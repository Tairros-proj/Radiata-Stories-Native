#include "combat_support_geometry.h"
#include <cmath>
#include <fstream>
#include <iomanip>
#include <set>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool ok,const char* text){if(!ok)throw std::runtime_error(text);}
void vectorValid(const Vec3& value){for(float v:value)require(std::isfinite(v)&&std::abs(v)<=1e8f,"Invalid support-point position");}
uint32_t number(std::istream& in,uint32_t maximum){uint64_t value=0;in>>std::ws;
    require(in.peek()!='-'&&bool(in>>value)&&value<=maximum,"Invalid support geometry integer");return uint32_t(value);}
std::string text(std::istream& in){std::string value;require(bool(in>>std::quoted(value))&&!value.empty()&&value.size()<=4096&&
    value.find('\0')==std::string::npos,"Invalid support geometry name");return value;}
Vec3 position(std::istream& in){Vec3 v{};require(bool(in>>v[0]>>v[1]>>v[2]),"Truncated support geometry position");vectorValid(v);return v;}
float squared(const Vec3& d){const float x=d[0]*d[0],y=d[1]*d[1],z=d[2]*d[2];return z+(x+y);}
bool descendant(const Scene& scene,size_t node,size_t root){
    for(size_t n=0;n<=scene.nodes.size();++n){if(node==root)return true;
        const auto parent=scene.nodes.at(node).parent;if(parent<0)return false;
        require(size_t(parent)<scene.nodes.size(),"Invalid support bone hierarchy");node=size_t(parent);}
    throw std::runtime_error("Cyclic support bone hierarchy");
}
Vec3 worldCenter(const Vec3& local,const Matrix& matrix){
    for(float v:matrix)require(std::isfinite(v)&&std::abs(v)<=1e8f,"Invalid support bone matrix");
    require(matrix[3]==0&&matrix[7]==0&&matrix[11]==0&&matrix[15]==1,"Support bone matrix must be affine");
    Vec3 result{};
    for(size_t i=0;i<3;++i){const float x=local[0]*matrix[i],y=local[1]*matrix[4+i],z=local[2]*matrix[8+i];
        result[i]=((x+y)+z)+matrix[12+i];}
    vectorValid(result);return result;
}
}
Vec3 combatSphereSupport(const Vec3& query,const Vec3& center,float radius){
    vectorValid(query);vectorValid(center);
    require(std::isfinite(radius)&&radius>=0&&radius<=1e8f,"Invalid support sphere radius");
    Vec3 delta{},result{};for(size_t i=0;i<3;++i)delta[i]=query[i]-center[i];
    const float lengthSquared=squared(delta);
    // Source sqrt/div has no zero-ray branch. EE finite saturation followed
    // by multiplication with an all-zero vector yields the center. Do not
    // invent an arbitrary fallback direction or produce native IEEE NaNs.
    if(lengthSquared==0){require(delta==Vec3{},"Subnormal support direction is unresolved");return center;}
    require(std::isnormal(lengthSquared),"Subnormal support distance is unresolved");
    const float reciprocal=1.0f/std::sqrt(lengthSquared);
    for(size_t i=0;i<3;++i){const float normalized=delta[i]*reciprocal;const float offset=normalized*radius;result[i]=offset+center[i];}
    vectorValid(result);return result;
}
CombatSupportGeometry::CombatSupportGeometry(const Scene& scene,const std::filesystem::path& file):nodes_(scene.nodes.size()){
    require(std::filesystem::file_size(file)<=4*1024*1024,"Support geometry catalog exceeds budget");
    std::ifstream in(file);require(text(in)=="RADIATA_COMBAT_SUPPORT_GEOMETRY_V1","Invalid support geometry catalog");
    const auto count=number(in,1024);require(count>0,"Empty support geometry catalog");size_t total=0;
    for(uint32_t i=0;i<count;++i){const auto id=number(in,0xffffff),model=number(in,255),mask=number(in,255);
        require(id&&model&&mask,"Invalid model-specific support geometry");
        const auto root=scene.find(text(in));const auto n=number(in,16384);require(n&&total+n<=65536,"Support shape budget exceeded");total+=n;
        Actor actor;actor.model=model;actor.coveredMask=uint8_t(mask);std::set<std::pair<uint32_t,uint32_t>> identities;
        for(uint32_t j=0;j<n;++j){const auto kind=number(in,15),flags=number(in,255),owner=number(in,4095),shape=number(in,16383);
            require(kind==1&&(flags&mask)&&identities.emplace(owner,shape).second,"Unsupported/duplicate support shape");
            Sphere sphere;sphere.node=scene.find(text(in));sphere.flags=uint8_t(flags);sphere.owner=owner;sphere.shape=shape;
            require(descendant(scene,sphere.node,root),"Support bone is outside selected actor model");
            sphere.center=position(in);require(bool(in>>sphere.radius)&&std::isfinite(sphere.radius)&&sphere.radius>=0&&sphere.radius<=1e8f,
                "Invalid support sphere radius");actor.spheres.push_back(sphere);}
        require(entries_.emplace(id,std::move(actor)).second,"Duplicate support actor identity");}
    std::string tail;require(!(in>>tail),"Trailing support geometry data");
}
bool CombatSupportGeometry::hasActor(uint32_t actor,uint32_t model)const{
    const auto it=entries_.find(actor);return it!=entries_.end()&&it->second.model==model;
}
void CombatSupportGeometry::configureApproachEnvelope(uint32_t actor,float offset,float angle){
    const auto it=entries_.find(actor);require(it!=entries_.end(),"Missing envelope actor binding");
    require(std::isfinite(offset)&&offset>=0&&offset<=1e8f&&std::isfinite(angle),"Invalid source approach envelope");
    require(offset==0||(it->second.coveredMask&12)==12,"Incomplete source envelope owner4/8 coverage");
    // Validate before changing any runtime state. Source39ff80 always stores
    // angle, but radius<=0 explicitly bypasses its shape mutation loop.
    auto next=it->second.envelope.value_or(CombatSupportEnvelope{});next.angle=angle;
    if(offset>0){
        next.radius=offset;
        for(auto& sphere:it->second.spheres)if(sphere.flags&12)sphere.radius=offset;
    }
    it->second.envelope=next;
    // Source also updates local AABB extents and broad owner/root spheres to
    // radius1000+offset. This exact support query enumerates every eligible
    // shape without broad-phase culling, so no additional bound is required.
}
std::optional<CombatSupportEnvelope> CombatSupportGeometry::approachEnvelope(uint32_t actor)const{
    const auto it=entries_.find(actor);require(it!=entries_.end(),"Missing envelope actor binding");
    return it->second.envelope;
}
std::optional<Vec3> CombatSupportGeometry::firstCenter(const Frame& frame,uint32_t actor,uint8_t flags)const{
    require(frame.nodes.size()==nodes_,"Support pose does not match bound scene");
    for(const auto& sphere:entries_.at(actor).spheres)if(sphere.flags==flags)
        return worldCenter(sphere.center,frame.nodes.at(sphere.node).world);
    return std::nullopt;
}
CombatSupportPoint CombatSupportGeometry::query(const Frame& frame,uint32_t actor,uint8_t mask,const Vec3& point)const{
    vectorValid(point);const auto it=entries_.find(actor);require(it!=entries_.end(),"Missing support actor binding");
    require(mask&&(mask&~it->second.coveredMask)==0,"Unconverted support owner mask");
    require(frame.nodes.size()==nodes_,"Support pose does not match bound scene");
    CombatSupportPoint result;bool found=false;
    for(const auto& sphere:it->second.spheres){if(!(sphere.flags&mask))continue;
        //30f1fc reads bone+90, the geometry-composed matrix. Hierarchy+d0
        // is distinct: it is inherited by children, not used for this query.
        const auto center=worldCenter(sphere.center,frame.nodes.at(sphere.node).world);
        const auto surface=combatSphereSupport(point,center,sphere.radius);Vec3 delta{};
        for(size_t i=0;i<3;++i)delta[i]=point[i]-surface[i];const float distance=squared(delta);
        require(std::isfinite(distance),"Support distance overflow");
        if(!found||distance<result.distanceSquared){result={surface,center,sphere.owner,sphere.shape,distance};found=true;}}
    // The original no-shape fallback leaves its optional out-reference
    // unresolved. A kind0 approach must not silently invent that reference.
    require(found,"No eligible source support sphere");return result;
}
}
