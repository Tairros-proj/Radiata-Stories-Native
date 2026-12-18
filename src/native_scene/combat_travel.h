#pragma once
#include "combat_actions.h"
#include "combat_targeting.h"
#include "motion_graph.h"
#include <optional>

namespace radiata::scene {
struct CombatReactionState;
// Imported from the selected model/bank, not inferred from actor identity.
struct CombatTravelProfile {
    std::array<uint8_t,5> capabilities{};
    float facingRate=0; // Selected RCAD +0c, radians per authored update unit.
};
enum class CombatFacingTarget { None, DirectTransform, TurnController };
// Per-fighter locomotion only. Never scale the battle clock or attack clips.
struct CombatTravelPace {
    float stride=1,turn=1;
};
struct CombatTravelContext {
    uint8_t appearanceState=0,status=0;
    int16_t speedModifier=0; // Signed Stats+b0 payload+0a; upper clamp only.
    bool playerIdentityMatches=false; // Actual player actor AND instance match.
    uint8_t slowEffectCount=0; // Stats+b0 payload byte28.
    bool facingAllowed=false; // Exact Action+3c permission result.
    CombatFacingTarget facingTarget=CombatFacingTarget::None;
    CombatTravelPace pace;
};
struct CombatTravelFacing {
    float yaw=0;
    // nullopt means the source has no turn component: set orientation directly.
    std::optional<float> maximumRadians;
};
struct CombatTravelCommitContext {
    uint8_t animationPendingPriority=0; // Animation request arbitration, not action state.
    bool animationOverrideActive=false; // Manager+36c !=0 forces state request.
    // True only when the graph already owns desired action "walk" in the same
    // variant. A stop clip owned by "idle" is false: a renewed walk must stage
    // its deferred stop->start transition. Never infer from clip/state3 alone.
    bool sameTravelRequest=false;
    bool sameIdleRequest=false; // Desired graph action "idle", not current clip.
    float currentPlaybackSpeed=1;
    float primaryRateOverride=0,secondaryRateOverride=0; // Manager378/37c.
};
struct CombatTravelBatch {
    std::optional<CombatTravelFacing> facing;
    std::optional<MotionStateRequest> motion;
    std::optional<float> rate; // Apply in place BEFORE a new graph request.
    std::optional<uint8_t> selectMotionFamily; // Source2bb8e0, not a no-op hint.
    uint8_t animationPriority=3,variant=0;
    bool animationSubmitted=false; // Includes same-request + zero/no-rate cases.
    bool coordinatorChanged=false;
    uint8_t previousState=0,requestedState=3;
};
class CombatTravelOutput {
public:
    virtual ~CombatTravelOutput()=default;
    // Preflight the entire batch (bindings, graph ownership, family selection,
    // notification and facing) before changing animation. False means NOTHING
    // was applied. Never accept an unsupported command as a successful no-op.
    virtual bool applyTravel(const CombatTravelBatch&)=0;
};
enum class CombatTravelRequestResult { NoDirection, PermissionDenied, OutputRejected, Staged };
enum class CombatTravelCommitResult { NothingPending, Superseded, OutputRejected, AnimationPriorityRejected, Applied };
struct CombatTravelPending {uint8_t variant=0;uint32_t flags=0;float speed=0;};
class CombatTravel {
public:
    CombatTravel(CombatActionMotionState& sharedCoordinator,CombatTravelProfile);
    CombatTravel(const CombatTravel&)=delete;
    CombatTravel& operator=(const CombatTravel&)=delete;
    // Source39abf0: facing precedes state3 eligibility. Zero does not walk or
    // stop. Direction magnitude is an animation multiplier, NOT world velocity.
    CombatTravelRequestResult requestDirection(const CombatTargetPosition&,
        const CombatActionPolicy&,const CombatTravelContext&,CombatTravelOutput&);
    // Source391ab0/2bb6c0. Caller invokes at the shared coordinator commit point,
    // after higher-priority action producers have had their turn this tick.
    CombatTravelCommitResult commit(const CombatTravelCommitContext&,CombatTravelOutput&);
    const std::optional<CombatTravelPending>& pending()const{return pending_;}
    const CombatActionMotionState& motionCoordinator()const{return coordinator_;}
private:
    CombatActionMotionState& coordinator_;
    CombatTravelProfile profile_;
    std::optional<CombatTravelPending> pending_;
};
struct CombatIdleProfile {
    // Source391300 asks for direct base clip1 +50*variant, NOT the travel
    // capability table. These are resolved selected-bank resource facts.
    bool normalMotionAvailable=false,alternateMotionAvailable=false;
};
struct CombatIdleContext {
    uint8_t appearanceState=0,status=0,slowEffectCount=0;
};
class CombatIdle {
public:
    CombatIdle(CombatActionMotionState& sharedCoordinator,CombatIdleProfile);
    CombatIdle(const CombatIdle&)=delete;
    CombatIdle& operator=(const CombatIdle&)=delete;
    // Source39864c/393030: stage default state1 AFTER the current coordinator
    // commit. A fresh travel/action producer supersedes it before next commit.
    // This never stops locomotion or clears another producer's intent.
    CombatTravelRequestResult request(const CombatActionPolicy&,const CombatIdleContext&);
    CombatTravelCommitResult commit(const CombatTravelCommitContext&,CombatTravelOutput&);
    // Direct motion ownership falling to zero stages state1 without a new
    // status-idle request. Source391bc8 commits its callback, then391d38 submits
    // neutral variant0 at animation priority1. No 0x40 active-rate override.
    // Bounded normal attack4->1 path; does not synthesize completion itself.
    CombatTravelCommitResult commitCompletionFallback(const CombatTravelCommitContext&,CombatTravelOutput&);
    const std::optional<CombatTravelPending>& pending()const{return pending_;}
private:
    CombatActionMotionState& coordinator_;
    CombatIdleProfile profile_;
    std::optional<CombatTravelPending> pending_;
};
// Pure native helpers also support offline source-catalog validation/tests.
uint8_t combatTravelVariant(uint8_t status,const std::array<uint8_t,5>& capabilities);
float combatTravelSpeed(float positiveMagnitude,const CombatTravelContext&);
std::optional<float> combatTravelRate(float requested,float primaryOverride,float secondaryOverride);
std::optional<float> combatTravelBlend(const CombatActionMotionState&);
std::optional<float> combatIdleBlend(const CombatActionMotionState&);

// Source2bb6c0 arbitrates a single update's request, not the number of clips in
// the animation queue. The caller publishes only after output preflight.
class CombatAnimationFrameArbiter {
public:
    uint8_t pendingPriority()const noexcept{return priority_;}
    bool canSubmit(uint8_t priority)const noexcept{return priority>=priority_;}
    bool submit(uint8_t priority)noexcept{if(!canSubmit(priority))return false;priority_=priority;return true;}
    void finishUpdate()noexcept{priority_=0;} // Source2bb068..078, after playback.
private:
    uint8_t priority_=0; // Source constructor2bbe5c..6c.
};
struct CombatTravelTransitionState {
    uint8_t outputCategory=0; // Source action281, authored state-category table.
    uint8_t retainedCategory=0,resumeState=255; // Action282/2c, AI resume state.
    uint8_t transitionMarker=0; // Opaque action2c3; no guard/skill meaning guessed.
    float facingTolerance=0; // Selected resource's active movement-facing gate.
    bool operator==(const CombatTravelTransitionState&)const=default;
};
class CombatTravelTransition {
public:
    CombatTravelTransition(CombatTravelTransitionState,float authoredFacingTolerance,bool playerIdentityMatches);
    // Coordinator is embedded at Action+1c, so its alternate(+10) and this
    // callback's resumeState(Action+2c) are ONE source field. Bind explicitly
    // before live use; an initial mismatch or another owner is an error.
    void bindMotionCoordinator(CombatActionMotionState&);
    void bindReactionState(CombatReactionState&);
    CombatTravelTransitionState state()const noexcept;
    // Exact callback396c90 subset. Other action transitions must be implemented
    // separately; this is not permission to omit their attack/skill side effects.
    bool canApply(uint8_t previous,uint8_t requested)const noexcept{
        return (previous==1&&requested==3)||(previous==3&&requested==1)||
            (previous==2&&(requested==1||requested==3)&&reaction_)||
            (previous==6&&(requested==1||requested==3)&&targetActionChannels_);
    }
    bool apply(uint8_t previous,uint8_t requested)noexcept;
    float travelFacingTolerance()const noexcept{return authoredTolerance_;}
private:
    friend class CombatAttackTransition;
    friend class CombatReactions;
    friend class CombatControl;
    friend class CombatTargetAction;
    CombatActionChannels* targetActionChannels_=nullptr;
    CombatTravelTransitionState state_;
    CombatActionMotionState* coordinator_=nullptr;
    CombatReactionState* reaction_=nullptr;
    void clearControlReaction()noexcept;
    void applyState(const CombatTravelTransitionState&)noexcept;
    float authoredTolerance_;
    bool player_;
};
}
