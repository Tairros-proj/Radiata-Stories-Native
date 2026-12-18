#pragma once
#include "scene.h"

namespace radiata::scene {
struct MapOcclusionBox {
    size_t owner=0;
    Vec3 center{},halfExtent{},broadCenter{};
    float broadRadius=0;
};
struct MapOcclusionSettings {float durationTicks=0,radius=0;Vec3 cameraOffset{};};
// Source1e8980 zero-roll look-at basis: local +Y down,+Z forward. Unlike
// an RH render-view inverse this is suitable for authored capture offsets.
// Near-vertical directions use the source's alternate reference vector.
Matrix sourceCameraWorld(Vec3 eye,Vec3 target);
// Source map-object display owner: camera-local sphere against authored
// rigid-box descriptors, layer-2 mesh opacity, recursively below each owner.
// It does not raycast scenery or infer which walls should disappear.
class MapOcclusion {
public:
    MapOcclusion(const Scene&,MapOcclusionSettings,std::vector<MapOcclusionBox>,bool layered=false);
    MapOcclusion(const Scene&,const std::filesystem::path&);
    // Once per source tick, after updating the camera. cameraWorld must be
    // the current source look-at world frame (+Y down,+Z forward), not the
    // old authored camera rotation or an unconverted RH render-view inverse.
    // False is source disable: finish active fades, then restore opacity.
    void step(const Frame&,const Matrix& cameraWorld,bool enabled=true);
    const std::vector<float>& opacities()const{return opacities_;}
    uint64_t ticks()const{return ticks_;}
    static bool intersects(const MapOcclusionBox&,const Matrix& ownerWorld,Vec3 sphere,float radius);
private:
    struct Owner {std::vector<MapOcclusionBox> boxes;std::vector<size_t> meshes;float opacity=1,start=1,target=1,clock=0;bool active=false;};
    MapOcclusionSettings settings_;
    std::vector<Owner> owners_;
    std::vector<float> opacities_;
    uint64_t ticks_=0;
};
}
