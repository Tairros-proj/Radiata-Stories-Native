#pragma once
#include "scene.h"
#include <algorithm>
#include <cmath>

namespace radiata::scene {
// A masked leaf, tuft or flower can be consistently wound but still be
// visible from both sides. Use the draw's authored side policy for those
// cutouts; retain the camera cutaway for solid room shells. Old packages
// without a side policy continue to use the previous orientation rule.
inline bool cullSurface(const Material& material,SurfaceSides part,bool cutout){
    const auto sides=part==SurfaceSides::Inherit?material.sides:part;
    return material.cullBack&&!(cutout&&sides==SurfaceSides::Both);
}
// Static field shells are viewed through their exterior. The extractor
// preserves both winding conventions, including pre-reflected geometry.
// Classify winding here. cullSurface chooses the final policy per draw.
inline void orientFieldSurfaces(Scene& scene){
    for(auto& mesh:scene.meshes){
        if(!mesh.id.starts_with("Map/")||mesh.material.blend!=Blend::Opaque||
           !mesh.bones.empty()||!mesh.morphs.empty())continue;
        int direction=0;bool mixed=false;
        for(size_t i=0;i+2<mesh.indices.size();i+=3){
            const auto& a=mesh.vertices[mesh.indices[i]];
            const auto& b=mesh.vertices[mesh.indices[i+1]];
            const auto& c=mesh.vertices[mesh.indices[i+2]];
            double product=0,area=0,norm=0;
            for(int j=0;j<3;++j){
                const int u=(j+1)%3,v=(j+2)%3;
                const double cross=(b.position[u]-a.position[u])*(c.position[v]-a.position[v])-
                    (b.position[v]-a.position[v])*(c.position[u]-a.position[u]);
                const double normal=a.normal[j]+b.normal[j]+c.normal[j];
                product+=cross*normal;area+=cross*cross;norm+=normal*normal;
            }
            if(std::abs(product)<=std::max(1e-6,1e-5*std::sqrt(area*norm)))continue;
            const int sign=product>0?1:-1;
            if(direction&&direction!=sign){mixed=true;break;}
            direction=sign;
        }
        if(!mixed&&direction){mesh.material.cullBack=true;mesh.material.reverseWinding=direction<0;}
    }
}
// Opt-in 3D world policy, not used by the ordered 2D intro/menu scene.
// A head may start with an alpha eye overlay and then contain opaque skull
// surfaces. Its first part cannot determine depth writes for every part.
// GpuScene still disables writes on each explicitly blended submesh.
inline void enableOpaqueSubmeshDepth(Scene& scene){
    for(auto& mesh:scene.meshes)if(std::any_of(mesh.submeshes.begin(),mesh.submeshes.end(),
        [](const Submesh& part){return part.blend==Blend::Opaque;}))mesh.material.depthWrite=true;
}
}
