#pragma once
#include "combat_actions.h"
#include "combat_targeting.h"
#include <optional>

namespace radiata::scene {
// Source type501 attack approach (3aa140/3a9a70), not a replacement physics
// integrator. Distances are original world units; travel remains root motion.
struct CombatApproachSpec {
    float range=0,envelopeOffset=0,envelopeAngle=0;
    uint8_t kind=0;
    bool addStatOffset=false;
};
CombatApproachSpec combatApproachSpec(const CombatTechniqueAction&,uint32_t parameter=0);
struct CombatApproachGeometry {
    CombatTargetPosition selfCenter,targetPoint;
    // Kind0 requires both outputs of the self support-point query38bc70(mask4).
    // They are NOT reconstructed from a guessed character capsule/radius.
    std::optional<CombatTargetPosition> selfSupport,selfReference;
};
float combatApproachGap(const CombatApproachSpec&,const CombatApproachGeometry&);
bool combatApproachInRange(const CombatApproachSpec&,const CombatApproachGeometry&);
struct CombatApproachSteering {
    CombatTargetPosition direction;
    uint8_t contactFlags=0; // Source3aaaf0 result sets bit0;3ab650 sets bit1.
};
struct CombatApproachState {
    bool active=false;
    CombatAttackApproachRequest request;
    CombatApproachSpec spec;
    int32_t result=-1; // -1 traveling;0 arrived;1 unavailable;2 action blocked.
    uint8_t contactFlags=0;
};
class CombatApproachHost {
public:
    virtual ~CombatApproachHost()=default;
    // Availability is the original target Stats+74 result, not inferred HP>0.
    virtual bool targetStatsAvailable(CombatTargetId)=0;
    virtual bool targetActionBlocked(CombatTargetId)=0; // Original Action+f8.
    virtual CombatApproachGeometry approachGeometry(CombatTargetId self,CombatTargetId target,uint8_t kind)=0;
    // Exact map/contact-stop predicate3aa500. Never substitute a guessed
    // stopping radius; unresolved native map collision must explicitly fail.
    virtual bool contactStopsApproach(CombatTargetId self,CombatTargetId target)=0;
    // Type501 steering3abed0 includes actor/map avoidance before normalization.
    // Output is already scaled by request.speed; it is NOT units-per-second.
    virtual CombatApproachSteering steerApproach(CombatTargetId self,
        const CombatAttackApproachRequest&,const CombatApproachGeometry&,float steeringDistance)=0;
    // Source Action+1bc turns and requests authored travel motion. A concrete
    // host must have an animation/root-motion owner, not simply update position.
    virtual bool requestTravelDirection(CombatTargetId self,const CombatTargetPosition&)=0;
    // Source component+a0 virtual38, used only for kind0's entry callback.
    // Native adapter must implement this contract or reject the approach.
    virtual bool configureApproachEnvelope(CombatTargetId self,float offset,float angle)=0;
};
class CombatApproach {
public:
    explicit CombatApproach(CombatTargetId self);
    const CombatApproachState& state()const{return state_;}
    // statOffset is explicit Stats+c4 evidence; never a made-up character size.
    bool begin(const CombatAttackApproachRequest&,const CombatTechniqueAction&,
        float statOffset,CombatApproachHost&);
    // Source component virtual50/3aa2a0; constructor default500 is preserved
    // across requests/stops, but is not assumed immutable for later gameplay.
    void setSteeringDistance(float);
    float steeringDistance()const{return steeringDistance_;}
    void stop();
    void update(CombatApproachHost&);
private:
    CombatTargetId self_;
    CombatApproachState state_;
    float steeringDistance_=500;
    void finish(int32_t result);
};
struct CombatTargetMovementState {
    bool active=false;
    CombatMovementRequest request;
    int32_t result=-1;
    uint8_t contactFlags=0;
};
// Type501 target-follow/orbit callback3a9030, distinct from the technique
// envelope callback. It reuses native avoidance and authored travel output.
class CombatTargetMovement {
public:
    explicit CombatTargetMovement(CombatTargetId self);
    bool begin(const CombatMovementRequest&);
    void stop();
    void configure(float arrivalDistance,float steeringDistance);
    void update(CombatApproachHost&,bool referenceValid,bool targetBlocked,
        CombatTargetPosition selfCenter,CombatTargetPosition targetCenter);
    const CombatTargetMovementState& state()const{return state_;}
private:
    CombatTargetId self_;CombatTargetMovementState state_;
    float arrivalDistance_=0,steeringDistance_=500; // Actual501 constructor.
    void finish(int32_t result);
};
}
