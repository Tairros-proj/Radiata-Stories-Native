#pragma once
#include "scene.h"
#include <map>

namespace radiata::scene {
struct CombatSupportPoint {
    Vec3 point{},reference{};
    uint32_t owner=0,shape=0;
    float distanceSquared=0;
};
struct CombatSupportEnvelope {
    float angle=0;
    // Positive source requests replace eligible sphere radii. A zero request
    // changes only angle, retaining any previous positive radius override.
    std::optional<float> radius;
};
//38b298..38b4c0 sphere branch. Interior queries project to the surface, not
// to the query itself. Coincident queries preserve the source center result.
Vec3 combatSphereSupport(const Vec3& query,const Vec3& center,float radius);

// Native model-specific sphere data. Pose matrices are supplied by the native
// animation system, including the bone's geometry TRS (source bone+0x90),
// never read from source pointers or runtime console state.
class CombatSupportGeometry {
public:
    CombatSupportGeometry(const Scene&,const std::filesystem::path&);
    void add(const Scene& s,const std::filesystem::path& file){
        CombatSupportGeometry part(s,file);
        entries_.merge(part.entries_);
        if(!part.entries_.empty())throw std::runtime_error("Duplicate support actor");
    }
    CombatSupportPoint query(const Frame&,uint32_t actor,uint8_t ownerMask,const Vec3&)const;
    std::optional<Vec3> firstCenter(const Frame&,uint32_t actor,uint8_t ownerFlags)const;
    // Component601 virtual38=39ff80. Requires complete owner4/8 coverage for
    // a positive request; unsupported/missing source shapes fail closed.
    // Angle is retained for the separate collision component, not applied to
    // support projection (38b0e0 never reads that angle).
    void configureApproachEnvelope(uint32_t actor,float offset,float angle);
    std::optional<CombatSupportEnvelope> approachEnvelope(uint32_t actor)const;
    bool hasActor(uint32_t actor,uint32_t model)const;
    size_t size()const{return entries_.size();}
private:
    struct Sphere {size_t node=0;uint32_t owner=0,shape=0;uint8_t flags=0;Vec3 center{};float radius=0;};
    struct Actor {uint32_t model=0;uint8_t coveredMask=0;std::vector<Sphere> spheres;
        std::optional<CombatSupportEnvelope> envelope;};
    std::map<uint32_t,Actor> entries_;
    size_t nodes_=0;
};
}
