#include "map_occlusion.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <set>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool value,const char* why){if(!value)throw std::runtime_error(why);}
bool finite(float value){return std::isfinite(value)&&std::abs(value)<=1e8f;}
void vector(Vec3 value){require(std::all_of(value.begin(),value.end(),finite),"Invalid map occlusion vector");}
Vec3 cross(Vec3 a,Vec3 b){return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};}
Vec3 normal(Vec3 v){const float length=std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);
    require(std::isfinite(length)&&length>1e-10f,"Degenerate source camera direction");for(auto& value:v)value/=length;return v;}
void rigid(const Matrix& matrix){
    require(std::all_of(matrix.begin(),matrix.end(),finite),"Invalid map occlusion matrix");
    require(std::abs(matrix[3])+std::abs(matrix[7])+std::abs(matrix[11])+std::abs(matrix[15]-1)<1e-5f,"Non-affine map occlusion matrix");
    // Source supports scaled transforms through additional VU scale terms.
    // This certified policy deliberately refuses those rather than treating
    // a world sphere as an unscaled local sphere.
    for(size_t a=0;a<3;++a)for(size_t b=0;b<3;++b){float dot=0;
        for(size_t c=0;c<3;++c)dot+=matrix[4*a+c]*matrix[4*b+c];
        require(std::abs(dot-(a==b?1.f:0.f))<.001f,"Scaled/sheared map occlusion transform is unsupported");}
}
Vec3 point(Vec3 value,const Matrix& matrix){Vec3 result{};
    for(size_t i=0;i<3;++i)result[i]=value[0]*matrix[i]+value[1]*matrix[4+i]+value[2]*matrix[8+i]+matrix[12+i];
    vector(result);return result;
}
void box(const MapOcclusionBox& b){vector(b.center);vector(b.halfExtent);vector(b.broadCenter);
    require(std::all_of(b.halfExtent.begin(),b.halfExtent.end(),[](float v){return v>=0;})&&finite(b.broadRadius)&&b.broadRadius>=0,
            "Invalid map occlusion box dimensions");}
}
Matrix sourceCameraWorld(Vec3 eye,Vec3 target){
    vector(eye);vector(target);Vec3 direction{};for(size_t i=0;i<3;++i)direction[i]=target[i]-eye[i];vector(direction);
    const auto forward=normal(direction);Vec3 reference{0,-1,0};
    // 1e89dc literal3f7fbe77 and1e89fc..8a04: avoid a zero cross
    // product at vertical without inventing a fitted camera orientation.
    if(std::abs(forward[1])>std::bit_cast<float>(uint32_t{0x3f7fbe77}))reference={0,0,forward[1]};
    const auto right=normal(cross(direction,reference));const auto down=cross(forward,right);
    Matrix result{right[0],right[1],right[2],0,down[0],down[1],down[2],0,
        forward[0],forward[1],forward[2],0,eye[0],eye[1],eye[2],1};rigid(result);return result;
}
MapOcclusion::MapOcclusion(const Scene& scene,MapOcclusionSettings settings,std::vector<MapOcclusionBox> boxes,bool layered):settings_(settings),opacities_(scene.nodes.size(),1){
    require(finite(settings.durationTicks)&&settings.durationTicks>=0&&settings.durationTicks<=65535&&finite(settings.radius)&&settings.radius>=0,
            "Invalid map occlusion settings");vector(settings.cameraOffset);
    require(!boxes.empty()&&boxes.size()<=4096,"Invalid map occlusion owner count");
    std::set<size_t> identities,claimedMeshes;
    for(const auto& binding:boxes){box(binding);require(binding.owner<scene.nodes.size(),"Invalid map occlusion owner");
        if(!identities.insert(binding.owner).second){
            require(layered&&owners_.back().boxes.front().owner==binding.owner,"Invalid chained map occlusion owner");
            owners_.back().boxes.push_back(binding);continue;
        }
        Owner owner;owner.boxes.push_back(binding);
        for(size_t i=0;i<scene.nodes.size();++i){if(scene.nodes[i].mesh<0)continue;
            size_t depth=0;int64_t node=static_cast<int64_t>(i);bool descendant=false;
            while(node>=0){require(static_cast<size_t>(node)<scene.nodes.size()&&++depth<=scene.nodes.size(),"Invalid/cyclic map occlusion hierarchy");
                if(static_cast<size_t>(node)==binding.owner)descendant=true;node=scene.nodes[node].parent;}
            if(descendant){require(layered||claimedMeshes.insert(i).second,"Overlapping map occlusion owners");owner.meshes.push_back(i);}}
        // The battle RTA includes valid empty FSS dummies. Keep their
        // identities for validation; there is no drawable opacity to set.
        require(layered||!owner.meshes.empty(),"Map occlusion owner has no drawable descendants");
        owners_.push_back(std::move(owner));}
    require(std::any_of(owners_.begin(),owners_.end(),[](const auto& o){return !o.meshes.empty();}),
            "Map visibility has no drawable owners");
}
MapOcclusion::MapOcclusion(const Scene& scene,const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=8*1024*1024,"Map occlusion config exceeds file budget");
    std::ifstream in(path);std::string signature;MapOcclusionSettings settings;uint32_t count=0;
    require(bool(in>>signature>>settings.durationTicks>>settings.radius>>settings.cameraOffset[0]>>settings.cameraOffset[1]>>settings.cameraOffset[2]>>count)&&
            (signature=="RADIATA_MAP_OCCLUSION_V1"||signature=="RADIATA_MAP_OCCLUSION_V2")&&count>0&&count<=4096,"Invalid map occlusion header");
    const bool layered=signature=="RADIATA_MAP_OCCLUSION_V2";
    std::vector<MapOcclusionBox> boxes;boxes.reserve(count);
    for(uint32_t i=0;i<count;++i){MapOcclusionBox b;std::string owner;
        require(bool(in>>std::quoted(owner)>>b.center[0]>>b.center[1]>>b.center[2]>>b.halfExtent[0]>>b.halfExtent[1]>>b.halfExtent[2]>>
            b.broadCenter[0]>>b.broadCenter[1]>>b.broadCenter[2]>>b.broadRadius),"Truncated map occlusion owner");
        require(!owner.empty()&&owner.size()<=1024,"Invalid map occlusion owner name");
        if(layered)owner+='@';
        size_t matches=0;for(size_t n=0;n<scene.nodes.size();++n)
            if(layered?scene.nodes[n].name.starts_with(owner):scene.nodes[n].name==owner){b.owner=n;++matches;}
        require(matches==1,"Unbound/ambiguous map occlusion owner");boxes.push_back(b);}
    std::string extra;require(!(in>>extra),"Trailing map occlusion config data");
    *this=MapOcclusion(scene,settings,std::move(boxes),layered);
}
bool MapOcclusion::intersects(const MapOcclusionBox& b,const Matrix& matrix,Vec3 sphere,float radius){
    box(b);rigid(matrix);vector(sphere);require(finite(radius)&&radius>=0,"Invalid map occlusion sphere radius");
    Vec3 local{},delta{};for(size_t i=0;i<3;++i)delta[i]=sphere[i]-matrix[12+i];
    for(size_t i=0;i<3;++i)for(size_t j=0;j<3;++j)local[i]+=delta[j]*matrix[4*i+j];vector(local);
    // 1b6990 owner-sphere rejection precedes the exact box check. Retaining
    // authored broad bounds also preserves its source rounding boundary.
    float distance=0;for(size_t i=0;i<3;++i){const float d=local[i]-b.broadCenter[i];distance+=d*d;}
    const float combined=radius+b.broadRadius;if(distance>combined*combined)return false;
    distance=0;for(size_t i=0;i<3;++i){const float lo=b.center[i]-b.halfExtent[i],hi=b.center[i]+b.halfExtent[i];
        const float d=local[i]<lo?local[i]-lo:local[i]>hi?local[i]-hi:0;distance+=d*d;}
    return distance<=radius*radius; // 1b6f7c: inclusive contact.
}
void MapOcclusion::step(const Frame& frame,const Matrix& cameraWorld,bool enabled){
    require(frame.nodes.size()==opacities_.size()&&frame.hierarchy.size()==opacities_.size(),"Map occlusion frame shape mismatch");
    rigid(cameraWorld);const auto sphere=point(settings_.cameraOffset,cameraWorld);
    // Validate the entire update before changing a single owner or clock.
    std::vector<bool> hits;hits.reserve(owners_.size());
    for(const auto& owner:owners_){
        // Map-box source1b6a68 transposes +d0 into+150;1ce6b0
        // inverts that into+190. Geometry translation is not part of this
        // box frame. +90 is nevertheless used for scale terms, which must
        // also be rigid for the currently certified unit-scale policy.
        const auto node=owner.boxes.front().owner;
        rigid(frame.nodes[node].world);
        hits.push_back(std::any_of(owner.boxes.begin(),owner.boxes.end(),[&](const auto& b){
            return intersects(b,frame.hierarchy[node],sphere,settings_.radius);}));
    }
    for(const auto& owner:owners_)for(auto node:owner.meshes)opacities_[node]=1;
    for(size_t i=0;i<owners_.size();++i){auto& owner=owners_[i];
        if(!owner.active){const float target=enabled&&hits[i]?0.f:1.f;
            if(target!=owner.opacity){owner.start=owner.opacity;owner.target=target;owner.clock=0;
                if(settings_.durationTicks==0)owner.opacity=target;else owner.active=true;}}
        if(owner.active){
            owner.opacity=owner.start+std::min(owner.clock/settings_.durationTicks,1.f)*(owner.target-owner.start);
            // Source background update2712b0 queues before2707e0 samples;
            // 270bd0 samples before271190 increments. The source keeps the
            // scalar alive until duration+0.1, including its endpoint sample.
            if(owner.clock<settings_.durationTicks+.1f)owner.clock+=1;else owner.active=false;
        }
        for(auto node:owner.meshes)opacities_[node]=std::min(opacities_[node],owner.opacity);
    }
    ++ticks_;
}
}
