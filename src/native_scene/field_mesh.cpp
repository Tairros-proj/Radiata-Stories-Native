#include "field_mesh.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
bool valid(Vec3 v){
    for(float x:v)if(!std::isfinite(x)||std::abs(x)>1e7f)return false;
    return true;
}
double side(Vec3 a,Vec3 b,Vec3 p){
    return (double(b[0])-a[0])*(double(p[2])-a[2])-(double(b[2])-a[2])*(double(p[0])-a[0]);
}
bool sample(Vec3 a,Vec3 b,Vec3 c,Vec3 p,float& y){
    const double s=side(a,b,c);
    const double x=side(b,c,p),z=side(a,b,p),w=side(c,a,p);
    if(std::min({x,z,w}) < -s*1e-6)return false;
    y=float((x*a[1]+w*b[1]+z*c[1])/s);
    return true;
}
}

FieldMesh::FieldMesh(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=16*1024*1024,"Oversized field mesh");
    std::ifstream in(path);std::string magic;uint32_t points,links,faces;
    require(bool(in>>magic>>map_>>points>>links>>faces)&&magic=="RADIATA_FIELD_MESH_V1"&&map_<=65535&&
            points&&points<=65535&&links<=65535&&faces&&faces<=65535,"Invalid field mesh header");
    auto readPoint=[&](Vec3& p){return bool(in>>p[0]>>p[1]>>p[2])&&valid(p);};
    for(uint32_t i=0;i<points;++i){
        FieldEntry entry;uint32_t id;
        require(bool(in>>id)&&id&&id<=65535&&readPoint(entry.position)&&bool(in>>entry.yaw)&&
                std::isfinite(entry.yaw)&&entries_.emplace(id,entry).second,"Invalid field spawn point");
    }
    for(uint32_t i=0;i<links;++i){
        FieldExit link;uint32_t trigger;
        require(bool(in>>trigger>>link.map>>link.point)&&trigger&&trigger<=65535&&link.map&&link.map<=65535&&
                link.point&&link.point<=65535&&exits_.emplace(trigger,link).second,"Invalid field exit");
    }
    // Only exact, reversed 3D edges join floors. In particular a rail
    // of the staircase can project onto a landing many storeys away.
    using Key=std::pair<Vec3,Vec3>;
    std::map<Key,std::pair<uint32_t,unsigned>> uses;
    for(uint32_t i=0;i<faces;++i){
        uint32_t kind;Face f;
        require(bool(in>>kind>>f.contact)&&kind<=1&&f.contact<=65535&&readPoint(f.a)&&readPoint(f.b)&&
                readPoint(f.c)&&std::abs(side(f.a,f.b,f.c))>1e-6,"Invalid field surface");
        if(side(f.a,f.b,f.c)<0)std::swap(f.a,f.b);
        if(kind){events_.push_back(f);continue;}
        const auto index=uint32_t(floors_.size());
        unsigned sideIndex=0;
        for(const auto& edge:{Key{f.a,f.b},Key{f.b,f.c},Key{f.c,f.a}}){
            require(uses.emplace(edge,std::pair{index,sideIndex}).second,"Overlapping field edges");
            if(auto other=uses.find({edge.second,edge.first});other!=uses.end()){
                const auto [face,slot]=other->second;
                floors_[face].across[slot]=index+1;
                f.across[sideIndex]=face+1;
            }
            ++sideIndex;
        }
        floors_.push_back(f);
    }
    std::string extra;
    require(!(in>>extra)&&!floors_.empty(),"Unexpected field mesh contents");
    require(std::any_of(floors_.begin(),floors_.end(),[](const Face& f){
        return std::find(f.across.begin(),f.across.end(),0u)!=f.across.end();
    }),"Empty field walkable perimeter");
}
const FieldMesh::Face* FieldMesh::floorAt(Vec3 p,float& y)const{
    const Face* chosen=nullptr;
    for(const Face& f:floors_){
        float height;
        if(sample(f.a,f.b,f.c,p,height)&&(!chosen||std::abs(height-p[1])<std::abs(y-p[1]))){
            chosen=&f;y=height;
        }
    }
    return chosen;
}
bool FieldMesh::contains(Vec3 p)const{float y;return valid(p)&&floorAt(p,y);}
uint32_t FieldMesh::floorContact(Vec3 p)const{
    float y=0;
    const auto* f=valid(p)?floorAt(p,y):nullptr;
    return f&&std::abs(y-p[1])<.01f?f->contact:0;
}
FieldEntry FieldMesh::marker(uint32_t point)const{
    const auto it=entries_.find(point);
    require(it!=entries_.end(),"Unknown field entry point");
    return it->second;
}
FieldEntry FieldMesh::entry(uint32_t point)const{
    FieldEntry result=marker(point);
    require(floorAt(result.position,result.position[1])!=nullptr,"Field entry is off the walkable mesh");
    return result;
}
std::optional<FieldExit> FieldMesh::exit(uint32_t contact)const{
    auto it=exits_.find(contact);
    if(it==exits_.end())return {};
    return it->second;
}
uint32_t FieldMesh::trigger(Vec3 p)const{return contactAt(p,false);}
uint32_t FieldMesh::interaction(Vec3 p)const{return contactAt(p,true);}
bool FieldMesh::occupies(Vec3 p,uint32_t contact)const{
    return contact&&contactAt(p,false,contact)==contact;
}
uint32_t FieldMesh::contactAt(Vec3 p,bool confirm,uint32_t match)const{
    float y;
    if(!valid(p))return 0;
    auto floor=floorAt(p,y);
    if(!floor)return 0;
    // The floor owns travel between areas. Broad interaction volumes (for
    // example, the Coliseum's ring around the stands) also cover exit strips;
    // they must not shadow a real door on the selected floor.
    if(!match&&exits_.contains(floor->contact))return floor->contact;
    for(const Face& f:events_){
        if(match&&match!=f.contact)continue;
        if(confirm&&(f.contact<256||f.contact>=32768))continue;
        float eventY;
        if(!sample(f.a,f.b,f.c,p,eventY))continue;
        // Interaction faces are offset from the walkable mesh. Resolve
        // their nearest floor instead of using a global height cutoff: two
        // landings can have the same footprint on different storeys.
        if(floorAt({p[0],eventY,p[2]},y)==floor)return f.contact;
    }
    return confirm||match?0:floor->contact;
}
Vec3 FieldMesh::move(Vec3 from,Vec3 delta)const{
    auto floor=valid(from)&&valid(delta)?floorAt(from,from[1]):nullptr;
    require(floor!=nullptr,"Invalid field movement");
    // Sweep along connected triangles, including during a slide. Testing
    // all projected walls and then picking a new floor by XZ can lose a
    // wall at a rounded edge and snap the actor onto the floor below.
    for(unsigned pass=0;pass<4;++pass){
        const double distance=std::hypot(double(delta[0]),double(delta[2]));
        if(distance<1e-6)break;
        Vec3 to={from[0]+delta[0],from[1],from[2]+delta[2]};
        double entered=0;
        for(size_t hops=0;;++hops){
            if(hops>=floors_.size())return from;
            if(sample(floor->a,floor->b,floor->c,to,to[1]))return to;
            const Vec3 v[]={floor->a,floor->b,floor->c,floor->a};
            double first=1;
            unsigned hit=0;
            for(unsigned i=0;i<3;++i){
                const double b=side(v[i],v[i+1],to);
                if(b>=0)continue;
                // A point accepted on an edge can be a fraction of a
                // float outside it. Treat this as contact at entry.
                const double a=side(v[i],v[i+1],from);
                const double t=a<=0?entered:std::max(entered,a/(a-b));
                if(t<first||(t==first&&floor->across[i])){first=t;hit=i;}
            }
            if(auto next=floor->across[hit]){
                entered=first;
                floor=&floors_[next-1];
                continue;
            }
            // Keep the wall clearance on this face, even when a full
            // step crosses a tiny sliver between a seam and a wall.
            const double backoff=std::max(entered,first-0.002/distance);
            Vec3 step={float(from[0]+backoff*delta[0]),from[1],float(from[2]+backoff*delta[2])};
            if(!sample(floor->a,floor->b,floor->c,step,step[1]))return from;
            from=step;
            const double dx=double(v[hit+1][0])-v[hit][0],dz=double(v[hit+1][2])-v[hit][2];
            const double slide=(1-first)*(dx*delta[0]+dz*delta[2])/(dx*dx+dz*dz);
            delta={float(slide*dx),0,float(slide*dz)};
            break;
        }
    }
    return from;
}
}
