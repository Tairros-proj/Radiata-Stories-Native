#pragma once
#include "scene.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

namespace radiata::scene {
// Static PRGL pairs. Select by apparent radius from the active viewpoint,
// not Jack's position: the same group is seen from other roads and movies.
// The importer admits only the two-level profile with a 0.5 split.
class WorldDetail {
    struct Pair {
        size_t nearNode,farNode;
        Vec3 center;
        float radiusSq;
    };
    std::vector<Pair> pairs_;
public:
    explicit WorldDetail(const Scene& world){
        std::map<int32_t,std::array<size_t,2>> groups;
        for(size_t i=0;i<world.nodes.size();++i){
            const auto& n=world.nodes[i];
            if(n.mesh<0||n.parent<0||!n.name.starts_with("Map/"))continue;
            const auto leaf=std::string_view(n.name).substr(n.name.rfind('/')+1);
            if(leaf.starts_with("LOD01@")||leaf.starts_with("LOD02@"))
                groups[n.parent][leaf[4]-'1']=i;
        }
        for(const auto& [owner,levels]:groups){
            auto [front,back]=levels;
            if(!front||!back)continue; // Old packages may only have one mesh.
            const auto& vertices=world.meshes.at(world.nodes[front].mesh).vertices;
            if(vertices.empty())throw std::runtime_error("Empty field detail shape");
            auto lo=vertices[0].position,hi=lo;
            for(auto& v:vertices)for(int i=0;i<3;++i){
                lo[i]=std::min(lo[i],v.position[i]);hi[i]=std::max(hi[i],v.position[i]);
            }
            Vec3 center{};
            float radiusSq=0;
            for(int i=0;i<3;++i){
                center[i]=(lo[i]+hi[i])*.5f;
                radiusSq+=(hi[i]-center[i])*(hi[i]-center[i]);
            }
            pairs_.push_back({front,back,center,radiusSq});
        }
    }
    void select(Frame& f,size_t camera)const{
        if(pairs_.empty())return;
        const auto& eye=f.nodes.at(camera).world;
        for(const auto& pair:pairs_){
            auto& front=f.nodes.at(pair.nearNode);
            auto& back=f.nodes.at(pair.farNode);
            if(!front.visible||!back.visible)continue;
            const auto& m=front.world;
            float d2=0,scaleSq=0;
            for(int i=0;i<3;++i){
                float delta=m[12+i]-eye[12+i],axisSq=0;
                for(int k=0;k<3;++k){
                    delta+=m[k*4+i]*pair.center[k];
                    axisSq+=m[4*i+k]*m[4*i+k];
                }
                d2+=delta*delta;scaleSq=std::max(scaleSq,axisSq);
            }
            if(d2*.25f<=pair.radiusSq*scaleSq)back.visible=false;
            else front.visible=false;
        }
    }
};
}
