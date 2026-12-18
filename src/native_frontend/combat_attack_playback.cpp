#include "combat_attack_playback.h"
#include <cmath>
#include <stdexcept>

namespace radiata::frontend {
namespace {void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}}
CombatVisualAttackPlayback::CombatVisualAttackPlayback(CombatVisuals& visuals,uint32_t actor,
    scene::CombatAttackTransition& transition,scene::CombatAttackTransitionHost& host,
    scene::CombatAnimationFrameArbiter& arbiter,CombatVisualStrikePlayback& strikes)
    :visuals_(visuals),actor_(actor),node_(visuals.actor(actor)),transition_(transition),host_(host),arbiter_(arbiter),strikes_(strikes){
    require(&strikes.visuals()==&visuals&&strikes.actor()==actor,"Mismatched attack/strike visual ownership");
}
bool CombatVisualAttackPlayback::play(double tick,const scene::CombatActionMotionRequest& request,uint32_t techniqueId){
    if(!std::isfinite(tick)||tick!=std::floor(tick)||tick!=visuals_.timelineTime()||request.priority!=4||
       (request.flags&0x01000001u)!=0x01000001u||(request.flags&0x80u)||!arbiter_.canSubmit(4)||
       !strikes_.hasSchedule(request.baseClip,request.variant,techniqueId))return false;
    if(!transition_.prepare(4,{float(tick)},host_))return false;
    strikes_.preflight(request.baseClip,request.variant,techniqueId);
    if(!visuals_.canPlayActionMotion(actor_,request))return false;
    if(strikes_.active())strikes_.finish();
    if(!visuals_.playActionMotion(tick,actor_,request))return false;
    strikes_.begin(tick,request.baseClip,request.variant,techniqueId);
    entryCommitted_=false;requestedTick_=tick;
    require(arbiter_.submit(4),"Prevalidated attack priority rejected");return true;
}
bool CombatVisualAttackPlayback::commitEntry(double tick){
    if(!std::isfinite(tick)||tick!=requestedTick_+1||tick!=visuals_.timelineTime()||!strikes_.active())return false;
    const auto plan=transition_.prepare(4,{float(tick)},host_);if(!plan||!transition_.canCommit(*plan))return false;
    visuals_.animation().setTurnTranslationTolerance(tick,node_,plan->facingTolerance());
    entryCommitted_=transition_.commit(*plan,host_);return entryCommitted_;
}
void CombatVisualAttackPlayback::advance(double tick){if(entryCommitted_&&strikes_.active())strikes_.advance(tick);}
}
