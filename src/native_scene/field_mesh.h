#pragma once
#include "scene.h"
#include <map>

namespace radiata::scene {
struct FieldEntry { Vec3 position{}; float yaw=0; };
struct FieldExit { uint32_t map=0,point=0; };

// Walkable surfaces use the authored center paths. The wall clearance is
// already baked into the perimeter: another actor-radius inset closes doors.
class FieldMesh {
    friend struct FieldRouteProbe;
public:
    explicit FieldMesh(const std::filesystem::path&);
    uint32_t map()const{return map_;}
    FieldEntry entry(uint32_t point)const;
    // Moving platform markers are not grounded on a static triangle.
    FieldEntry marker(uint32_t point)const;
    std::optional<FieldExit> exit(uint32_t contact)const;
    bool contains(Vec3 position)const;
    // Map travel uses the grounded floor, never a coincident event volume.
    uint32_t floorContact(Vec3 position)const;
    uint32_t trigger(Vec3 position)const;
    // Background tasks stay occupied even where an exit or another event
    // takes priority for player input.
    bool occupies(Vec3 position,uint32_t contact)const;
    // Confirm-only script surfaces may sit inside much larger map events.
    // Do not change the trigger used by travel, saves or automatic scripts.
    uint32_t interaction(Vec3 position)const;
    Vec3 move(Vec3 from,Vec3 delta)const;
private:
    struct Face {
        Vec3 a,b,c;
        uint32_t contact=0;
        // Across AB, BC, CA respectively. Zero is a wall; positive
        // values are one-based floor indices so meshes stay movable.
        std::array<uint32_t,3> across{};
    };
    uint32_t map_=0;
    std::map<uint32_t,FieldEntry> entries_;
    std::map<uint32_t,FieldExit> exits_;
    std::vector<Face> floors_,events_;
    const Face* floorAt(Vec3 position,float& y)const;
    uint32_t contactAt(Vec3 position,bool confirm,uint32_t match=0)const;
};
}
