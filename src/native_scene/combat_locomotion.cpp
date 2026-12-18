#include "combat_locomotion.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void point(const CombatTargetPosition& p){require(std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z),"Nonfinite combat approach geometry");}
float planarSquared(const CombatTargetPosition& a,const CombatTargetPosition& b){
    point(a);point(b);const float x=a.x-b.x,z=a.z-b.z;
    const float result=x*x+z*z;require(std::isfinite(result),"Combat approach geometry overflow");return result;
}
void spec(const CombatApproachSpec& s){
    require(std::isfinite(s.range)&&s.range>=0&&std::isfinite(s.envelopeOffset)&&s.envelopeOffset>=0&&
        std::isfinite(s.envelopeAngle),"Invalid combat approach specification");
}
}
CombatApproachSpec combatApproachSpec(const CombatTechniqueAction& action,uint32_t parameter){
    for(const auto byte:action.metadata)require(byte<=255,"Invalid combat approach action byte");
    const auto found=std::find_if(action.parameters.begin(),action.parameters.end(),
        [parameter](const auto& p){return p.index==parameter;});
    require(found!=action.parameters.end(),"Missing combat approach technique parameter");
    require(std::count_if(action.parameters.begin(),action.parameters.end(),
        [parameter](const auto& p){return p.index==parameter;})==1,"Duplicate combat approach technique parameter");
    require(found->property08<=65535&&found->angle0a<=65535&&found->flags02<=255,"Invalid combat approach parameter fields");
    const uint32_t range=action.metadata[0]|(action.metadata[1]<<8);
    const float unlimited=std::bit_cast<float>(uint32_t{0x4e6e6b28});
    CombatApproachSpec out;
    out.range=range==65535?unlimited:float(range);
    out.kind=uint8_t(action.metadata[2]);
    out.envelopeOffset=std::max(found->property08==65535?unlimited:float(found->property08),0.1f);
    out.envelopeAngle=float(found->angle0a)*std::bit_cast<float>(uint32_t{0x3c8efa35});
    out.addStatOffset=(found->flags02&4)!=0;
    return out;
}
float combatApproachGap(const CombatApproachSpec& s,const CombatApproachGeometry& g){
    spec(s);point(g.selfCenter);point(g.targetPoint);
    if(s.kind!=0)return std::sqrt(planarSquared(g.selfCenter,g.targetPoint));
    require(g.selfSupport.has_value()&&g.selfReference.has_value(),"Unresolved authored combat support-point geometry");
    //3a9968..3a99c4: distance(reference,target)-distance(reference,support).
    return std::sqrt(planarSquared(*g.selfReference,g.targetPoint))-
        std::sqrt(planarSquared(*g.selfReference,*g.selfSupport));
}
bool combatApproachInRange(const CombatApproachSpec& s,const CombatApproachGeometry& g){
    spec(s);
    if(s.kind==0)return combatApproachGap(s,g)<s.range;
    // Preserve the source nonzero-kind squared comparison, including equality.
    const float squared=s.range*s.range;require(std::isfinite(squared),"Combat approach range overflow");
    return planarSquared(g.selfCenter,g.targetPoint)<squared;
}
CombatApproach::CombatApproach(CombatTargetId self):self_(self){require(self>=0,"Invalid combat approach owner");}
bool CombatApproach::begin(const CombatAttackApproachRequest& request,const CombatTechniqueAction& action,
    float statOffset,CombatApproachHost& host){
    require(request.target>=0&&request.action>=0&&request.action<=255&&request.mode==-1&&
        (request.flags==3||request.flags==11)&&std::isfinite(request.speed)&&request.speed>=0&&request.speed<=1000,
        "Unsupported combat approach request");
    if(request.target==self_)return false; // Source rejects self before reset/entry.
    require(std::isfinite(statOffset),"Unresolved combat approach Stats+c4 value");
    const uint32_t base=uint32_t(request.action)%10+25,variant=uint32_t(request.action)/10;
    require(action.id==uint8_t(base+50*variant),"Combat approach action/motion identity mismatch");
    const auto decoded=combatApproachSpec(action);
    if(decoded.kind==0){
        const float offset=decoded.envelopeOffset+(decoded.addStatOffset?statOffset:0.f);
        require(std::isfinite(offset),"Combat approach envelope overflow");
        if(!host.configureApproachEnvelope(self_,std::max(offset,0.f),decoded.envelopeAngle))return false;
    }
    const auto oldResult=state_.result;state_={};state_.result=oldResult;
    state_.active=true;state_.request=request;state_.spec=decoded;
    return true;
}
void CombatApproach::stop(){const auto oldResult=state_.result;state_={};state_.result=oldResult;}
void CombatApproach::setSteeringDistance(float distance){
    require(std::isfinite(distance)&&distance>=0,"Invalid combat steering distance");steeringDistance_=distance;
}
void CombatApproach::finish(int32_t result){stop();state_.result=result;}
void CombatApproach::update(CombatApproachHost& host){
    if(!state_.active)return;
    const auto target=state_.request.target;
    if(!host.targetStatsAvailable(target)){finish(1);return;}
    if(host.targetActionBlocked(target)){finish(2);return;}
    const auto geometry=host.approachGeometry(self_,target,state_.spec.kind);
    if(combatApproachInRange(state_.spec,geometry)||host.contactStopsApproach(self_,target)){finish(0);return;}
    // Type501 ctor default is500. It is an avoidance look-ahead, not speed.
    const auto steering=host.steerApproach(self_,state_.request,geometry,steeringDistance_);
    point(steering.direction);require(steering.contactFlags<=3,"Invalid combat approach contact flags");
    require(host.requestTravelDirection(self_,steering.direction),"Native travel motion owner rejected combat approach direction");
    state_.contactFlags=steering.contactFlags;state_.result=-1;
}
CombatTargetMovement::CombatTargetMovement(CombatTargetId self):self_(self){require(self>=0,"Invalid target-movement owner");}
bool CombatTargetMovement::begin(const CombatMovementRequest& request){
    require(request.target>=0&&request.mode>=-1&&request.mode<=4&&request.mode!=0,
        "Invalid native target movement request");
    require(std::isfinite(request.scalar)&&request.scalar>=0&&std::isfinite(request.angleRadians),"Invalid target movement scalar/angle");
    if(request.target==self_)return false;
    stop();state_.request=request;state_.active=true;return true;
}
void CombatTargetMovement::stop(){const auto result=state_.result;state_={};state_.result=result;}
void CombatTargetMovement::finish(int32_t result){stop();state_.result=result;}
void CombatTargetMovement::configure(float arrival,float steering){
    require(std::isfinite(arrival)&&arrival>=0&&std::isfinite(steering)&&steering>=0,"Invalid target movement configuration");
    arrivalDistance_=arrival;steeringDistance_=steering;
}
void CombatTargetMovement::update(CombatApproachHost& host,bool valid,bool blocked,
    CombatTargetPosition self,CombatTargetPosition target){
    if(!state_.active)return;
    if(!valid){finish(1);return;}if(blocked){finish(2);return;}
    point(self);point(target);const float x=target.x-self.x,z=target.z-self.z;
    if(x*x+z*z<arrivalDistance_*arrivalDistance_){finish(0);return;}
    const auto& r=state_.request;
    CombatAttackApproachRequest steeringRequest{-1,r.target,r.mode,r.flags,r.scalar};
    CombatApproachGeometry geometry;geometry.selfCenter=self;geometry.targetPoint=target;
    const auto steering=host.steerApproach(self_,steeringRequest,geometry,steeringDistance_);
    point(steering.direction);require(steering.contactFlags<=3,"Invalid target movement contact flags");
    //3a9314..941c rotates the avoidance output AFTER scaling, about world Y.
    const float sine=std::sin(r.angleRadians),cosine=std::cos(r.angleRadians);
    const CombatTargetPosition direction{cosine*steering.direction.x+sine*steering.direction.z,steering.direction.y,
        -sine*steering.direction.x+cosine*steering.direction.z};
    point(direction);require(host.requestTravelDirection(self_,direction),"Native travel rejected target movement");
    state_.contactFlags=steering.contactFlags;state_.result=-1;
}
}
