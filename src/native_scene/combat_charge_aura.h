#pragma once
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace radiata::scene {
struct CombatChargeAuraEligibility {
    // Selected family3 bank capability byte+10, NOT motion playback flags.
    // Bit1 is built by2bc234..25c from the existence of bank clip11.
    uint8_t capabilityFlags=0;
    uint8_t team=0,status=0,actionCategory=0;
    float readiness=0;
};
// Source399494..399668. The persistent full-gauge aura is an action-owned
// effect, independent of the transient special title and attack event actors.
inline bool combatChargeAuraEligible(const CombatChargeAuraEligibility& value){
    if(value.team>15||!std::isfinite(value.readiness)||value.readiness<0)
        throw std::runtime_error("Invalid charge aura readiness/team");
    return (value.capabilityFlags&2)&&value.team&&value.readiness>=1&&
        value.status!=9&&value.status!=10&&value.actionCategory!=0&&
        (value.actionCategory<9||value.actionCategory>12);
}
// Action+27c lifetime and +2b0 preparation timer. This is independent of the
// +2a0 counter-attack window:39e970 reads +2b0 for special admission.
struct CombatChargeAuraState {
    bool active=false;
    float preparationFrames=0;
};
inline void advanceCombatChargeAura(CombatChargeAuraState& state,
    const CombatChargeAuraEligibility& eligibility,float elapsed){
    if(!std::isfinite(elapsed)||elapsed<0||!std::isfinite(state.preparationFrames)||
        (!state.active&&state.preparationFrames!=0))
        throw std::runtime_error("Invalid charge preparation clock");
    const bool desired=combatChargeAuraEligible(eligibility);
    if(desired&&!state.active){state.active=true;state.preparationFrames=300;}
    else if(!desired&&state.active){state.active=false;state.preparationFrames=0;}
    //399670..399690 subtracts the elapsed source tick only while positive;
    // it does not clamp a fractional last step back to zero.
    if(state.preparationFrames>0)state.preparationFrames-=elapsed;
}
}
