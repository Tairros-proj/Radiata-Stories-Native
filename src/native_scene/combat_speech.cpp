#include "combat_speech.h"
#include "combat_random.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string>

namespace radiata::scene {
namespace {
constexpr uint32_t preempt=1,ending=2,repeatable=4,dropIfBusy=8,showPortrait=16,skipDelay=32,ignoreOcclusion=64;
void require(bool valid,const char* reason){
    if(!valid)throw std::runtime_error(reason);
}
}
SpeechConditions::SpeechConditions(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<4096,"Oversized battle speech conditions");
    std::ifstream in(path);std::string key;
    require(bool(in>>key>>longEvent>>longAt>>idleEvent>>period>>bound>>chance>>hurtEvent>>protect
                 >>exempt0>>exempt1>>abort0>>abort1>>block0>>block1)&&key=="RADIATA_COMBAT_SPEECH_CONDITIONS_V1"&&
            longAt&&period&&bound&&chance<=bound&&protect&&exempt0<=255&&exempt1<=255&&abort0<=255&&abort1<=255&&
            block0<=255&&block1<=255&&!(in>>key),"Invalid battle speech conditions");
}
std::span<const SpeechRequest> CombatAmbientSpeech::advance(std::span<const uint32_t> party,CombatRandom& random){
    ++normalTicks_;++interval_;
    size_t count=0;
    const auto pick=[&](uint32_t event){
        if(!party.empty())requests_[count++]={party[random.modulo(uint32_t(party.size()))],event};
    };
    if(normalTicks_==rules_.longAt)pick(rules_.longEvent);
    if(interval_>rules_.period){
        interval_-=rules_.period;
        if(!party.empty()&&random.modulo(rules_.bound)<rules_.chance)pick(rules_.idleEvent);
    }
    return {requests_.data(),count};
}
CombatSpeech::CombatSpeech(const std::filesystem::path& path,const SpeechConditions& conditions):conditions_(conditions){
    require(std::filesystem::file_size(path)<32768,"Oversized battle speech rules");
    std::ifstream in(path);
    std::string magic;
    require(bool(in>>magic>>warning_>>threshold_>>protection_>>retry_)&&magic=="RADIATA_COMBAT_SPEECH_RULES_V1"&&
            warning_<=65535&&threshold_>0&&threshold_<=1&&protection_>=0&&protection_<=65535&&
            retry_>0&&retry_<=1,"Invalid battle speech timing");
    for(auto& allowed:statusAllowed_){
        unsigned gate;
        require(bool(in>>gate)&&gate<=1,"Invalid battle speech status");
        allowed=gate!=0;
    }
    unsigned count;
    require(bool(in>>count)&&count<=256,"Invalid battle speech rule count");
    for(unsigned i=0;i<count;++i){
        uint32_t event;
        Rule rule;
        require(bool(in>>event>>rule.priority>>rule.flags>>rule.duration)&&event<=65535&&
                rule.priority<=255&&!(rule.flags&~(preempt|ending|repeatable|dropIfBusy|showPortrait|skipDelay|ignoreOcclusion))&&
                (!(rule.flags&ending)||(event>=219&&event<=221))&&
                rule.duration>0&&rule.duration<=65535&&rules_.emplace(event,rule).second,
                "Invalid battle speech descriptor");
    }
    require(!(in>>magic),"Trailing battle speech rules");
    require(rules_.contains(warning_)&&rules_.contains(conditions.longEvent)&&rules_.contains(conditions.idleEvent)&&
            rules_.contains(conditions.hurtEvent)&&protection_==float(conditions.protect),"Missing battle speech descriptor");
}

bool CombatSpeech::obstructed(float x0,float y0,float x1,float y1){
    // 3bc9f0 projects the player and target before checking the bottom
    // left third. Bounds are inclusive and the order of the points may flip.
    return std::isfinite(x0)&&std::isfinite(y0)&&std::isfinite(x1)&&std::isfinite(y1)&&
           std::max(x0,x1)>=0&&std::min(x0,x1)<=640.f/3&&std::max(y0,y1)>=320&&std::min(y0,y1)<=480;
}
bool CombatSpeech::low(const CombatSpeechActor& actor)const{
    return actor.hp>0&&actor.maxHp>0&&float(actor.hp)/float(actor.maxHp)<=threshold_;
}
bool CombatSpeech::victory(const CombatSpeechActor& actor,uint64_t ticks){
    // 3bdaf0 clears in-flight conversation before the winner is admitted.
    clear();
    if(actor.hp<=0||actor.status>=statusAllowed_.size()||!statusAllowed_[actor.status])return false;
    return submit(actor,actor.status?220:(ticks>=conditions_.longAt||low(actor)?219:221));
}
bool CombatSpeech::damaged(const CombatSpeechActor& actor,bool specialApplication){
    // 3af348..418: death withdraws only a not-yet-started warning. Other
    // HP mutations can notify again below the threshold; admission, not a
    // guessed threshold-crossing latch, prevents duplicate active messages.
    if(actor.hp<=0){
        std::erase_if(queue_,[&](const Entry& e){return e.handle==actor.handle&&e.event==warning_;});
        return false;
    }
    return !specialApplication&&low(actor)&&submit(actor,warning_);
}
bool CombatSpeech::reacted(const CombatSpeechActor& actor,uint8_t reaction){
    if(!active_||active_->handle!=actor.handle||active_->elapsed<conditions_.protect||
       reaction==conditions_.exempt0||reaction==conditions_.exempt1)return false;
    return submit(actor,conditions_.hurtEvent);
}
unsigned CombatSpeech::pendingItems(uint32_t handle)const{
    // 3bd78c dequeues one item on release of its actor's theft speech.
    // Keep the payload with its script so cancellation cannot desync it.
    const auto owns=[handle](const auto& e){return e.handle==handle&&e.item;};
    return unsigned(active_&&owns(*active_))+unsigned(std::count_if(queue_.begin(),queue_.end(),owns));
}
bool CombatSpeech::submit(const CombatSpeechActor& actor,uint32_t event,uint32_t item){
    const auto found=rules_.find(event);
    if(found==rules_.end()||!actor.handle||actor.team||!actor.participant||actor.policy==1||actor.policy==2)return false;
    const auto& rule=found->second;
    const auto same=[&](const auto& e){return e.handle==actor.handle&&e.event==event;};
    // 3bde30..3be0d8. Pending and active entries participate in duplicate
    // checks, but a new priority can never reorder the running script.
    if(!(rule.flags&repeatable)&&((active_&&same(*active_))||std::any_of(queue_.begin(),queue_.end(),same)))return false;
    const auto priority=[&](const Entry& e){return rules_.at(e.event).priority;};
    if((rule.flags&dropIfBusy)&&(active_||(!queue_.empty()&&rule.priority>=priority(queue_.front()))))return false;
    if(queue_.size()>=256)return false;
    if(rule.flags&preempt)active_.reset(); // 3bda20: retain other waiting scripts.
    for(auto i=queue_.begin();i!=queue_.end();){
        if(priority(*i)<rule.priority)break;
        if(rules_.at(i->event).flags&dropIfBusy)i=queue_.erase(i);
        else ++i;
    }
    const auto pos=std::find_if(queue_.begin(),queue_.end(),[&](const Entry& e){return priority(e)>rule.priority;});
    const bool head=!active_&&pos==queue_.begin();
    queue_.insert(pos,{actor.handle,event,item});
    if(head)delay_=retry_;
    return true;
}
void CombatSpeech::finish(){
    active_.reset();
    delay_=!queue_.empty()&&(rules_.at(queue_.front().event).flags&skipDelay)?retry_:protection_;
}
void CombatSpeech::clear(){
    active_.reset();
    queue_.clear();
    delay_=0;
}
void CombatSpeech::step(float ticks,std::span<const CombatSpeechActor> actors,
                        bool portraitObstructed,bool disabled,bool interrupt,bool scriptFinished){
    require(std::isfinite(ticks)&&ticks>=0,"Invalid combat speech step");
    if(interrupt){
        if(active_)finish();
        return;
    }
    if(!ticks)return;
    const auto resolve=[&](uint32_t handle)->const CombatSpeechActor*{
        for(const auto& actor:actors)if(actor.handle==handle)return &actor;
        return nullptr;
    };
    const auto valid=[&](const CombatSpeechActor* actor){
        return actor&&actor->participant&&!actor->team&&actor->status<statusAllowed_.size()&&statusAllowed_[actor->status];
    };
    // 3bcc40: protect the first 60 ticks from camera/action conflicts, not
    // from script completion or status loss. Duration has a strict > test.
    if(active_){
        const auto* actor=resolve(active_->handle);
        const auto& rule=rules_.at(active_->event);
        if(scriptFinished||!valid(actor)||(rule.duration!=65535&&active_->elapsed>float(rule.duration)))finish();
        else if(active_->elapsed>=protection_&&(actor->action==conditions_.abort0||actor->action==conditions_.abort1)){
            finish();
            if(!actor->suppressActionReply)submit(*actor,conditions_.hurtEvent);
        }else if(active_->elapsed>=protection_&&portraitObstructed&&!(rule.flags&ignoreOcclusion))finish();
        else if(rule.flags&showPortrait)active_->portrait=true;
    }
    // 3be5c8..3be708. The delay runs only until admission. New queue
    // heads reset it; the 60-tick gap applies to an already queued line.
    if(!active_&&delay_>0){
        delay_=std::max(0.f,delay_-ticks);
        while(!queue_.empty()&&delay_==0){
            const auto entry=queue_.front();
            const auto& rule=rules_.at(entry.event);
            const auto* actor=resolve(entry.handle);
            if(!actor||!actor->participant||actor->team){queue_.pop_front();continue;}
            const bool blockedAction=actor->action==conditions_.block0||actor->action==conditions_.block1;
            const bool hurt=entry.event==conditions_.hurtEvent;
            if(disabled||!valid(actor)||(!hurt&&blockedAction)||(portraitObstructed&&!(rule.flags&ignoreOcclusion))){
                if(rule.flags&dropIfBusy){queue_.pop_front();continue;}
                delay_=retry_;
                break;
            }
            queue_.pop_front();
            // 3bd3f0: interruption scripts check this late, with a discard
            // result rather than admission deferred until the action ends.
            if(hurt&&blockedAction)continue;
            // 3bd2d0: the warning can be stale by the time its script starts.
            if(entry.event==warning_&&!low(*actor))continue;
            active_=CombatSpeechCue{entry.handle,entry.event,++serial_,0,false,entry.item};
            break;
        }
    }
    if(active_)active_->elapsed+=ticks;
}
}
