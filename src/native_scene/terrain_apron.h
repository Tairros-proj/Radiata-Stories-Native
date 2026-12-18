#pragma once
#include "scene.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <string_view>

namespace radiata::scene {
// Recover a representative ground, wall or cliff swatch and its world
// scale from projected area on an eight-cell UV grid. Choose by mesh
// role, not by texture ID, time of day or map number.
struct TerrainApron {
    size_t root,node,group;
    float u,v,units,height;
    bool wall;
};
inline std::vector<TerrainApron> terrainAprons(const Scene& scene){
    struct Bin {
        size_t node=0,group=0;
        double area=0,uvArea=0,height=0;
    };
    using Atlas=std::map<std::pair<std::string,int>,Bin>;
    std::map<int,Atlas> fields,walls;
    for(size_t i=0;i<scene.nodes.size();++i){
        const auto& n=scene.nodes[i];
        if(n.parent<0||n.mesh<0||!n.name.starts_with("Map/"))continue;
        const auto name=std::string_view(n.name).substr(n.name.rfind('/')+1);
        const bool ground=name.starts_with("ground")||name.starts_with("michi");
        if(!ground&&!name.starts_with("iwa")&&!name.starts_with("kabe")&&!name.starts_with("wall")&&
           !name.starts_with("corridor")&&!name.starts_with("cover"))continue;
        const auto& m=scene.meshes.at(n.mesh);
        if(!m.bones.empty()||!m.morphs.empty()||m.material.blend!=Blend::Opaque)continue;
        int root=n.parent;
        while(scene.nodes.at(root).parent>=0)root=scene.nodes[root].parent;
        auto& bins=ground?fields[root]:walls[root];
        size_t group=0;
        for(size_t k=0;k+2<m.indices.size();k+=3){
            while(group+1<m.submeshes.size()&&k>=m.submeshes[group+1].firstIndex)++group;
            const auto& tex=m.submeshes.empty()?m.texture:m.submeshes[group].texture;
            const auto& a=m.vertices.at(m.indices[k]);
            const auto& b=m.vertices.at(m.indices[k+1]);
            const auto& c=m.vertices.at(m.indices[k+2]);
            const auto cross=[](auto& p,auto& q,auto& r,size_t j){
                return std::abs((q[0]-p[0])*(r[j]-p[j])-(r[0]-p[0])*(q[j]-p[j]));
            };
            auto area=cross(a.position,b.position,c.position,2);
            if(!ground){
                const auto& p=a.position;const auto& q=b.position;const auto& r=c.position;
                area=std::max(cross(p,q,r,1),std::abs((q[2]-p[2])*(r[1]-p[1])-(r[2]-p[2])*(q[1]-p[1])));
            }
            const auto uv=cross(a.uv,b.uv,c.uv,1);
            if(tex.empty()||area<1||uv<1e-7f)continue;
            auto cell=[&](int j){return int(std::clamp((a.uv[j]+b.uv[j]+c.uv[j])*8.f/3.f,0.f,7.f));};
            auto& bin=bins[{tex,cell(0)+8*cell(1)}];
            bin.node=i;bin.group=group;bin.area+=area;bin.uvArea+=uv;
            bin.height+=area*(n.position[1]+(a.position[1]+b.position[1]+c.position[1])/3);
        }
    }
    std::vector<TerrainApron> result;
    auto append=[&](const auto& maps,bool wall){
        for(const auto& [root,bins]:maps)if(!bins.empty()){
            const auto& [key,bin]=*std::max_element(bins.begin(),bins.end(),
                [](const auto& a,const auto& b){return a.second.area<b.second.area;});
            const auto size=float(std::sqrt(bin.area/bin.uvArea)/8);
            if(!wall&&(size<32||size>1024))continue;
            result.push_back({size_t(root),bin.node,bin.group,
                (key.second%8+.5f)/8,(key.second/8+.5f)/8,size,float(bin.height/bin.area)+size,wall});
        }
    };
    append(fields,false);
    append(walls,true);
    return result;
}
}
