#pragma once
#include "combat_visuals.h"
#include "combat_reaction.h"

namespace radiata::frontend {
// Concrete visual output only. CombatReactions owns the shared coordinator,
// categories, counters and cancellation of action intents. This adapter owns
// no duplicate gameplay state and observes real direct-motion completion.
class CombatVisualReactionPlayback final:public scene::CombatReactionOutput {
public:
    CombatVisualReactionPlayback(CombatVisuals&,uint32_t actor,scene::CombatApproach&,
                                 scene::CombatAnimationFrameArbiter&);
    void at(double tick); // shared visuals must already be at this integer tick
    bool hasReactionMotion(uint8_t base,uint8_t variant)const override;
    bool canApplyReaction(const scene::CombatReactionBatch&)const override;
    // Known data/policy failures are rejected by canApply before state changes.
    // Unexpected allocation/internal failures are fatal, never swallowed into
    // a false successful reaction after HP/coordinator state was committed.
    void commitReaction(const scene::CombatReactionBatch&)noexcept override;
    std::optional<scene::CombatReactionPlaybackObservation> observation()const;
private:
    CombatVisuals& visuals_;uint32_t actor_;size_t node_;
    scene::CombatApproach& approach_;scene::CombatAnimationFrameArbiter& arbiter_;
    double tick_=-1;
    std::optional<scene::CombatReactionPlaybackObservation> motion_;
    std::string motionKey_;uint64_t generation_=0;
    std::optional<float> knockdownYaw_;
    std::string downedKey_;
};
}
