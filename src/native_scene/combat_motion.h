#pragma once
#include "combat.h"
#include "animation.h"

namespace radiata::scene {
struct CombatMotionBinding {
    uint32_t fighter=0;
    CombatEventKind event=CombatEventKind::AttackStarted;
    std::optional<CombatPhase> phase;
    std::optional<std::string> action;
    std::string motion;
    MotionRequest request;
};
// Routes combat events into the SAME resident animation controller used by
// scenes. Attack clips, hit reactions and defeat clips are explicit bindings;
// no character names, guessed clip indices, speed fitting or AI live here.
// Hit/Defeated select the recipient, other events select the acting fighter.
class CombatMotionRouter {
public:
    CombatMotionRouter(AnimationController&,std::vector<CombatMotionBinding>,double animationTicksPerCombatTick=1);
    void consume(uint64_t tick,std::span<const CombatEvent>);
    uint64_t applied()const{return applied_;}
private:
    AnimationController& animation_;
    std::vector<CombatMotionBinding> bindings_;
    double clockScale_=1;
    std::optional<uint64_t> lastTick_;
    uint64_t applied_=0;
};
}
