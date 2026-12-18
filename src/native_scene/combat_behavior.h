#pragma once
#include <array>
#include <compare>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace radiata::scene {
struct CombatBehaviorBits {uint32_t value=0;auto operator<=>(const CombatBehaviorBits&)const=default;};
using CombatBehaviorValue=std::variant<int32_t,float,CombatBehaviorBits>;
enum class CombatBehaviorBank {ActorValues,GroupValues,SingleValue,SharedValues,Results,Conditions};
struct CombatBehaviorRegister {CombatBehaviorBank bank=CombatBehaviorBank::Results;uint32_t index=0;uint32_t bit=255;};
struct CombatBehaviorOperand {
    std::variant<CombatBehaviorValue,CombatBehaviorRegister> value=CombatBehaviorValue{int32_t(0)};
};
enum class CombatBehaviorCompare {Equal,NotEqual,LessEqual,Less,GreaterEqual,Greater};
enum class CombatBehaviorOp {Return,AdvanceStep,SetStep,SetState,Assign,BitwiseAnd,Compare,Branch,
    RandomResult,ReadSpecialReadiness,ReadActionStatus,ReadTarget,RequestSpecialAttack,
    CancelSpecialOrders,ReadHealthPercent,ReadIdentity,ReadStateMask,ReadActiveOrder,
    Add,Subtract,LookupResult,SetStateIndexed,ReadSelectionEligibility,ReadAlternateEligibility,
    RunSelectionHook,StageActionSelection,StopMovement,BitwiseOr,ResetBehavior,
    WatchPriorityTargets,ClearConditions,QueryTargets,AssignTarget,ReadTargetGap,
    ReadActionAvailability,ReadCategory3Availability,ReadActionMetric,ValidateActionChoice,ReadInteractionHistory,
    SetActionControl,RequestTargetAction,RequestAttack,RequestMovement,ReadProfileSupport,ReadAttackResult,RaiseComboChance,FaceCurrentTarget,ReadSameTeam,ReadControlResponseChance,ReadTeamInfo,Unsupported};
enum class CombatBehaviorTargetFilter {Distance,Shuffle,Unfiltered,TargetsOrigin,SameTeamOthers,SameTeam,DifferentTeam,LeastTargeted,Status,ActivePlayer};
struct CombatBehaviorTargetQuery {
    CombatBehaviorTargetFilter filter=CombatBehaviorTargetFilter::Distance;
    bool retain=false,invert=false,sharedOrigin=false,relaxed=false;
    uint32_t statusMask=0;
};
enum class CombatBehaviorActorScope {Self,CurrentTarget};
enum class CombatBehaviorActionChoice {Category3,Primary,Special};
struct CombatBehaviorInstruction {
    CombatBehaviorOp operation=CombatBehaviorOp::Return;
    CombatBehaviorRegister destination;
    CombatBehaviorOperand lhs,rhs;
    std::array<CombatBehaviorOperand,5> movement;
    CombatBehaviorCompare comparison=CombatBehaviorCompare::Equal;
    uint32_t target=0,group=0,state=0,step=0;
    bool invert=false;
    std::string diagnostic;
    std::vector<int32_t> lookup;
    CombatBehaviorTargetQuery query;
    CombatBehaviorActorScope actorScope=CombatBehaviorActorScope::Self;
};
enum class CombatBehaviorEntryKind {Step,ProgramHook,GroupHook,StateHook};
struct CombatBehaviorEntry {
    CombatBehaviorEntryKind kind=CombatBehaviorEntryKind::Step;
    uint32_t group=0,state=0,slot=0;
    auto operator<=>(const CombatBehaviorEntry&)const=default;
};
struct CombatBehaviorSelection {uint32_t group=0,state=0,step=0;};
struct CombatBehaviorTargetWatch {bool active=false,current=false,everTriggered=false;};
struct CombatBehaviorState {
    std::array<CombatBehaviorValue,12> actorValues{};
    std::array<CombatBehaviorValue,8> groupValues{};
    std::array<CombatBehaviorValue,1> singleValue{};
    CombatBehaviorSelection selection;
    bool faulted=false;
    // Native lifecycle, independent of source addresses/packed flag fields.
    bool schedulerStarted=false,selectionActive=true,selectorPending=true;
    bool groupEntryPending=true,stateEntryPending=true,executingExitHook=false;
    int32_t retainedGroup=-1;
    // Original gate0 executes steps; gate1 only update hooks; gates2/3 suspend
    // the regular behavior lane. Event/condition arbitration supplies these.
    uint32_t suspensionLevel=0;
    float suspensionFrames=0;
    // Source condition kind4/response3 only. Other condition contracts remain
    // explicit traps; this is not a generic arbitrary-expression callback.
    std::array<CombatBehaviorTargetWatch,4> targetWatches{};
    bool priorityTargetOverride=false;
};
// These banks are shared by the source behavior service, not actor-local.
// Source constructor3d8c64..3d8ce8 allocates8 working cells,16 result
// cells and8 condition cells. Nested hooks preserve working/condition cells.
struct CombatBehaviorShared {
    std::array<CombatBehaviorValue,8> values{};
    std::array<CombatBehaviorValue,16> results{};
    std::array<CombatBehaviorValue,8> conditions{};
};
struct CombatBehaviorActionStatus {int32_t authoredState=0,variant=0;bool ready=false;};
struct CombatBehaviorIdentity {int32_t actor=0,instance=0;};
struct CombatBehaviorOrder {int32_t kind=0,target=-1;};
// Source stats+34 record and BCB self-age constructors establish these exact
// empty-history defaults. A host must supply its current record/age, not keep
// returning this initial value after an actual interaction.
struct CombatBehaviorInteraction {
    int32_t value=-1,actor=-1;
    uint32_t kind=0;
    float ageFrames=2147483648.f;
    int32_t count=0;
};
class CombatBehaviorHost {
public:
    virtual ~CombatBehaviorHost()=default;
    // Source property3 includes action/status eligibility, not just gauge.
    virtual int32_t readSpecialReadinessPercent()=0;
    virtual CombatBehaviorActionStatus readActionStatus()=0;
    virtual CombatBehaviorActionStatus readTargetActionStatus()=0;
    virtual std::optional<CombatBehaviorInteraction> incomingEvent()=0;
    virtual bool sameTeam(int32_t other)=0;
    virtual int32_t readControlResponseChance(bool control)=0;
    virtual std::array<int32_t,4> teamInfo(CombatBehaviorActorScope)=0;
    // A native stable target id, or -1 when absent; never a packed pointer.
    virtual int32_t readTarget()=0;
    // The source selector106 resolves to the special/Volty manager. Its real
    // eligibility/animation/consumption remains the host adapter's contract.
    virtual bool requestSpecialAttack(int32_t parameter)=0;
    // After the behavior's stop/reset prefix: resolve concrete or103/108
    // normal selector using the actor's real profile, then request its action.
    // Acceptance may stage a native approach; it does not imply a swing/hit.
    virtual bool requestNormalAttack(int32_t selector)=0;
    // Source2022(8): remove every queued special order, preserving other
    // orders; refresh the active-order indication if the head changes.
    // This is NOT a gauge reset or cancellation of an already playing move.
    virtual void cancelSpecialAttackOrders()=0;
    // Source property0 includes valid-actor eligibility and a minimum1 for
    // a living actor whose displayed percentage rounds to0.
    virtual int32_t readHealthPercent()=0;
    // Property1 returns separate actor and instance ids, not maximum HP.
    virtual CombatBehaviorIdentity readIdentity()=0;
    // Property2: source authored-state code maps to a bit, zero when none.
    // No unverified ailment/status names are assigned to those bits.
    virtual int32_t readStateMask()=0;
    // Source2020 returns the active queued order kind and target. No active
    // order returns {0,-1}; this does not mean a currently playing action.
    virtual CombatBehaviorOrder readActiveOrder()=0;
    // Source action+14c returns0 when no secondary action is selected;
    // action+158(ffff,0) tests its complete eligibility. Property9 first
    // queries selectedAction and only tests eligibility when it is zero.
    virtual int32_t selectedAction()=0;
    virtual bool canSelectAction()=0;
    // Property8 is distinct: valid actor class plus action+140 eligibility.
    virtual bool canBeginAlternateAction()=0;
    // Nested selection-hook stage0..10 is applied via source action+148.
    virtual void applyActionSelection(int32_t selection)=0;
    // Source2000 stops the current movement controller, clears locomotion
    // intent and resets action steering. It does not relocate the actor.
    virtual void stopMovement()=0;
    virtual void faceTarget(float degrees,int32_t target)=0;
    // Source2001/3df5c0: the host owns prior-controller cancellation, action
    // steering reset and the actual locomotion request. Scalars are NOT an
    // inferred displacement; target is already a stable native handle.
    virtual void requestMovement(int32_t mode,float scalar,float angleDegrees,int32_t target,uint32_t flags)=0;
    // Scheduler3d7a38 updates an active movement controller after all hooks
    // and before wait countdown. No active controller means no motion.
    virtual void advanceMovementController(float elapsedFrames)=0;
    // Shared native action owner implements source200f's immediate enable /
    // three-update delayed disable, including matching-request short-circuit.
    virtual void setActionControl(bool enabled)=0;
    // Runs after movement, before suspension/wait countdown; one update, even
    // when behavior steps are suspended. Never use elapsedFrames as its count.
    virtual void advanceActionControl()=0;
    // Source2009: cancel movement/steering and conditionally stage state6's
    // target-bound intent. It is not an alias for stopMovement or a fake hit.
    virtual void requestTargetAction()=0;
    // Source condition4: enemy-team candidates surviving the relaxed base
    // pool, with component28 getter54 >=0. Missing metadata must not become a
    // false condition. Team15's source rule excludes only the origin actor.
    virtual bool hasPriorityTarget()=0;
    // Query results are stable native target IDs, -1 for unused cells. The
    // host retains its query candidate list between retain=true operations.
    virtual std::array<int32_t,16> queryTargets(const CombatBehaviorTargetQuery&,std::optional<int32_t> sharedOrigin)=0;
    virtual bool assignTarget(int32_t target,bool priorityOverride)=0;
    virtual float targetSurfaceGap(int32_t target)=0;
    // Source property6 is resolved profile availability mode0..3; property7
    // reports category3 presence. No raw technique-table category guessing.
    virtual int32_t readActionAvailabilityMode()=0;
    virtual bool hasCategory3Action()=0;
    virtual int32_t readProfileSupport(uint32_t property)=0;
    virtual int32_t readAttackResult()=0;
    virtual void raiseComboChance(uint8_t)=0;
    // Property17: explicit converted action metric, NOT Volty or guessed time.
    virtual int32_t readActionMetric(CombatBehaviorActorScope)=0;
    // Source op13 validates selector103/108 with resolve=false. It neither
    // chooses a random action nor applies the action44 execution gate.
    virtual bool validateActionChoice(CombatBehaviorActionChoice)=0;
    // Source201a: value, validated stable actor/-1, kind, age, count. Self age
    // is its behavior clock; external age is battle time minus record time.
    // A current same-team observation overrides self actor/kind and sets age0.
    // Missing actor/record data is an error, distinct from initialized history.
    virtual CombatBehaviorInteraction readInteractionHistory(CombatBehaviorActorScope)=0;
    virtual int32_t randomInteger(int32_t minimum,int32_t exclusiveMaximum)=0;
};
enum class CombatBehaviorOutcome {Returned,Transition,Unsupported,BudgetExceeded,Failed};
struct CombatBehaviorRun {
    CombatBehaviorOutcome outcome=CombatBehaviorOutcome::Failed;
    uint32_t instructions=0,instruction=0;
    bool groupChanged=false;
    bool selectionChanged=false;
    std::string diagnostic;
};
class CombatBehavior {
public:
    explicit CombatBehavior(const std::filesystem::path&);
    CombatBehavior(std::vector<CombatBehaviorInstruction>,std::map<CombatBehaviorEntry,uint32_t>);
    CombatBehaviorRun invokeStep(CombatBehaviorState&,CombatBehaviorShared&,CombatBehaviorHost&,uint32_t budget=1024)const;
    // Regular source scheduler lane, AFTER host event/condition arbitration.
    // elapsedFrames is authored time: source2c5048 uses seconds=frames/60.
    // It runs one update, not multiple catch-up ticks. Unsupported host events
    // must not be silently omitted by a future live adapter.
    CombatBehaviorRun tick(CombatBehaviorState&,CombatBehaviorShared&,CombatBehaviorHost&,float elapsedFrames,uint32_t budget=4096)const;
    // Direct bounded invocation remains useful for isolated hooks and tests.
    CombatBehaviorRun invoke(const CombatBehaviorEntry&,CombatBehaviorState&,CombatBehaviorShared&,CombatBehaviorHost&,uint32_t budget=1024)const;
    const auto& instructions()const{return instructions_;}
    const auto& entries()const{return entries_;}
private:
    std::vector<CombatBehaviorInstruction> instructions_;
    std::map<CombatBehaviorEntry,uint32_t> entries_;
    void validate()const;
    CombatBehaviorRun leaveState(CombatBehaviorState&,CombatBehaviorShared&,CombatBehaviorHost&,uint32_t budget)const;
    CombatBehaviorRun resetSelection(CombatBehaviorState&,CombatBehaviorShared&,CombatBehaviorHost&,uint32_t budget,bool stopMovement)const;
};
}
