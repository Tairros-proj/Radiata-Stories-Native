#pragma once
#include "combat_boundary.h"
#include "combat_locomotion.h"
#include <span>

namespace radiata::scene {
// Source3abed0/type501. Positions are the standalone actor anchor and the
// resolved authored approach point, not render mesh bounds or target centers.
struct CombatSteeringRequest {
    CombatTargetId self=noCombatTarget,ignoredTarget=noCombatTarget;
    CombatTargetPosition selfPosition,selfForward,targetPoint;
    float targetPointW=1;
    float geometryRadius=0,steeringDistance=500,speed=1;
    uint32_t flags=0; // bit0 actor avoidance;bit1 map avoidance;bit3 enemy-only.
};
// Registered roster order, not the targeting eligible pool. Source filters
// character IDs<2000, self/ignored target, Action+f8 and planar search distance.
// A missing candidate geometryRadius represents absent source geometry and is
// skipped. No HP/lifecycle/readiness assumptions are made. The selected self
// anchor is required to exist with homogeneous W=1; target W is retained.
//
// Returns source-normalized, speed-scaled direction and avoidance contact bits;
// it does NOT integrate motion or alter any input actor. Map query degeneracy,
// invalid inputs and unrepresentable floating-point ranges fail closed.
CombatApproachSteering combatSteerApproach(const CombatSteeringRequest&,
    std::span<const CombatTargetFighter>,const CombatMapBoundary&);
}
