#include "combat_strike_playback.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace radiata::frontend {
namespace {void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}}
CombatVisualStrikePlayback::CombatVisualStrikePlayback(CombatVisuals& visuals,uint32_t actor,
    const scene::CombatStrikeCatalog& catalog,const scene::CombatTechniqueCatalog::Selection& techniques,
    float weaponOffset,scene::CombatStrikeState& state,CombatVisualStrikeHost& host)
    :visuals_(visuals),actor_(actor),node_(visuals.actor(actor)),catalog_(catalog),techniques_(techniques),
     weaponOffset_(weaponOffset),state_(state),host_(host){
    require(std::isfinite(weaponOffset_)&&visuals_.contactGeometry()&&visuals_.supportGeometry(),"Missing concrete strike geometry/resources");
}
bool CombatVisualStrikePlayback::hasSchedule(uint8_t base,uint8_t variant,uint32_t techniqueId)const{
    const auto key=visuals_.actionMotionKey(actor_,base,variant);if(!key)return false;
    try{(void)catalog_.schedule(*key);(void)techniques_.action(techniqueId);return true;}
    catch(const std::out_of_range&){return false;}
    catch(const std::runtime_error&){return false;}
}
void CombatVisualStrikePlayback::preflight(uint8_t base,uint8_t variant,uint32_t techniqueId)const{
    // Read-only validation also precedes replacement of a live combo instance.
    const auto key=visuals_.actionMotionKey(actor_,base,variant);require(key.has_value(),"Missing strike motion binding");
    const auto& schedule=catalog_.schedule(*key);(void)techniques_.action(techniqueId);
    auto support=*visuals_.supportGeometry();auto contacts=*visuals_.contactGeometry();
    for(const auto& event:schedule.events)if(event.kind==scene::CombatStrikeKind::SetParameter){
        const auto& p=techniques_.parameter(techniqueId,event.parameter);const auto effect=scene::combatSetStrikeParameter(state_,p,weaponOffset_);
        support.configureApproachEnvelope(actor_,*effect.envelopeRadius,*effect.envelopeAngle);
        contacts.configureEnvelope(actor_,*effect.envelopeRadius);
    }
}
void CombatVisualStrikePlayback::begin(double tick,uint8_t base,uint8_t variant,uint32_t techniqueId){
    require(!active()&&std::isfinite(tick)&&tick>=tick_&&tick==std::floor(tick)&&tick==visuals_.timelineTime(),"Invalid strike instance start");
    const auto key=visuals_.actionMotionKey(actor_,base,variant);require(key.has_value(),"Missing strike motion binding");
    const auto& schedule=catalog_.schedule(*key);const auto& action=techniques_.action(techniqueId);
    auto& animation=visuals_.animation();require(animation.activeMotion(node_,tick)==*key&&animation.ownedDirectMotions(node_)>0,
        "Strike instance does not own the rendered direct motion");
    const float frame=animation.animationTime(node_,tick);require(frame<=0,"Strike instance attached after its start");
    preflight(base,variant,techniqueId);
    scene::CombatStrikeTimeline pending(schedule);auto initial=pending.begin(frame);
    timeline_=std::move(pending);initial_=std::move(initial);action_=&action;key_=*key;
    tick_=tick;motionGeneration_=animation.motionGeneration(node_);faulted_=false;++generation_;
}
void CombatVisualStrikePlayback::apply(const scene::CombatStrikeEvent& event){
    if(event.kind==scene::CombatStrikeKind::Control3){host_.attackControl3(uint8_t(event.parameter));return;}
    const auto effect=event.kind==scene::CombatStrikeKind::SetParameter?
        scene::combatSetStrikeParameter(state_,techniques_.parameter(action_->id,event.parameter),weaponOffset_):
        scene::combatClearStrikeGeometry(state_);
    if(effect.envelopeRadius)require(visuals_.configureApproachEnvelope(actor_,*effect.envelopeRadius,*effect.envelopeAngle),
        "Strike geometry rejected an authored envelope");
    state_=effect.state;
    if(effect.setAction6e)host_.requestAction6e();
    if(effect.clearTargetCooldowns)host_.clearStrikeCooldowns();
}
void CombatVisualStrikePlayback::dispatch(std::span<const scene::CombatStrikeEvent> events,uint64_t generation){
    for(const auto& event:events){if(generation_!=generation||!active())return;
        apply(event);
        // A Control3 callback can replace even the SAME motion key. Never
        // apply the old instance's later markers to a new combo.
        if(generation_!=generation||!active())return;
        if(visuals_.animation().motionGeneration(node_)!=motionGeneration_){finish();return;}
    }
}
void CombatVisualStrikePlayback::advance(double tick){
    require(!faulted_,"A failed strike callback requires explicit cleanup before continuing");
    require(std::isfinite(tick)&&tick==std::floor(tick)&&tick>=tick_&&tick<=tick_+1&&tick==visuals_.timelineTime(),
        "Strike playback requires consecutive simulation ticks");tick_=tick;
    if(!active())return;auto& animation=visuals_.animation();
    if(animation.motionGeneration(node_)!=motionGeneration_||animation.activeMotion(node_,tick)!=key_){finish();return;}
    try{
        const auto generation=generation_;auto initial=std::move(initial_);initial_.clear();dispatch(initial,generation);
        if(!active()||generation_!=generation)return;
        auto events=timeline_->advance(animation.animationTime(node_,tick));dispatch(events,generation);
        if(active()&&generation_==generation&&animation.ownedDirectMotions(node_)==0)finish();
    }catch(...){faulted_=true;throw;}
}
void CombatVisualStrikePlayback::finish(){
    faulted_=false;if(!active())return;const auto cleanup=timeline_->finish();timeline_.reset();initial_.clear();++generation_;
    // Cleanup in the certified catalog has no control callbacks. The catalog
    // validator rejects such commands, avoiding recursive combo ownership.
    for(const auto& event:cleanup)apply(event);
    action_=nullptr;key_.clear();
}
}
