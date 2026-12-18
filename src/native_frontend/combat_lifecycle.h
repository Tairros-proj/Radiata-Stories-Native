#pragma once
#include "combat_encounter.h"

namespace radiata::frontend {
struct CombatActivation {
    std::vector<CombatEncounterActivation> fighters;
    uint32_t playerHandle=0,initialTarget=0;
};
// A successful native resource-load boundary, not a copied test roster. The
// campaign supplies its actual player identity; team0 never implies player.
CombatActivation activateCombat(const PreparedCombatResources&,uint32_t campaignPlayer);
uint32_t initialCampaignPlayer(const AssetProfiles&);

// Native convex ground-cell collision built from the extracted map boundary.
// It does not use a hardcoded arena radius, a render-mesh approximation or the
// diagnostic ClearFloor. Unsupported non-planar/non-convex cells fail at load.
class CombatArenaCollision final:public CombatGroundClearance {
public:
    explicit CombatArenaCollision(PreparedCombatResources&);
    bool clear(const scene::Frame&,uint32_t,const scene::Vec3&)const override;
    std::optional<scene::Vec3> resolve(const scene::Frame&,uint32_t,const scene::Vec3&)const override;
    void constrain(double tick)const override;
    std::optional<float> floorHeight(const scene::Vec3&)const override;
    size_t cellCount()const{return cells_.size();}
    uint64_t contacts()const{return contacts_;}
private:
    struct Plane {float x,z,d;};
    struct Cell {std::vector<Plane> walls;float height;};
    struct Body {size_t node,cell;float radius;};
    CombatVisuals& visuals_;
    std::vector<Cell> cells_;
    std::map<uint32_t,Body> bodies_;
    mutable uint64_t contacts_=0;
    scene::Vec3 project(const Body&,scene::Vec3)const;
};
}
