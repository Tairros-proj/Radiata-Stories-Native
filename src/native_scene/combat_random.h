#pragma once
#include "combat_damage.h"
#include <array>

namespace radiata::scene {
// Native deterministic random stream shared by behavior and damage consumers.
// The encounter/session owner supplies its seed. This does not assume the
// original game's current seed, tick count or global draw history.
struct CombatRandomState {
    std::array<uint32_t,56> values{};
    uint32_t cursor=55;
    uint64_t draws=0;
    bool operator==(const CombatRandomState&)const=default;
};
class CombatRandom final:public CombatDamageRandom {
public:
    explicit CombatRandom(uint32_t seed);
    explicit CombatRandom(const CombatRandomState&);
    uint32_t next();
    uint32_t modulo(uint32_t exclusiveMaximum); // Zero consumes no random word.
    // BCBop6/3d9af0 uses unsigned span then1239f0; this is NOT resident123a40,
    // whose separate two-bound helper takes an absolute signed-wrapped span.
    int32_t ascending(int32_t minimum,int32_t exclusiveMaximum);
    float variance()override;
    uint32_t bounded(uint32_t exclusiveMaximum,CombatDamageDraw)override;
    const CombatRandomState& state()const{return state_;}
    // Separate conversion permits endpoint tests independent of stream seed.
    static float unitFromWord(uint32_t);
private:
    CombatRandomState state_;
    void refill();
};
}
