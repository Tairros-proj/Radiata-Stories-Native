#pragma once
#include "combat_targeting.h"
#include <array>
#include <filesystem>
#include <optional>
#include <vector>

namespace radiata::scene {
struct CombatBoundaryGroup {
    uint16_t flags=0;
    CombatTargetPosition origin;
    std::vector<std::array<CombatTargetPosition,2>> edges;
};
struct CombatBoundaryHit {
    CombatTargetPosition position;
    std::array<CombatTargetPosition,2> edge;
    float selfWeight=0;
    size_t group=0,edgeIndex=0;
};
struct CombatBoundaryCrossings {
    size_t count=0;
    std::optional<CombatBoundaryHit> nearest;
};
// RLF group data only. Camera type2/id10 does not participate in the source
// battle query; source filters ALL groups using(flags&0x8007)==0.
class CombatMapBoundary {
public:
    explicit CombatMapBoundary(std::vector<CombatBoundaryGroup>);
    explicit CombatMapBoundary(const std::filesystem::path&);
    const auto& groups()const{return groups_;}
    CombatBoundaryCrossings crossings(CombatTargetPosition self,CombatTargetPosition target)const;
    // Movement only. Sweep an actor's planar collision volume, preserving the
    // requested height and any movement that can slide along a wall.
    CombatTargetPosition sweep(CombatTargetPosition from,CombatTargetPosition to,float radius)const;
private:
    std::vector<CombatBoundaryGroup> groups_;
    void validate()const;
};
//3aa500. Geometry byte68 bit3 is runtime state, NOT RCAD movementPolicy.
// Constructor clears it; collision update2a0fbc writes it from its result.
// This is map contact, NOT pairwise character-sphere overlap.
bool combatMapContactStopsApproach(const CombatMapBoundary&,CombatTargetPosition self,
    CombatTargetPosition target,bool geometryContactFlag,float geometryRadius);
}
