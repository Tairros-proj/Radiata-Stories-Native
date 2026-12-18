#include "dialogue_timing.h"
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
size_t nextPoint(const std::string& text,size_t at){
    const auto lead=uint8_t(text.at(at));const size_t size=lead<128?1:lead>=0xc2&&lead<=0xdf?2:lead>=0xe0&&lead<=0xef?3:lead>=0xf0&&lead<=0xf4?4:0;
    require(size&&size<=text.size()-at,"Invalid dialogue timing UTF-8");
    uint32_t point=lead&(size==1?127:((1u<<(7-size))-1));
    for(size_t i=1;i<size;++i){const auto b=uint8_t(text[at+i]);require((b&0xc0)==0x80,"Invalid dialogue timing UTF-8");point=(point<<6)|(b&63);}
    require(point&&point<=0x10ffff&&!(point>=0xd800&&point<=0xdfff)&&
        (size==1||point>=(size==2?0x80u:size==3?0x800u:0x10000u)),"Invalid dialogue timing UTF-8");
    return at+size;
}
void valid(const DialogueTiming& p){
    require(p.id<=65535&&p.intervalQ8<=65535&&p.initialCreditQ8==2048&&p.waitTicks<=65535&&p.policy<=3&&
        !p.text.empty()&&p.text.size()<=65536,"Invalid dialogue timing policy");
    for(size_t i=0;i<p.text.size();)i=nextPoint(p.text,i);
    require(p.progressMarkers.size()<=1024,"Too many dialogue progress markers");size_t previous=0;
    for(const auto& [at,value]:p.progressMarkers){require(at>=previous&&at<=p.text.size()&&value<=65535&&
        (at==p.text.size()||(uint8_t(p.text[at])&0xc0)!=0x80),"Invalid dialogue progress marker");previous=at;}
    require(p.actions.size()<=1024&&(p.actions.empty()||p.progressMarkers.empty()),"Invalid action timeline");
    previous=0;bool terminal=false;
    using Kind=DialogueAction::Kind;
    for(const auto& a:p.actions){
        require(a.at>=previous&&a.at<=p.text.size()&&
            (a.at==p.text.size()||(uint8_t(p.text[a.at])&0xc0)!=0x80),"Invalid dialogue action boundary");
        previous=a.at;
        const auto [x,y,z]=a.arguments;
        require(!terminal||a.kind==Kind::ExitExpression,"Action follows dialogue completion");
        if(a.kind==Kind::ExitExpression){
            require(a.at==p.text.size(),"Completion expression before text end");terminal=true;
        }
        if(a.kind==Kind::Expression||a.kind==Kind::ExitExpression)
            require(x<=65535&&y<=255&&z<=65535,"Invalid timed dialogue expression");
        else if(a.kind==Kind::Pause)
            require(x>0&&x<=65535&&(x!=65535||y==1)&&y<=1&&z==0&&a.at<p.text.size(),"Invalid inline dialogue wait");
        else require((a.kind==Kind::Progress||a.kind==Kind::Interval)&&x<=65535&&y==0&&z==0,
                     "Invalid dialogue action or operand");
    }
}
}
DialogueTimings::DialogueTimings(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=16*1024*1024,"Dialogue timing file exceeds budget");std::ifstream in(path,std::ios::binary);
    auto word=[&]{uint32_t v;require(bool(in.read(reinterpret_cast<char*>(&v),4)),"Truncated dialogue timing");return v;};
    std::string magic(8,'\0');require(bool(in.read(magic.data(),8))&&(magic=="RNDIALT1"||magic=="RNDIALT2"||magic=="RNDIALT3"),"Invalid dialogue timing signature");
    const auto count=word();require(count&&count<=65536,"Invalid dialogue timing count");
    for(uint32_t i=0;i<count;++i){DialogueTiming p;p.id=word();const auto bytes=word();p.intervalQ8=word();p.initialCreditQ8=word();p.waitTicks=word();p.policy=word();
        require(bytes&&bytes<=65536,"Invalid dialogue timing text size");p.text.resize(bytes);require(bool(in.read(p.text.data(),bytes)),"Truncated dialogue timing text");
        if(magic=="RNDIALT2"){const auto markers=word();require(markers<=1024,"Too many dialogue progress markers");
            for(uint32_t j=0;j<markers;++j){const auto at=word(),value=word();p.progressMarkers.emplace_back(at,value);}}
        if(magic=="RNDIALT3"){
            p.follow=word();const auto countActions=word();require(countActions<=1024,"Too many dialogue actions");
            for(uint32_t j=0;j<countActions;++j){
                DialogueAction a;a.at=word();a.kind=DialogueAction::Kind(word());a.arguments={word(),word(),word()};
                p.actions.push_back(a);
            }
        }
        valid(p);
        require(pages.emplace(p.id,std::move(p)).second,"Duplicate dialogue timing page");}
    require(in.peek()==std::char_traits<char>::eof(),"Trailing dialogue timing data");
}
void DialogueTimings::validate(const DialogueCatalog& catalog)const{
    require(!pages.empty()&&pages.size()<=65536,"Invalid dialogue timing catalog");
    for(const auto& [id,p]:pages){valid(p);const auto found=catalog.pages.find(id);
        require(id==p.id&&found!=catalog.pages.end()&&found->second.text==p.text,"Dialogue timing does not match text catalog");
        uint32_t hops=0;
        for(auto next=p.follow;next!=UINT32_MAX;next=pages.at(next).follow)
            require(++hops<=32&&pages.contains(next),"Cyclic, oversized or missing dialogue continuation");
    }
}
DialogueTimeline::DialogueTimeline(const DialogueCatalog& catalog,const DialogueTimings& timing,DialogueHost& host)
    :catalog_(catalog),timing_(timing),host_(host){timing.validate(catalog);}
void DialogueTimeline::setMode(DialogueMode mode){
    require(!busy()&&(mode==DialogueMode::VoiceAndText||mode==DialogueMode::VoiceOnly||mode==DialogueMode::TextOnly),"Invalid/active dialogue mode change");mode_=mode;
}
void DialogueTimeline::begin(uint32_t id,uint64_t tick){
    require(!busy()&&tick<=1000000000&&(!clockStarted_||tick==lastTick_),"Invalid/overlapping timed dialogue request");
    const auto found=catalog_.pages.find(id);const auto t=timing_.pages.find(id);
    require(found!=catalog_.pages.end()&&t!=timing_.pages.end(),"Missing timed dialogue page");
    // All actors/expressions/voices resolve before the first sound or text.
    if(t->second.actions.empty())host_.validate(found->second);
    else {
        auto checkPage=found->second;
        for(const auto& action:t->second.actions)
            if(action.kind==DialogueAction::Kind::Expression||action.kind==DialogueAction::Kind::ExitExpression)
                checkPage.cues.push_back({DialogueCue::Kind::Expression,action.arguments});
        host_.validate(checkPage);
    }
    page_=&found->second;timingPage_=&t->second;startedAt_=tick;
    action_=0;pauseTicks_=0;interval_=timingPage_->intervalQ8;
    visible_=marker_=0;progress_=0;credit_=t->second.initialCreditQ8;remaining_=0;cuesStarted_=waiting_=voicePending_=fast_=hideText_=false;
}
std::string_view DialogueTimeline::visibleText()const{
    if(!page_||hideText_)return {};
    return std::string_view(page_->text).substr(0,visible_);
}
std::optional<uint64_t> DialogueTimeline::promptAge()const{
    // 2f2548..25f8: only a nonzero wait with policy bit 0 set owns
    // the type-2 prompt. Do not infer it from text length or voice time.
    if(!page_||hideText_||!visible_)return std::nullopt;
    if((waiting_&&timingPage_->waitTicks&&(timingPage_->policy&1))||(pauseTicks_&&pauseAllowsConfirm_))
        return lastTick_-waitStartedAt_;
    return std::nullopt;
}
void DialogueTimeline::enterWait(){waiting_=true;waitStartedAt_=lastTick_;remaining_=timingPage_->waitTicks;}
void DialogueTimeline::expression(const DialogueAction& action){
    try{host_.cue({DialogueCue::Kind::Expression,action.arguments},double(lastTick_));}
    catch(...){cancel();throw;}
}
void DialogueTimeline::stepWait(bool confirm){
    // Source policy bit 1 waits for the tagged speech channel. The fixed
    // post-speech hold is 42 scene ticks, NOT a duration guessed from WAV size.
    if(voicePending_){
        if(host_.voicePending())return;
        // A fresh confirm may end the voiced wait in Voice+Text, but not in
        // VoiceOnly. The earlier reveal action has already been consumed.
        if((timingPage_->policy&2)&&confirm&&mode_==DialogueMode::VoiceAndText){
            voicePending_=false;
        }else if(host_.voiceBusy()&&(timingPage_->policy&2))return;
        else if(!host_.voiceBusy()){
            voicePending_=false;
            if(timingPage_->policy&2)remaining_=42;
        }
    }
    if(timingPage_->waitTicks){
        if(remaining_&&remaining_!=65535)--remaining_;
        if(remaining_&&!((timingPage_->policy&1)&&confirm))return;
    }
    if(host_.voiceBusy())host_.cancelVoice();
    while(action_<timingPage_->actions.size()){
        const auto& a=timingPage_->actions[action_++];
        require(a.kind==DialogueAction::Kind::ExitExpression,"Dialogue closed before an inline action");
        expression(a);
    }
    const auto follow=timingPage_->follow;
    page_=nullptr;timingPage_=nullptr;++completed_;
    if(follow!=UINT32_MAX)begin(follow,lastTick_);
}
void DialogueTimeline::update(uint64_t tick,bool confirm){
    require(tick<=1000000000&&(!clockStarted_||tick==lastTick_+1),"Dialogue requires consecutive authored updates");clockStarted_=true;lastTick_=tick;
    if(!page_||tick<=startedAt_)return;
    if(!cuesStarted_){
        try{for(const auto& c:page_->cues){if(c.kind==DialogueCue::Kind::Voice&&mode_==DialogueMode::TextOnly)continue;
                host_.cue(c,double(tick));voicePending_|=c.kind==DialogueCue::Kind::Voice;}}
        catch(...){host_.cancelVoice();page_=nullptr;timingPage_=nullptr;throw;}
        cuesStarted_=true;hideText_=mode_==DialogueMode::VoiceOnly&&voicePending_;
    }
    if(waiting_){stepWait(confirm);return;}
    if(pauseTicks_){
        // A pause inside a run holds reveal credit, not the speech channel.
        // Markers immediately following it must not fire on entry.
        if(pauseAllowsConfirm_&&confirm)pauseTicks_=0;
        else if(pauseTicks_!=65535)--pauseTicks_;
        if(pauseTicks_)return;
        confirm=false;
    }
    // One action accelerates reveal; it cannot also dismiss the page. Source
    // fast reveal consumes four intervals per update, not an unbounded flush.
    if(confirm)fast_=true;
    credit_=fast_?uint64_t(interval_)*4:credit_+256;
    const bool hidden=hideText_;
    while(credit_>=interval_){
        while(marker_<timingPage_->progressMarkers.size()&&timingPage_->progressMarkers[marker_].first==visible_)
            progress_=timingPage_->progressMarkers[marker_++].second;
        using Kind=DialogueAction::Kind;
        while(action_<timingPage_->actions.size()){
            const auto& a=timingPage_->actions[action_];
            if(a.at!=visible_||a.kind==Kind::ExitExpression)break;
            ++action_;
            if(a.kind==Kind::Pause){
                waitStartedAt_=lastTick_;
                pauseTicks_=a.arguments[0];pauseAllowsConfirm_=a.arguments[1]!=0;
                return;
            }
            if(a.kind==Kind::Progress)progress_=a.arguments[0];
            else if(a.kind==Kind::Expression)expression(a);
            else if(a.kind==Kind::Interval)interval_=a.arguments[0];
        }
        if(credit_<interval_)return;
        if(visible_==page_->text.size()){enterWait();stepWait(false);return;}
        const char c=page_->text[visible_];visible_=nextPoint(page_->text,visible_);
        if(c!='\n'&&(!hidden||c==' '))credit_-=interval_;
    }
}
void DialogueTimeline::cancel(){if(page_){host_.cancelVoice();page_=nullptr;timingPage_=nullptr;}visible_=0;remaining_=pauseTicks_=0;}
void TimedStoryServices::request(const std::string& name,std::span<const int32_t> args,double tick){
    if(name=="dialogue_start"){
        require(args.size()==1&&args[0]>=0&&std::isfinite(tick)&&tick>=0&&tick<=1000000000&&std::floor(tick)==tick,"Invalid timed dialogue request");
        dialogue_.begin(uint32_t(args[0]),uint64_t(tick));
    }else if(name=="dialogue_cancel"){require(args.empty(),"Invalid dialogue cancel request");dialogue_.cancel();}
    else other_.request(name,args,tick);
}
bool TimedStoryServices::busy(const std::string& name,uint32_t selector,double tick){
    if(name=="dialogue"){require(selector<=65535,"Invalid dialogue progress selector");return dialogue_.busy()&&(!selector||dialogue_.progress()<selector);}
    return other_.busy(name,selector,tick);
}
int32_t TimedStoryServices::query(const std::string& name,uint32_t selector,double tick){
    if(name=="dialogue_busy")return busy("dialogue",selector,tick)?1:0;
    return other_.query(name,selector,tick);
}
}
