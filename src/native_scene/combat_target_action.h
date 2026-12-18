#pragma once
#include "combat_actions.h"
#include "combat_travel.h"
#include <limits>
#include <stdexcept>

namespace radiata::scene {
// The shared state6 owner, used by authored BCB2009 requests. This is the
// actual clip10 animation, not an artificial delay or cleared pending flag.
class CombatTargetAction {
public:
    CombatTargetAction(CombatActions& actions,CombatTravelTransition& category):actions_(actions),category_(category){
        category_.bindMotionCoordinator(actions_.motionCoordinator());
        category_.targetActionChannels_=&actions_.state_.channels;
    }
    bool commitPending(){
        auto& motion=actions_.state_.motion;if(motion.pendingPriority!=6)return false;
        if(motion.current!=1&&motion.current!=2&&motion.current!=3&&motion.current!=6)
            throw std::runtime_error("Untranslated targeted-action entry");
        if(motion.current!=6){
            if(motion.current==2)category_.clearControlReaction();
            auto next=category_.state();
            if(!category_.player_){next.retainedCategory=0;next.resumeState=255;}
            next.outputCategory=6; //3f1ec0[6]
            next.facingTolerance=std::numeric_limits<float>::max();next.transitionMarker=0;
            category_.applyState(next);
        }
        motion.current=6;motion.pendingPriority=255;motion.blendOverride=false;return true;
    }
private:
    CombatActions& actions_;CombatTravelTransition& category_;
};
}
