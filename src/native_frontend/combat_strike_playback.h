#pragma once
#include "combat_visuals.h"
#include "combat_strike.h"

namespace radiata::frontend {
class CombatVisualStrikeHost {
public:
    virtual ~CombatVisualStrikeHost()=default;
    virtual void requestAction6e()=0;
    // CLEAR255 removes this attacker from every registered target's cooldowns.
    virtual void clearStrikeCooldowns()=0;
    virtual void attackControl3(uint8_t operand)=0;
};
// Connects authored attack events to the SAME native clock and geometry used
// for rendering. Collision/damage are a separate simulation step after advance.
// This is a strike-event owner, not the projected-away effect/audio sidecars.
class CombatVisualStrikePlayback {
public:
    CombatVisualStrikePlayback(CombatVisuals&,uint32_t actor,const scene::CombatStrikeCatalog&,
        const scene::CombatTechniqueCatalog::Selection&,float weaponOffset,
        scene::CombatStrikeState&,CombatVisualStrikeHost&);
    bool hasSchedule(uint8_t base,uint8_t variant,uint32_t techniqueId)const;
    void preflight(uint8_t base,uint8_t variant,uint32_t techniqueId)const;
    const CombatVisuals& visuals()const{return visuals_;}
    uint32_t actor()const{return actor_;}
    // Bind only an already accepted direct motion at its initial/pre-roll
    // frame. Initial events are deferred to advance, after state4 entry reset.
    // Stats can remap a motion identity to a different technique; the action
    // owner supplies its resolved ID instead of deriving it from the filename.
    void begin(double tick,uint8_t base,uint8_t variant,uint32_t techniqueId);
    void advance(double tick);
    void finish();
    bool active()const{return timeline_.has_value();}
    uint64_t generation()const{return generation_;}
private:
    CombatVisuals& visuals_;uint32_t actor_;size_t node_;
    const scene::CombatStrikeCatalog& catalog_;
    const scene::CombatTechniqueCatalog::Selection& techniques_;
    float weaponOffset_;
    scene::CombatStrikeState& state_;CombatVisualStrikeHost& host_;
    std::optional<scene::CombatStrikeTimeline> timeline_;
    const scene::CombatTechniqueAction* action_=nullptr;
    std::vector<scene::CombatStrikeEvent> initial_;
    std::string key_;uint64_t motionGeneration_=0,generation_=0;
    double tick_=0;
    bool faulted_=false;
    void apply(const scene::CombatStrikeEvent&);
    void dispatch(std::span<const scene::CombatStrikeEvent>,uint64_t generation);
};
}
