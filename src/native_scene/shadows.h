#pragma once
#include "scene.h"
namespace radiata::scene {
struct ShadowDraw {
    size_t node=0;Matrix projection{};float opacity=0;
    bool outdoorSun=false;
    void applyFieldAmbient(){if(!outdoorSun)opacity*=.29f;}
};
struct ShadowFrame {std::vector<size_t> owners;std::vector<ShadowDraw> draws;};
// Resident, data-driven planar shadows. Receiver triangles are taken from
// native scene geometry; skeletal silhouette vertices never leave the GPU.
class ProjectedShadows {
public:
    ProjectedShadows(const Scene&,const std::filesystem::path&);
    void addCasters(const std::filesystem::path&);
    ShadowFrame evaluate(const Frame&)const;
    // Actors in a separate scene use the field's receivers and lights.
    // Assign each draw's node in the actor scene and apply the field fade there.
    std::vector<ShadowDraw> project(const Frame& field,Vec3 position,float height=170.f)const;
    static Matrix projection(Vec4 plane,Vec4 light);
private:
    struct Caster {size_t node,actor;float offset,height,opacity;uint32_t lights;};
    struct Light {size_t node,target;uint32_t type;float nearDistance,farDistance,cosine,opacity;
        float coneInverse=0;uint32_t falloff=0;bool attenuate=false,bounded=false,legacy=true,outdoorSun=false;};
    struct Triangle {Vec3 a,b,c;};
    struct Receiver {size_t node;std::vector<Triangle> triangles;};
    const Scene& scene_;
    std::vector<Caster> casters_;
    std::vector<Light> lights_;
    std::vector<Receiver> receivers_;
    std::optional<Vec4> ground(const Frame&,Vec3,float)const;
    void append(std::vector<ShadowDraw>&,const Frame&,Vec3,const Caster&,float alphaScale)const;
};
}
