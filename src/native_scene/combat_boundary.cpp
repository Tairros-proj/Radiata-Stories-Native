#include "combat_boundary.h"
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>

namespace radiata::scene {
namespace {
void require(bool v,const char* m){if(!v)throw std::runtime_error(m);}
void finite(float v){require(std::isfinite(v),"Nonfinite combat map boundary calculation");}
void point(const CombatTargetPosition& p){finite(p.x);finite(p.y);finite(p.z);}
CombatTargetPosition add(const CombatTargetPosition& a,const CombatTargetPosition& b){
    CombatTargetPosition p{a.x+b.x,a.y+b.y,a.z+b.z};point(p);return p;
}
struct Line {float x,z,c;};
Line line(const CombatTargetPosition& a,const CombatTargetPosition& b){
    Line l{a.z-b.z,b.x-a.x,a.x*b.z-a.z*b.x};finite(l.x);finite(l.z);finite(l.c);return l;
}
float side(const Line& l,const CombatTargetPosition& p){const float v=(l.x*p.x+l.z*p.z)+l.c;finite(v);return v;}
float squared(float x,float z){const float v=x*x+z*z;finite(v);return v;}
}
CombatMapBoundary::CombatMapBoundary(std::vector<CombatBoundaryGroup> groups):groups_(std::move(groups)){validate();}
CombatMapBoundary::CombatMapBoundary(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=16*1024*1024,"Oversized combat map boundary catalog");
    std::ifstream file(path);std::string header;size_t count=0;
    require(bool(file>>header>>count)&&header=="RADIATA_COMBAT_MAP_BOUNDARY_V1"&&count<=255,"Invalid combat map boundary header");
    size_t total=0;
    for(size_t i=0;i<count;++i){CombatBoundaryGroup g;uint32_t flags=0;size_t edges=0;
        require(bool(file>>flags>>g.origin.x>>g.origin.y>>g.origin.z>>edges)&&flags<=65535&&edges<=65535,
            "Invalid combat map boundary group");
        total+=edges;require(total<=262144,"Oversized combat map boundary edge set");g.flags=uint16_t(flags);
        for(size_t e=0;e<edges;++e){std::array<CombatTargetPosition,2> edge;
            require(bool(file>>edge[0].x>>edge[0].y>>edge[0].z>>edge[1].x>>edge[1].y>>edge[1].z),"Truncated combat map boundary edge");
            g.edges.push_back(edge);}
        groups_.push_back(std::move(g));}
    std::string extra;require(!(file>>extra),"Trailing combat map boundary catalog data");validate();
}
void CombatMapBoundary::validate()const{
    require(groups_.size()<=255,"Too many combat map boundary groups");size_t total=0;
    for(const auto& g:groups_){point(g.origin);require(g.edges.size()<=65535,"Too many combat map boundary group edges");
        total+=g.edges.size();require(total<=262144,"Too many combat map boundary edges");
        for(const auto& e:g.edges){point(e[0]);point(e[1]);
            require(e[0].x!=e[1].x||e[0].z!=e[1].z,"Degenerate planar combat boundary edge");
            add(e[0],g.origin);add(e[1],g.origin);}}
}
CombatBoundaryCrossings CombatMapBoundary::crossings(CombatTargetPosition self,CombatTargetPosition target)const{
    point(self);point(target);CombatBoundaryCrossings result;
    if(squared(self.x-target.x,self.z-target.z)<=0)return result;
    const auto pathLine=line(self,target);float best=-std::numeric_limits<float>::max();
    for(size_t i=0;i<groups_.size();++i){const auto& group=groups_[i];if(group.flags&0x8007)continue;
        for(size_t j=0;j<group.edges.size();++j){const auto a=add(group.edges[j][0],group.origin),b=add(group.edges[j][1],group.origin);
            const float pathA=side(pathLine,a),pathB=side(pathLine,b),product=pathA*pathB;finite(product);if(product>0)continue;
            const auto edgeLine=line(a,b);const float selfSide=side(edgeLine,self),targetSide=side(edgeLine,target);
            const float crossing=selfSide*targetSide;finite(crossing);if(crossing>0)continue;
            // Source counts this candidate even if collinear/parallel. It may
            // leave output untouched. Preserve count, never invent a hit point.
            ++result.count;const float denominator=targetSide-selfSide;
            if(squared(denominator,0)<=0)continue;
            const float weight=targetSide/denominator;finite(weight);if(weight<=best)continue;
            const float targetWeight=selfSide/denominator;finite(targetWeight);
            CombatTargetPosition hit{self.x*weight-target.x*targetWeight,self.y*weight-target.y*targetWeight,
                self.z*weight-target.z*targetWeight};point(hit);
            result.nearest=CombatBoundaryHit{hit,{a,b},weight,i,j};best=weight;
        }}
    return result;
}
bool combatMapContactStopsApproach(const CombatMapBoundary& boundary,CombatTargetPosition self,
    CombatTargetPosition target,bool contactFlag,float radius){
    if(!contactFlag)return false;
    point(self);point(target);require(std::isfinite(radius)&&radius>=0,"Unresolved combat contact radius");
    const auto query=boundary.crossings(self,target);if(query.count!=1)return false;
    require(query.nearest.has_value(),"Collinear source combat contact has no defined hit point");
    const auto& hit=*query.nearest;const float dx=hit.position.x-self.x,dz=hit.position.z-self.z;
    const float distanceSquared=squared(dx,dz),limit=radius+10;finite(limit);
    if(distanceSquared>squared(limit,0))return false;
    require(distanceSquared>0,"Source combat contact direction is undefined at zero distance");
    const float distance=std::sqrt(distanceSquared);
    const auto edgeLine=line(hit.edge[0],hit.edge[1]);const float length=std::sqrt(squared(edgeLine.x,edgeLine.z));
    require(length>0,"Source combat contact edge normal is undefined");
    const float facing=-((edgeLine.x/length)*(dx/distance)+(edgeLine.z/length)*(dz/distance));finite(facing);
    return facing>=0.7f;
}
}
