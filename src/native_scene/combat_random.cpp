#include "combat_random.h"
#include <bit>
#include <limits>
#include <stdexcept>

namespace radiata::scene {
CombatRandom::CombatRandom(uint32_t seed){
    // Resident123b20: unrolled54 stores at(21*i)%55, with seed in slot55.
    // Unsigned native arithmetic deliberately retains source SUBU wrapping.
    state_.values[55]=seed;uint32_t current=1,previous=seed;
    for(uint32_t i=1;i<55;++i){state_.values[(21*i)%55]=current;
        const auto next=previous-current;previous=current;current=next;}
    for(unsigned i=0;i<3;++i)refill();
    state_.cursor=55; // First draw performs the fourth source refill.
}
CombatRandom::CombatRandom(const CombatRandomState& state):state_(state){
    if(state.cursor<1||state.cursor>55||state.values[0]!=0)throw std::runtime_error("Invalid combat random checkpoint");
}
void CombatRandom::refill(){
    // Resident123d90: forward in-place subtractive updates. The second loop
    // intentionally consumes values already updated by the first loop.
    for(size_t i=1;i<=24;++i)state_.values[i]-=state_.values[i+31];
    for(size_t i=25;i<=55;++i)state_.values[i]-=state_.values[i-24];
}
uint32_t CombatRandom::next(){
    if(state_.draws==std::numeric_limits<uint64_t>::max())throw std::runtime_error("Combat random draw counter overflow");
    if(++state_.cursor==56){refill();state_.cursor=1;}
    ++state_.draws;return state_.values[state_.cursor];
}
uint32_t CombatRandom::modulo(uint32_t maximum){return maximum?next()%maximum:0;}
int32_t CombatRandom::ascending(int32_t minimum,int32_t maximum){
    if(maximum<minimum)throw std::runtime_error("Descending combat behavior random interval");
    const uint32_t width=uint32_t(int64_t(maximum)-minimum);
    return int32_t(int64_t(minimum)+modulo(width));
}
float CombatRandom::unitFromWord(uint32_t word){
    // Resident12399c..1239dc: jam the discarded bit before signed conversion,
    // double when the original word had its top bit set, then scale by the
    // original binary32 constant. The upper endpoint is slightly above1.
    volatile float value=word<0x80000000u?float(word):float((word>>1)|(word&1));
    if(word>=0x80000000u)value=value+value;
    volatile float result=value*std::bit_cast<float>(uint32_t(0x2f800001));
    return result;
}
float CombatRandom::variance(){return unitFromWord(next());}
uint32_t CombatRandom::bounded(uint32_t maximum,CombatDamageDraw){
    if(!maximum)throw std::runtime_error("Zero-size combat damage random interval");
    return modulo(maximum);
}
}
