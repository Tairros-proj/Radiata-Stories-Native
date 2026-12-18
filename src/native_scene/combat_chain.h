#pragma once
#include <cstdint>

namespace radiata::scene {
enum class CombatChainEvent {None,Start,Update,End};

// Battle HUD 3e7898..3e7a44. One instance per HUD, not per attacker.
// Sample the selected target's reaction.normalCount190 once per battle
// update (zero for no target). The actor owns its existing 75-tick timeout.
// armedNow is the controlled actor's selected-target contact on this tick
// (39d8a8 -> 394fb0 stamps battle time; 394f60 tests equality).
struct CombatChainDisplay {
    uint32_t value=0;
    bool visible=false;
    CombatChainEvent event=CombatChainEvent::None;

    void step(uint32_t count,bool armedNow) noexcept {
        event=CombatChainEvent::None;
        armed_|=armedNow;
        // The source compares signed counters. UINT32_MAX is a non-incrementing
        // sentinel, never a request for 99 hits.
        const auto current=static_cast<int32_t>(count);
        if(!count){
            if(visible)event=CombatChainEvent::End;
            visible=false;
            value=0;
            armed_=false;
        }else if(current>=2&&current>previous_&&(visible||armed_)){
            // A teammate may advance a chain after the player opened it.
            // A downward nonzero sample doesn't close the widget or rewrite
            // its digits, but DOES update the previous sample for next tick.
            event=visible?CombatChainEvent::Update:CombatChainEvent::Start;
            if(!visible)armed_=false;
            value=count<100?count:99; // 3ee0d0 and 3edffc; cap only the digits.
            visible=true;
        }
        previous_=current;
    }
private:
    int32_t previous_=0; // +394
    bool armed_=false;   // +3a3
};
}
