#include "combat_steering.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace radiata::scene {
namespace {
void require(bool ok,const char* why){if(!ok)throw std::invalid_argument(why);}
float finite(float f){require(std::isfinite(f),"Nonfinite combat steering arithmetic");return f;}
void point(CombatTargetPosition p){finite(p.x);finite(p.y);finite(p.z);}
struct V3 {float x=0,y=0,z=0;}; // Source planar homogeneous vectors [worldX,worldZ,W].
struct P4 {float x=0,y=0,z=0,w=1;};
V3 add(V3 a,V3 b){return {finite(a.x+b.x),finite(a.y+b.y),finite(a.z+b.z)};}
V3 sub(V3 a,V3 b){return {finite(a.x-b.x),finite(a.y-b.y),finite(a.z-b.z)};}
V3 mul(V3 a,float f){return {finite(a.x*f),finite(a.y*f),finite(a.z*f)};}
float dot(V3 a,V3 b){return finite(finite(a.x*b.x+a.y*b.y)+a.z*b.z);}
float length(V3 a){return std::sqrt(dot(a,a));}
V3 normal(V3 a){
    const float n=length(a);
    if(n==0){require(a.x==0&&a.y==0&&a.z==0,"Underflowed source steering normalization");return {};}
    return mul(a,finite(1.f/n));
}
V3 cross(V3 a,V3 b){return {finite(a.y*b.z-a.z*b.y),finite(a.z*b.x-a.x*b.z),finite(a.x*b.y-a.y*b.x)};}
V3 line(V3 a,V3 b){
    auto v=cross(a,b);const float n=std::sqrt(finite(v.x*v.x+v.y*v.y));
    if(n==0){require(v.x==0&&v.y==0&&v.z==0,"Underflowed source steering path line");return {};}
    return mul(v,finite(1.f/n));
}
V3 planar(P4 p){return {p.x,p.z,1};}
V3 planar(CombatTargetPosition p){return {p.x,p.z,1};}
CombatTargetPosition xyz(P4 p){return {p.x,p.y,p.z};}
P4 placed(V3 p,float y,float w){return {p.x,y,p.y,w};}
float mapInfluence(float near,float distance){return std::clamp(finite(2.f+finite(-2.f*finite(near/distance))),0.f,1.f);}
float actorInfluence(float near,float distance){return std::clamp(finite(2.f+finite(finite(-2.f/distance)*near)),0.f,1.f);}
bool anyCrossing(const CombatMapBoundary& map,P4 self,P4 to){return map.crossings(xyz(self),xyz(to)).count!=0;}

struct Stage {P4 point;bool contact=false;};
Stage mapAvoidance(const CombatSteeringRequest& request,const CombatMapBoundary& map,P4 self,P4 target){
    if(!(request.flags&2))return {target,false};
    const auto crossing=map.crossings(xyz(self),xyz(target));
    // 3ab6e0: one crossing is deliberately NOT this avoidance branch.
    if(crossing.count<2)return {target,false};
    require(crossing.nearest.has_value(),"Source steering map crossing has no defined nearest point");
    const auto& hit=*crossing.nearest;
    const V3 s=planar(self),t=planar(target),a=planar(hit.edge[0]),b=planar(hit.edge[1]);
    const auto forward=normal({request.selfForward.x,request.selfForward.z,0});
    const auto displacement=sub(t,s);const float targetDistance=length(displacement);
    const auto edge=sub(b,a);auto n=cross(a,b);n.z=0;n=normal(n);
    // 3ab96c..ba64 projects CURRENT facing onto the edge, then normalizes.
    // This chooses the signed edge direction; it is not shortest-path A*.
    const auto tangent=normal(mul(edge,dot(edge,forward)));
    const auto h=planar(hit.position);
    const auto detour=add(add(mul(tangent,targetDistance),mul(n,0.5f*request.steeringDistance)),h);
    const float blend=mapInfluence(length(sub(h,s)),request.steeringDistance);
    const auto mixed=add(mul(t,1.f-blend),mul(detour,blend));
    const auto direction=normal(sub(mixed,s));
    const auto endpoint=add(mul(direction,targetDistance),s);
    if(blend>=0.9f){
        // Source probes exactly100 units along the resulting direction; a
        // blocked detour returns the original target WITH contact=true.
        const auto probe=placed(add(mul(normal(sub(endpoint,s)),100),s),target.y,1);
        if(anyCrossing(map,self,probe))return {target,true};
    }
    // 3abe64 stores source constant0 atW, unlike actor avoidance's W=1.
    return {placed(endpoint,target.y,0),true};
}

struct Candidate {const CombatTargetFighter* fighter;V3 point;};
std::vector<Candidate> candidates(const CombatSteeringRequest& request,
    std::span<const CombatTargetFighter> roster,P4 self,float search){
    const auto me=std::find_if(roster.begin(),roster.end(),[&](const auto& f){return f.id==request.self;});
    require(me!=roster.end(),"Source steering self is not registered");
    const uint8_t team=uint8_t(me->orderFlags&15);
    const float limit=finite(search*search);std::vector<Candidate> result;
    for(const auto& f:roster){
        if(f.id==request.self||f.id==request.ignoredTarget||f.actor>=2000||f.actionF8)continue;
        if((request.flags&8)&&team!=15&&(f.orderFlags&15)==team)continue;
        // 3b7170 called witha1=0: strict planar center distance, no radius.
        const auto p=f.position.value_or(CombatTargetPosition{});const float x=p.x-self.x,z=p.z-self.z;
        if(finite(x*x+z*z)<limit)result.push_back({&f,planar(p)});
    }
    return result;
}
bool corridorHit(const std::vector<Candidate>& pool,V3 ahead,V3 side,float radius,V3 self){
    // 3ab448 narrows the already filtered list to strict100-unit proximity;
    // 3aa930 uses source geometry+104 and its two supplied line equations.
    for(const auto& c:pool){
        const auto d=sub(c.point,self);if(dot(d,d)>=10000.f||!c.fighter->geometryRadius)continue;
        if(dot(ahead,c.point)<0)continue;
        const float gap=dot(side,c.point),sum=finite(*c.fighter->geometryRadius+radius);
        if(finite(gap*gap)<=finite(sum*sum))return true;
    }
    return false;
}
Stage actorAvoidance(const CombatSteeringRequest& request,std::span<const CombatTargetFighter> roster,
    const CombatMapBoundary& map,P4 self,P4 target){
    if(!(request.flags&1))return {target,false};
    const auto s=planar(self),t=planar(target),displacement=sub(t,s);
    const float distance=length(displacement);
    // At exact zero the source reciprocal saturates. Its zero vector remains
    // zero. The final travel request also stays zero; do not fabricate a yaw.
    if(distance==0)return {target,false};
    const auto direction=normal(displacement),side=line(s,t);
    auto ahead=direction;ahead.z=-dot(direction,s);
    const auto pool=candidates(request,roster,self,std::min(distance,request.steeringDistance));
    V3 sum{};size_t blocked=0;float nearest=std::numeric_limits<float>::max();
    for(const auto& c:pool){
        if(!c.fighter->geometryRadius)continue; //282f30 null is explicitly skipped.
        const auto offset=sub(c.point,s),unit=normal(offset);
        // ALL geometry-bearing candidates contribute before corridor gating,
        // even those behind or outside the path corridor (3aaef0..3aaf1c).
        sum=add(sum,unit);
        if(dot(ahead,c.point)<0)continue;
        const float clearance=finite(*c.fighter->geometryRadius+request.geometryRadius);
        const float lateral=dot(side,c.point);
        if(finite(lateral*lateral)>finite(clearance*clearance))continue;
        ++blocked;nearest=std::min(nearest,dot(offset,unit));
    }
    if(!blocked)return {target,false};
    // 3aaff4..3ab0e0 explicitly replaces the planar line's third component
    // with1 BEFORE projection and three-component normalization. Keep it:
    // removing it as an 'obvious' planar optimization changes steering.
    const V3 perpendicular{side.x,side.y,1};
    const auto repulsion=mul(normal(mul(perpendicular,-dot(perpendicular,sum))),distance);
    const float blend=actorInfluence(nearest,request.steeringDistance);
    const auto mixed=add(mul(displacement,1.f-blend),mul(repulsion,blend));
    const auto steered=normal(mixed);
    const auto endpoint=add(mul(steered,distance),s);
    const auto probePoint=add(mul(steered,100),s);
    if(anyCrossing(map,self,placed(probePoint,target.y,1)))return {target,true};
    if(blend>=0.9f&&blocked>=2){
        auto newAhead=steered;newAhead.z=-dot(steered,s);
        const auto newSide=line(s,probePoint);
        if(corridorHit(pool,newAhead,newSide,request.geometryRadius,s)){
            // Crowded candidate remains obstructed: use CURRENT facing, not
            // another invented side step. Source3ab474..588 returns W=1.
            const auto facing=normal({request.selfForward.x,request.selfForward.z,0});
            return {placed(add(mul(facing,distance),s),target.y,1),true};
        }
    }
    return {placed(endpoint,target.y,1),true};
}
}

CombatApproachSteering combatSteerApproach(const CombatSteeringRequest& request,
    std::span<const CombatTargetFighter> roster,const CombatMapBoundary& map){
    require(request.self>=0&&request.ignoredTarget>=-1,"Invalid combat steering identity");
    point(request.selfPosition);point(request.selfForward);point(request.targetPoint);
    finite(request.targetPointW);finite(request.geometryRadius);finite(request.steeringDistance);finite(request.speed);
    require(request.geometryRadius>=0&&request.steeringDistance>0&&request.speed>=0&&request.speed<=1000,
        "Unsupported combat steering radius/distance/speed");
    require(roster.size()<=196,"Combat steering roster exceeds source capacity");
    std::unordered_set<CombatTargetId> ids;
    for(const auto& f:roster){require(f.id>=0&&ids.insert(f.id).second,"Duplicate/invalid steering actor");
        if(f.position)point(*f.position);
        if(f.geometryRadius)require(std::isfinite(*f.geometryRadius)&&*f.geometryRadius>=0,"Invalid steering actor geometry");}
    require(ids.contains(request.self)&&(request.ignoredTarget==-1||ids.contains(request.ignoredTarget)),
        "Unregistered combat steering actor/ignored target");
    P4 self{request.selfPosition.x,request.selfPosition.y,request.selfPosition.z,1};
    P4 target{request.targetPoint.x,request.targetPoint.y,request.targetPoint.z,request.targetPointW};
    const auto mapped=mapAvoidance(request,map,self,target);
    const auto actors=actorAvoidance(request,roster,map,self,mapped.point);
    const float x=finite(actors.point.x-self.x),y=finite(actors.point.y-self.y),
        z=finite(actors.point.z-self.z),w=finite(actors.point.w-self.w);
    const float squared=finite(finite(finite(x*x+y*y)+z*z)+w*w);
    CombatApproachSteering result;result.contactFlags=uint8_t((mapped.contact?2:0)|(actors.contact?1:0));
    if(squared==0){require(x==0&&y==0&&z==0&&w==0,"Underflowed final steering normalization");return result;}
    const float inverse=finite(1.f/std::sqrt(squared));
    result.direction={finite(finite(x*inverse)*request.speed),finite(finite(y*inverse)*request.speed),
        finite(finite(z*inverse)*request.speed)};
    return result;
}
}
