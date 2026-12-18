#pragma once
#include "combat_travel_output.h"
#include "combat_boundary.h"
#include <span>

namespace radiata::frontend {
// Stable native handles and ORIGINAL registration order. The component owner
// supplies facts from its state, not from HP/visibility or guessed readiness.
struct CombatApproachActor {
    scene::CombatTargetFighter target;
    uint32_t visualActor=0;
    bool statsAvailable=false,geometryContact=false;
    scene::CombatTravelContext travelContext;
    scene::CombatTravel* travel=nullptr;
    CombatVisualTravelOutput* output=nullptr;
};
class CombatVisualApproachHost final:public scene::CombatApproachHost {
public:
    CombatVisualApproachHost(CombatVisuals&,const scene::CombatMapBoundary&,
        const scene::CombatActionPolicy&,std::span<CombatApproachActor>);
    void at(double tick);
    bool targetStatsAvailable(scene::CombatTargetId)override;
    bool targetActionBlocked(scene::CombatTargetId)override;
    scene::CombatApproachGeometry approachGeometry(scene::CombatTargetId,scene::CombatTargetId,uint8_t)override;
    bool contactStopsApproach(scene::CombatTargetId,scene::CombatTargetId)override;
    scene::CombatApproachSteering steerApproach(scene::CombatTargetId,
        const scene::CombatAttackApproachRequest&,const scene::CombatApproachGeometry&,float)override;
    bool requestTravelDirection(scene::CombatTargetId,const scene::CombatTargetPosition&)override;
    bool configureApproachEnvelope(scene::CombatTargetId,float,float)override;
private:
    CombatVisuals& visuals_;const scene::CombatMapBoundary& boundary_;const scene::CombatActionPolicy& policy_;
    std::span<CombatApproachActor> actors_;double tick_=0;
    CombatApproachActor& actor(scene::CombatTargetId);
    std::vector<scene::CombatTargetFighter> roster(const scene::Frame&)const;
};
}
