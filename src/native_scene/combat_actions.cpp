#include "combat_actions.h"
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <utility>

namespace radiata::scene {
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
bool boolean(std::istream& in){int n=-1;require(bool(in>>n)&&(n==0||n==1),"Invalid native action policy bit");return n!=0;}
void validate(const CombatActionState& state){
    const auto& m=state.motion;
    require(m.current<19&&(m.pendingPriority<19||m.pendingPriority==255)&&(m.alternate<19||m.alternate==255),"Invalid native action motion state");
    require(std::isfinite(m.previousExitBlend)&&m.previousExitBlend>=0,"Invalid native action exit blend");
    require(std::isfinite(m.attackSpeed)&&m.attackSpeed>=0&&m.attackSpeed<=1000,"Invalid native attack playback rate");
    require(m.completionFallback<19||m.completionFallback==255,"Invalid native animation completion fallback");
    require(state.controlDelay<=3,"Invalid native action control delay");
    require(std::isfinite(state.downedTicks)&&state.downedTicks>=0,"Invalid native downed duration");
    require(state.channels.target>=-1&&std::isfinite(state.channels.steering),"Invalid native action channels");
    require(state.channels.action>=-1&&std::isfinite(state.channels.approachFrames)&&
        std::isfinite(state.channels.counterWindowFrames),"Invalid native action approach state");
}
}
CombatActionPolicy::CombatActionPolicy(Transitions transitions,StatusRules control,StatusRules attack)
    :transitions_(std::move(transitions)),control_(control),attack_(attack){}
CombatActionPolicy::CombatActionPolicy(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<8192,"Native action policy exceeds size limit");
    std::ifstream in(path);std::string word;
    require(bool(in>>word)&&word=="RADIATA_COMBAT_ACTION_POLICY_V1","Invalid native action policy header");
    require(bool(in>>word)&&word=="transitions","Missing native action transition policy");
    for(auto& row:transitions_)for(auto& value:row)value=boolean(in);
    require(bool(in>>word)&&word=="control_status","Missing native control status policy");
    for(auto& value:control_)value=boolean(in);
    require(bool(in>>word)&&word=="attack_status","Missing native attack status policy");
    for(auto& value:attack_)value=boolean(in);
    require(bool(in>>word)&&word=="end"&&!(in>>word),"Trailing/truncated native action policy");
}
bool CombatActionPolicy::transition(uint8_t previous,uint8_t requested)const{
    require(previous<19&&requested<19,"Action transition outside authored policy");return transitions_[requested][previous];
}
bool CombatActionPolicy::controlAllowed(uint8_t status)const{require(status<16,"Control status outside certified policy");return control_[status];}
bool CombatActionPolicy::attackAllowed(uint8_t status)const{require(status<16,"Attack status outside certified policy");return attack_[status];}
CombatActions::CombatActions(CombatActionState initial):state_(initial){validate(state_);}
void CombatActions::advanceDowned(uint8_t previousMotion,uint8_t committedCategory,float deltaTicks){
    require(std::isfinite(deltaTicks)&&deltaTicks>=0,"Invalid native action tick delta");
    const auto current=state_.motion.current;
    // 396fbc/39709c clear on entry and exit, not on repeated updates of
    // the same loop. 399088..b4 counts the first committed update too.
    float elapsed=state_.downedTicks;
    if(current!=previousMotion&&(current==17||previousMotion==17))elapsed=0;
    if(intentCategory(committedCategory)==10)elapsed+=deltaTicks;
    require(std::isfinite(elapsed),"Downed action duration overflow");
    state_.downedTicks=elapsed;
}
int32_t CombatActions::downedDuration()const{
    // 39ec80 -> 3db61c: property 17 exposes whole ticks to the AI.
    return state_.downedTicks>=float(INT32_MAX)?INT32_MAX:int32_t(state_.downedTicks);
}
uint8_t CombatActions::intentCategory(uint8_t committed)const{
    const auto& c=state_.channels;
    if(c.primary)return c.primary==3?13:3;
    if(c.secondary==1)return 4;
    require(c.secondary<2||c.secondary>=5,"Secondary action category requires its variant owner");
    if(c.auxiliary)return 18;
    if(c.targeted)return 6;
    if(state_.controlActive)return 5;
    return committed;
}
void CombatActions::setControl(bool enabled){
    if(enabled==state_.controlActive)return;
    if(state_.controlDelay>0&&enabled==state_.controlDesired)return;
    if(enabled){state_.controlDelay=0;state_.controlActive=true;}
    else{state_.controlDelay=3;state_.controlDesired=false;}
}
bool CombatActions::canTransition(const CombatActionPolicy& policy,const CombatActionContext& context,uint8_t requested)const{
    require(requested<19,"Action request outside certified state range");
    const auto& motion=state_.motion;
    if(motion.transitionLocked)return false;
    if(motion.pendingPriority!=255&&requested<motion.pendingPriority)return false;
    if(motion.blocked)return false;
    if(context.appearanceState==1){if(requested!=1&&requested!=3)return false;}
    else if(context.appearanceState==0)return false;
    return policy.transition(motion.alternate==255?motion.current:motion.alternate,requested);
}
float CombatActions::transitionBlend(uint8_t requested)const{
    const auto& m=state_.motion;const auto previous=m.current;
    if(requested==16)return 4;
    if(m.blendOverride)return 8;
    if(requested==15)return previous==15?4.f:0.f;
    if(previous==15)return m.previousExitBlend;
    if(requested==1){if(previous==17)return 15;if(previous==2||(m.currentClip&255)%50==8)return 5;}
    if(requested==3&&previous==2)return 4;
    switch(requested){case 2:return 5;case 6:return 3;case 4:return 4;case 13:return 6;
    case 7:case 18:return 5;case 8:case 12:case 9:case 10:return 4;default:break;}
    if(previous==9&&requested!=11)return 6;
    if(requested==11)return previous==9||previous==10?2.f:6.f;
    if(previous==5)return 10;
    if(m.blendFromNeutral||(m.blendFromNonzeroClip&&m.currentClip!=0))return 8;
    return 0;
}
void CombatActions::cancelIntents(bool full,CombatActionOutput& output){
    auto& c=state_.channels;
    auto clearTarget=[&]{c.steering=-1;c.target=-1;};
    if(c.primary&&(full||c.primary==1||c.primary==2)){
        c.primary=0;output.stopLocomotion();clearTarget();c.primaryMarker=false;
    }
    if(c.secondary>0&&c.secondary<5&&(full||c.secondary==1)){
        c.secondary=0;output.stopLocomotion();clearTarget();
    }
    if(c.auxiliary&&full){c.auxiliary=0;clearTarget();}
    if(c.targeted&&full){c.targeted=0;clearTarget();}
}
bool CombatActions::continueNormalAction(const CombatActionPolicy& policy,const CombatActionContext& context,
        int32_t action,float blend,CombatActionOutput& output){
    require(action>=0&&action<100&&std::isfinite(blend)&&blend>=0,"Invalid native queued command/blend");
    if(state_.motion.current!=4||!canTransition(policy,context,4))return false;
    const auto base=uint8_t(action%10+25),variant=uint8_t(action/10);
    if(!output.hasMotion(base,variant))return false;
    CombatActionMotionRequest request{base,variant,4,state_.motion.playbackFlags|0x01000001u,
        state_.motion.attackSpeed*(context.halveMotionSpeed?.5f:1.f),blend,blend==0};
    if(!output.playMotion(request))return false;
    state_.motion.pendingPriority=4;state_.motion.completionFallback=1;
    state_.motion.observedOverrideCount=0;state_.motion.changed=true;
    state_.channels.action=action;
    if(state_.channels.target!=context.currentTarget)state_.channels.target=-1;
    state_.channels.steering=blend;return true;
}
void CombatActions::applyControl(const CombatActionPolicy& policy,const CombatActionContext& context,CombatActionOutput& output){
    auto& c=state_.channels;
    // Action+48/397980 queries motion availability before status eligibility.
    if(c.controlRestricted||!output.hasMotion(8,0)||!policy.controlAllowed(context.status))return;
    if(c.auxiliary||c.targeted)return;
    bool accepted=false;
    if(canTransition(policy,context,2)&&output.hasMotion(8,0)){
        CombatActionMotionRequest request{8,0,2,state_.motion.playbackFlags|0x81u,
            context.halveMotionSpeed?0.5f:1.f,c.controlMode==1?0.f:transitionBlend(2)};
        accepted=output.playMotion(request);
        if(accepted){state_.motion.pendingPriority=2;state_.motion.changed=true;state_.motion.completionFallback=1;}
    }
    if(accepted)c.controlRequested=true;
    cancelIntents(accepted,output);
}
void CombatActions::advanceControl(const CombatActionPolicy& policy,const CombatActionContext& context,CombatActionOutput& output){
    if(state_.controlDelay>0&&--state_.controlDelay==0)state_.controlActive=state_.controlDesired;
    if(state_.controlActive)applyControl(policy,context,output);
}
bool CombatActions::requestTargetAction(const CombatActionPolicy& policy,const CombatActionContext& context,CombatActionOutput& output){
    require(context.currentTarget>=-1,"Invalid native target-action handle");
    output.stopMovement();
    if(state_.channels.primary||state_.channels.auxiliary||!canTransition(policy,context,6))return false;
    cancelIntents(false,output);
    state_.channels.target=context.currentTarget;state_.channels.targeted=1;
    return true;
}
bool CombatActions::requestNormalAction(const CombatActionPolicy& policy,const CombatActionContext& context,
    int32_t action,const CombatTechniqueAction& technique,CombatActionOutput& output){
    require(action>=0&&action<=255,"Normal action selector outside certified concrete range");
    require(context.currentTarget>=-1,"Invalid native normal-action target");
    auto& c=state_.channels;
    if(c.auxiliary||c.targeted)return false;
    if(c.attackRequestLocked){c.followupRequested=true;return false;}
    const auto base=uint8_t(action%10+25),variant=uint8_t(action/10);
    require(technique.id==uint8_t(base+50*variant),"Normal action technique/motion identity mismatch");
    require(technique.metadata[6]<=255&&technique.metadata[7]<=255,"Invalid normal action metadata");
    const auto kind=technique.metadata[6];
    if(!policy.attackAllowed(context.status)&&(kind==0||kind==1||kind==10))return false;
    if(state_.motion.current==4){
        if(c.comboRequestLocked){c.followupRequested=true;return false;}
        // Only original automatic selector-1 is permitted to queue a combo;
        // this concrete-selector API follows39a150's rejection branch.
        return false;
    }
    if(!canTransition(policy,context,4)||c.primary)return false;
    if(!output.hasMotion(base,variant))return false;
    const bool immediate=context.currentTarget==-1||technique.metadata[7]==1||
        (kind!=0&&kind!=1)||c.attackApproachMode==2;
    require(!immediate,"Native direct normal-action playback convention is unresolved");
    require(c.counterWindowFrames<=0,"Native accepted-action counter notification is unresolved");
    if(c.attackApproachMode==0){
        CombatAttackApproachRequest request{action,context.currentTarget,-1,
            context.approachAdditionalFlag?11u:3u,1};
        if(!output.beginAttackApproach(request,technique))return false;
        c.primary=1;c.approachFrames=0;
    }else{
        c.primary=2;c.steering=std::numeric_limits<float>::max();
    }
    c.action=action;c.target=context.currentTarget;c.primaryMarker=false;
    return true;
}
CombatPrimaryResult CombatActions::advancePrimary(const CombatActionPolicy& policy,const CombatPrimaryContext& context,CombatActionOutput& output){
    if(context.actorLifecycle<4)return CombatPrimaryResult::Unchanged;
    auto& c=state_.channels;
    if(c.primary!=1&&c.primary!=2)return CombatPrimaryResult::Unchanged;
    require(context.action.currentTarget>=-1,"Invalid current primary-action target");
    auto cancel=[&]{cancelIntents(true,output);return CombatPrimaryResult::Cancelled;};
    auto meter=[&]{require(context.markedActionMeter.has_value(),"Missing marked-action meter observation");return *context.markedActionMeter;};
    if(c.primary==1){
        if(context.action.currentTarget!=c.target)return cancel();
        if(c.primaryMarker&&meter()<10)return cancel();
        require(context.locomotion.has_value(),"Missing primary-action locomotion observation");
        const auto& locomotion=*context.locomotion;
        if(!context.playerIdentityMatches){
            require(std::isfinite(context.elapsedFrames)&&context.elapsedFrames>=0,"Invalid primary-action frame delta");
            const float elapsed=(locomotion.contactFlags&1u)?c.approachFrames+context.elapsedFrames:0.f;
            require(std::isfinite(elapsed),"Primary-action blocked timer overflow");
            c.approachFrames=elapsed;
            if(elapsed>=180)return cancel(); // Source timeout CANCELS; it never launches an attack.
        }
        if(locomotion.active)return CombatPrimaryResult::Waiting;
        if(locomotion.result!=0)return cancel();
        c.steering=std::numeric_limits<float>::max();c.primary=2;
        return CombatPrimaryResult::Facing; // Source switch does not fall through.
    }
    if(c.target!=-1){
        require(context.target.has_value()&&context.target->actor==c.target,"Missing/mismatched primary-action target observation");
        if(context.target->inactiveResult!=1){
            require(context.target->absoluteFacingAngle.has_value(),"Missing primary-action facing observation");
            const float angle=*context.target->absoluteFacingAngle;
            require(std::isfinite(angle)&&angle>=0&&angle<=3.14159265359f,"Invalid primary-action facing angle");
            constexpr float threshold=.0872664600610733f; // Source bits3db2b8c2, STRICT comparison.
            if(!(angle<threshold))return CombatPrimaryResult::Waiting;
        }
    }
    require(c.action>=0&&c.action<=255,"Missing concrete primary action identity");
    if(c.primaryMarker&&c.action==10&&meter()<10)return cancel();
    if(!canTransition(policy,context.action,4))return cancel();
    // Marked action10 changes entry mode to255, whose source callback spends
    // a separately modified meter. Do not launch an animation that the real
    // state4 owner cannot commit yet, or accidentally accept a free attack.
    require(c.attackMode!=255&&!(c.primaryMarker&&c.action==10),"Native marked attack entry meter cost is unresolved");
    const float blend=transitionBlend(4);
    require(std::isfinite(blend)&&blend>=0&&blend<=65535,"Unsupported normal attack blend");
    const float speed=state_.motion.attackSpeed*(context.action.halveMotionSpeed?.5f:1.f);
    require(std::isfinite(speed)&&speed>=0&&speed<=1000,"Invalid adjusted normal attack rate");
    CombatActionMotionRequest request{uint8_t(c.action%10+25),uint8_t(c.action/10),4,
        state_.motion.playbackFlags|0x01000001u,speed,blend,false};
    if(!output.playMotion(request))return cancel();
    state_.motion.pendingPriority=4;state_.motion.changed=true;state_.motion.completionFallback=1;
    c.steering=2;c.primary=3;
    return CombatPrimaryResult::AttackSubmitted;
}
CombatPrimaryResult CombatActions::advanceTargetAction(const CombatActionPolicy& policy,const CombatActionContext& context,
    const std::optional<CombatPrimaryTarget>& target,CombatActionOutput& output){
    auto& c=state_.channels;
    if(c.targeted!=1)return CombatPrimaryResult::Unchanged;
    if(c.target!=-1){
        require(target&&target->actor==c.target,"Missing targeted-action observation");
        if(target->inactiveResult!=1){
            require(target->absoluteFacingAngle.has_value(),"Missing targeted-action facing observation");
            const auto angle=*target->absoluteFacingAngle;
            require(std::isfinite(angle)&&angle>=0&&angle<=3.14159265359f,"Invalid targeted-action angle");
            if(!(angle<.0872664600610733f)){
                c.steering=std::numeric_limits<float>::max();return CombatPrimaryResult::Waiting;
            }
        }
    }
    c.targeted=2;c.steering=-1;
    //392c20 uses speed1, not status-scaled attack speed, and no repeat bit.
    if(!canTransition(policy,context,6)||!output.hasMotion(10,0)||
       !output.playMotion({10,0,6,state_.motion.playbackFlags|1u,1,transitionBlend(6)})){
        cancelIntents(true,output);return CombatPrimaryResult::Cancelled;
    }
    state_.motion.pendingPriority=6;state_.motion.changed=true;state_.motion.completionFallback=1;
    return CombatPrimaryResult::AttackSubmitted;
}
CombatActionFacingStep CombatActions::advanceFacing(uint8_t committed,float elapsed){
    require(std::isfinite(elapsed)&&elapsed>=0,"Invalid action-facing frame delta");
    CombatActionFacingStep result;
    if(intentCategory(committed)==9)return result;
    auto& c=state_.channels;
    if(c.steering<0){result.resetOrientation=true;c.steering=0;}
    if(c.steering>0){
        result.ownsFacing=true;result.target=c.target;
        if(c.steering!=std::numeric_limits<float>::max())c.steering-=elapsed;
        if(c.steering<=0)c.steering=-1;
    }
    return result;
}
void CombatActions::refreshMotionOverride(uint32_t count){
    auto& motion=state_.motion;
    require(!(count<motion.observedOverrideCount&&motion.reblockOnOverrideDrop),"Native special completion reblock path is unresolved");
    motion.transitionLocked=false; //391ae4 clears the per-update lock before arbitration.
    if(count<motion.observedOverrideCount){
        motion.pendingPriority=motion.completionFallback;motion.completionFallback=255;
    }
    motion.observedOverrideCount=count;
}
}
