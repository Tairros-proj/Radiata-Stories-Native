#pragma once
#include "combat_visuals.h"
#include "combat_travel.h"
#include "combat_attack.h"

namespace radiata::frontend {
// Concrete native output for the certified normal-travel graph. Gameplay
// supplies actual permissions/stats; this adapter never fabricates readiness.
// The transition and priority owners are shared with the actor's other action
// producers. Unsupported families/transitions fail before any visual mutation.
class CombatVisualTravelOutput final:public scene::CombatTravelOutput {
public:
    CombatVisualTravelOutput(CombatVisuals&,uint32_t actor,
        scene::CombatActionMotionState&,scene::CombatTravelTransition&,scene::CombatAnimationFrameArbiter&);
    // Called after the shared simulation clock reaches this integer tick.
    // Caller owns arbiter.finishUpdate() at the end of the action update.
    void at(double tick);
    scene::CombatTravelCommitContext context()const;
    bool applyTravel(const scene::CombatTravelBatch&)override;
    void bindAttackTransition(scene::CombatAttackTransition&,scene::CombatAttackTransitionHost&);
    const CombatVisuals& visuals()const{return visuals_;}
    uint32_t actor()const{return actor_;}
    const scene::CombatActionMotionState& motionCoordinator()const{return coordinator_;}
private:
    CombatVisuals& visuals_;
    uint32_t actor_;size_t node_;
    scene::CombatActionMotionState& coordinator_;
    scene::CombatTravelTransition& transition_;
    scene::CombatAnimationFrameArbiter& arbiter_;
    double tick_=0;
    scene::CombatAttackTransition* attack_=nullptr;
    scene::CombatAttackTransitionHost* attackHost_=nullptr;
};
}
