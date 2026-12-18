#include "combat_special.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>
namespace radiata::scene {
bool combatSpecialEligible(const CombatSpecialEligibility& e){
    if(!std::isfinite(e.readiness)||e.readiness<0||e.deathPhase>4)
        throw std::runtime_error("Invalid special-attack eligibility");
    // 3ceef0. Keep these facts separate: HP alone is not action readiness or
    // death-animation state, and meter admission is rechecked after the fade.
    return e.actionReady&&e.readiness>=1&&e.statusAllowed&&e.deathPhase!=1&&e.targetAvailable&&e.targetAlive;
}
int32_t combatSpecialGaugeCost(int32_t reduction){
    if(reduction<INT16_MIN||reduction>INT16_MAX)throw std::runtime_error("Invalid special gauge modifier");
    // 3cf2f0..354: distinct binary32 operations; the source caps only the
    // upper side. Negative modifiers can increase the cost above100.
    volatile float fraction=float(100-std::min(reduction,100))/100.f;
    volatile float scaled=100.f*fraction;
    volatile float rounded=std::bit_cast<float>(uint32_t(0x3f7d70a4))+scaled;
    return int32_t(rounded);
}
bool CombatSpecial::request(CombatSpecialRequest r){
    if(!r.actor||!r.target||r.actor==r.target)throw std::runtime_error("Invalid special-attack ownership");
    if(busy()||!combatSpecialEligible(host_.eligibility(r.actor)))return false;
    host_.prepare(r);host_.beginFade(8,8);owner_=r;phase_=Phase::Fading;return true;
}
void CombatSpecial::update(){
    if(phase_==Phase::Idle)return;
    if(phase_==Phase::Fading){
        if(!host_.fadeReady())return;
        if(!combatSpecialEligible(host_.eligibility(owner_->actor))||!host_.start(*owner_)){
            host_.release(false);owner_.reset();phase_=Phase::Idle;return;
        }
        phase_=Phase::Playing;return;
    }
    if(phase_==Phase::Finishing){host_.release(true);owner_.reset();phase_=Phase::Idle;return;}
    // 3cf240 consumes only the authored event flag0x1299. A slow frame,
    // repeated update or an elapsed cinematic duration does not spend meter.
    if(host_.consumeGaugeSignal())host_.consumeGauge(owner_->actor,combatSpecialGaugeCost(host_.gaugeReduction(owner_->actor)));
    if(!host_.running())phase_=Phase::Finishing;
}
}
