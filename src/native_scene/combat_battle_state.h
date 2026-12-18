#pragma once
#include "combat_attack.h"
#include "combat_contacts.h"
#include "combat_completion.h"
#include "combat_random.h"
#include "combat_reaction.h"
#include "combat_setup.h"
#include "combat_strike.h"
#include <memory>

namespace radiata::scene {
// This is an explicit fresh-constructor boundary, NOT a way to infer that an
// arbitrary saved game or event stream had no status/effect grants.
enum class CombatBattleInitialization {CertifiedFreshEquipment};
struct CombatBattleActorSeed {
    uint32_t handle=0,actor=0,geometryActor=0,model=0,rootHandle=0,orderFlags=0;
    CombatActorStats encounter; // Equipped stats AFTER actual event arithmetic.
    uint8_t personalStatus54=0;
    CombatActions* actions=nullptr; // The actual shared coordinator, never a copy.
};
struct CombatBattleModifiers {
    std::array<int32_t,5> elementResistance{};
    int32_t volty10=0,survival1c=0,reaction24=0,cancellation26=0,filter2a=-1;
    int32_t special48=0,critical4a=0;
    float impulse14=0; // Source modifier block float14, not a signed half.
    bool operator==(const CombatBattleModifiers&)const=default;
};
struct CombatBattleEffect {uint32_t code=0,parameter=0;};
struct CombatBattleActorState {
    uint32_t handle=0,actor=0,geometryActor=0,model=0,rootHandle=0,orderFlags=0,target=0;
    uint8_t lifecycle=0,status5c=0,actionF8=0,action2c1=0;
    uint8_t specialStatus=0,deathPhase=0; // Stats.b0 byte0 / Action.94, separate from HP.
    float deathTimer=0; // Action.98; source hold begins only after actual downed state.
    bool action88=false;
    std::optional<uint8_t> runtimeActionByte8; // Real expanded action-header kind.
    std::optional<uint8_t> scriptReactionClass; // Mutable RCAD+0a bits6..9, selector3a.
    std::optional<uint8_t> geometryState;
    bool geometryStateResolved=false; // null only means absence after explicit binding.
    std::optional<CombatGroundImpulseContext> groundPhysics;
    CombatGroundImpulseState groundImpulse;
    CombatHitActor numeric;
    CombatBattleModifiers modifiers;
    std::vector<CombatBattleEffect> effects;
    CombatContactTargetGate contactGate;
    CombatContactCooldowns cooldowns;
    CombatStrikeState strike;
    CombatAttackRuntimeState attack;
    CombatReactionState reaction;
    CombatAttackRecord incoming;
    uint8_t receivedCountMode=0;
    uint32_t receivedNormalCount=0,receivedGuardCount=0;
};
// Events remain owned until explicitly drained by an actual consumer. Enqueue
// is not claimed to have rendered particles, played audio or run script code.
enum class CombatBattleEventKind {RootD4,TargetD5,HitEffect,HitSound,NormalContactTail,SpecialDamage};
struct CombatBattleEvent {
    uint64_t sequence=0;
    CombatBattleEventKind kind=CombatBattleEventKind::NormalContactTail;
    uint32_t attacker=0,target=0;
    uint32_t action=0,parameter=0;
    int32_t damage=0,targetHp=0;
    uint8_t recordKind=3;
    float battleTime=0;
    float sourceHitStopFrames=0;
    CombatReactionEffectRequest effect;
    CombatReactionSoundRequest sound;
    uint8_t strikeOwner=0; // capture before reaction/cleanup can reset the attack
    CombatNormalReactionKind reactionKind=CombatNormalReactionKind::None;
    bool critical=false;
};
struct CombatBattleReactionReservation {
    uint64_t token=0;
    CombatReactionRequestOutcome outcome;
};
class CombatBattleContactHost {
public:
    virtual ~CombatBattleContactHost()=default;
    // Preparation must not mutate animation, battle state or the shared RNG.
    // nullopt means missing required host capability, not permission denial.
    // A real source permission denial returns its typed outcome/recordKind3.
    virtual std::optional<CombatBattleReactionReservation> prepareReaction(uint32_t target,
        const CombatNormalReactionPlan&)=0;
    virtual bool canCommitReaction(uint32_t target,const CombatBattleReactionReservation&)const=0;
    virtual void commitReaction(uint32_t target,const CombatBattleReactionReservation&)noexcept=0;
};
class CombatBattleState;
class CombatBattleMovementOutput {
public:
    virtual ~CombatBattleMovementOutput()=default;
    // The actual geometry owner must validate its resource policy and map
    // movement. A rejected/swept contact must not become an invented slide.
    virtual bool canApplyGroundDisplacement(uint32_t actor,const Vec3&)const=0;
    virtual void commitGroundDisplacement(uint32_t actor,const Vec3&)noexcept=0;
};
class CombatBattleGroundStep {
public:
    uint32_t actor()const noexcept{return actor_;}
    const Vec3& displacement()const noexcept{return displacement_;}
private:
    friend class CombatBattleState;
    CombatBattleState* owner_=nullptr;
    uint64_t revision_=0;
    uint32_t actor_=0;
    bool consumed_=false;
    CombatGroundImpulseState before_,after_;
    Vec3 displacement_{};
};
class CombatBattleContactPlan {
public:
    CombatBattleContactPlan(CombatBattleContactPlan&&)noexcept;
    CombatBattleContactPlan& operator=(CombatBattleContactPlan&&)noexcept;
    ~CombatBattleContactPlan();
    const CombatContactResult& contact()const;
    const CombatNormalReactionPlan& reaction()const;
    const std::optional<CombatGroundImpulsePlan>& impulse()const;
    uint32_t attacker()const;uint32_t target()const;
    const CombatBattleReactionReservation& reservation()const;
private:
    friend class CombatBattleState;
    struct Data;std::unique_ptr<Data> data_;
    explicit CombatBattleContactPlan(std::unique_ptr<Data>);
};
class CombatBattleState {
public:
    CombatBattleState(CombatRandom&,const CombatStatsCatalog&,std::vector<CombatBattleActorSeed>,
                     CombatBattleInitialization);
    ~CombatBattleState();
    CombatBattleState(const CombatBattleState&)=delete;
    CombatBattleState& operator=(const CombatBattleState&)=delete;
    const CombatBattleActorState& actor(uint32_t handle)const;
    // Source39ed20 (Action+f8) reads the live death phase at Action+78.
    uint8_t actionInactive(uint32_t handle)const;
    CombatActions& actions(uint32_t handle)const;
    // These are shared component owners, not setter copies. Plans also compare
    // their relevant values so retained references cannot bypass stale checks.
    CombatAttackRuntimeState& attack(uint32_t handle);
    CombatReactionState& reaction(uint32_t handle);
    CombatStrikeState& strike(uint32_t handle);
    void setLifecycle(uint32_t handle,uint8_t);
    void setTarget(uint32_t handle,uint32_t target); //0 clears.
    void setOrderFlags(uint32_t handle,uint32_t);
    void setStatus(uint32_t handle,uint8_t);
    void setGeometryState(uint32_t handle,std::optional<uint8_t>);
    // Binds explicitly certified live physics. Fresh mass/drag=1,state=0 is
    // source-proven but is deliberately not inferred from a geometry ID.
    void setGroundPhysics(uint32_t handle,const CombatGroundImpulseContext&,const CombatGroundImpulseState&);
    // The cinematic physical owner admits its separately audited airborne
    // modes. Normal ground movement still rejects those modes explicitly.
    void setScriptPhysics(uint32_t handle,const CombatGroundImpulseContext&,const CombatGroundImpulseState&);
    void setContactGate(uint32_t handle,const CombatContactTargetGate&);
    void setActionFlags(uint32_t handle,uint8_t actionF8,bool action88,uint8_t action2c1);
    // Call only after a committed action transition (including a 4 -> 4 combo).
    void actionEntered(uint32_t handle,uint8_t previous,uint8_t current);
    void setRuntimeActionByte8(uint32_t handle,uint8_t);
    void setScriptReactionClass(uint32_t handle,uint8_t);
    void setModifiers(uint32_t handle,const CombatBattleModifiers&);
    // Called only after a real special script/animation has been admitted.
    // Source3cf630/3cf66c persist these bits through the finish-condition check.
    void beginSpecial(uint32_t attacker,uint32_t target);
    void consumeSpecialGauge(uint32_t attacker,int32_t cost);
    // Scripted A0/11 damage marker: uses selected model's action12 parameter,
    // shared RNG/HP. Cinematic owner handles pose/reaction/effect presentation.
    // No ordinary hit cooldown, counter, record or Volty-gain block is run.
    CombatHitResult applySpecialHit(uint32_t attacker,uint32_t target,
        const CombatTechniqueAction&,uint32_t parameter,float battleTime);
    // Death phase4 must come from the completed native reaction, never a timer
    // or HP==0 inference. The first trial can instead finish on special bit5.
    void setDeathPhase(uint32_t handle,uint8_t phase);
    // Source393f90 active-player branch. Category10 must be the actual shared
    // reaction category after real16->17 playback, not inferred from zero HP.
    bool advancePlayerDeath(uint32_t handle,float deltaTicks,uint8_t outputCategory,bool deathMessageActive=false);
    std::vector<CombatFinishActor> finishActors(uint32_t activePlayer)const;
    // Source CLEAR255 clears first matching cooldown on each registered actor.
    void clearStrikeCooldowns(uint32_t attacker);
    // Source action-update phase; no lifecycle/coordinator is invented here.
    void advance(float deltaTicks);
    // Separate source physical phase, with mandatory geometry output and no
    // live mutation before its full preflight. Counter advance never calls it.
    CombatBattleGroundStep prepareGroundStep(uint32_t handle,float deltaTicks);
    bool canCommitGroundStep(const CombatBattleGroundStep&,const CombatBattleMovementOutput&)const;
    bool commitGroundStep(CombatBattleGroundStep&,CombatBattleMovementOutput&)noexcept;
    std::vector<uint32_t> candidates(uint32_t attacker,const CombatTechniqueAction&,uint32_t parameter)const;
    // Performs actual posed overlap, list/gate checks and arithmetic. Returns
    // null for no eligible contact, throws for uncertified branches. Preparation
    // evaluates a copied shared RNG checkpoint; failed preflight consumes none.
    std::optional<CombatBattleContactPlan> prepareContact(const CombatContactGeometry&,const Frame&,
        uint32_t attacker,uint32_t target,const CombatTechniqueAction&,uint32_t parameter,
        float battleTime,const CombatNormalReactionContext& pose,CombatBattleContactHost&);
    bool canCommit(const CombatBattleContactPlan&,const CombatBattleContactHost&)const;
    bool commit(CombatBattleContactPlan&,CombatBattleContactHost&)noexcept;
    const std::vector<CombatBattleEvent>& events()const noexcept{return events_;}
    std::vector<CombatBattleEvent> takeEvents();
private:
    struct Entry;std::map<uint32_t,std::unique_ptr<Entry>> actors_;
    std::vector<uint32_t> order_;
    CombatRandom& random_;uint64_t revision_=0,eventSequence_=0;
    std::vector<CombatBattleEvent> events_;
    Entry& entry(uint32_t);const Entry& entry(uint32_t)const;
};
}
