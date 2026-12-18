#pragma once
#include "combat_actions.h"
#include "combat_contacts.h"
#include "combat_travel.h"
#include <optional>

namespace radiata::scene {
class CombatAttackTransition;
class CombatAttackTransitionHost;
// 0x3f3200: blend in, hold, blend out, indexed by the pre-contact chain.
struct CombatStaggerTiming {unsigned blend,hold,exit;};
inline constexpr CombatStaggerTiming combatStaggerTiming(uint32_t prior){
    constexpr std::array<CombatStaggerTiming,7> rows{{{8,18,28},{6,14,22},{5,12,19},
        {5,12,18},{5,11,16},{4,9,14},{3,7,11}}};
    return prior<rows.size()?rows[prior]:CombatStaggerTiming{};
}
// One live owner, shared by the battle state and reaction coordinator. Source
// count sentinels are UINT32_MAX; timer FLT_MAX means indefinite. Negative
// expired timers are retained, not clamped or reconstructed from animation.
struct CombatReactionState {
    uint32_t normalCount190=0,guardCount198=0,airborneCount1a0=0;
    float timer194=0,timer19c=0,timer1a4=0,guardTimer2a0=0;
    float holdFrames=0; // Embedded coordinator+18; advanced by CombatReactions.
    bool operator==(const CombatReactionState&)const=default;
    void advance(float deltaTicks,std::optional<uint8_t> geometryState);
};
enum class CombatNormalReactionKind:uint8_t {None=0,Stagger=1,LethalKnockdown=2};
struct CombatNormalReactionContext {
    bool rootAttackerStatus80=false; // Source389b60(root,80): exempts the 5% gate.
    bool airborne=false; // Exact source stack170, not inferred from actor Y.
    float targetYaw=0,attackDirectionYaw=0;
    // A resolved absent physical component skips39c620..898. The safe default
    // requires explicit policy; it does not infer absence from missing data.
    bool targetGeometryPresent=true;
    std::optional<uint32_t> targetGeometryFlags; // Geometry.word4, initially RCAD60.
};
// Returns {targetYaw, attackDirectionYaw} from the live independent anchors.
// Source attack direction points attacker->target (not target->attacker).
std::array<float,2> combatReactionAngles(CombatTargetPosition attacker,CombatTargetPosition target,Vec4 targetOrientation);
struct CombatGroundImpulseState {
    Vec3 velocity{},integral{},displacement{};
    float fractionalTicks=0;
    uint8_t flags=0; // Source physical-owner85, not actor geometry policy flags.
    bool operator==(const CombatGroundImpulseState&)const=default;
};
struct CombatGroundImpulseContext {
    float mass=0,drag=0; // Live physical-owner7c/80; unknown is not default1.
    uint8_t geometryState=0;
    bool ownerMovementBlocked=false; // Actor resource+34!=0.
};
struct CombatGroundImpulsePlan {
    CombatGroundImpulseState before,after;
    float force=0,pitch=0,yaw=0;
    bool applied=false;
};
// Exact grounded final-reaction0/1 path: prepare2b2cc0, then39b510 clears
// vertical impulse and2b2ab0 consumes it. Does not move an actor by itself.
CombatGroundImpulsePlan prepareCombatGroundImpulse(const CombatTechniqueParameter&,
    float attackDirectionYaw,float attackerModifier14,const CombatGroundImpulseContext&,const CombatGroundImpulseState&);
// Script-authored velocity is already a velocity, not a technique force: no
// mass division or damage-angle conversion. Source2b2ea0 then2b2ab0, bounded to
// the grounded branch. The caller supplies the actual actor's source heading.
// A vertical request needs an airborne/floor owner and is rejected, not erased.
CombatGroundImpulseState prepareCombatScriptGroundVelocity(Vec3 localVelocity,float actorYaw,
    const CombatGroundImpulseContext&);
// Script-consumed knockdown velocity and its authored skeletal phase breaks.
// The source physical owner predicts flight durations to retime the pose; a
// fixed-speed animation plus an independently invented arc is not equivalent.
struct CombatScriptedRecoil {
    CombatGroundImpulseState impulse;
    Vec3 position{};
    std::array<float,4> phaseLengths{};
    float motionSpeed=1;
    uint8_t geometryState=0;
    uint32_t landings=0;
};
void validateCombatScriptPhysicalState(const CombatGroundImpulseState&,const CombatGroundImpulseContext&);
// A0/1 on a contact fall consumes the pending polar force before the
// grounded fallback can clear Y. The two -1 markers omit the bounce.
CombatScriptedRecoil prepareCombatImpactRecoil(const CombatGroundImpulsePlan&,
    float firstFrame,std::array<float,4> phaseEnds,const CombatGroundImpulseContext&,
    float relativeHeight=0,unsigned airborneHits=0);
CombatScriptedRecoil prepareCombatScriptedRecoil(Vec3 localVelocity,float actorYaw,Vec3 position,
    float firstFrame,std::array<float,4> phaseEnds,const CombatGroundImpulseContext&,uint32_t resourceFlags,float lastFrame);
// Certified flat-stage branch: source resource bit19 is clear, hence the
// floor is Y0 (2b1cb4). Map-height/wall queries are not fabricated here.
void advanceCombatScriptedRecoil(CombatScriptedRecoil&,const CombatGroundImpulseContext&,float deltaTicks);
// Native physical state owner2b22a0/2b2140. Displacement is returned for the
// real geometry/scene owner; caller must enforce that owner's movement/map
// policy. This handler never teleports, guesses contacts or changes actor Y.
Vec3 advanceCombatGroundImpulse(CombatGroundImpulseState&,const CombatGroundImpulseContext&,float deltaTicks);
struct CombatReactionEffectRequest {
    // Preset5 is the critical hit effect. Otherwise an authored resource/slot.
    uint32_t preset=0,resource=0,slot=0;
    bool operator==(const CombatReactionEffectRequest&)const=default;
};
struct CombatReactionSoundRequest {
    uint32_t sound=0,volume=112,pan=64;
    bool operator==(const CombatReactionSoundRequest&)const=default;
};
struct CombatNormalReactionPlan {
    bool accepted=false,missed=false;
    uint8_t damageKind=0,recordKind=3; // 4 only after successful stagger submission.
    int32_t computedDamage=0;
    CombatNormalReactionKind kind=CombatNormalReactionKind::None;
    uint8_t preferredVariant=0;
    float knockdownYaw=0; // Action2b8, source attack direction + pi for rear variant.
    float blendFrames=0,holdFrames=0,exitBlendFrames=0;
    CombatReactionState countersAfter;
    std::optional<CombatReactionEffectRequest> effect;
    std::optional<CombatReactionSoundRequest> sound;
};
// Bounded ordinary grounded, zero-numeric-effect contact branch.
// Damage below5% maxHP suppresses only ordinary stagger; HP protection does
// not suppress counters, feedback, or calculated-damage meter gains. Knockdown,
// The lethal fallback uses real knockdown16 -> held17 animation. Dedicated
// death19/removal and airborne status branches still fail before mutation.
CombatNormalReactionPlan prepareNormalCombatReaction(const CombatContactResult&,
    const CombatTechniqueParameter&,const CombatNormalReactionContext&,const CombatReactionState&);

struct CombatReactionTransition {
    uint8_t previous=0,requested=0;
    float facingTolerance=0;
    // Source397490->290bb0 rebases the turn-component orientation to the
    // current rendered actor orientation. It must not reset position or yaw.
    bool rebaseOrientation=false;
};
struct CombatReactionBatch {
    std::optional<CombatActionMotionRequest> motion;
    std::optional<CombatActionMotionRequest> queuedMotion;
    std::optional<float> knockdownYaw;
    std::optional<CombatReactionTransition> transition;
    bool stopLocomotion=false;
    // Source391d38 generic idle request after real direct ownership ends.
    bool returnToIdle=false;
    uint32_t idleFlags=0;
};
class CombatReactionOutput {
public:
    virtual ~CombatReactionOutput()=default;
    virtual bool hasReactionMotion(uint8_t base,uint8_t variant)const=0;
    // Preflight ALL resources/effects before any HP or reaction mutation.
    // Caller must not interleave mutations before matching noexcept commit.
    virtual bool canApplyReaction(const CombatReactionBatch&)const=0;
    virtual void commitReaction(const CombatReactionBatch&)noexcept=0;
};
enum class CombatReactionRequestResult {NoReaction,PermissionDenied,MissingMotion,OutputRejected,Submitted};
struct CombatReactionRequestOutcome {
    CombatReactionRequestResult result=CombatReactionRequestResult::NoReaction;
    uint8_t recordKind=3;
};
class CombatReactions;
class CombatReactionSubmission {
public:
    const CombatReactionRequestOutcome& outcome()const noexcept{return outcome_;}
    const CombatReactionBatch& batch()const noexcept{return batch_;}
private:
    friend class CombatReactions;
    const CombatReactions* owner_=nullptr;
    CombatReactionRequestOutcome outcome_;
    CombatReactionBatch batch_;
    CombatActionState before_;
    CombatTravelTransitionState beforeCategory_;
    CombatReactionState beforeReaction_;
    float hold_=0,exitBlend_=0;
    uint8_t requested_=15,fallback_=1;
};
struct CombatReactionPlaybackObservation {
    uint8_t baseClip=0,variant=0;
    uint32_t flags=0;
    float speed=1;
};
enum class CombatReactionAdvance {Nothing,Waiting,OutputRejected,Released};
// Does not own a duplicate action coordinator or attack history. Initial
// scope1/3<->15; interruptions of state4 or other reactions fail closed until
// their entry/exit handlers are bound. Recovery observes real animation owners.
class CombatReactions {
public:
    CombatReactions(CombatActions&,CombatTravelTransition&,CombatReactionState&);
    // Bind the SAME attack owner; state4 must execute its exit callback when
    // a reaction replaces the swing, including sequence/contact cleanup.
    void bindAttackTransition(CombatAttackTransition&,CombatAttackTransitionHost&);
    CombatReactionSubmission prepareRequest(const CombatNormalReactionPlan&,
        const CombatActionPolicy&,const CombatActionContext&,const CombatReactionOutput&)const;
    bool canCommitRequest(const CombatReactionSubmission&)const noexcept;
    CombatReactionRequestOutcome commitRequest(const CombatReactionSubmission&,CombatReactionOutput&)noexcept;
    CombatReactionRequestOutcome request(const CombatNormalReactionPlan&,
        const CombatActionPolicy&,const CombatActionContext&,CombatReactionOutput&);
    bool commitPending(CombatReactionOutput&);
    CombatReactionAdvance advanceHold(float deltaTicks,
        const CombatReactionPlaybackObservation&,const CombatActionContext&,CombatReactionOutput&);
    bool commitRecovery(CombatReactionOutput&);
    const CombatActionMotionState& motionCoordinator()const noexcept;
private:
    CombatActions& actions_;
    CombatTravelTransition& category_;
    CombatReactionState& state_;
    CombatAttackTransition* attack_=nullptr;
    CombatAttackTransitionHost* attackHost_=nullptr;
};
}
