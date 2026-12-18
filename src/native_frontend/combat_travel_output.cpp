#include "combat_travel_output.h"
#include <cmath>
#include <stdexcept>

namespace radiata::frontend {
namespace {void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}}
CombatVisualTravelOutput::CombatVisualTravelOutput(CombatVisuals& visuals,uint32_t actor,
    scene::CombatActionMotionState& coordinator,scene::CombatTravelTransition& transition,scene::CombatAnimationFrameArbiter& arbiter)
    :visuals_(visuals),actor_(actor),node_(visuals.actor(actor)),coordinator_(coordinator),transition_(transition),arbiter_(arbiter){
    require(visuals_.spawnedModel(actor).has_value()&&visuals_.hasMotionState(actor,"walk"),"Missing native travel model/graph");
    transition_.bindMotionCoordinator(coordinator_);
}
void CombatVisualTravelOutput::at(double tick){
    require(std::isfinite(tick)&&tick>=tick_&&tick==std::floor(tick),"Invalid native travel output tick");
    visuals_.frame(tick);tick_=tick;
}
scene::CombatTravelCommitContext CombatVisualTravelOutput::context()const{
    scene::CombatTravelCommitContext result;
    result.animationPendingPriority=arbiter_.pendingPriority();
    result.animationOverrideActive=visuals_.animation().ownedDirectMotions(node_)!=0;
    result.sameTravelRequest=visuals_.animation().motionGraphAction(node_)==std::optional<std::string>{"walk"};
    result.sameIdleRequest=visuals_.animation().motionGraphAction(node_)==std::optional<std::string>{"idle"};
    const auto speed=visuals_.animation().motionSpeed(node_);
    require(speed.has_value(),"Native travel has no active animation clock");result.currentPlaybackSpeed=*speed;
    return result;
}
void CombatVisualTravelOutput::bindAttackTransition(scene::CombatAttackTransition& attack,scene::CombatAttackTransitionHost& host){
    require(!attack_&&!attackHost_&&&attack.motionCoordinator()==&coordinator_&&&attack.categoryOwner()==&transition_,
        "Mismatched/already bound attack transition");attack_=&attack;attackHost_=&host;
}
bool CombatVisualTravelOutput::applyTravel(const scene::CombatTravelBatch& batch){
    // All resource/policy rejection paths precede advancement or mutation.
    if(tick_!=visuals_.timelineTime())return false;
    if(batch.variant!=0||batch.selectMotionFamily)return false;
    if(batch.coordinatorChanged&&batch.previousState!=coordinator_.current)return false;
    std::optional<scene::CombatAttackTransitionPlan> attackPlan;
    if(batch.coordinatorChanged&&!transition_.canApply(batch.previousState,batch.requestedState)){
        if(!attack_||batch.previousState!=4)return false;
        attackPlan=attack_->prepare(batch.requestedState,{float(tick_)},*attackHost_);
        if(!attackPlan||!attack_->canCommit(*attackPlan))return false;
    }
    if(batch.animationSubmitted&&!arbiter_.canSubmit(batch.animationPriority))return false;
    if(batch.motion&&(!visuals_.hasMotionState(actor_,batch.motion->action)||(batch.motion->action!="walk"&&batch.motion->action!="idle")))return false;
    // This bounded travel adapter does not reorder a saturated gesture queue.
    // Reject before applying a rate/turn change; the action owner must drain or
    // explicitly cancel its gestures first.
    if(batch.motion&&visuals_.animation().queuedMotions(node_)>=8)return false;
    const auto rate=[](float v){return std::isfinite(v)&&v>=0&&v<=1000;};
    if(batch.rate&&!rate(*batch.rate))return false;
    if(batch.rate&&!visuals_.animation().motionSpeed(node_))return false;
    if(batch.motion&&(!rate(batch.motion->speed)||(batch.motion->blend&&(!std::isfinite(*batch.motion->blend)||
        *batch.motion->blend<0||*batch.motion->blend>65535))))return false;
    if(batch.facing&&(!std::isfinite(batch.facing->yaw)||std::abs(batch.facing->yaw)>6.28318530718f||(batch.facing->maximumRadians&&
        (!std::isfinite(*batch.facing->maximumRadians)||*batch.facing->maximumRadians<=0||*batch.facing->maximumRadians>3.14159265359f))))return false;
    if(batch.coordinatorChanged)visuals_.animation().setTurnTranslationTolerance(tick_,node_,transition_.travelFacingTolerance());
    if(batch.rate)visuals_.setMotionSpeed(tick_,actor_,*batch.rate);
    if(batch.motion)require(visuals_.playMotionState(tick_,actor_,*batch.motion),"Prevalidated travel graph rejected its request");
    if(batch.facing){const scene::Vec3 rotation{0,batch.facing->yaw,0};
        if(batch.facing->maximumRadians)visuals_.animation().turn(tick_,node_,rotation,*batch.facing->maximumRadians);
        else visuals_.animation().rotation(tick_,node_,rotation);}
    if(attackPlan)require(attack_->commit(*attackPlan,*attackHost_),"Prevalidated attack exit rejected");
    else if(batch.coordinatorChanged)require(transition_.apply(batch.previousState,batch.requestedState),"Prevalidated travel transition rejected");
    if(batch.animationSubmitted)require(arbiter_.submit(batch.animationPriority),"Prevalidated travel priority rejected");
    return true;
}
}
