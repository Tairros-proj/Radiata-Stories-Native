#include "dialogue_window.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace radiata::scene {
namespace {void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}}
SpeakerNames::SpeakerNames(const std::filesystem::path& path){
    check(std::filesystem::file_size(path)<=16*1024*1024,"Speaker catalog exceeds budget");std::ifstream in(path,std::ios::binary);
    auto read=[&](auto& n){check(bool(in.read(reinterpret_cast<char*>(&n),sizeof(n))),"Truncated speaker catalog");};
    auto word=[&]{uint32_t n;read(n);return n;};
    char magic[8];check(bool(in.read(magic,8))&&std::string_view(magic,8)=="RNDNAME1","Invalid speaker catalog signature");
    const auto count=word();check(count&&count<=65536,"Invalid speaker count");
    for(uint32_t i=0;i<count;++i){const auto keyBytes=word(),bytes=word(),glyphs=word();
        check(keyBytes&&keyBytes<=128&&bytes&&bytes<=256&&glyphs&&glyphs<=64&&glyphs<=bytes,"Invalid speaker text lengths");
        std::string key(keyBytes,'\0');SpeakerName name;name.text.resize(bytes);
        check(bool(in.read(key.data(),keyBytes))&&bool(in.read(name.text.data(),bytes)),"Truncated speaker text");
        check(std::all_of(key.begin(),key.end(),[](unsigned char c){return(c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='/'||c=='-'||c=='_';}),"Invalid speaker identity");
        uint32_t end=0;float previous=-1;
        for(uint32_t j=0;j<glyphs;++j){DialogueGlyph g;g.code=word();g.endByte=word();read(g.bounds);g.color={1,90.f/128,33.f/128,1};
            check(g.endByte>end&&g.endByte<=bytes&&g.endByte-end<=4,"Invalid name UTF-8 range");
            uint32_t code=uint8_t(name.text[end]);const auto length=g.endByte-end;
            check(length==(code<128?1u:code<224?2u:code<240?3u:4u),"Speaker text splits a character");
            if(length>1){check(code>=0xc2&&code<=0xf4,"Invalid name UTF-8");code&=(1u<<(7-length))-1;
                for(uint32_t k=end+1;k<g.endByte;++k){check((uint8_t(name.text[k])&0xc0)==0x80,"Invalid name continuation");code=(code<<6)|(uint8_t(name.text[k])&63);}}
            check(code==g.code&&code>=32&&code<=0x10ffff&&!(code>=0xd800&&code<=0xdfff)&&
                (length==1||code>=(length==2?128u:length==3?2048u:65536u)),"Invalid/mismatched name glyph");end=g.endByte;
            for(auto v:g.bounds)check(std::isfinite(v),"Nonfinite name geometry");
            check(g.bounds[0]>=0&&g.bounds[0]>previous&&g.bounds[0]<=4096&&g.bounds[1]==0&&g.bounds[2]>0&&g.bounds[2]<=512&&g.bounds[3]>0&&g.bounds[3]<=512,"Invalid name geometry");
            previous=g.bounds[0];name.width=std::max(name.width,g.bounds[0]+g.bounds[2]);name.glyphs.push_back(g);
        }
        check(end==bytes&&names.emplace(std::move(key),std::move(name)).second,"Incomplete/duplicate speaker name");
    }
    check(in.peek()==std::char_traits<char>::eof(),"Trailing speaker catalog data");
}
SpeakerPanel SpeakerWindows::sample(const Slot& slot)const{
    SpeakerPanel result;result.request=slot.request;const auto age=tick_-slot.since;
    if(slot.state==State::Closing&&age<4)return slot.held;
    const float width=slot.state==State::Closing||slot.state==State::Open?12.f:float(std::min<uint64_t>(age,12));
    const float fade=slot.state==State::Closing?float(6-std::min<uint64_t>(age,6))/3:width/12;
    const float base=slot.request.side==WindowSide::Left?120.f:24.f;
    const float slope=slot.request.side==WindowSide::Left?-8.f:8.f;
    result.reveal=std::trunc((256.f/12)*width)/256;
    result.leftAlpha=std::trunc(base*fade)/128;
    result.rightAlpha=std::trunc((base+slope*width)*fade)/128;
    const float name=slot.state==State::Closing?fade:slot.state==State::Open?1.f:float(std::clamp<int64_t>(int64_t(age)-8,0,24))/24;
    const auto alpha=std::trunc(128*name);result.nameAlpha=alpha/128;result.shadowAlpha=std::trunc(alpha*.4f)/128;
    return result;
}
void SpeakerWindows::update(uint64_t tick){
    check(tick>=tick_&&tick<=60ull*60*60*24*365,"Speaker clock moved backwards or exceeded budget");tick_=tick;
    for(auto& slot:slots_)if(slot){const auto age=tick_-slot->since;
        if(slot->state==State::Closing&&age>=6)slot.reset();
        else if(slot->state==State::Opening&&age>=32)slot->state=State::Open;
    }
}
void SpeakerWindows::closeSlot(Slot& slot){
    if(slot.state==State::Closing)return;slot.held=sample(slot);slot.heldAge=slot.state==State::Open?32:std::min<uint64_t>(32,tick_-slot.since);slot.state=State::Closing;slot.since=tick_;
}
void SpeakerWindows::open(uint64_t tick,const SpeakerRequest& request){
    check(!request.key.empty()&&request.key.size()<=128&&request.character<=65535&&request.variant<=255&&(request.side==WindowSide::Left||request.side==WindowSide::Right)&&
        std::isfinite(request.x)&&std::isfinite(request.y)&&std::abs(request.x)<=4096&&std::abs(request.y)<=4096,"Invalid speaker request");
    update(tick);auto& current=slots_[current_];
    if(current&&current->request==request){
        if(current->state==State::Closing){
            // Before the close delay expires, continue the original reveal.
            // Once fading out, the source reopens fully rather than restarting.
            const bool fading=tick_-current->since>=4;
            if(fading){current->state=State::Open;current->since=tick_;}
            else if(current->heldAge==32){current->state=State::Open;current->since=tick_;}
            else {current->state=State::Opening;current->since=tick_-current->heldAge;}
        }
        return;
    }
    if(current)closeSlot(*current);current_=(current_+1)%slots_.size();
    slots_[current_]=Slot{request,State::Opening,tick_,0,{}};
}
void SpeakerWindows::close(uint64_t tick){update(tick);if(slots_[current_])closeSlot(*slots_[current_]);}
void SpeakerWindows::cancel(){for(auto& slot:slots_)slot.reset();}
std::array<std::optional<SpeakerPanel>,2> SpeakerWindows::panels()const{
    std::array<std::optional<SpeakerPanel>,2> result;
    for(size_t i=0;i<slots_.size();++i)if(slots_[i])result[i]=sample(*slots_[i]);return result;
}
}
