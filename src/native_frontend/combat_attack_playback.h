#pragma once
#include "combat_strike_playback.h"
#include "combat_attack.h"

namespace radiata::frontend {
// Concrete normal-swing output. The action owner stages state4 only AFTER play
// succeeds; commitEntry runs at the next coordinator update, not inside play.
class CombatVisualAttackPlayback {
public:
    CombatVisualAttackPlayback(CombatVisuals&,uint32_t actor,scene::CombatAttackTransition&,
        scene::CombatAttackTransitionHost&,scene::CombatAnimationFrameArbiter&,CombatVisualStrikePlayback&);
    bool play(double tick,const scene::CombatActionMotionRequest&,uint32_t resolvedTechniqueId);
    bool commitEntry(double tick);
    bool awaitingNextUpdate(double tick)const noexcept{return !entryCommitted_&&requestedTick_==tick;}
    // After advancing visuals, BEFORE refreshing coordinator override count.
    // Also call after entry commit for the first instance update. Same-tick
    // calls are idempotent; terminal markers precede fallback replacement.
    void advance(double tick);
private:
    CombatVisuals& visuals_;uint32_t actor_;size_t node_;
    scene::CombatAttackTransition& transition_;scene::CombatAttackTransitionHost& host_;
    scene::CombatAnimationFrameArbiter& arbiter_;CombatVisualStrikePlayback& strikes_;
    bool entryCommitted_=false;
    double requestedTick_=-1;
};
}
