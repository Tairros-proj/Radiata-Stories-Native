#include "combat_battle_state.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>

namespace radiata::scene {
namespace {
void require(bool b,const char* m){if(!b)throw std::runtime_error(m);}
void half(int32_t v){require(v>=-32768&&v<=32767,"Invalid battle signed-half modifier");}
void modifiers(const CombatBattleModifiers& m){
    for(auto v:m.elementResistance)half(v);
    for(auto v:{m.volty10,m.survival1c,m.reaction24,m.cancellation26,m.filter2a,m.special48,m.critical4a})half(v);
    require(std::isfinite(m.impulse14)&&std::abs(m.impulse14)<=1e6f,"Invalid battle impulse modifier");
}
CombatGroundImpulseContext physics(const CombatBattleActorState& a){
    require(a.geometryStateResolved&&a.geometryState.has_value()&&a.groundPhysics.has_value(),"Unbound live ground physics");
    auto result=*a.groundPhysics;result.geometryState=*a.geometryState;return result;
}
bool status(const CombatBattleActorState& a,uint32_t effect){
    return std::any_of(a.effects.begin(),a.effects.end(),[&](const auto& e){return (e.code&4095)==effect;});
}
const CombatTechniqueParameter& parameter(const CombatTechniqueAction& a,uint32_t id){
    const auto i=std::find_if(a.parameters.begin(),a.parameters.end(),[&](const auto& p){return p.index==id;});
    require(i!=a.parameters.end()&&std::count_if(a.parameters.begin(),a.parameters.end(),[&](const auto& p){return p.index==id;})==1,
            "Missing/duplicate battle contact parameter");return *i;
}
bool sameStrike(const CombatStrikeState& a,const CombatStrikeState& b){return a.activeParameter==b.activeParameter&&a.handleFlags==b.handleFlags;}
void syncNumeric(CombatHitActor& a){a.stats.currentHp=a.hp;a.stats.volty=uint32_t(a.volty.meter);}
void copyCounters(CombatReactionState& a,const CombatReactionState& b){
    a.normalCount190=b.normalCount190;a.guardCount198=b.guardCount198;a.airborneCount1a0=b.airborneCount1a0;
    a.timer194=b.timer194;a.timer19c=b.timer19c;a.timer1a4=b.timer1a4;a.guardTimer2a0=b.guardTimer2a0;
}
}
struct CombatBattleState::Entry {
    CombatBattleActorState state;
    CombatActions* actions=nullptr;
};
struct CombatBattleContactPlan::Data {
    CombatBattleState* owner=nullptr;uint64_t revision=0;bool consumed=false;
    uint32_t attacker=0,target=0;float battleTime=0;
    CombatContactResult contact;
    CombatNormalReactionPlan reaction;
    std::optional<CombatGroundImpulsePlan> impulse;
    CombatBattleReactionReservation reservation;
    CombatRandomState randomBefore;
    CombatRandom randomAfter{0};
    CombatAttackRuntimeState attackerAttack,targetAttack;
    CombatReactionState attackerReaction,targetReaction;
    CombatStrikeState attackerStrike,targetStrike;
    CombatActionState attackerActions,targetActions;
    CombatAttackRecord incomingAfter,outgoingAfter;
    uint32_t attackerA8After=0,targetReceivedAfter=0;
    std::vector<CombatBattleEvent> notifications,presentation,tail;
};
CombatBattleContactPlan::CombatBattleContactPlan(std::unique_ptr<Data> d):data_(std::move(d)){}
CombatBattleContactPlan::CombatBattleContactPlan(CombatBattleContactPlan&&)noexcept=default;
CombatBattleContactPlan& CombatBattleContactPlan::operator=(CombatBattleContactPlan&&)noexcept=default;
CombatBattleContactPlan::~CombatBattleContactPlan()=default;
const CombatContactResult& CombatBattleContactPlan::contact()const{require(bool(data_),"Empty battle contact plan");return data_->contact;}
const CombatNormalReactionPlan& CombatBattleContactPlan::reaction()const{require(bool(data_),"Empty battle contact plan");return data_->reaction;}
const std::optional<CombatGroundImpulsePlan>& CombatBattleContactPlan::impulse()const{require(bool(data_),"Empty battle contact plan");return data_->impulse;}
uint32_t CombatBattleContactPlan::attacker()const{require(bool(data_),"Empty battle contact plan");return data_->attacker;}
uint32_t CombatBattleContactPlan::target()const{require(bool(data_),"Empty battle contact plan");return data_->target;}
const CombatBattleReactionReservation& CombatBattleContactPlan::reservation()const{require(bool(data_),"Empty battle contact plan");return data_->reservation;}

CombatBattleState::CombatBattleState(CombatRandom& random,const CombatStatsCatalog& catalog,std::vector<CombatBattleActorSeed> seeds,
        CombatBattleInitialization initialization):random_(random){
    require(initialization==CombatBattleInitialization::CertifiedFreshEquipment,"Unresolved battle initialization boundary");
    require(!seeds.empty()&&seeds.size()<=196,"Invalid battle actor count");std::set<uint32_t> geometry;
    std::set<const CombatActions*> coordinators;
    for(const auto& seed:seeds){
        require(seed.handle&&seed.handle<=uint32_t(std::numeric_limits<int32_t>::max())&&seed.actor&&seed.geometryActor&&seed.model&&seed.actions,
                "Missing battle actor identity/coordinator");
        require(!actors_.contains(seed.handle)&&geometry.insert(seed.geometryActor).second,"Duplicate battle actor/geometry identity");
        require(coordinators.insert(seed.actions).second,"Multiple fighters cannot share an action coordinator");
        // The current contact subset is ordinary actors, whose source root
        // resolution returns self. Special summoned-parent stat ownership is
        // not inferred merely from another registered handle.
        require(seed.actor<2000&&seed.rootHandle==seed.handle,"Unresolved battle root ownership");
        const auto& definition=catalog.definition(seed.actor);
        require(!definition.activeEffects,"Untranslated initial dynamic stat effects");
        auto e=std::make_unique<Entry>();auto& a=e->state;e->actions=seed.actions;
        a.handle=seed.handle;a.actor=seed.actor;a.geometryActor=seed.geometryActor;a.model=seed.model;
        a.rootHandle=seed.rootHandle;a.orderFlags=seed.orderFlags;
        a.status5c=seed.personalStatus54==10?0:seed.personalStatus54;
        a.numeric.stats=catalog.effective(seed.actor);
        require(seed.encounter.maxHp>=0&&seed.encounter.hp>=0&&seed.encounter.hp<=seed.encounter.maxHp&&
                seed.encounter.volty>=0&&seed.encounter.volty<=100,"Invalid prepared encounter HP/Volty");
        a.numeric.stats.maxHp=seed.encounter.maxHp;a.numeric.hp=seed.encounter.hp;a.numeric.volty=combatSetVolty(seed.encounter.volty);
        syncNumeric(a.numeric);
        // Constructor3bc130 is zero except2a=-1. C028 activation is the only
        // supported live modifier contribution from the accepted skill catalog.
        a.modifiers.elementResistance=a.numeric.stats.skillElementResistanceContributions;
        for(const auto& item:definition.equipment)if(item.effect)a.effects.push_back({item.effect,item.parameter});
        for(const auto& skill:definition.skills)a.effects.push_back({skill.effect,skill.parameter});
        modifiers(a.modifiers);
        // Lifecycle remains inactive until the real activation owner sets it;
        // constructor/certified equipment do not imply an idle-ready fighter.
        order_.push_back(seed.handle);actors_.emplace(seed.handle,std::move(e));
    }
}
CombatBattleState::~CombatBattleState()=default;
CombatBattleState::Entry& CombatBattleState::entry(uint32_t h){const auto i=actors_.find(h);require(i!=actors_.end(),"Unknown battle actor handle");return *i->second;}
const CombatBattleState::Entry& CombatBattleState::entry(uint32_t h)const{const auto i=actors_.find(h);require(i!=actors_.end(),"Unknown battle actor handle");return *i->second;}
const CombatBattleActorState& CombatBattleState::actor(uint32_t h)const{return entry(h).state;}
CombatActions& CombatBattleState::actions(uint32_t h)const{return *entry(h).actions;}
CombatAttackRuntimeState& CombatBattleState::attack(uint32_t h){++revision_;return entry(h).state.attack;}
CombatReactionState& CombatBattleState::reaction(uint32_t h){++revision_;return entry(h).state.reaction;}
CombatStrikeState& CombatBattleState::strike(uint32_t h){++revision_;return entry(h).state.strike;}
void CombatBattleState::setLifecycle(uint32_t h,uint8_t value){require(value<=4,"Invalid battle lifecycle");entry(h).state.lifecycle=value;++revision_;}
void CombatBattleState::setTarget(uint32_t h,uint32_t target){if(target)(void)entry(target);entry(h).state.target=target;++revision_;}
void CombatBattleState::setOrderFlags(uint32_t h,uint32_t flags){entry(h).state.orderFlags=flags;++revision_;}
void CombatBattleState::setStatus(uint32_t h,uint8_t value){entry(h).state.status5c=value;++revision_;}
void CombatBattleState::setScriptReactionClass(uint32_t h,uint8_t value){
    require(value<=15,"Invalid battle script reaction class");entry(h).state.scriptReactionClass=value;++revision_;
}
void CombatBattleState::setGeometryState(uint32_t h,std::optional<uint8_t> value){auto& a=entry(h).state;a.geometryState=value;a.geometryStateResolved=true;++revision_;}
void CombatBattleState::setGroundPhysics(uint32_t h,const CombatGroundImpulseContext& context,const CombatGroundImpulseState& state){
    // Validate the bounded properties/state without altering the caller's
    // displacement or consuming its fractional source clock.
    auto checked=state;(void)advanceCombatGroundImpulse(checked,context,0);
    auto& a=entry(h).state;a.groundPhysics=context;a.groundImpulse=state;
    a.geometryState=context.geometryState;a.geometryStateResolved=true;++revision_;
}
void CombatBattleState::setScriptPhysics(uint32_t h,const CombatGroundImpulseContext& context,const CombatGroundImpulseState& state){
    validateCombatScriptPhysicalState(state,context);
    auto& a=entry(h).state;a.groundPhysics=context;a.groundImpulse=state;
    a.geometryState=context.geometryState;a.geometryStateResolved=true;++revision_;
}
void CombatBattleState::setContactGate(uint32_t h,const CombatContactTargetGate& gate){
    require(std::isfinite(gate.timer2a4)&&std::isfinite(gate.timer2ac),"Invalid battle contact timer");entry(h).state.contactGate=gate;++revision_;
}
void CombatBattleState::setActionFlags(uint32_t h,uint8_t f8,bool flag88,uint8_t c1){auto& a=entry(h).state;a.actionF8=f8;a.action88=flag88;a.action2c1=c1;++revision_;}
void CombatBattleState::actionEntered(uint32_t h,uint8_t previous,uint8_t current){
    // 391c90 -> 396c90, 3974d8: clear Action+2c3 for a new motion
    // owner, not per target, contact, strike primitive, or input request.
    auto& a=entry(h).state;
    if((previous!=current||current==4)&&a.action88){a.action88=false;++revision_;}
}
uint8_t CombatBattleState::actionInactive(uint32_t h)const{
    const auto& a=actor(h);return a.deathPhase?uint8_t(1):a.actionF8;
}
void CombatBattleState::setRuntimeActionByte8(uint32_t h,uint8_t value){entry(h).state.runtimeActionByte8=value;++revision_;}
void CombatBattleState::setModifiers(uint32_t h,const CombatBattleModifiers& value){modifiers(value);entry(h).state.modifiers=value;++revision_;}
void CombatBattleState::beginSpecial(uint32_t ah,uint32_t th){
    auto& a=entry(ah).state;auto& t=entry(th).state;
    require(ah!=th&&a.lifecycle==4&&t.lifecycle==4,"Invalid live special participants");
    require(a.numeric.hp>0&&t.numeric.hp>0,"Special cannot start with a dead participant");
    a.specialStatus|=8;t.specialStatus|=32;++revision_;
}
void CombatBattleState::consumeSpecialGauge(uint32_t h,int32_t cost){
    require(cost>=0&&cost<=32868,"Invalid source special gauge cost");auto& a=entry(h).state;
    require(a.specialStatus&8,"Special gauge consumption has no admitted caster");
    a.numeric.volty=combatAddVolty(a.numeric.volty,-cost);syncNumeric(a.numeric);++revision_;
}
CombatHitResult CombatBattleState::applySpecialHit(uint32_t ah,uint32_t th,const CombatTechniqueAction& action,
        uint32_t index,float time){
    require(std::isfinite(time)&&time>=0,"Invalid special battle time");
    auto& a=entry(ah).state;auto& t=entry(th).state;
    require(ah!=th&&a.lifecycle==4&&t.lifecycle==4,"Invalid live special participants");
    require((a.specialStatus&8)&&(t.specialStatus&32),"Special damage has no admitted cinematic owner");
    require(action.id==12,"Scripted special requires selected action12");const auto& p=parameter(action,index);
    require(t.modifiers.filter2a<0,"Untranslated special action filter");
    require(!status(a,0x80)&&!status(t,0x61),"Untranslated special reaction effect");
    require(std::all_of(a.effects.begin(),a.effects.end(),[](const auto& e){return (e.code>>12)==2||(e.code>>12)==12;})&&
            std::all_of(t.effects.begin(),t.effects.end(),[](const auto& e){return (e.code>>12)==2||(e.code>>12)==12;}),
            "Untranslated persistent special effect");
    CombatHitContext c;c.eligibility=CombatHitEligibility::Accepted;
    c.interveningEffects=CombatHitNumericEffects::VerifiedNoMutation;
    c.parameter.special=true;c.parameter.hasRootAttacker=true;
    c.parameter.accuracyGate=combatNormalAccuracyGate(a.orderFlags,action,p);
    c.parameter.targetActionDc=t.reaction.normalCount190;c.parameter.targetActionE0=t.reaction.guardCount198;
    c.parameter.criticalBonus=a.modifiers.critical4a;c.specialDamagePercent=a.modifiers.special48;
    const auto element=action.flags==5?a.numeric.stats.attackElement:action.flags;
    require(element<5,"Unresolved special attack element");c.targetElementResistance=t.modifiers.elementResistance[element];
    c.attackerAction88=a.action88;c.hp.characterFlag12Bit7=combatOrderPreventsHpDamage(t.orderFlags);
    c.hp.status60=status(t,0x60);c.hp.survivorModifier1c=t.modifiers.survival1c;c.targetTeam=t.orderFlags&15;
    // Source39b850 draws even when the cinematic owns the reaction. Do all
    // arithmetic against a checkpoint so a rejected branch consumes nothing.
    CombatRandom after(random_.state());(void)after.bounded(100,CombatDamageDraw::ContactReaction);
    auto result=resolveCombatHit(action,index,a.numeric,t.numeric,c,after);
    CombatBattleEvent event;event.sequence=eventSequence_+1;event.kind=CombatBattleEventKind::SpecialDamage;
    event.attacker=ah;event.target=th;event.action=action.id;event.parameter=index;
    event.damage=result.computedDamage;event.targetHp=result.target.hp;event.battleTime=time;
    event.recordKind=result.hp.died?5:3;event.sourceHitStopFrames=float(p.property1a);
    events_.reserve(events_.size()+1); // No allocations after shared state commit.
    random_=after;a.numeric=result.attacker;t.numeric=result.target;syncNumeric(a.numeric);syncNumeric(t.numeric);
    if(result.hp.died&&t.deathPhase==0)t.deathPhase=1;
    events_.push_back(event);++eventSequence_;++revision_;return result;
}
void CombatBattleState::setDeathPhase(uint32_t h,uint8_t phase){
    require(phase<=4,"Invalid source death phase");auto& a=entry(h).state;
    require(!phase||a.numeric.hp==0,"Live actor cannot enter a death phase");a.deathPhase=phase;++revision_;
}
bool CombatBattleState::advancePlayerDeath(uint32_t h,float delta,uint8_t category,bool messageActive){
    require(std::isfinite(delta)&&delta>=0&&delta<=1024,"Invalid source player-death tick delta");
    auto& a=entry(h).state;require(a.deathPhase<=4&&std::isfinite(a.deathTimer),"Invalid native death lifecycle");
    if(a.deathPhase==0||a.deathPhase==4)return false;
    require(a.numeric.hp==0,"Death lifecycle cannot advance a living actor");
    if(a.deathPhase==1){
        if(category!=10)return false;
        require(actions(h).motionCoordinator().current==17&&actions(h).motionCoordinator().observedOverrideCount==1,
            "Player death must observe the real authored downed loop");
        a.deathPhase=2;a.deathTimer=10;++revision_;return false;
    }
    require(a.deathPhase==2,"NPC disappearance lifecycle is not a player death");
    a.deathTimer-=delta;
    if(a.deathTimer<=0&&!messageActive)a.deathPhase=4;
    ++revision_;return a.deathPhase==4;
}
std::vector<CombatFinishActor> CombatBattleState::finishActors(uint32_t player)const{
    (void)entry(player);std::vector<CombatFinishActor> result;result.reserve(order_.size());
    for(auto h:order_){const auto& a=actor(h);if(a.lifecycle!=4)continue;
        result.push_back({a.actor,a.orderFlags,h==player,a.deathPhase,a.specialStatus});}
    return result;
}
void CombatBattleState::clearStrikeCooldowns(uint32_t attacker){(void)entry(attacker);for(auto& [_,e]:actors_)e->state.cooldowns.clearFirst(attacker);++revision_;}
void CombatBattleState::advance(float delta){
    require(std::isfinite(delta)&&delta>=0,"Invalid battle tick delta");
    // Validate all potentially throwing counter updates before mutating any.
    std::vector<CombatReactionState> next;next.reserve(order_.size());
    for(auto h:order_){const auto& a=actor(h);next.push_back(a.reaction);next.back().advance(delta,a.geometryState);}
    for(size_t i=0;i<order_.size();++i){auto& a=entry(order_[i]).state;a.reaction=next[i];a.cooldowns.advance(delta);
        if(a.contactGate.timer2a4>0)a.contactGate.timer2a4-=delta;}
    //2ac is not decremented by this source action-update block; its real
    // geometry/reaction owner must update it, not an invented generic timer.
    ++revision_;
}
CombatBattleGroundStep CombatBattleState::prepareGroundStep(uint32_t h,float delta){
    const auto& a=actor(h);CombatBattleGroundStep step;step.owner_=this;step.revision_=revision_;step.actor_=h;
    step.before_=a.groundImpulse;step.after_=a.groundImpulse;
    step.displacement_=advanceCombatGroundImpulse(step.after_,physics(a),delta);return step;
}
bool CombatBattleState::canCommitGroundStep(const CombatBattleGroundStep& step,const CombatBattleMovementOutput& output)const{
    if(step.owner_!=this||step.consumed_||step.revision_!=revision_)return false;
    return actor(step.actor_).groundImpulse==step.before_&&output.canApplyGroundDisplacement(step.actor_,step.displacement_);
}
bool CombatBattleState::commitGroundStep(CombatBattleGroundStep& step,CombatBattleMovementOutput& output)noexcept{
    try{if(!canCommitGroundStep(step,output))return false;}catch(...){return false;}
    step.consumed_=true;entry(step.actor_).state.groundImpulse=step.after_;
    output.commitGroundDisplacement(step.actor_,step.displacement_);++revision_;return true;
}
std::vector<uint32_t> CombatBattleState::candidates(uint32_t h,const CombatTechniqueAction& action,uint32_t index)const{
    const auto& source=actor(h);const auto& p=parameter(action,index);
    require(source.status5c==0||source.status5c==10,"Untranslated attacker status/controller contact policy");
    std::vector<CombatContactRosterActor> roster;roster.reserve(order_.size());
    for(auto handle:order_){const auto& a=actor(handle);roster.push_back({handle,a.rootHandle,a.lifecycle,uint8_t(a.orderFlags&15),actionInactive(handle),a.strike.handleFlags});}
    return combatContactCandidates(roster,{h,source.strike.handleFlags,source.target,source.status5c,status(source,0x19)},action,p);
}
std::optional<CombatBattleContactPlan> CombatBattleState::prepareContact(const CombatContactGeometry& geometry,const Frame& frame,
        uint32_t ah,uint32_t th,const CombatTechniqueAction& action,uint32_t index,float time,
        const CombatNormalReactionContext& pose,CombatBattleContactHost& host){
    require(std::isfinite(time)&&time>=0,"Invalid contact battle time");
    const auto& a=actor(ah);const auto& t=actor(th);
    require(ah!=th,"Self-contact branch is not certified");const auto& p=parameter(action,index);
    if(a.lifecycle!=4)return {};
    const auto selected=candidates(ah,action,index);if(std::find(selected.begin(),selected.end(),th)==selected.end())return {};
    require(geometry.hasActor(a.geometryActor,a.model)&&geometry.hasActor(t.geometryActor,t.model),"Battle contact model binding mismatch");
    require(a.strike.activeParameter==int32_t(index),"Contact parameter differs from live strike owner");
    const auto contact=geometry.strikeOverlap(frame,a.geometryActor,combatContactOwnerMask(12,a.strike.handleFlags),
                                             t.geometryActor,combatContactOwnerMask(32,t.strike.handleFlags),
                                             combatStrikeEnvelopeAngle(p));
    if(!contact)return {};
    if(combatContactGate(ah,t.cooldowns,t.contactGate,(p.flags02&64)!=0)!=CombatContactRejection::None)return {};
    require(a.runtimeActionByte8.has_value(),"Unresolved expanded action kind for Volty/records");
    require(t.geometryStateResolved,"Unresolved target geometry presence/state");
    const bool airborne=t.geometryState&&*t.geometryState>=2&&*t.geometryState<7;
    require(!airborne,"Airborne normal contact requires its reaction owner");
    require(!status(a,0x80)&&!status(t,0x61),"Untranslated battle reaction effect");
    require(std::all_of(a.effects.begin(),a.effects.end(),[](const auto& e){return (e.code>>12)==2||(e.code>>12)==12;})&&
            std::all_of(t.effects.begin(),t.effects.end(),[](const auto& e){return (e.code>>12)==2||(e.code>>12)==12;}),
            "Untranslated persistent on-hit effect");
    CombatHitContext context;context.interveningEffects=CombatHitNumericEffects::VerifiedNoMutation;
    context.parameter.hasRootAttacker=true;context.parameter.accuracyGate=combatNormalAccuracyGate(a.orderFlags,action,p);
    context.parameter.targetActionDc=t.reaction.normalCount190;context.parameter.targetActionE0=t.reaction.guardCount198;
    context.parameter.criticalBonus=a.modifiers.critical4a;context.specialDamagePercent=a.modifiers.special48;
    const auto element=action.flags==5?a.numeric.stats.attackElement:action.flags;
    require(element<5,"Unresolved battle attack element");context.targetElementResistance=t.modifiers.elementResistance[element];
    context.attackerAction88=a.action88;context.hp.characterFlag12Bit7=combatOrderPreventsHpDamage(t.orderFlags);
    context.hp.status60=status(t,0x60);context.hp.survivorModifier1c=t.modifiers.survival1c;
    context.runtimeActionByte8=*a.runtimeActionByte8;context.targetTeam=t.orderFlags&15;
    context.attackerVoltyModifier=a.modifiers.volty10;context.targetVoltyModifier=t.modifiers.volty10;
    CombatNeutralContactState neutral;neutral.coordinatorState=actions(th).motionCoordinator().current;
    neutral.targetStatus5c=t.status5c;neutral.targetModifier24=t.modifiers.reaction24;neutral.targetModifier2a=t.modifiers.filter2a;
    neutral.targetAction2c1=t.action2c1;
    auto data=std::make_unique<CombatBattleContactPlan::Data>();data->owner=this;data->revision=revision_;
    data->attacker=ah;data->target=th;data->battleTime=time;data->randomBefore=random_.state();
    data->randomAfter=CombatRandom(data->randomBefore);
    data->contact=resolveNeutralCombatContact(contact,{ah,a.geometryActor},{th,t.geometryActor},action,index,a.numeric,t.numeric,
                                             t.cooldowns,t.contactGate,neutral,context,data->randomAfter);
    require(data->contact.hit.has_value(),"Battle contact resolution lost accepted hit");
    auto actualPose=pose;actualPose.rootAttackerStatus80=status(a,0x80);actualPose.airborne=airborne;
    actualPose.targetGeometryPresent=t.geometryState.has_value();
    // Source strike activation/SET/CLEAR mutate this same geometry.word4.
    // Never reconstruct it from the initial RCAD or retain a second owner.
    actualPose.targetGeometryFlags=t.strike.handleFlags;
    data->reaction=prepareNormalCombatReaction(data->contact,p,actualPose,t.reaction);
    // Grounded no-flinch hits still apply source physics. Absence is allowed
    // only when geometry presence was explicitly resolved as absent.
    if(!data->reaction.missed&&t.geometryState)
        data->impulse=prepareCombatGroundImpulse(p,actualPose.attackDirectionYaw,a.modifiers.impulse14,physics(t),t.groundImpulse);
    const auto reservation=host.prepareReaction(th,data->reaction);
    require(reservation.has_value()&&reservation->outcome.result!=CombatReactionRequestResult::OutputRejected,
            "Required native reaction output unavailable");data->reservation=*reservation;
    require((reservation->outcome.result==CombatReactionRequestResult::Submitted&&reservation->outcome.recordKind==4)||
            (reservation->outcome.result!=CombatReactionRequestResult::Submitted&&reservation->outcome.recordKind==data->reaction.recordKind),"Invalid source reaction record kind");
    const bool lethal=data->reaction.kind==CombatNormalReactionKind::LethalKnockdown;
    require(!lethal||reservation->outcome.result==CombatReactionRequestResult::Submitted,
            "Lethal contact requires its complete authored knockdown output");
    const bool noReaction=data->reaction.kind==CombatNormalReactionKind::None||data->reaction.missed||(!lethal&&data->reaction.holdFrames==0);
    require(noReaction==(reservation->outcome.result==CombatReactionRequestResult::NoReaction),
            "Reaction host skipped a required source request");
    data->reaction.recordKind=reservation->outcome.recordKind;
    data->attackerAttack=a.attack;data->targetAttack=t.attack;data->attackerReaction=a.reaction;data->targetReaction=t.reaction;
    data->attackerStrike=a.strike;data->targetStrike=t.strike;
    data->attackerActions=actions(ah).state();data->targetActions=actions(th).state();
    const auto& hit=*data->contact.hit;
    auto event=[&](CombatBattleEventKind kind){CombatBattleEvent e;e.kind=kind;e.attacker=ah;e.target=th;e.damage=hit.computedDamage;
        e.targetHp=hit.target.hp;e.recordKind=data->reaction.recordKind;e.battleTime=time;e.action=action.id;e.parameter=index;
        e.sourceHitStopFrames=float(p.property1a);e.reactionKind=data->reaction.kind;e.critical=hit.criticalApplied;return e;};
    for(const auto n:hit.notifications)data->notifications.push_back(event(n==CombatHitNotification::RootLowRelativeDamageD4?
        CombatBattleEventKind::RootD4:CombatBattleEventKind::TargetD5));
    if(data->reaction.effect){auto e=event(CombatBattleEventKind::HitEffect);e.effect=*data->reaction.effect;
        e.strikeOwner=(a.strike.handleFlags&0x400000)?4:8;data->presentation.push_back(e);}
    if(data->reaction.sound){auto e=event(CombatBattleEventKind::HitSound);e.sound=*data->reaction.sound;data->presentation.push_back(e);}
    data->outgoingAfter=a.attack.outgoing;data->incomingAfter=t.incoming;
    data->attackerA8After=a.attack.statStateA8;data->targetReceivedAfter=t.receivedNormalCount;
    if(!hit.missed){
        if(p.damageKind){
            data->outgoingAfter.actor=int32_t(th);data->outgoingAfter.value=hit.computedDamage;data->outgoingAfter.kind=data->reaction.recordKind;
            data->incomingAfter.actor=int32_t(a.rootHandle);data->incomingAfter.secondaryActor=a.rootHandle==ah?-1:int32_t(ah);
            data->incomingAfter.value=hit.computedDamage;data->incomingAfter.kind=data->reaction.recordKind;data->incomingAfter.timestamp=time;
            if(data->incomingAfter.count!=std::numeric_limits<uint32_t>::max())++data->incomingAfter.count;
        }
        ++data->attackerA8After; // Native unsigned wrap matches source ADDIU.
        require(t.receivedCountMode!=2,"Source progress-dependent received-count mode2 needs progress owner");
        if(t.receivedCountMode!=3||*a.runtimeActionByte8==1)++data->targetReceivedAfter;
        data->tail.push_back(event(CombatBattleEventKind::NormalContactTail));
    }
    const auto added=data->notifications.size()+data->presentation.size()+data->tail.size();
    require(events_.size()+added<=65536&&eventSequence_<=std::numeric_limits<uint64_t>::max()-added,"Undrained battle event queue budget exceeded");
    events_.reserve(events_.size()+added);
    return CombatBattleContactPlan(std::move(data));
}
bool CombatBattleState::canCommit(const CombatBattleContactPlan& plan,const CombatBattleContactHost& host)const{
    if(!plan.data_)return false;const auto& d=*plan.data_;
    if(d.owner!=this||d.consumed||d.revision!=revision_||d.randomBefore!=random_.state())return false;
    const auto& a=actor(d.attacker);const auto& t=actor(d.target);
    return a.attack==d.attackerAttack&&t.attack==d.targetAttack&&a.reaction==d.attackerReaction&&t.reaction==d.targetReaction&&
        sameStrike(a.strike,d.attackerStrike)&&sameStrike(t.strike,d.targetStrike)&&
        actions(d.attacker).state()==d.attackerActions&&actions(d.target).state()==d.targetActions&&
        host.canCommitReaction(d.target,d.reservation);
}
bool CombatBattleState::commit(CombatBattleContactPlan& plan,CombatBattleContactHost& host)noexcept{
    try{if(!canCommit(plan,host))return false;}catch(...){return false;}
    auto& d=*plan.data_;auto& a=actors_.find(d.attacker)->second->state;auto& t=actors_.find(d.target)->second->state;
    auto& hit=*d.contact.hit;d.consumed=true;random_=d.randomAfter;
    // 39bc68..39bcd0, v84/v88: one critical per action. Keep the
    // parameter roll on subsequent contacts, suppress only its application.
    if(hit.criticalApplied)a.action88=true;
    auto emit=[&](const auto& events){for(auto e:events){e.sequence=++eventSequence_;events_.push_back(e);}};
    //39c388 HP,39c4d8 notifications,39ca38 reaction,39cd60 cooldown,
    //39cd80 presentation,39d318 meters,39d490 counters,39d530 records.
    if(!hit.missed){t.numeric.hp=hit.target.hp;syncNumeric(t.numeric);
        if(hit.hp.died&&t.deathPhase==0){t.deathPhase=1;t.deathTimer=0;}
        emit(d.notifications);}
    host.commitReaction(d.target,d.reservation);
    //39c798 prepares pending impulse first, but39cb28->39b510 consumes it
    // into ACTIVE velocity only after the reaction request/intent clearing.
    if(d.impulse)t.groundImpulse=d.impulse->after;
    t.cooldowns=std::move(d.contact.targetCooldowns);emit(d.presentation);
    if(!hit.missed){
        a.numeric.volty=hit.attacker.volty;t.numeric.volty=hit.target.volty;syncNumeric(a.numeric);syncNumeric(t.numeric);
        copyCounters(t.reaction,d.reaction.countersAfter);
        a.attack.outgoing=d.outgoingAfter;t.incoming=d.incomingAfter;
        a.attack.statStateA8=d.attackerA8After;t.receivedNormalCount=d.targetReceivedAfter;emit(d.tail);
    }
    ++revision_;return true;
}
std::vector<CombatBattleEvent> CombatBattleState::takeEvents(){auto result=std::move(events_);events_.clear();++revision_;return result;}
}
