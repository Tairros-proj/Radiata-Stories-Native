#pragma once
#include "combat_actions.h"
#include "combat_travel.h"
#include <array>
#include <optional>
#include <span>

namespace radiata::scene {
struct CombatAttackRecord {
    int32_t actor=-1,secondaryActor=-1,value=-1;
    uint8_t kind=0;
    float timestamp=-1;
    uint32_t count=0; // UINT32_MAX is the source disabled-count sentinel.
    bool operator==(const CombatAttackRecord&)const=default;
};
struct CombatAttackContact {
    int32_t actor=-1;
    int32_t sourceValue=0; // Source208 signed contribution to387ac0's probabilistic reaction test.
    bool operator==(const CombatAttackContact&)const=default;
};
struct CombatAttackProgress {
    uint8_t flags=0,counter=0,limit=0;
    uint32_t actionMask=0;
    bool operator==(const CombatAttackProgress&)const=default;
};
struct CombatAttackRuntimeState {
    CombatAttackRecord outgoing;
    std::array<CombatAttackContact,24> contacts{};
    uint8_t sequenceCount=0,sequenceStep=0,sequenceNpc=0,sequenceSecondary=0,sequenceTail=0;
    uint32_t statStateA8=0,statStateAC=0; // Exact Stats+f4/+fc observations/owners.
    uint32_t comboCarry=0; // Opaque action2a8, reset on leaving state4.
    std::optional<CombatAttackProgress> progress; // Real actor+b0 presence, never invented.
    bool operator==(const CombatAttackRuntimeState&)const=default;
};
struct CombatAttackTransitionContext {float battleTime=0;};
class CombatAttackTransitionHost {
public:
    virtual ~CombatAttackTransitionHost()=default;
    // Distinct from authored CLEAR255: only Stats+a0/activeParameter becomes-1.
    virtual bool canResetAttackParameter()const=0;
    virtual void resetAttackParameter()noexcept=0;
    // Source397640 includes interaction validation/reactions/notifications.
    // Nonempty histories require a real implementation, not just vector clear.
    virtual bool canReconcileAttackContacts(std::span<const CombatAttackContact>)const=0;
    virtual void reconcileAttackContacts(std::span<const CombatAttackContact>)noexcept=0;
    virtual bool supportsAttackCombos()const{return false;}
    virtual void requestBehaviorCombo(){}
    virtual bool continueQueuedAttack(){return false;}
};
class CombatRandom;
enum class CombatAttackControllerKind:uint8_t {Player,Behavior};
struct CombatAttackControlContext {
    bool battleEnabled=false;
    uint8_t operand=255;
    // Action+a8 compares the authored operand with the real command-sequence
    // selector. Operand255 bypasses that query; never invent a next command.
    std::optional<uint8_t> nextAction;
    CombatAttackControllerKind controller=CombatAttackControllerKind::Player;
    uint8_t behaviorComboChance=0; // Actual BCB+35, not a default AI policy.
};
enum class CombatAttackControlResult {Ignored,Applied};
// Authored A0 mode3: command match -> controller notification -> Action+ac.
// Supports the exact no-queued-combo branch. NPC chance0 still consumes one
// shared RNG(100) draw. Nonzero chance or queued combo needs its real owner;
// those cases fail before random/state mutation rather than silently ignoring.
CombatAttackControlResult applyCombatAttackControl3(CombatAttackRuntimeState&,
    const CombatAttackControlContext&,CombatAttackTransitionHost&,CombatRandom*);
class CombatAttackTransition;
class CombatAttackTransitionPlan {
public:
    uint8_t previousState()const noexcept{return previous_;}
    uint8_t requestedState()const noexcept{return requested_;}
    bool resetsAttackParameter()const noexcept{return requested_==4;}
    bool reconcilesContacts()const noexcept{return contactCount_!=0;}
    std::span<const CombatAttackContact> exitContacts()const noexcept{return {contacts_.data(),contactCount_};}
    float facingTolerance()const noexcept{return nextCategory_.facingTolerance;}
private:
    friend class CombatAttackTransition;
    const CombatAttackTransition* owner_=nullptr;
    uint64_t revision_=0;
    uint8_t previous_=0,requested_=0,attackMode_=0;
    int32_t action_=-1;
    size_t contactCount_=0;
    std::array<CombatAttackContact,24> contacts_{};
    CombatAttackRuntimeState before_,next_;
    CombatTravelTransitionState beforeCategory_,nextCategory_;
};
// Owns the source4 entry/exit effects while sharing action/coordinator and
// category/facing state with travel. Does not apply hits or invent completion.
class CombatAttackTransition {
public:
    CombatAttackTransition(CombatActions&,CombatTravelTransition&,CombatAttackRuntimeState&);
    const CombatActionMotionState& motionCoordinator()const noexcept{return actions_.motionCoordinator();}
    const CombatTravelTransition& categoryOwner()const noexcept{return category_;}
    // Certified normal1/3->4 and4->1/3 subset. Marked-cost mode255 remains
    // explicit unsupported on entry until its meter-cost owner is connected.
    std::optional<CombatAttackTransitionPlan> prepare(uint8_t requested,
        const CombatAttackTransitionContext&,const CombatAttackTransitionHost&)const;
    bool canCommit(const CombatAttackTransitionPlan&)const noexcept;
    // Caller preflights visual resources, then commits without interleaved
    // mutations. Host methods are noexcept after their matching preflight.
    bool commit(const CombatAttackTransitionPlan&,CombatAttackTransitionHost&)noexcept;
private:
    CombatActions& actions_;
    CombatTravelTransition& category_;
    CombatAttackRuntimeState& state_;
    uint64_t revision_=0;
};
}
