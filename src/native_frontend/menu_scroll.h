#pragma once
#include "gamepad.h"
#include <cstddef>
#include <cmath>

namespace radiata::frontend {
// US 2be244/31f740: 12 ticks of initial delay and 3 ticks between pulses,
// tested before advancing. Run the clock at 60 Hz, not the presentation rate.
// A pulse while the 6-tick row animation is busy is ignored (31edd8/31f3b0).
class MenuScroll {
public:
    enum Lane { Off, Row, Scroll, Limit };
    // 31d658/31d7c8: the jump from last to first (or first to last) needs
    // a new press. Sliding the window itself has no cursor tween.
    static Lane list(uint32_t held,size_t index,size_t count,size_t first=0,size_t visible=0){
        if(index>=count)return Off;
        if(held&PadButton::Up){
            if(!index)return Limit;
            return visible&&index==first?Scroll:Row;
        }
        if(index+1>=count)return Limit;
        return visible&&index+1==first+visible?Scroll:Row;
    }
    // Return extra edges only. The original press is still routed normally.
    uint32_t poll(Lane lane,uint32_t pressed,uint32_t held,double seconds){
        using namespace PadButton;
        const auto direction=held&(Up|Down);
        if(lane==Off||direction==0||direction==(Up|Down)||(pressed&~(Up|Down))){
            *this={};return 0;
        }
        if(pressed&direction){
            armed_=direction;remaining_=13.;return 0;
        }
        if(direction!=armed_){*this={};return 0;}
        remaining_-=seconds*60.;
        if(remaining_>1e-7)return 0;
        // No bursts after a slow frame, loading stall or window drag.
        const double period=lane==Scroll?4.:8.;
        remaining_=period+std::fmod(remaining_,period);
        return lane==Limit?0:direction;
    }
private:
    uint32_t armed_=0;
    double remaining_=0;
};
}
