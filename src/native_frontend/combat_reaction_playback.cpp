#include "combat_reaction_playback.h"
#include <cmath>
#include <exception>
#include <limits>
#include <stdexcept>

namespace radiata::frontend {
CombatVisualReactionPlayback::CombatVisualReactionPlayback(CombatVisuals& v,uint32_t actor,
        scene::CombatApproach& approach,scene::CombatAnimationFrameArbiter& arbiter)
    :visuals_(v),actor_(actor),node_(v.actor(actor)),approach_(approach),arbiter_(arbiter){
    if(!visuals_.spawnedModel(actor)||!visuals_.hasMotionState(actor,"idle"))
        throw std::runtime_error("Missing reaction model/idle graph");
}
void CombatVisualReactionPlayback::at(double tick){
    if(!std::isfinite(tick)||tick<tick_||tick<0||tick!=std::floor(tick)||tick!=visuals_.timelineTime())
        throw std::runtime_error("Reaction output requires current shared simulation tick");
    tick_=tick;
    if(knockdownYaw_){
        const auto key=visuals_.animation().activeMotion(node_,tick_);
        if(key==motionKey_||key==downedKey_)
            //399020..84 updates the source knockdown orientation target at
            //pi/20 radians/tick; no immediate facing snap on lethal contact.
            visuals_.animation().turn(tick_,node_,{0,*knockdownYaw_,0},.15707963705062866f);
        else knockdownYaw_.reset();
    }
}
bool CombatVisualReactionPlayback::hasReactionMotion(uint8_t base,uint8_t variant)const{
    return (base==16||base==17||base==19||base==24)&&variant<=1&&visuals_.hasActionMotion(actor_,base,variant);
}
bool CombatVisualReactionPlayback::canApplyReaction(const scene::CombatReactionBatch& b)const{
    if(tick_<0||tick_!=visuals_.timelineTime()||(!b.motion&&!b.transition&&!b.returnToIdle))return false;
    if(b.motion&&b.returnToIdle)return false;
    if(b.stopLocomotion&&!b.motion)return false;
    if((b.queuedMotion||b.knockdownYaw)&&(!b.motion||b.motion->baseClip!=16))return false;
    if(b.motion){const auto& m=*b.motion;
        if(!hasReactionMotion(m.baseClip,m.variant)||!arbiter_.canSubmit(m.priority)||
           m.firstFrame!=0||!visuals_.canPlayActionMotion(actor_,m))return false;
        if(m.baseClip==24){
            if(m.priority!=15||b.queuedMotion||b.knockdownYaw)return false;
            const bool held=(m.flags&0x80)!=0;
            if(held){if((m.flags&~0x87u)||!(m.flags&1)||m.lastFrame!=1||m.blendFrames<=0||m.blendTranslation)return false;}
            else if((m.flags&~0x01000007u)||(m.flags&0x01000001u)!=0x01000001u||m.lastFrame!=0||m.blendFrames!=0||!m.blendTranslation)return false;
        }else if(m.baseClip==16){
            if(m.priority!=16||m.flags&~0x01000007u||(m.flags&0x01000001u)!=0x01000001u||
                m.lastFrame!=0||m.blendFrames!=4||m.blendTranslation||!b.queuedMotion||!b.knockdownYaw||
                !std::isfinite(*b.knockdownYaw))return false;
            const auto& q=*b.queuedMotion;
            if(q.baseClip!=17||q.variant!=m.variant||q.priority!=16||q.flags&~0x86u||!(q.flags&0x80)||
                q.speed!=m.speed||(q.blendFrames!=0&&q.blendFrames!=8)||!q.blendTranslation||q.firstFrame!=0||q.lastFrame!=0||
                !hasReactionMotion(17,q.variant)||!visuals_.canPlayActionMotion(actor_,q))return false;
        }else return false;
    }
    if(b.transition){const auto& t=*b.transition;
        if(!std::isfinite(t.facingTolerance)||t.facingTolerance<0)return false;
        const bool enter=((t.previous==1||t.previous==2||t.previous==3||t.previous==4||t.previous==15)&&
            (t.requested==15||t.requested==16))||(t.previous==16&&t.requested==17);
        const bool leave=t.previous==15&&t.requested==1;
        if(!enter&&!leave)return false;
        if(enter&&(!t.rebaseOrientation||t.facingTolerance!=std::numeric_limits<float>::max()||b.returnToIdle))return false;
        if(leave&&(t.rebaseOrientation||!b.returnToIdle||b.motion))return false;
    }
    if(b.returnToIdle){
        if(!b.transition||(b.idleFlags&~7u)||!arbiter_.canSubmit(1)||!visuals_.hasMotionState(actor_,"idle")||
            visuals_.animation().ownedDirectMotions(node_)!=0||visuals_.animation().queuedMotions(node_)!=0)return false;
    }else if(b.idleFlags)return false;
    return true;
}
void CombatVisualReactionPlayback::commitReaction(const scene::CombatReactionBatch& b)noexcept{
    if(!canApplyReaction(b))std::terminate();
    if(b.motion){
        if(!visuals_.playActionMotion(tick_,actor_,*b.motion)||!arbiter_.submit(b.motion->priority))std::terminate();
        const auto& m=*b.motion;
        motion_=scene::CombatReactionPlaybackObservation{m.baseClip,m.variant,m.flags&~0x80u,m.speed};
        motionKey_=*visuals_.actionMotionKey(actor_,m.baseClip,m.variant);
        generation_=visuals_.animation().motionGeneration(node_);
        knockdownYaw_=b.knockdownYaw;downedKey_.clear();
        if(b.queuedMotion){
            if(!visuals_.playActionMotion(tick_,actor_,*b.queuedMotion))std::terminate();
            downedKey_=*visuals_.actionMotionKey(actor_,b.queuedMotion->baseClip,b.queuedMotion->variant);
        }
    }
    // Source full primary cancellation stops the actual501 request only after
    // the higher-priority reaction motion was accepted.
    if(b.stopLocomotion)approach_.stop();
    if(b.transition){const auto& t=*b.transition;
        if(t.rebaseOrientation)visuals_.animation().rebaseOrientation(tick_,node_);
        visuals_.animation().setTurnTranslationTolerance(tick_,node_,t.facingTolerance);
    }
    if(b.returnToIdle){scene::MotionStateRequest request{"idle",(b.idleFlags&1)!=0,
            (b.idleFlags&2)!=0,(b.idleFlags&4)!=0,1,{}};
        if(!visuals_.playMotionState(tick_,actor_,request)||!arbiter_.submit(1))std::terminate();
        motion_.reset();motionKey_.clear();generation_=0;knockdownYaw_.reset();downedKey_.clear();
    }
}
std::optional<scene::CombatReactionPlaybackObservation> CombatVisualReactionPlayback::observation()const{
    if(!motion_||tick_<0||tick_!=visuals_.timelineTime()||
       visuals_.animation().motionGeneration(node_)!=generation_||
       visuals_.animation().activeMotion(node_,tick_)!=motionKey_)return {};
    const auto speed=visuals_.animation().motionSpeed(node_);if(!speed)return {};
    auto result=*motion_;result.speed=*speed;return result;
}
}
