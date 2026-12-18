#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace radiata::scene {
// Absolute deadlines avoid adding every scheduler oversleep to the next frame.
// Late frames advance to the current slot; no burst of obsolete frames is drawn.
// A fixed-step simulation may use the elapsed slots instead of counting
// scheduler jitter a second time. Audio and continuous clocks stay independent.
class FrameCadence {
public:
    using Clock=std::chrono::steady_clock;
    explicit FrameCadence(Clock::time_point origin,double hz=60):origin(origin),hz(hz){
        if(!std::isfinite(hz)||hz<=0||hz>1000)throw std::invalid_argument("Invalid native frame cadence");
    }
    Clock::time_point deadline()const{return deadlineFor(next);}
    // Read before submitted(), from the same frame-start timestamp. Only
    // consecutive active frames count missed slots. A resumed clock takes
    // this slot alone; a capped stall never leaves debt on a later frame.
    uint64_t elapsedSlots(Clock::time_point at,bool continuous,uint64_t cap)const{
        if(at<deadline())return 0;
        return std::min(cap,continuous?slotAt(at)-next+1:uint64_t(1));
    }
    void submitted(Clock::time_point at){
        const auto following=slotAt(at)+1;
        skipped+=following-next-1;next=following;
    }
    uint64_t missedSlots()const{return skipped;}
private:
    Clock::time_point deadlineFor(uint64_t slot)const{
        return origin+std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(double(slot)/hz));
    }
    uint64_t slotAt(Clock::time_point at)const{
        const double slots=std::chrono::duration<double>(at-origin).count()*hz;
        if(slots<0||slots>1e12)throw std::invalid_argument("Invalid native frame timestamp");
        auto slot=std::max(next,uint64_t(std::floor(slots)));
        // duration_cast truncates fractional clock units. Recognize the
        // exact deadline of a late slot instead of submitting twice there.
        if(at>=deadlineFor(slot+1))++slot;
        return slot;
    }
    Clock::time_point origin;double hz;uint64_t next=0,skipped=0;
};
}
