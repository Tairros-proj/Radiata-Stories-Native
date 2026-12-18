#pragma once
#include "combat_techniques.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>

namespace radiata::scene {
// Imported transition/status policy. This is native domain data, never a
// memory-mapped guest structure. Numeric states retain authored identities.
class CombatActionPolicy {
public:
    using Transitions=std::array<std::array<bool,19>,19>;
    using StatusRules=std::array<bool,16>;
    explicit CombatActionPolicy(const std::filesystem::path&);
    CombatActionPolicy(Transitions,StatusRules control,StatusRules attack);
    bool transition(uint8_t previous,uint8_t requested)const;
    bool controlAllowed(uint8_t status)const;
    bool attackAllowed(uint8_t status)const;
private:
    Transitions transitions_{};
    StatusRules control_{},attack_{};
};
struct CombatActionMotionState {
    uint8_t current=0,pendingPriority=255,alternate=255;
    bool transitionLocked=false,blocked=false;
    bool blendOverride=false,blendFromNeutral=false,blendFromNonzeroClip=false;
    float previousExitBlend=0;
    uint32_t currentClip=0; // Source resolved motion identity, not a pointer.
    uint32_t playbackFlags=0;
    float attackSpeed=1; // Source393410; Action+134 is the explicit rate setter.
    bool changed=false;
    uint8_t completionFallback=255; // Source coordinator0e, not a boolean changed marker.
    uint32_t observedOverrideCount=0; // Saved source manager36c direct-motion ownership count.
    bool reblockOnOverrideDrop=false; // Source12 special393120 path, currently unsupported.
    bool operator==(const CombatActionMotionState&)const=default;
};
struct CombatActionChannels {
    // Independent source intent channels. Names deliberately do not invent
    // guard/evade/skill interpretations for uncertified action identities.
    uint8_t primary=0,secondary=0,auxiliary=0,targeted=0;
    int32_t target=-1;
    float steering=-1;
    bool primaryMarker=false;
    uint8_t attackMode=0; // Source action29d, not the primaryMarker29e.
    uint8_t controlMode=0,controlVariant=0;
    bool controlRequested=false,controlRestricted=false;
    uint8_t attackApproachMode=0;
    bool attackRequestLocked=false,comboRequestLocked=false,followupRequested=false;
    int32_t action=-1;
    float approachFrames=0,counterWindowFrames=0;
    bool operator==(const CombatActionChannels&)const=default;
};
struct CombatActionState {
    bool controlActive=false,controlDesired=false;
    uint8_t controlDelay=0;
    CombatActionMotionState motion;
    CombatActionChannels channels;
    float downedTicks=0; // Action+2b4, not the phase-2 death countdown.
    bool operator==(const CombatActionState&)const=default;
};
struct CombatActionContext {
    uint8_t appearanceState=0,status=0; // Appearance component+40 virtual38, NOT actor lifecycle.
    // Source status60==1 or equipment/skill payload byte28>0 halves speed.
    bool halveMotionSpeed=false;
    int32_t currentTarget=-1;
    bool approachAdditionalFlag=false; // Source action+278 exists.
};
struct CombatActionMotionRequest {
    uint8_t baseClip=0,variant=0,priority=0;
    uint32_t flags=0;
    float speed=1,blendFrames=0;
    bool blendTranslation=true; // Negative source blend becomes positive bone preroll, false here.
    float firstFrame=0,lastFrame=0; // last0 means authored end; explicit subranges are native frames.
    // Source391380 passes time0/start0 for the control clips in this subset.
};
struct CombatAttackApproachRequest {
    int32_t action=-1,target=-1,mode=-1;
    uint32_t flags=3;
    float speed=1;
};
struct CombatPrimaryLocomotion {
    bool active=false;
    int32_t result=0;
    uint32_t contactFlags=0;
};
struct CombatPrimaryTarget {
    int32_t actor=-1;
    uint8_t inactiveResult=0; // Exact target Action+f8 result; only1 bypasses facing.
    std::optional<float> absoluteFacingAngle;
};
struct CombatPrimaryContext {
    CombatActionContext action;
    uint8_t actorLifecycle=0; // Separate38a570 full-update activation gate.
    bool playerIdentityMatches=false;
    float elapsedFrames=1;
    std::optional<CombatPrimaryLocomotion> locomotion;
    std::optional<CombatPrimaryTarget> target;
    std::optional<uint32_t> markedActionMeter; // Stats+d8, required only by marked requests.
};
enum class CombatPrimaryResult { Unchanged, Waiting, Facing, AttackSubmitted, Cancelled };
struct CombatActionFacingStep {
    bool resetOrientation=false,ownsFacing=false;
    int32_t target=-1;
};
class CombatActionOutput {
public:
    virtual ~CombatActionOutput()=default;
    // Full2000-equivalent cancellation: controller, locomotion and steering.
    virtual void stopMovement()=0;
    //397d30 only stops locomotion for selected intent channels.
    virtual void stopLocomotion()=0;
    virtual bool hasMotion(uint8_t baseClip,uint8_t variant)=0;
    // Return true only after accepting this exact native animation request.
    // Missing binding/resources must not be replaced by a successful no-op.
    virtual bool playMotion(const CombatActionMotionRequest&)=0;
    // Exact source locomotion+58 request. Accept only if the native locomotion
    // component owns this real intent. Acceptance alone is not movement/contact.
    virtual bool beginAttackApproach(const CombatAttackApproachRequest&,const CombatTechniqueAction&)=0;
};
class CombatActions {
public:
    explicit CombatActions(CombatActionState initial={});
    const CombatActionState& state()const{return state_;}
    // Advance once after this fighter's motion commits, before later AI
    // owners run. Behavior property 17 is a read, never a timer update.
    void advanceDowned(uint8_t previousMotion,uint8_t committedCategory,float deltaTicks);
    int32_t downedDuration()const;
    // Shared source coordinator for other native action producers. They must
    // preserve the same permission/priority/commit rules, never own a copy.
    CombatActionMotionState& motionCoordinator(){return state_.motion;}
    const CombatActionMotionState& motionCoordinator()const{return state_.motion;}
    // Source200f/3d6290. Repeat requests do not restart an existing delay.
    void setControl(bool enabled);
    // One source scheduler update, after movement and before wait countdown.
    // Delay is UPDATE-counted, not scaled by elapsed frames.
    void advanceControl(const CombatActionPolicy&,const CombatActionContext&,CombatActionOutput&);
    // Source2009: always cancel movement first; only stage targeted intent
    // when exact state6 permission accepts. No damage or immediate clip implied.
    bool requestTargetAction(const CombatActionPolicy&,const CombatActionContext&,CombatActionOutput&);
    // Source399d20 concrete nonnegative normal-action branch. The behavior
    // caller performs its stop/reset prefix BEFORE selector resolution. The
    // original direct-swing/continuation paths fail closed until their separate
    // playback/combination contracts are implemented; no fake rejection/hit.
    bool requestNormalAction(const CombatActionPolicy&,const CombatActionContext&,
        int32_t concreteAction,const CombatTechniqueAction&,CombatActionOutput&);
    // Source3977d0 ->397c60 ->3929f0; queued command already resolved by
    // the sequence owner. Blend comes from its extracted command matrix.
    bool continueNormalAction(const CombatActionPolicy&,const CombatActionContext&,int32_t action,float blend,CombatActionOutput&);
    // Source398654..3988bc, called after coordinator commit/default-idle staging.
    // Arrival only advances primary1->2; a later update passes the exact facing
    // gate before requesting a real motion. No damage is produced here.
    CombatPrimaryResult advancePrimary(const CombatActionPolicy&,const CombatPrimaryContext&,CombatActionOutput&);
    // Source398d00..db8: target-facing intent must submit clip10/state6,
    // or cancel on rejection. Leaving the completed state clears the intent.
    CombatPrimaryResult advanceTargetAction(const CombatActionPolicy&,const CombatActionContext&,
        const std::optional<CombatPrimaryTarget>&,CombatActionOutput&);
    //398e00..398f54: one shared target-facing lane for all action intents.
    // FLT_MAX persists while admission waits; finite values count down, then
    // negative values rebase orientation once. Category9 suspends this lane.
    CombatActionFacingStep advanceFacing(uint8_t committedCategory,float elapsedFrames);
    // Source391b80..bc8: observe the REAL direct-animation owner/queue count.
    // A decrease stages the recorded fallback; no duration/timer is inferred.
    void refreshMotionOverride(uint32_t actualOwnedDirectMotions);
    // Source397d30: clear specific intent channels and associated target/
    // steering values; preserve channels that source partial cancellation keeps.
    void cancelIntents(bool full,CombatActionOutput&);
    bool canTransition(const CombatActionPolicy&,const CombatActionContext&,uint8_t requested)const;
    // Source397b20: active intents override the committed visual category.
    // The caller supplies the category after any retained-animation mapping.
    uint8_t intentCategory(uint8_t committedCategory)const;
private:
    friend class CombatAttackTransition;
    friend class CombatReactions;
    friend class CombatControl;
    friend class CombatTargetAction;
    CombatActionState state_;
    float transitionBlend(uint8_t requested)const;
    void applyControl(const CombatActionPolicy&,const CombatActionContext&,CombatActionOutput&);
};
}
