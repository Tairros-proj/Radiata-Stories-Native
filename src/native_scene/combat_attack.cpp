#include "combat_attack.h"
#include "combat_random.h"
#include <cmath>
#include <limits>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}
void validate(const CombatAttackRuntimeState& s){
    require(s.outgoing.actor>=-1&&s.outgoing.secondaryActor>=-1&&std::isfinite(s.outgoing.timestamp),"Invalid native attack interaction record");
    for(const auto& c:s.contacts)require(c.actor>=-1,"Invalid native attack contact identity");
}
}
CombatAttackControlResult applyCombatAttackControl3(CombatAttackRuntimeState& state,
    const CombatAttackControlContext& context,CombatAttackTransitionHost& host,CombatRandom* random){
    if(!context.battleEnabled)return CombatAttackControlResult::Ignored;
    if(context.operand!=255){
        require(context.nextAction.has_value(),"Missing native attack sequence command observation");
        if(context.operand!=*context.nextAction)return CombatAttackControlResult::Ignored;
    }
    validate(state);
    require(context.controller==CombatAttackControllerKind::Player||context.controller==CombatAttackControllerKind::Behavior,
        "Invalid native attack controller kind");
    //3977d0 can launch a queued combo only for sequenceStep==1. Other nonzero
    // values only clear sequenceNpc and skip contact reconciliation.
    require(state.sequenceStep!=1||host.supportsAttackCombos(),"Native queued attack combo continuation is unresolved");
    if(context.controller==CombatAttackControllerKind::Behavior){
        require(context.behaviorComboChance==0||host.supportsAttackCombos(),"Native behavior combo request is unresolved");
        require(random!=nullptr,"Missing shared native attack control random stream");
    }
    std::array<CombatAttackContact,24> contacts{};size_t count=0;
    const bool reconcile=state.sequenceStep==0;
    if(reconcile){
        for(const auto& contact:state.contacts)if(contact.actor!=-1)contacts[count++]=contact;
        require(count==0||host.canReconcileAttackContacts({contacts.data(),count}),
            "Native attack control contact reconciliation is unavailable");
    }
    //3a0d10 player notification is genuinely empty. NPC3d5960 unconditionally
    // draws before comparing chance. With chance0 it changes NO behavior flags.
    if(context.controller==CombatAttackControllerKind::Behavior){
        const auto roll=random->modulo(100);
        if(roll<context.behaviorComboChance)host.requestBehaviorCombo();
    }
    state.sequenceNpc=0;
    if(state.sequenceStep==1)(void)host.continueQueuedAttack();
    // A successful continuation owns a new sequence and its own contact list.
    if(state.sequenceStep!=0)return CombatAttackControlResult::Applied;
    if(count)host.reconcileAttackContacts({contacts.data(),count});
    if(reconcile)for(auto& contact:state.contacts)contact.actor=-1;
    return CombatAttackControlResult::Applied;
}
CombatAttackTransition::CombatAttackTransition(CombatActions& actions,CombatTravelTransition& category,CombatAttackRuntimeState& state)
    :actions_(actions),category_(category),state_(state){validate(state);category_.bindMotionCoordinator(actions_.motionCoordinator());}
std::optional<CombatAttackTransitionPlan> CombatAttackTransition::prepare(uint8_t requested,
    const CombatAttackTransitionContext& context,const CombatAttackTransitionHost& host)const{
    const auto previous=actions_.state_.motion.current;
    const bool entering=(previous==1||previous==2||previous==3||previous==4)&&requested==4;
    const bool leaving=previous==4&&(requested==1||requested==3||requested==15||requested==16);
    if(!entering&&!leaving)return {};
    if(previous==2&&!category_.reaction_)return {};
    validate(state_);
    const auto& channels=actions_.state_.channels;
    require(channels.action>=0&&channels.action<=255,"State4 has no concrete action identity");
    //396e40..eec spends a separately modified meter for marked mode255.
    // Normal requests do not enter this branch; never replace it with zero cost.
    if(entering&&channels.attackMode==255)return {};
    CombatAttackTransitionPlan p;p.owner_=this;p.revision_=revision_;
    p.previous_=previous;p.requested_=requested;p.attackMode_=channels.attackMode;p.action_=channels.action;
    p.before_=state_;p.next_=state_;p.beforeCategory_=category_.state();p.nextCategory_=p.beforeCategory_;
    if(!category_.player_){p.nextCategory_.retainedCategory=0;p.nextCategory_.resumeState=255;}
    p.nextCategory_.outputCategory=requested==4?13:requested==15?8:requested==16?9:requested==1?1:2;
    p.nextCategory_.facingTolerance=(requested==4||requested==15||requested==16)?std::numeric_limits<float>::max():category_.authoredTolerance_;
    p.nextCategory_.transitionMarker=0;
    if(entering){
        require(std::isfinite(context.battleTime),"Invalid native battle timestamp");
        if(!host.canResetAttackParameter())return {};
        if(previous==4){
            if(channels.attackMode!=0)return {}; // Marked and secondary combos need their cost owners.
            p.next_.comboCarry=0;
            if(p.next_.progress&&p.next_.statStateA8==0&&p.next_.statStateAC==0)p.next_.progress->flags|=2;
            p.next_.statStateA8=p.next_.statStateAC=0;
        }
        //3ae780 resets outgoing actor/value/kind but PRESERVES secondaryActor.
        auto& r=p.next_.outgoing;r.actor=-1;r.value=-1;r.kind=0;r.timestamp=context.battleTime;
        if(r.count!=std::numeric_limits<uint32_t>::max())++r.count;
        p.next_.sequenceCount=uint8_t(p.next_.sequenceCount+1u);
        p.next_.sequenceStep=0;p.next_.sequenceSecondary=0;p.next_.sequenceNpc=category_.player_?0:1;
        // Source leaves sequenceTail/action70 alone on entry.
        if(p.next_.progress){auto& progress=*p.next_.progress;
            if(channels.attackMode==0)progress.actionMask|=uint32_t(1)<<(uint32_t(channels.action)&31u);
            else progress.flags|=0x10u;
        }
    }else{
        for(const auto& contact:state_.contacts)if(contact.actor!=-1)p.contacts_[p.contactCount_++]=contact;
        if(p.contactCount_&&!host.canReconcileAttackContacts(p.exitContacts()))return {};
        // Exit callbacks can change live stats/progress. Their later source
        // field writes must be evaluated after reconciliation, not precomputed
        // into a full snapshot that would erase callback effects.
    }
    return p;
}
bool CombatAttackTransition::canCommit(const CombatAttackTransitionPlan& p)const noexcept{
    return p.owner_==this&&p.revision_==revision_&&p.before_==state_&&p.beforeCategory_==category_.state()&&
        actions_.state_.motion.current==p.previous_&&actions_.state_.motion.pendingPriority==p.requested_&&
        actions_.state_.channels.attackMode==p.attackMode_&&actions_.state_.channels.action==p.action_;
}
bool CombatAttackTransition::commit(const CombatAttackTransitionPlan& p,CombatAttackTransitionHost& host)noexcept{
    if(!canCommit(p))return false;
    auto& channels=actions_.state_.channels;
    if(p.previous_==2)category_.clearControlReaction();
    if(p.previous_==4&&p.requested_!=4){
        // Source clears intent/sequence BEFORE contact reconciliation397640.
        channels.primary=0;channels.steering=-1;channels.primaryMarker=false;channels.target=-1;
        state_.sequenceCount=0;state_.sequenceStep=0;state_.sequenceNpc=0;state_.sequenceSecondary=0;state_.sequenceTail=0;
        if(p.contactCount_)host.reconcileAttackContacts(p.exitContacts());
        for(auto& contact:state_.contacts)contact.actor=-1; //397640 preserves live source values208.
        if(state_.progress){auto& progress=*state_.progress;progress.counter=0;
            if(state_.statStateA8==0&&state_.statStateAC==0)
                progress.flags|=(channels.attackMode==0||channels.attackMode==255)?2u:4u;
        }
        state_.comboCarry=0;
        if(channels.attackMode!=255)channels.attackMode=0;
        state_.statStateA8=0;state_.statStateAC=0;
    }else{
        state_=p.next_;
    }
    // Player resume/category metadata is preserved as it exists AFTER host
    // callbacks; NPC source assignments clear it. Do not restore an old copy.
    auto category=category_.state();
    if(!category_.player_){category.retainedCategory=0;category.resumeState=255;}
    category.outputCategory=p.nextCategory_.outputCategory;category.facingTolerance=p.nextCategory_.facingTolerance;category.transitionMarker=0;
    category_.applyState(category);
    if(p.requested_==4)host.resetAttackParameter();
    auto& motion=actions_.state_.motion;motion.current=p.requested_;motion.pendingPriority=255;motion.blendOverride=false;
    ++revision_;return true;
}
}
