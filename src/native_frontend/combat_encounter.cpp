#include "combat_encounter.h"
#include "../native_scene/combat_target_action.h"
#include "combat_approach_host.h"
#include "combat_attack_playback.h"
#include "combat_contact_playback.h"
#include "combat_reaction_playback.h"
#include "combat_facing.h"
#include "combat_control.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace radiata::frontend {
namespace {
void require(bool b,const char* message){if(!b)throw std::runtime_error(message);}
scene::CombatTargetPosition point(const scene::Matrix& m){return {m[12],m[13],m[14]};}
CombatVisuals& requiredVisuals(PreparedCombatResources& r){require(bool(r.visuals),"Missing encounter visuals");return *r.visuals;}
}
struct CombatEncounter::Impl {
    struct Fighter;
    PreparedCombatResources& resources;
    scene::CombatRandom random;
    std::optional<scene::CombatAmbientSpeech> ambient;
    std::vector<uint32_t> party;
    std::span<const scene::SpeechRequest> ambientRequests;
    std::vector<std::unique_ptr<Fighter>> fighters;
    std::unique_ptr<scene::CombatBattleState> battle;
    std::vector<CombatApproachActor> roster;
    std::unique_ptr<CombatVisualApproachHost> approachHost;
    CombatContactPlayback contacts;
    CombatVisualGroundPlayback ground;
    const CombatGroundClearance& clearance;
    uint64_t tick=0,downedQueries=0;bool failed=false;
    scene::CombatBehaviorShared behaviorShared;
    scene::CombatSpecial* special=nullptr;
    Impl(PreparedCombatResources&,const scene::CombatStatsCatalog&,std::vector<CombatEncounterActivation>,const CombatGroundClearance&,uint32_t);
    Fighter& fighter(uint32_t);
    bool normal(uint32_t,scene::CombatCommandProducer,int32_t,uint32_t);
    std::vector<scene::CombatTargetFighter> targets();
    void update();
};
struct CombatEncounter::Impl::Fighter final:scene::CombatActionOutput,
    CombatVisualStrikeHost,scene::CombatAttackTransitionHost,scene::CombatBehaviorHost,scene::CombatControlOutput {
    Impl& owner;CombatEncounterActivation activation;PreparedCombatFighter& resources;
    scene::CombatActions actions;
    scene::CombatCommands commands;
    scene::CombatTravel travel;
    scene::CombatIdle idle;
    scene::CombatTravelTransition category;
    scene::CombatAnimationFrameArbiter arbiter;
    CombatVisualTravelOutput travelOutput;
    scene::CombatApproach approach;
    scene::CombatTargetMovement movement;
    scene::CombatBehaviorState behavior;
    scene::CombatChargeAuraState charge;
    scene::CombatTargetQuery targetQuery;
    bool comboNotified=false;
    int32_t facingTarget=-1;
    float facingOffset=0;
    bool facingPending=false;
    float observedIncoming=-1,incomingAge=2147483648.f;
    std::optional<BattleInputFrame> playerInput;
    uint32_t playerInputTarget=0;
    std::unique_ptr<scene::CombatAttackTransition> transition;
    std::unique_ptr<CombatVisualStrikePlayback> strikes;
    std::unique_ptr<CombatVisualAttackPlayback> attacks;
    std::unique_ptr<scene::CombatReactions> reactions;
    std::unique_ptr<scene::CombatControl> control;
    std::unique_ptr<scene::CombatTargetAction> targetAction;
    CombatVisualReactionPlayback reactionOutput;
    const scene::CombatTechniqueAction* technique=nullptr;
    Fighter(Impl& o,CombatEncounterActivation a):owner(o),activation(a),resources(o.resources.fighters.at(a.actor)),
        actions(a.actions),commands(actions,a.producer),travel(actions.motionCoordinator(),resources.travel.value()),
        idle(actions.motionCoordinator(),{o.resources.visuals->hasActionMotion(a.actor,1,0),false}),
        category({},resources.facingTranslationTolerance.value(),a.producer==scene::CombatCommandProducer::Player),
        travelOutput(*o.resources.visuals,a.actor,actions.motionCoordinator(),category,arbiter),approach(a.handle),movement(a.handle),
        reactionOutput(*o.resources.visuals,a.actor,approach,arbiter){}
    void bind(){
        auto& b=*owner.battle;const auto h=activation.handle;
        category.bindReactionState(b.reaction(h));
        transition=std::make_unique<scene::CombatAttackTransition>(actions,category,b.attack(h));
        travelOutput.bindAttackTransition(*transition,*this);
        strikes=std::make_unique<CombatVisualStrikePlayback>(*owner.resources.visuals,activation.actor,*owner.resources.strikes,
            *resources.selectedTechniques,resources.effective.weaponFloatC4,b.strike(h),*this);
        attacks=std::make_unique<CombatVisualAttackPlayback>(*owner.resources.visuals,activation.actor,*transition,*this,arbiter,*strikes);
        reactions=std::make_unique<scene::CombatReactions>(actions,category,b.reaction(h));
        control=std::make_unique<scene::CombatControl>(actions,category);
        targetAction=std::make_unique<scene::CombatTargetAction>(actions,category);
        reactions->bindAttackTransition(*transition,*this);
        owner.contacts.bind(h,*reactions,*owner.resources.actionPolicy,activation.context,reactionOutput);
        owner.ground.bind(h,activation.actor,activation.resourceFlags);
    }
    bool canResetAttackParameter()const override{return true;}
    void resetAttackParameter()noexcept override{owner.battle->strike(activation.handle).activeParameter=-1;}
    bool canReconcileAttackContacts(std::span<const scene::CombatAttackContact> c)const override{return c.empty();}
    void reconcileAttackContacts(std::span<const scene::CombatAttackContact>)noexcept override{std::terminate();}
    void requestAction6e()override{
        owner.battle->attack(activation.handle).sequenceNpc=1;
    }
    void clearStrikeCooldowns()override{owner.battle->clearStrikeCooldowns(activation.handle);}
    bool supportsAttackCombos()const override{return true;}
    bool queueAutomaticCombo(){
        auto& runtime=owner.battle->attack(activation.handle);const auto& state=actions.state();
        if(state.motion.current!=4||state.channels.comboRequestLocked||!owner.resources.actionPolicy->attackAllowed(activation.context.status)||
            !runtime.sequenceNpc||runtime.sequenceStep==1||runtime.sequenceTail==1||runtime.sequenceCount>=5||nextCommand()==255)return false;
        runtime.sequenceStep=1;runtime.sequenceSecondary=0;return true;
    }
    void requestBehaviorCombo()override{
        (void)queueAutomaticCombo();activation.behaviorComboChance=0;comboNotified=true;
    }
    bool continueQueuedAttack()override{
        const auto command=nextCommand();if(command==255||command==10)return false;
        const auto& selected=*resources.selectedTechniques;
        const auto index=owner.battle->actor(activation.handle).attack.sequenceCount;
        float blend=0;
        if(index>0&&index<5&&selected.comboCount){
            const auto prior=selected.defaults->at(index-1),next=selected.defaults->at(index);
            if(prior!=255&&next!=255){const uint32_t from=(prior%10+25+50*(prior/10))&255,to=(next%10+25+50*(next/10))&255;
                const auto n=selected.comboCount;require(selected.combos.size()==size_t(n)*(n+1),"Invalid native command blend matrix");
                const auto first=std::find(selected.combos.begin(),selected.combos.begin()+n,from);
                const auto second=std::find(selected.combos.begin(),selected.combos.begin()+n,to);
                if(first!=selected.combos.begin()+n&&second!=selected.combos.begin()+n)
                    blend=float(selected.combos[(size_t(first-selected.combos.begin())+1)*n+size_t(second-selected.combos.begin())]);
            }
        }
        const auto* previous=technique;technique=&selected.action(uint8_t(command%10+25+50*(command/10)));
        if(actions.continueNormalAction(*owner.resources.actionPolicy,activation.context,command,blend,*this))return true;
        technique=previous;return false;
    }
    void attackControl3(uint8_t operand)override{
        scene::CombatAttackControlContext c;c.battleEnabled=true;c.operand=operand;c.nextAction=nextCommand();
        c.controller=activation.producer==scene::CombatCommandProducer::Player?scene::CombatAttackControllerKind::Player:scene::CombatAttackControllerKind::Behavior;
        c.behaviorComboChance=activation.behaviorComboChance;
        scene::applyCombatAttackControl3(owner.battle->attack(activation.handle),c,*this,&owner.random);
    }
    uint8_t nextCommand()const{
        //394270 uses sequence byte7, otherwise byte4 indexes3859e0.
        const auto& sequence=owner.battle->actor(activation.handle).attack;
        if(sequence.sequenceSecondary==1)return 10;
        require(resources.selectedTechniques->defaults.has_value(),"Unresolved equipped command slots");
        const auto index=sequence.sequenceCount;
        return index<5?uint8_t(resources.selectedTechniques->defaults->at(index)):255;
    }
    void stopMovement()override{
        movement.stop();approach.stop();
        facingTarget=-1;facingPending=false; // Action11c clears294/29c.
        auto& v=*owner.resources.visuals;
        v.animation().rebaseOrientation(double(owner.tick),v.actor(activation.actor));
    }
    bool facingAllowed()const{
        const auto state=actions.state().motion.current;
        const bool enabled=state==1||state==2||state==3||state==4||state==9; //3f1e90
        const auto value=actions.intentCategory(category.state().outputCategory);
        return enabled&&(value<13||value>16); //397fd0
    }
    void applyFacing(){
        if(facingTarget<0||!facingAllowed())return;
        auto& v=*owner.resources.visuals;auto& animation=v.animation();const auto node=v.actor(activation.actor);
        animation.turnTo(double(owner.tick),node,v.actor(owner.fighter(uint32_t(facingTarget)).activation.actor),
            facingOffset,animation.turnRate(node),0,-1);
        facingPending=false;
    }
    void faceTarget(float degrees,int32_t target)override{
        movement.stop();approach.stop(); // source locomotion68, before Action114
        require(target>=0,"Facing request has no target");owner.fighter(uint32_t(target));
        facingTarget=target;facingOffset=degrees*std::bit_cast<float>(uint32_t(0x3c8efa35));
        facingPending=true;applyFacing();
    }
    void stopLocomotion()override{movement.stop();approach.stop();}
    int32_t readTarget()override{return activation.context.currentTarget;}
    int32_t readHealthPercent()override{
        const auto& n=owner.battle->actor(activation.handle).numeric;
        require(n.stats.maxHp>0,"Behavior health has no maximum");
        const int32_t percentage=int32_t(100.f*(float(n.hp)/float(n.stats.maxHp)));
        return n.hp>0?std::max(1,percentage):percentage;
    }
    scene::CombatBehaviorIdentity readIdentity()override{return {int32_t(activation.actor),0};}
    int32_t readStateMask()override{
        const auto status=owner.battle->actor(activation.handle).status5c;
        return status?std::bit_cast<int32_t>(1u<<((status-1)&31)):0;
    }
    scene::CombatChargeAuraEligibility chargeEligibility()const{
        const auto& a=owner.battle->actor(activation.handle);
        //Stats virtual60/3af480 returns status74 or zero when a controller
        //suppresses it. Fresh status0 is exact in both branches.
        require(a.status5c==0,"Unresolved charge-aura effective status controller");
        return {uint8_t(owner.resources.visuals->selectedBankSpecialAvailable(activation.actor)?2:0),
            uint8_t(a.orderFlags&15),0,actions.intentCategory(category.state().outputCategory),
            float(a.numeric.volty.meter)/100.f};
    }
    int32_t readSpecialReadinessPercent()override{
        //Action4c/39e970 + property3/3db180. Cinematic ownership suspends this
        // ordinary action lane; readiness still observes the live coordinator.
        if(!owner.resources.visuals->selectedBankSpecialAvailable(activation.actor)||charge.preparationFrames>0||activation.context.status==2)return 0;
        const auto meter=owner.battle->actor(activation.handle).numeric.volty.meter;
        return int32_t(100.f*(meter>=100?1.f:float(meter)/100.f));
    }
    scene::CombatBehaviorActionStatus readActionStatus()override{
        //397b20 maps the live intent/category;3de340 then maps that result.
        constexpr std::array<uint8_t,24> mapped{1,1,1,6,7,2,3,5,4,4,0,0,9,6,7,6,7,6,9,9,8,1,0,0};
        const auto& s=actions.state();
        const uint8_t categoryValue=actions.intentCategory(category.state().outputCategory);
        require(categoryValue<mapped.size(),"Behavior action category is out of range");
        const bool eligible=actions.canTransition(*owner.resources.actionPolicy,activation.context,4)&&s.motion.current!=4;
        const bool action40=!eligible&&s.channels.primary==0; //39a300
        return {mapped[categoryValue],0,!action40&&mapped[categoryValue]!=7};
    }
    bool requestSpecialAttack(int32_t parameter)override{
        require(parameter==0,"Unsupported special attack parameter");
        require(owner.special,"Native Volty manager is not connected");
        if(readTarget()<0)return false;
        const auto& selected=resources.selectedTechniques->action(12);
        require(selected.metadata[6]<=255,"Invalid selected special script");
        return owner.special->request({activation.handle,uint32_t(readTarget()),uint8_t(selected.metadata[6])});
    }
    std::array<int32_t,4> teamInfo(scene::CombatBehaviorActorScope scope)override{
        const auto id=scope==scene::CombatBehaviorActorScope::Self?int32_t(activation.handle):readTarget();
        require(id>=0,"Team query has no target");const auto flags=owner.battle->actor(uint32_t(id)).orderFlags;
        std::array<int32_t,4> result{int32_t(flags&15),int32_t((flags&0xf0)!=0),0,-1};
        for(const auto& f:owner.targets()){
            if((f.orderFlags&15)==(flags&15))++result[2];
            if(result[3]==-1&&(f.orderFlags&0xf0))result[3]=f.id;
        }return result;
    }
    int32_t readControlResponseChance(bool control)override{
        if(control&&(actions.state().channels.controlRestricted||!hasMotion(8,0)||!owner.resources.actionPolicy->controlAllowed(activation.context.status)))return 0;
        require(selectedAction()==0,"Linked control-response probability is unresolved");
        const auto& weights=resources.selectedTechniques->reactionWeights;
        require(weights.has_value(),"Missing extracted reaction probability bank");
        const auto count=owner.battle->actor(activation.handle).reaction.normalCount190;
        return weights->at((control?8:4)+std::min(count,4u)); //3ae350/3ae300: min(count-1,3)+9/+5
    }
    bool sameTeam(int32_t other)override{
        if(other<0)return false;
        const auto roster=owner.targets();const scene::CombatTargetFighter* self=nullptr;const scene::CombatTargetFighter* target=nullptr;
        for(const auto& f:roster){if(f.id==int32_t(activation.handle))self=&f;if(f.id==other)target=&f;}
        return self&&target&&(self->orderFlags&15)!=15&&(self->orderFlags&15)==(target->orderFlags&15);
    }
    scene::CombatBehaviorActionStatus readTargetActionStatus()override{
        require(readTarget()>=0,"Behavior target status has no target");return owner.fighter(uint32_t(readTarget())).readActionStatus();
    }
    bool requestNormalAttack(int32_t selector)override{
        require(readTarget()>=0,"Behavior normal attack has no target");
        const auto& sequence=owner.battle->actor(activation.handle).attack;
        const bool action44=actions.state().motion.current==4&&sequence.sequenceNpc&&sequence.sequenceStep!=1&&
            sequence.sequenceTail!=1&&sequence.sequenceCount<5&&nextCommand()!=255&&owner.resources.actionPolicy->attackAllowed(activation.context.status);
        int32_t action=selector;
        if(selector==103||selector==108)action=scene::resolveCombatProfileAction(resources.actionProfile,selector,true,action44,&owner.random).action;
        if(action==-1||action==INT32_MAX)return false;
        require(action>=0&&action<100,"Unresolved special behavior selector");
        const bool accepted=owner.normal(activation.handle,scene::CombatCommandProducer::Behavior,action,uint32_t(readTarget()));
        activation.behaviorComboChance=0;return accepted;
    }
    void cancelSpecialAttackOrders()override{
        // This encounter has no secondary party-order producer. Its actual
        // selected special request is owned by the bound cinematic manager.
    }
    scene::CombatBehaviorOrder readActiveOrder()override{return {};}
    int32_t selectedAction()override{return 0;}
    bool canSelectAction()override{
        //395078 reads battle-character+10 bits4..7: the LIVE order leader
        // nibble, not an unextracted character archetype/class.
        if((owner.battle->actor(activation.handle).orderFlags&0xf0)==0)return false;
        throw std::runtime_error("Native secondary-action eligibility is not connected");
    }
    bool canBeginAlternateAction()override{
        if((owner.battle->actor(activation.handle).orderFlags&0xf0)==0)return false; //3db2d0..320
        throw std::runtime_error("Native alternate-action eligibility is not connected");
    }
    void applyActionSelection(int32_t)override{throw std::runtime_error("Native secondary-action selection is not connected");}
    void requestMovement(int32_t mode,float scalar,float angle,int32_t target,uint32_t flags)override{
        owner.fighter(uint32_t(target));
        const auto request=scene::makeCombatMovementRequest(mode,scalar,angle,target,flags,false,movement.state().active);
        stopMovement();require(movement.begin(request),"Native behavior movement rejected");
    }
    void advanceMovementController(float elapsed)override{
        require(elapsed==1,"Behavior movement requires a single authored tick");
        if(!movement.state().active)return;
        const auto target=movement.state().request.target;
        const auto g=owner.approachHost->approachGeometry(activation.handle,target,1);
        movement.update(*owner.approachHost,owner.approachHost->targetStatsAvailable(target),
            owner.approachHost->targetActionBlocked(target),g.selfCenter,g.targetPoint);
    }
    void setActionControl(bool enabled)override{actions.setControl(enabled);}
    void advanceActionControl()override{actions.advanceControl(*owner.resources.actionPolicy,activation.context,*this);}
    void requestTargetAction()override{actions.requestTargetAction(*owner.resources.actionPolicy,activation.context,*this);}
    bool hasPriorityTarget()override{return scene::hasCombatPriorityTarget(owner.targets(),activation.handle);}
    std::array<int32_t,16> queryTargets(const scene::CombatBehaviorTargetQuery& query,std::optional<int32_t> origin)override{
        constexpr std::array<uint32_t,10> modes{0,3,8,11,13,14,15,16,2,21};
        const auto flags=modes.at(size_t(query.filter))|(uint32_t(query.retain)<<16)|(uint32_t(query.invert)<<17)|
            (uint32_t(query.sharedOrigin)<<18)|(uint32_t(query.relaxed)<<19);
        auto result=scene::queryCombatTargets(owner.targets(),activation.handle,targetQuery,flags,origin,&owner.random,query.statusMask);
        targetQuery=std::move(result.query);return result.targets;
    }
    bool assignTarget(int32_t target,bool priority)override{
        const auto assignment=scene::assignCombatTarget(owner.targets(),activation.handle,target,priority?4:0,&owner.random);
        if(assignment.accepted){activation.context.currentTarget=assignment.target;
            owner.battle->setTarget(activation.handle,assignment.target<0?0:uint32_t(assignment.target));}
        return assignment.accepted;
    }
    float targetSurfaceGap(int32_t target)override{
        const auto roster=owner.targets();const scene::CombatTargetFighter *a=nullptr,*b=nullptr;
        for(const auto& f:roster){if(f.id==int32_t(activation.handle))a=&f;if(f.id==target)b=&f;}
        require(a&&b,"Behavior distance references an unknown actor");return scene::combatTargetSurfaceGap(*a,*b);
    }
    int32_t readActionAvailabilityMode()override{return scene::combatTargetProperty6(resources.actionProfile);}
    bool hasCategory3Action()override{return scene::combatTargetProperty7(resources.actionProfile)!=0;}
    int32_t readProfileSupport(uint32_t property)override{
        return scene::combatTargetSupportProperty(resources.actionProfile,property,0,activation.producer==scene::CombatCommandProducer::Player);
    }
    int32_t readAttackResult()override{
        const auto categoryValue=actions.intentCategory(category.state().outputCategory);
        return !comboNotified&&categoryValue==13?owner.battle->actor(activation.handle).attack.outgoing.kind:0;
    }
    void raiseComboChance(uint8_t value)override{activation.behaviorComboChance=std::max(activation.behaviorComboChance,value);}
    int32_t readActionMetric(scene::CombatBehaviorActorScope scope)override{
        const auto id=scope==scene::CombatBehaviorActorScope::Self?int32_t(activation.handle):readTarget();
        require(id>=0,"Action duration query has no target");const auto& f=owner.fighter(uint32_t(id));
        const auto ticks=f.actions.downedDuration();
        if(ticks>0)++owner.downedQueries;
        return ticks;
    }
    bool validateActionChoice(scene::CombatBehaviorActionChoice choice)override{
        if(choice==scene::CombatBehaviorActionChoice::Special)return resources.actionProfile.has_value(); //3d5ae4 + resolve=false
        return scene::resolveCombatProfileAction(resources.actionProfile,choice==scene::CombatBehaviorActionChoice::Category3?103:108,false,false).action!=INT32_MAX;
    }
    scene::CombatBehaviorInteraction readInteractionHistory(scene::CombatBehaviorActorScope scope)override{
        const auto handle=scope==scene::CombatBehaviorActorScope::Self?int32_t(activation.handle):readTarget();
        require(handle>=0,"Behavior history has no actor");const auto& record=owner.battle->actor(uint32_t(handle)).incoming;
        scene::CombatBehaviorInteraction result;result.value=record.value;result.kind=record.kind;result.count=std::bit_cast<int32_t>(record.count);
        result.actor=record.actor;
        if(result.actor>=0){const auto roster=owner.targets();const auto actor=std::find_if(roster.begin(),roster.end(),[&](const auto& f){return f.id==result.actor;});
            if(actor==roster.end()||!scene::combatTargetAssignmentEligible(*actor))result.actor=-1;}
        if(scope==scene::CombatBehaviorActorScope::CurrentTarget)result.ageFrames=float(owner.tick)-record.timestamp;
        else result.ageFrames=incomingAge;
        return result;
    }
    int32_t randomInteger(int32_t minimum,int32_t maximum)override{return owner.random.ascending(minimum,maximum);}
    std::optional<scene::CombatBehaviorInteraction> incomingEvent()override{
        return incomingAge==0?std::optional{readInteractionHistory(scene::CombatBehaviorActorScope::Self)}:std::nullopt;
    }
    bool hasMotion(uint8_t base,uint8_t variant)override{return owner.resources.visuals->hasActionMotion(activation.actor,base,variant);}
    bool playMotion(const scene::CombatActionMotionRequest& request)override{
        // Non-attack direct clips share arbitration without requiring a sword technique.
        if(request.priority==2||request.priority==6){
            require(request.baseClip==(request.priority==2?8:10)&&request.variant==0,"Untranslated native direct motion");
            auto& visuals=*owner.resources.visuals;
            auto clip=request;
            if(!arbiter.canSubmit(clip.priority)||!visuals.canPlayActionMotion(activation.actor,clip))return false;
            if(!visuals.playActionMotion(double(owner.tick),activation.actor,clip))return false;
            require(arbiter.submit(request.priority),"Prevalidated direct animation priority rejected");return true;
        }
        require(request.priority==4,"Untranslated native action motion priority");
        require(technique!=nullptr,"Attack motion has no selected technique");
        auto strike=request;
        return attacks->play(double(owner.tick),strike,technique->id);
    }
    bool canFaceControlTarget()const override{
        if(activation.context.currentTarget<0)return true;
        owner.fighter(uint32_t(activation.context.currentTarget));return true;
    }
    void faceControlTarget()noexcept override{try{
        if(activation.context.currentTarget<0)return;
        auto& visuals=*owner.resources.visuals;const auto target=owner.fighter(uint32_t(activation.context.currentTarget)).activation.actor;
        visuals.animation().turnTo(double(owner.tick),visuals.actor(activation.actor),visuals.actor(target),0,3.14159265359f,0,1);
    }catch(...){std::terminate();}}
    bool beginAttackApproach(const scene::CombatAttackApproachRequest& request,const scene::CombatTechniqueAction& action)override{
        return approach.begin(request,action,resources.effective.weaponFloatC4,*owner.approachHost);
    }
    scene::CombatTargetPosition cameraDirection(GamepadStick stick)const{
        const auto* camera=owner.resources.visuals->battleCamera();require(camera,"Player movement has no battle camera");
        const auto& pose=camera->pose();
        const float x=pose.target[0]-pose.eye[0],z=pose.target[2]-pose.eye[2],length=std::hypot(x,z);
        require(length>0,"Player camera has no horizontal heading");
        return {(z*stick.x-x*stick.y)/length,0,(-x*stick.x-z*stick.y)/length};
    }
    void consumePlayerInput(){
        if(!playerInput)return;
        const auto input=*playerInput;playerInput.reset();
        //3a3070..30a8: direct stick movement is dispatched only when the
        // locomotion owner is inactive. A held stick must not cancel the
        // approach admitted by Circle on the previous simulation update.
        if((input.movement.x!=0||input.movement.y!=0)&&!approach.state().active&&!movement.state().active){
            const auto direction=cameraDirection(input.movement);
            // A denied walk request must not cancel a live attack's approach
            // or its pending target-facing controller. Facing itself has its
            // independent source gate and is evaluated by requestDirection.
            if(actions.canTransition(*owner.resources.actionPolicy,activation.context,3))stopMovement();
            auto context=activation.travel;context.facingAllowed=facingAllowed();
            const auto result=travel.requestDirection(direction,*owner.resources.actionPolicy,context,travelOutput);
            require(result!=scene::CombatTravelRequestResult::OutputRejected,"Player travel output rejected");
        }
        (void)requestNormal(input,playerInputTarget);
    }
    bool requestNormal(const BattleInputFrame& input,uint32_t target){
        const auto request=normalAttackRequest(input,actions.state().motion.current==4);
        if(request==NormalAttackRequest::None)return false;
        if(request==NormalAttackRequest::Continue)return queueAutomaticCombo();
        const auto selection=nextCommand();
        return selection!=255&&selection!=10&&owner.normal(activation.handle,scene::CombatCommandProducer::Player,selection,target);
    }
    void update(){
        const auto previousMotion=actions.state().motion.current;
        updateMotion(previousMotion);
        actions.advanceDowned(previousMotion,category.state().outputCategory,1);
    }
    void updateMotion(uint8_t previousMotion){
        auto& v=*owner.resources.visuals;auto& b=*owner.battle;const auto h=activation.handle;const double t=double(owner.tick);
        reactionOutput.at(t);
        const auto reactionPending=actions.state().motion.pendingPriority;
        if(reactionPending==15||reactionPending==16||reactionPending==17)
            require(reactions->commitPending(reactionOutput),"Reaction entry rejected");
        if(b.reaction(h).holdFrames>0){const auto observation=reactionOutput.observation();
            require(observation.has_value(),"Reaction lost actual animation owner");
            require(reactions->advanceHold(1,*observation,activation.context,reactionOutput)!=scene::CombatReactionAdvance::OutputRejected,"Reaction release rejected");}
        attacks->advance(t);
        actions.refreshMotionOverride(uint32_t(v.animation().ownedDirectMotions(v.actor(activation.actor))));
        if(actions.state().motion.pendingPriority==17)
            require(reactions->commitPending(reactionOutput),"Death hold entry rejected");
        if(activation.producer==scene::CombatCommandProducer::Player&&b.actor(h).deathPhase!=0)
            b.advancePlayerDeath(h,1,category.state().outputCategory);
        if(b.actor(h).deathPhase!=0){b.actionEntered(h,previousMotion,actions.state().motion.current);return;}
        if(actions.state().motion.current==15&&actions.state().motion.pendingPriority==1)
            require(reactions->commitRecovery(reactionOutput),"Reaction recovery rejected");
        approach.update(*owner.approachHost);
        const bool attackEntry=actions.state().motion.pendingPriority==4&&!attacks->awaitingNextUpdate(t);
        if(actions.state().motion.pendingPriority==4){
            if(attackEntry)require(attacks->commitEntry(t),"Attack entry rejected");
        }
        else if(actions.state().motion.pendingPriority==2)
            require(control->commitPending(*this),"Control stance entry rejected");
        else if(actions.state().motion.pendingPriority==6)
            require(targetAction->commitPending(),"Targeted action entry rejected");
        else if((actions.state().motion.current==4||actions.state().motion.current==6)&&actions.state().motion.pendingPriority==1)
            require(idle.commitCompletionFallback(travelOutput.context(),travelOutput)==scene::CombatTravelCommitResult::Applied,"Attack recovery rejected");
        else {
            require(idle.commit(travelOutput.context(),travelOutput)!=scene::CombatTravelCommitResult::OutputRejected,"Idle output rejected");
            require(travel.commit(travelOutput.context(),travelOutput)!=scene::CombatTravelCommitResult::OutputRejected,"Travel output rejected");
        }
        if(attackEntry||previousMotion!=actions.state().motion.current)
            b.actionEntered(h,previousMotion,actions.state().motion.current);
        idle.request(*owner.resources.actionPolicy,{activation.context.appearanceState,activation.context.status,0});
        scene::CombatPrimaryContext primary;primary.action=activation.context;primary.actorLifecycle=activation.lifecycle;
        primary.playerIdentityMatches=activation.producer==scene::CombatCommandProducer::Player;
        primary.locomotion=scene::CombatPrimaryLocomotion{approach.state().active,approach.state().result,approach.state().contactFlags};
        if(activation.context.currentTarget>=0){auto& target=owner.fighter(uint32_t(activation.context.currentTarget));const auto frame=v.frame(t);
            primary.target=scene::CombatPrimaryTarget{activation.context.currentTarget,owner.battle->actionInactive(target.activation.handle),
                scene::combatAttackFacingAngle(point(frame.hierarchy.at(v.actor(activation.actor))),point(frame.hierarchy.at(v.actor(target.activation.actor))),
                    v.animation().orientation(v.actor(activation.actor),t))};}
        actions.advancePrimary(*owner.resources.actionPolicy,primary,*this);
        std::optional<scene::CombatPrimaryTarget> targeted;
        const auto targetHandle=actions.state().channels.target;
        if(actions.state().channels.targeted==1&&targetHandle>=0){
            const auto& target=owner.fighter(uint32_t(targetHandle));const auto frame=v.frame(t);
            targeted=scene::CombatPrimaryTarget{targetHandle,b.actionInactive(uint32_t(targetHandle)),
                scene::combatAttackFacingAngle(point(frame.hierarchy.at(v.actor(activation.actor))),
                    point(frame.hierarchy.at(v.actor(target.activation.actor))),v.animation().orientation(v.actor(activation.actor),t))};
        }
        actions.advanceTargetAction(*owner.resources.actionPolicy,activation.context,targeted,*this);
        const auto facing=actions.advanceFacing(category.state().outputCategory,1);
        if(facing.resetOrientation)v.animation().rebaseOrientation(t,v.actor(activation.actor));
        if(facing.ownsFacing&&facing.target>=0){
            //398e78..398f08: duration1 target tracking at twice the selected
            // model's facing rate. This is shared by primary/targeted intents;
            // restricting it to targeted left close-range attacks facing away
            // waiting forever at the primary action's five-degree gate.
            const float rate=2*resources.travel->facingRate;
            v.animation().turnTo(t,v.actor(activation.actor),v.actor(owner.fighter(uint32_t(facing.target)).activation.actor),
                0,rate,0,1);
        }
        attacks->advance(t);
        if(!facing.ownsFacing&&facingPending)applyFacing();
    }
};
CombatEncounter::Impl::Impl(PreparedCombatResources& r,const scene::CombatStatsCatalog& stats,
    std::vector<CombatEncounterActivation> activation,const CombatGroundClearance& clearance,uint32_t seed):
    resources(r),random(seed),ground(requiredVisuals(r),clearance),clearance(clearance){
    require(r.visuals&&r.boundary&&r.actionPolicy&&r.strikes&&r.visuals->contactGeometry(),"Incomplete encounter resources");
    require(activation.size()==r.handoff.participants.size(),"Encounter activation roster mismatch");
    std::vector<scene::CombatBattleActorSeed> seeds;
    for(const auto& participant:r.handoff.participants){
        const auto found=std::find_if(activation.begin(),activation.end(),[&](const auto& a){return a.actor==participant.actor;});
        require(found!=activation.end()&&found->handle>0&&found->handle<=INT32_MAX,"Missing/invalid encounter activation");
        require(found->producer==scene::CombatCommandProducer::Player||found->producer==scene::CombatCommandProducer::Behavior,"Invalid encounter command producer");
        for(const auto& f:fighters)require(f->activation.handle!=found->handle,"Duplicate encounter handle");
        auto f=std::make_unique<Fighter>(*this,*found);
        scene::CombatBattleActorSeed s;s.handle=found->handle;s.actor=found->actor;s.geometryActor=found->actor;
        s.model=r.visuals->spawnedModel(found->actor).value();s.rootHandle=found->handle;s.orderFlags=f->resources.initialOrderFlags;
        s.encounter=r.state.actors.at(found->actor);s.actions=&f->actions;seeds.push_back(s);fighters.push_back(std::move(f));
    }
    battle=std::make_unique<scene::CombatBattleState>(random,stats,std::move(seeds),scene::CombatBattleInitialization::CertifiedFreshEquipment);
    if(resources.speechConditions)ambient.emplace(*resources.speechConditions);
    for(auto& f:fighters){const auto& a=f->activation;
        battle->setLifecycle(a.handle,a.lifecycle);battle->strike(a.handle).handleFlags=a.geometryFlags;
        battle->setGeometryState(a.handle,a.geometryState);battle->setGroundPhysics(a.handle,a.physics,{});
        if(f->resources.scriptReactionClass)battle->setScriptReactionClass(a.handle,*f->resources.scriptReactionClass);
        CombatApproachActor row;row.visualActor=a.actor;row.target.id=int32_t(a.handle);row.target.actor=uint16_t(a.actor);
        row.target.activePlayer=a.producer==scene::CombatCommandProducer::Player;
        row.target.orderFlags=f->resources.initialOrderFlags;row.target.geometryRadius=f->resources.geometry->targetRadius;
        row.statsAvailable=a.statsAvailable;row.geometryContact=a.geometryContact;row.travel=&f->travel;row.output=&f->travelOutput;
        row.travelContext=a.travel;roster.push_back(row);
        f->bind();require(r.visuals->playMotionState(0,a.actor,{"idle",true,true,true,1,{}}),"Encounter initial idle missing");
        f->idle.request(*r.actionPolicy,{a.context.appearanceState,a.context.status,0});
    }
    approachHost=std::make_unique<CombatVisualApproachHost>(*r.visuals,*r.boundary,*r.actionPolicy,roster);approachHost->at(0);
}
CombatEncounter::Impl::Fighter& CombatEncounter::Impl::fighter(uint32_t handle){
    for(auto& f:fighters)if(f->activation.handle==handle)return *f;throw std::runtime_error("Unknown encounter handle");
}
uint32_t CombatEncounter::resourceFlags(uint32_t handle)const{return impl_->fighter(handle).activation.resourceFlags;}
std::vector<scene::CombatTargetFighter> CombatEncounter::Impl::targets(){
    const auto frame=resources.visuals->frame(double(tick));std::vector<scene::CombatTargetFighter> out;
    for(size_t index=0;index<fighters.size();++index){const auto& f=*fighters[index];const auto& a=battle->actor(f.activation.handle);
        auto row=roster[index].target;row.lifecycle=a.lifecycle;row.currentTarget=a.target?int32_t(a.target):-1;
        row.status5c=a.status5c;row.status60=a.status5c;row.actionF8=battle->actionInactive(f.activation.handle);row.actionState=f.actions.state().motion.current;
        row.position=point(frame.hierarchy.at(resources.visuals->actor(f.activation.actor)));
        // Player virtual54 and the freshly-reset AI priority both return-1.
        // The priority-writing BCB operation remains an explicit catalog trap.
        row.priority28_54=-1.f;out.push_back(row);
    }return out;
}
void CombatEncounter::Impl::update(){
    require(!failed,"Encounter is faulted");
    try{
        approachHost->at(double(tick));clearance.constrain(double(tick));ground.at(double(tick));battle->advance(1);
        const auto liveTargets=targets();
        for(size_t index=0;index<roster.size();++index){roster[index].target=liveTargets[index];
            roster[index].statsAvailable=fighters[index]->activation.statsAvailable&&battle->actor(fighters[index]->activation.handle).numeric.hp!=0;}
        for(auto& f:fighters){auto move=battle->prepareGroundStep(f->activation.handle,1);
            if(!battle->canCommitGroundStep(move,ground)||!battle->commitGroundStep(move,ground))
                throw std::runtime_error("Ground geometry rejected encounter movement: actor="+std::to_string(f->activation.actor)+" tick="+std::to_string(tick));}
        for(auto& f:fighters){
            // Normal battle owns the source Action+2b0 clock. Evaluate before
            // AI/input admission so a meter filled by the prior contact pass
            // is visible to all actors on this tick.
            scene::advanceCombatChargeAura(f->charge,f->chargeEligibility(),1);
            if(battle->actor(f->activation.handle).deathPhase!=0){
                f->playerInput.reset();f->update();continue;
            }
            f->consumePlayerInput();
            if(f->activation.runBehavior){
                require(f->activation.producer==scene::CombatCommandProducer::Behavior&&bool(f->resources.behavior),"Missing live native behavior owner");
                const auto timestamp=battle->actor(f->activation.handle).incoming.timestamp;
                if(timestamp>=0&&timestamp!=f->observedIncoming){f->observedIncoming=timestamp;f->incomingAge=0;}
                const auto run=f->resources.behavior->tick(f->behavior,behaviorShared,*f,1);
                if(run.outcome!=scene::CombatBehaviorOutcome::Returned&&run.outcome!=scene::CombatBehaviorOutcome::Transition)
                    throw std::runtime_error("Native AI actor="+std::to_string(f->activation.actor)+" tick="+std::to_string(tick)+
                        " instruction="+std::to_string(run.instruction)+": "+run.diagnostic);
                if(f->incomingAge<2147483648.f)f->incomingAge+=1;
            }
            f->update();
        }
        // All actors advance BEFORE contacts: no attacker observes another
        // actor at the previous simulation tick or owns an isolated HP copy.
        clearance.constrain(double(tick));
        const auto frame=resources.visuals->frame(double(tick));
        for(auto& source:fighters){
            // An earlier contact in this registration-ordered pass can replace
            // this actor's swing. Observe generation loss before considering
            // its hit volume; never let the interrupted swing retaliate.
            source->attacks->advance(double(tick));
            const auto h=source->activation.handle;const auto& strike=battle->actor(h).strike;
            if(!source->technique||strike.activeParameter<0||!scene::combatContactOwnerMask(12,strike.handleFlags))continue;
            for(const auto targetHandle:battle->candidates(h,*source->technique,uint32_t(strike.activeParameter))){auto& target=fighter(targetHandle);
                const auto angles=scene::combatReactionAngles(point(frame.hierarchy.at(resources.visuals->actor(source->activation.actor))),
                    point(frame.hierarchy.at(resources.visuals->actor(target.activation.actor))),
                    resources.visuals->animation().orientation(resources.visuals->actor(target.activation.actor),double(tick)));
                scene::CombatNormalReactionContext pose;pose.targetYaw=angles[0];pose.attackDirectionYaw=angles[1];
                auto plan=battle->prepareContact(*resources.visuals->contactGeometry(),frame,h,targetHandle,*source->technique,
                    uint32_t(strike.activeParameter),float(tick),pose,contacts);
                if(plan)require(battle->canCommit(*plan,contacts)&&battle->commit(*plan,contacts),"Encounter contact rejected");
            }
        }
        if(ambient){
            party.clear();
            for(const auto& f:fighters){
                const auto h=f->activation.handle;const auto& a=battle->actor(h);
                if(!(a.orderFlags&15)&&a.actor<2000)party.push_back(h);
            }
            ambientRequests=ambient->advance(party,random);
        }
        for(auto& f:fighters)f->arbiter.finishUpdate();++tick;
        // Long free-movement sessions write a root key on every input tick.
        // Preserve the last minute for particle history and cinematic handoff.
        if(tick>3600&&tick%600==0)resources.visuals->animation().discardHistoryBefore(double(tick)-3600);
    }catch(...){failed=true;throw;}
}
CombatEncounter::CombatEncounter(PreparedCombatResources& r,const scene::CombatStatsCatalog& s,
    std::vector<CombatEncounterActivation> a,const CombatGroundClearance& c,uint32_t seed):impl_(std::make_unique<Impl>(r,s,std::move(a),c,seed)){}
CombatEncounter::~CombatEncounter()=default;
void CombatEncounter::bindSpecial(scene::CombatSpecial& special){
    require(!impl_->failed&&!impl_->special&&!special.busy(),"Invalid special lifecycle binding");
    impl_->special=&special;
}
void CombatEncounter::flushPlayerInput(uint32_t handle){
    impl_->fighter(handle).playerInput.reset();
}
void CombatEncounter::submitPlayerInput(uint32_t handle,const BattleInputFrame& input,uint32_t target){
    require(!impl_->failed,"Encounter is faulted");auto& f=impl_->fighter(handle);impl_->fighter(target);
    require(f.activation.producer==scene::CombatCommandProducer::Player,"Input submitted to nonplayer fighter");
    require(((input.held|input.pressed|input.released)&~PadButton::All)==0&&
        std::isfinite(input.movement.x)&&std::isfinite(input.movement.y)&&
        std::hypot(input.movement.x,input.movement.y)<=1.0001f,"Invalid battle movement input");
    auto pending=input;
    if(f.playerInput){pending.pressed|=f.playerInput->pressed;pending.released|=f.playerInput->released;}
    f.playerInput=pending;f.playerInputTarget=target;
}
bool CombatEncounter::playerNormal(uint32_t handle,const BattleInputFrame& input,uint32_t target){
    require(!impl_->failed,"Encounter is faulted");
    auto& f=impl_->fighter(handle);if(f.activation.producer!=scene::CombatCommandProducer::Player)return false;
    return f.requestNormal(input,target);
}
bool CombatEncounter::behaviorNormal(uint32_t handle,int32_t selector,uint32_t target,bool action44){
    require(!impl_->failed,"Encounter is faulted");
    auto& f=impl_->fighter(handle);impl_->fighter(target);if(f.activation.producer!=scene::CombatCommandProducer::Behavior)return false;
    int32_t action=selector;
    if(selector==103||selector==108)action=scene::resolveCombatProfileAction(f.resources.actionProfile,selector,true,action44,&impl_->random).action;
    if(action==INT32_MAX||action==-1)return false;
    require(action>=0&&action<100,"Unresolved special behavior action");
    return normal(handle,scene::CombatCommandProducer::Behavior,action,target);
}
bool CombatEncounter::normal(uint32_t handle,scene::CombatCommandProducer producer,int32_t action,uint32_t target){
    return impl_->normal(handle,producer,action,target);
}
bool CombatEncounter::Impl::normal(uint32_t handle,scene::CombatCommandProducer producer,int32_t action,uint32_t target){
    auto& i=*this;require(!i.failed,"Encounter is faulted");auto& f=i.fighter(handle);i.fighter(target);
    if(producer!=f.activation.producer)return false;
    require(action>=0&&action<=255,"Invalid concrete encounter action");
    const auto& technique=f.resources.selectedTechniques->action(uint8_t(action%10+25+50*(action/10)));
    auto context=f.activation.context;context.currentTarget=int32_t(target);
    // An in-range command can synchronously submit its motion. Publish the
    // selected technique for that callback, not after it has already run.
    const auto* previous=f.technique;f.technique=&technique;
    try{if(!f.commands.normal(producer,*i.resources.actionPolicy,context,action,technique,f)){f.technique=previous;return false;}}
    catch(...){f.technique=previous;i.failed=true;throw;}
    f.technique=&technique;f.activation.context=context;i.battle->setTarget(handle,target);
    i.battle->setRuntimeActionByte8(handle,0);return true;
}
void CombatEncounter::update(){impl_->update();}
void CombatEncounter::cinematicTick(){
    require(!impl_->failed,"Encounter is faulted");impl_->ambientRequests={};
    for(auto& f:impl_->fighters)f->playerInput.reset();
    ++impl_->tick;
}
std::span<const scene::SpeechRequest> CombatEncounter::ambientRequests()const{return impl_->ambientRequests;}
scene::CombatSpecialEligibility CombatEncounter::specialEligibility(uint32_t handle)const{
    auto& f=impl_->fighter(handle);const auto& a=impl_->battle->actor(handle);
    scene::CombatSpecialEligibility e;
    e.actionReady=impl_->resources.visuals->selectedBankSpecialAvailable(f.activation.actor)&&f.charge.preparationFrames<=0;
    e.statusAllowed=f.activation.context.status!=2;
    e.targetAvailable=a.target!=0;
    e.targetAlive=e.targetAvailable&&impl_->battle->actor(a.target).numeric.hp>0;
    e.readiness=float(a.numeric.volty.meter)/100.f;e.deathPhase=a.deathPhase;return e;
}
scene::CombatChargeAuraEligibility CombatEncounter::chargeAuraEligibility(uint32_t identity)const{
    const Impl::Fighter* selected=nullptr;
    for(const auto& fighter:impl_->fighters)if(fighter->activation.actor==identity){
        require(!selected,"Ambiguous charge-aura fighter identity");selected=fighter.get();}
    require(selected,"Charge aura has no live fighter");
    return selected->chargeEligibility();
}
const scene::CombatChargeAuraState& CombatEncounter::chargeState(uint32_t handle)const{return impl_->fighter(handle).charge;}
std::vector<uint32_t> CombatEncounter::participants()const{
    std::vector<uint32_t> result;
    for(const auto& f:impl_->fighters)result.push_back(f->activation.handle);
    return result;
}
scene::CombatSpeechActor CombatEncounter::speaker(uint32_t handle)const{
    const auto& f=impl_->fighter(handle);const auto& a=impl_->battle->actor(handle);
    return {handle,a.numeric.hp,a.numeric.stats.maxHp,uint8_t(a.orderFlags&15),a.status5c,
            f.actions.intentCategory(f.category.state().outputCategory)};
}
scene::Frame CombatEncounter::frame()const{
    auto& v=*impl_->resources.visuals;const auto at=double(impl_->tick?impl_->tick-1:0);
    return at<v.timelineTime()?v.sample(v.timelineTime()):v.frame(at);
}
uint64_t CombatEncounter::ticks()const{return impl_->tick;}
bool CombatEncounter::faulted()const{return impl_->failed;}
const scene::CombatBattleState& CombatEncounter::battle()const{return *impl_->battle;}
scene::CombatBattleState& CombatEncounter::battle(){return *impl_->battle;}
const scene::CombatActionState& CombatEncounter::action(uint32_t h)const{return impl_->fighter(h).actions.state();}
const scene::CombatBehaviorState& CombatEncounter::behavior(uint32_t h)const{return impl_->fighter(h).behavior;}
uint64_t CombatEncounter::randomDraws()const{return impl_->random.state().draws;}
uint64_t CombatEncounter::downedQueries()const{return impl_->downedQueries;}
}
