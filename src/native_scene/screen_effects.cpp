#include "screen_effects.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool ok,const char *why){if(!ok)throw std::runtime_error(why);}
void valid(double tick){require(std::isfinite(tick)&&tick>=0&&tick<=1e9,"Invalid native screen-effect time");}
}
void ScreenEffects::command(double tick,double duration){
    valid(tick);require(tick>=lastRequest_&&std::isfinite(duration)&&duration>=0&&duration<=65535,"Invalid native screen-effect command");lastRequest_=tick;
}
void ScreenEffects::fade(double tick,double duration,bool out,bool hold,Vec3 color){
    for(float x:color)require(std::isfinite(x)&&x>=0&&x<=1,"Invalid native fade color");
    command(tick,duration);fade_=Fade{tick,duration,out,hold,color};
    transition_.reset(); // An active replacement cancels the previous channel.
}
void ScreenEffects::transition(double tick,double duration,double holdTicks){
    require(std::isfinite(holdTicks)&&holdTicks>=0&&holdTicks<=65535,"Unsupported native transition delay");
    command(tick,duration);transition_=Transition{nextId_++,tick,duration,holdTicks};
    // Do not cancel an existing fade until its composited image was copied.
}
void ScreenEffects::frameBlend(double tick,float coefficient){
    require(std::isfinite(coefficient)&&coefficient>=0&&coefficient<=1,"Invalid native frame blend");
    command(tick,0);
    // A renderer can outlive its script, and two scripts may begin a blend
    // at the same tick. Never inherit a previous owner's framebuffer.
    static std::atomic<uint64_t> sequence{0};
    if(frameWeight_==1&&coefficient<1)blendSequence_=++sequence;
    frameWeight_=coefficient;blendAt_=tick;
}
void ScreenEffects::captured(uint64_t id,double tick){
    valid(tick);require(transition_&&transition_->id==id&&!transition_->captured&&tick>=transition_->requested,"Invalid native transition capture acknowledgement");
    transition_->captured=true;transition_->at=tick;fade_.reset();
}
ScreenEffectFrame ScreenEffects::frame(double tick)const{
    valid(tick);ScreenEffectFrame result;
    if(tick>=blendAt_){result.frameWeight=frameWeight_;result.blendSequence=blendSequence_;}
    if(fade_&&tick>=fade_->at){const auto &f=*fade_;const double elapsed=tick-f.at;
        if(elapsed<f.duration||f.hold){
            const float fraction=f.duration>0?float(std::clamp(elapsed/f.duration,0.0,1.0)):1;
            result.overlay={f.color[0],f.color[1],f.color[2],f.out?fraction:1-fraction};
        }
    }
    if(transition_&&tick>=transition_->requested){const auto &t=*transition_;
        result.transition=t.id;result.capture=!t.captured;
        if(t.captured){const double elapsed=std::max(0.0,tick-t.at-t.hold);
            result.snapshotOpacity=t.duration>0?float(1-std::clamp(elapsed/t.duration,0.0,1.0)):0;}
    }
    return result;
}
bool ScreenEffects::busy(double tick,bool captureOnly)const{
    valid(tick);if(needsCapture())return true;if(captureOnly)return false;
    return (fade_&&tick<fade_->at+fade_->duration)||
        (transition_&&tick<transition_->at+transition_->hold+transition_->duration);
}
}
