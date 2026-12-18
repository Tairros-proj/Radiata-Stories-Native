#include "combat_approach_host.h"
#include "combat_steering.h"
#include <cmath>
#include <set>
#include <stdexcept>

namespace radiata::frontend {
namespace {
void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}
scene::CombatTargetPosition position(const scene::Matrix& m){return {m[12],m[13],m[14]};}
}
CombatVisualApproachHost::CombatVisualApproachHost(CombatVisuals& visuals,const scene::CombatMapBoundary& boundary,
    const scene::CombatActionPolicy& policy,std::span<CombatApproachActor> actors)
    :visuals_(visuals),boundary_(boundary),policy_(policy),actors_(actors),tick_(visuals.timelineTime()){
    require(!actors.empty()&&actors.size()<=196,"Invalid native approach roster");
    std::set<int32_t> ids;std::set<uint32_t> visualIds;
    for(const auto& item:actors){require(item.target.id>=0&&ids.insert(item.target.id).second&&visualIds.insert(item.visualActor).second&&
        visuals.spawnedModel(item.visualActor).has_value(),"Duplicate/unbound native approach actor");
        require(bool(item.travel)==bool(item.output),"Incomplete native travel output binding");
        if(item.output)require(&item.output->visuals()==&visuals&&item.output->actor()==item.visualActor&&
            &item.travel->motionCoordinator()==&item.output->motionCoordinator(),"Mismatched native travel actor/scene/coordinator");}
}
CombatApproachActor& CombatVisualApproachHost::actor(scene::CombatTargetId id){
    for(auto& item:actors_)if(item.target.id==id)return item;throw std::runtime_error("Unregistered native approach actor");
}
void CombatVisualApproachHost::at(double tick){
    require(std::isfinite(tick)&&tick>=tick_&&tick<=tick_+1&&tick==std::floor(tick),"Approach requires consecutive native simulation ticks");
    visuals_.frame(tick);for(auto& item:actors_)if(item.output)item.output->at(tick);tick_=tick;
}
std::vector<scene::CombatTargetFighter> CombatVisualApproachHost::roster(const scene::Frame& frame)const{
    std::vector<scene::CombatTargetFighter> result;result.reserve(actors_.size());
    for(const auto& item:actors_){auto value=item.target;value.position=position(frame.nodes.at(visuals_.actor(item.visualActor)).world);result.push_back(value);}
    return result;
}
bool CombatVisualApproachHost::targetStatsAvailable(scene::CombatTargetId id){return actor(id).statsAvailable;}
bool CombatVisualApproachHost::targetActionBlocked(scene::CombatTargetId id){return actor(id).target.actionF8;}
scene::CombatApproachGeometry CombatVisualApproachHost::approachGeometry(scene::CombatTargetId self,scene::CombatTargetId target,uint8_t kind){
    const auto frame=visuals_.frame(tick_);const auto a=actor(self).visualActor,b=actor(target).visualActor;
    return visuals_.approachGeometry(frame,a,b,kind==0);
}
bool CombatVisualApproachHost::contactStopsApproach(scene::CombatTargetId self,scene::CombatTargetId target){
    const auto& item=actor(self);
    if(!item.target.geometryRadius||!item.geometryContact)return false;
    const auto frame=visuals_.frame(tick_);
    return scene::combatMapContactStopsApproach(boundary_,position(frame.nodes.at(visuals_.actor(item.visualActor)).world),
        position(frame.nodes.at(visuals_.actor(actor(target).visualActor)).world),item.geometryContact,*item.target.geometryRadius);
}
scene::CombatApproachSteering CombatVisualApproachHost::steerApproach(scene::CombatTargetId self,
    const scene::CombatAttackApproachRequest& request,const scene::CombatApproachGeometry& geometry,float lookAhead){
    const auto& item=actor(self);require(item.target.geometryRadius.has_value(),"Missing native approach steering radius");
    const auto frame=visuals_.frame(tick_);const auto& pose=frame.nodes.at(visuals_.actor(item.visualActor)).world;
    scene::CombatSteeringRequest steering;steering.self=self;steering.ignoredTarget=request.target;
    steering.selfPosition=geometry.selfCenter;steering.selfForward={pose[8],pose[9],pose[10]};steering.targetPoint=geometry.targetPoint;
    steering.geometryRadius=*item.target.geometryRadius;steering.steeringDistance=lookAhead;steering.speed=request.speed;steering.flags=request.flags;
    return scene::combatSteerApproach(steering,roster(frame),boundary_);
}
bool CombatVisualApproachHost::requestTravelDirection(scene::CombatTargetId self,const scene::CombatTargetPosition& direction){
    auto& item=actor(self);require(item.travel&&item.output,"Native approach has no concrete travel owner");
    const auto result=item.travel->requestDirection(direction,policy_,item.travelContext,*item.output);
    return result==scene::CombatTravelRequestResult::Staged||result==scene::CombatTravelRequestResult::NoDirection;
}
bool CombatVisualApproachHost::configureApproachEnvelope(scene::CombatTargetId self,float offset,float angle){
    return visuals_.configureApproachEnvelope(actor(self).visualActor,offset,angle);
}
}
