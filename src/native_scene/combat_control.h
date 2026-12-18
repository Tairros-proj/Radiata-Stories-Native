#pragma once
#include "combat_actions.h"
#include "combat_travel.h"
#include <stdexcept>

namespace radiata::scene {
class CombatControlOutput {
public:
    virtual ~CombatControlOutput()=default;
    virtual bool canFaceControlTarget()const=0;
    virtual void faceControlTarget()noexcept=0;
};
// Source state2 is the native direct control/counter stance, not an attack
// parameter owner and not guard state5. Its clip8 request is already produced
// by CombatActions; this owner commits the shared category/entry callback.
class CombatControl {
public:
    CombatControl(CombatActions& actions,CombatTravelTransition& category):actions_(actions),category_(category){
        category_.bindMotionCoordinator(actions_.motionCoordinator());
    }
    bool commitPending(CombatControlOutput& output){
        auto& motion=actions_.state_.motion;if(motion.pendingPriority!=2)return false;
        if(motion.current!=1&&motion.current!=2&&motion.current!=3)
            throw std::runtime_error("Untranslated control stance entry");
        const bool entering=motion.current!=2;
        const bool face=entering&&actions_.state_.channels.controlRequested;
        if(face&&!output.canFaceControlTarget())return false;
        //396c90/397108..1c4: actual entry faces the current target only when
        // Action2c4 was set by the admitted control clip. Repeated state2
        // requests do not repeat the generic change-state callback.
        if(entering){
            if(face){output.faceControlTarget();actions_.state_.channels.controlRequested=false;}
            auto next=category_.state();
            if(!category_.player_){next.retainedCategory=0;next.resumeState=255;}
            next.outputCategory=5;next.facingTolerance=category_.authoredTolerance_;next.transitionMarker=0;
            category_.applyState(next);
        }
        motion.current=2;motion.pendingPriority=255;motion.blendOverride=false;return true;
    }
private:
    CombatActions& actions_;CombatTravelTransition& category_;
};
}
