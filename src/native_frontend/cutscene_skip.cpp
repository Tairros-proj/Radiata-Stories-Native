#include "cutscene_skip.h"
#include <stdexcept>

namespace radiata::frontend {
MenuRect CutsceneSkip::bounds(uint32_t item){
    if(item>1)throw std::out_of_range("Invalid confirmation item");
    const float x=item?350.f:200.f;return {x,240,x+100,280};
}
void CutsceneSkip::reset(){visible=false;focus=1;++generation;}
void CutsceneSkip::layout(MenuPointer& pointer)const{
    pointer.layout(generation,visible?std::vector<MenuItem>{{0,bounds(0),true},{1,bounds(1),true}}:std::vector<MenuItem>{},visible,visible);
}
SkipResult CutsceneSkip::input(SkipPolicy policy,uint32_t pressed,const MenuActions& mouse){
    if(policy==SkipPolicy::Unavailable){if(visible)reset();return SkipResult::None;}
    if(policy==SkipPolicy::TitleConfirmButton){
        if(visible)reset();
        return pressed&0x4000 ? SkipResult::Confirmed : SkipResult::None;
    }
    if(!visible){
        if(!(pressed&EscapeKey))return SkipResult::None;
        if(policy==SkipPolicy::Immediate)return SkipResult::Confirmed;
        open();return SkipResult::Opened;
    }
    if((pressed&(EscapeKey|0x2000))||mouse.back){reset();return SkipResult::Declined;}
    if(mouse.focus&&*mouse.focus<2)focus=*mouse.focus;
    if(mouse.steps%2)focus=1-focus;
    if(pressed&(16|32|64|128))focus=1-focus;
    const bool click=mouse.activate&&*mouse.activate<2;if(click)focus=*mouse.activate;
    if(!click&&!(pressed&(8|0x4000)))return SkipResult::None;
    const bool confirmed=yes();reset();return confirmed?SkipResult::Confirmed:SkipResult::Declined;
}
int64_t PauseClock::sample(int64_t now){
    if(now<0||now<last)throw std::runtime_error("Pause clock moved backward");
    last=now;return (frozen?begin:now)-excluded;
}
void PauseClock::pause(bool value,int64_t now){
    sample(now);if(value==frozen)return;
    if(value)begin=now;else excluded+=now-begin;
    frozen=value;
}
}
