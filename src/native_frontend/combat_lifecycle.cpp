#include "combat_lifecycle.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <stdexcept>

namespace radiata::frontend {
namespace {
void require(bool b,const char* why){if(!b)throw std::runtime_error(why);}
bool finite(const scene::Vec3& p){return std::all_of(p.begin(),p.end(),[](float v){return std::isfinite(v)&&std::abs(v)<=1e8f;});}
CombatVisuals& requiredVisuals(PreparedCombatResources& r){require(bool(r.visuals),"Missing native battle visuals");return *r.visuals;}
}
uint32_t initialCampaignPlayer(const AssetProfiles& a){
    std::ifstream in(a.resolve("Config/campaign-start.txt").path);std::string magic,extra;uint32_t actor=0;
    require(bool(in>>magic>>actor)&&magic=="RADIATA_CAMPAIGN_START_V1"&&actor>0&&actor<0x1000000&&!(in>>extra),"Invalid campaign startup identity");
    return actor;
}
CombatActivation activateCombat(const PreparedCombatResources& r,uint32_t player){
    require(r.visuals&&r.boundary&&r.actionPolicy&&r.strikes&&r.visuals->battleCamera()&&r.visuals->contactGeometry(),"Battle resources are not ready for activation");
    require(player>0&&r.fighters.contains(player),"Campaign player is absent from battle roster");
    CombatActivation out;std::set<uint32_t> seen;
    for(const auto& p:r.handoff.participants){
        require(seen.insert(p.actor).second&&r.fighters.contains(p.actor),"Invalid activation roster");
        const auto& f=r.fighters.at(p.actor);const auto& state=r.state.actors.at(p.actor);
        require(f.selectedTechniques&&f.geometry&&f.travel&&f.facingTranslationTolerance&&f.actionProfile&&
            r.visuals->spawnedModel(p.actor)&&r.visuals->hasMotionState(p.actor,"idle")&&r.visuals->hasMotionState(p.actor,"walk"),
            "Incomplete selected fighter resources");
        require(state.hp>0&&state.maxHp>=state.hp,"Cannot activate a defeated battle participant");
        CombatEncounterActivation a;a.actor=p.actor;a.handle=p.actor;
        const bool isPlayer=p.actor==player;
        require(isPlayer||bool(f.behavior),"Nonplayer participant has no native AI");
        a.producer=isPlayer?scene::CombatCommandProducer::Player:scene::CombatCommandProducer::Behavior;
        // Successful native loading corresponds to the original component
        // initialization boundary. The idle request is actually installed by
        // CombatEncounter; these are its policy inputs, not guessed clip IDs.
        a.actions.motion.current=1;a.actions.motion.playbackFlags=6;
        a.context.appearanceState=2;a.statsAvailable=true;a.lifecycle=4;
        a.travel.appearanceState=2;a.travel.facingAllowed=true;
        a.travel.facingTarget=scene::CombatFacingTarget::TurnController;a.travel.playerIdentityMatches=isPlayer;
        a.geometryFlags=scene::combatActivatedGeometry601Flags();
        //281810/281d90 successful RCAD load sets17/18/22; geometry constructor
        //29bad0/2b30a0 supplies mass/drag1 and grounded state0.
        a.resourceFlags=0x460000;a.physics={1,1,0,false};a.runBehavior=!isPlayer;
        if(isPlayer)out.playerHandle=a.handle;
        out.fighters.push_back(a);
    }
    require(seen.size()==r.fighters.size()&&out.playerHandle,"Activation omitted a prepared fighter");
    const auto team=r.fighters.at(player).initialOrderFlags&15;
    for(const auto& p:r.handoff.participants)if(p.actor!=player&&((r.fighters.at(p.actor).initialOrderFlags&15)!=team||team==15)){
        out.initialTarget=p.actor;break;
    }
    require(out.initialTarget,"Battle has no opposing target");return out;
}
CombatArenaCollision::CombatArenaCollision(PreparedCombatResources& r):visuals_(requiredVisuals(r)){
    require(bool(r.boundary),"Missing native ground map");
    for(const auto& group:r.boundary->groups()){
        if(group.flags&0x8007)continue;
        require(group.edges.size()>=3,"Ground cell has no closed boundary");
        std::map<std::pair<float,float>,unsigned> degrees;scene::Vec3 center{};float height=0;
        for(const auto& edge:group.edges)for(const auto& p:edge){++degrees[{p.x,p.z}];center[0]+=p.x;center[2]+=p.z;height+=p.y;}
        require(degrees.size()==group.edges.size()&&std::all_of(degrees.begin(),degrees.end(),[](const auto& v){return v.second==2;}),"Ground cell boundary is not closed");
        const float count=float(group.edges.size()*2);center[0]/=count;center[2]/=count;height/=count;
        Cell cell;cell.height=height;
        for(const auto& edge:group.edges){
            require(std::abs(edge[0].y-height)<.001f&&std::abs(edge[1].y-height)<.001f,"Sloping ground cell needs triangle collision");
            const float dx=edge[1].x-edge[0].x,dz=edge[1].z-edge[0].z,length=std::hypot(dx,dz);
            require(length>.001f,"Degenerate ground edge");Plane plane{-dz/length,dx/length,0};plane.d=plane.x*edge[0].x+plane.z*edge[0].z;
            if(plane.x*center[0]+plane.z*center[2]<plane.d){plane.x=-plane.x;plane.z=-plane.z;plane.d=-plane.d;}
            for(const auto& [p,n]:degrees)require(plane.x*p.first+plane.z*p.second>=plane.d-.001f,"Nonconvex ground cell needs polygon decomposition");
            cell.walls.push_back(plane);
        }
        cells_.push_back(std::move(cell));
    }
    require(!cells_.empty(),"Map contains no supported walkable ground cells");
    const auto frame=visuals_.frame(0);
    for(const auto& p:r.handoff.participants){
        const auto& f=r.fighters.at(p.actor);require(f.geometry.has_value(),"Missing collision body radius");
        const auto node=visuals_.actor(p.actor);const auto& m=frame.hierarchy.at(node);const float radius=f.geometry->targetRadius;
        require(std::isfinite(radius)&&radius>0,"Invalid collision body radius");std::optional<size_t> cell;
        for(size_t c=0;c<cells_.size();++c){const auto& candidate=cells_[c];
            if(std::abs(m[13]-candidate.height)>.01f)continue;
            if(std::all_of(candidate.walls.begin(),candidate.walls.end(),[&](const Plane& wall){return wall.x*m[12]+wall.z*m[14]>=wall.d+radius-.001f;})){
                require(!cell,"Ambiguous overlapping ground cells");cell=c;}
        }
        require(cell.has_value(),"Authored spawn is not supported by ground cell");
        bodies_.emplace(p.actor,Body{node,*cell,radius});
    }
}
scene::Vec3 CombatArenaCollision::project(const Body& body,scene::Vec3 point)const{
    // Alternating projections onto the inset convex half-planes implements a
    // circle-wall slide without tunnelling. Ordinary interior motion is exact.
    // This is a native geometric solver over authored boundaries, not a claim
    // to reproduce the console's collision solver instruction for instruction.
    const auto& walls=cells_.at(body.cell).walls;
    for(unsigned pass=0;pass<128;++pass){bool changed=false;
        for(const auto& wall:walls){const float penetration=wall.d+body.radius-(wall.x*point[0]+wall.z*point[2]);
            if(penetration>0){point[0]+=wall.x*penetration;point[2]+=wall.z*penetration;changed|=penetration>.0001f;}}
        if(!changed)break;
    }
    require(std::all_of(walls.begin(),walls.end(),[&](const Plane& wall){return wall.x*point[0]+wall.z*point[2]>=wall.d+body.radius-.002f;}),"Ground collision did not converge");
    return point;
}
std::optional<float> CombatArenaCollision::floorHeight(const scene::Vec3& point)const{
    if(!finite(point))return {};
    std::optional<float> height;
    for(const auto& cell:cells_){
        if(!std::all_of(cell.walls.begin(),cell.walls.end(),[&](const auto& wall){return wall.x*point[0]+wall.z*point[2]>=wall.d-.001f;}))continue;
        if(height&&std::abs(*height-cell.height)>.001f)return {}; // Requires layered-floor selection.
        height=cell.height;
    }
    return height;
}
std::optional<scene::Vec3> CombatArenaCollision::resolve(const scene::Frame& frame,uint32_t actor,const scene::Vec3& delta)const{
    const auto found=bodies_.find(actor);if(found==bodies_.end()||!finite(delta)||delta[1]!=0)return {};
    const auto& m=frame.hierarchy.at(found->second.node);
    const scene::Vec3 from{m[12],m[13],m[14]};if(!finite(from))return {};
    auto point=project(found->second,from);scene::Vec3 remaining=delta;
    // Sweep the actual actor footprint against the other authored footprints.
    // A large knockback cannot pass through an opponent between two samples.
    // Contact removes only the inward component; tangent motion is retained.
    for(unsigned pass=0;pass<16;++pass){
        const auto destination=project(found->second,{point[0]+remaining[0],point[1],point[2]+remaining[2]});
        const float dx=destination[0]-point[0],dz=destination[2]-point[2],length2=dx*dx+dz*dz;
        if(length2<1e-10f)break;
        float earliest=1;std::optional<scene::Vec3> normal;
        for(const auto& [otherId,other]:bodies_){
            if(otherId==actor||other.cell!=found->second.cell)continue;
            const auto& otherMatrix=frame.hierarchy.at(other.node);
            const float ox=point[0]-otherMatrix[12],oz=point[2]-otherMatrix[14];
            const float radius=found->second.radius+other.radius;
            const float b=ox*dx+oz*dz,c=ox*ox+oz*oz-radius*radius;
            if(b>=0)continue; // Outside/touching and moving away cannot collide.
            const float discriminant=b*b-length2*c;if(discriminant<0)continue;
            const float time=std::max(0.f,(-b-std::sqrt(discriminant))/length2);
            if(time>earliest||time>1)continue;
            const float nx=ox+time*dx,nz=oz+time*dz,nlen=std::hypot(nx,nz);
            require(nlen>1e-6f,"Unresolved coincident swept collision");
            earliest=time;normal=scene::Vec3{nx/nlen,0,nz/nlen};
        }
        if(!normal){point=destination;break;}
        point=project(found->second,{point[0]+earliest*dx,point[1],point[2]+earliest*dz});
        remaining={(1-earliest)*dx,0,(1-earliest)*dz};
        const float inward=remaining[0]*(*normal)[0]+remaining[2]*(*normal)[2];
        if(inward<0){remaining[0]-=(*normal)[0]*inward;remaining[2]-=(*normal)[2]*inward;}
    }
    return scene::Vec3{point[0]-from[0],0,point[2]-from[2]};
}
bool CombatArenaCollision::clear(const scene::Frame& frame,uint32_t actor,const scene::Vec3& delta)const{
    const auto accepted=resolve(frame,actor,delta);return accepted&&std::hypot((*accepted)[0]-delta[0],(*accepted)[2]-delta[2])<.002f;
}
void CombatArenaCollision::constrain(double tick)const{
    const auto frame=visuals_.frame(tick);
    std::map<uint32_t,scene::Vec3> positions;
    for(const auto& [id,body]:bodies_){const auto& m=frame.hierarchy.at(body.node);
        positions.emplace(id,project(body,{m[12],m[13],m[14]}));}
    // Root-motion updates may bring both actors into contact in the same tick.
    // Resolve their shared penetration symmetrically (native bodies have the
    // source-initialized unit mass), then project them back onto walkable cells.
    // Deterministic actor ordering also resolves coincident spawn/pose centers.
    for(unsigned pass=0;pass<128;++pass){bool changed=false;
        for(auto first=bodies_.begin();first!=bodies_.end();++first){
            auto second=first;++second;
            for(;second!=bodies_.end();++second){
                if(first->second.cell!=second->second.cell)continue;
                auto& a=positions.at(first->first);auto& b=positions.at(second->first);
                float dx=b[0]-a[0],dz=b[2]-a[2],distance=std::hypot(dx,dz);
                const float penetration=first->second.radius+second->second.radius-distance;
                if(penetration<=.0001f)continue;
                if(distance<1e-6f){dx=1;dz=0;distance=1;}
                const float correction=penetration*.5f/distance;
                a=project(first->second,{a[0]-dx*correction,a[1],a[2]-dz*correction});
                b=project(second->second,{b[0]+dx*correction,b[1],b[2]+dz*correction});changed=true;
            }
        }
        if(!changed)break;
    }
    for(const auto& [id,body]:bodies_){const auto& m=frame.hierarchy.at(body.node);const scene::Vec3 from{m[12],m[13],m[14]};
        const auto& to=positions.at(id);
        if(std::hypot(to[0]-from[0],to[2]-from[2])>.0001f){
            visuals_.animation().position(tick,body.node,to);++contacts_;
        }
    }
}
}
