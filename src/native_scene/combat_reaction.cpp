#include "combat_reaction.h"
#include "combat_attack.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>

namespace radiata::scene {
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void validState(const CombatReactionState& s){
    for(float value:{s.timer194,s.timer19c,s.timer1a4,s.guardTimer2a0,s.holdFrames})
        require(std::isfinite(value),"Nonfinite native reaction timer");
}
void countdown(uint32_t& count,float& timer,float delta){
    if(timer!=std::numeric_limits<float>::max()&&timer>0){timer-=delta;if(timer<=0)count=0;}
}
void increment(uint32_t& count){if(count!=UINT32_MAX)++count;}
uint8_t side(float target,float attack){
    require(std::isfinite(target)&&std::isfinite(attack)&&std::abs(target)<=1e6f&&std::abs(attack)<=1e6f,
        "Invalid native reaction orientation");
    constexpr float pi=std::bit_cast<float>(0x40490fdbu),tau=std::bit_cast<float>(0x40c90fdbu);
    target=std::fmod(target,tau);if(target<0)target+=tau;
    attack=std::fmod(attack,tau);if(attack<0)attack+=tau;
    float difference=std::abs(target-attack);if(difference>pi)difference=tau-difference;
    return difference>std::bit_cast<float>(0x3fc90fdbu)?0:1;
}
bool sameMotion(const CombatActionMotionState& a,const CombatActionMotionState& b)noexcept{
    return std::tie(a.current,a.pendingPriority,a.alternate,a.transitionLocked,a.blocked,a.blendOverride,a.blendFromNeutral,
        a.blendFromNonzeroClip,a.previousExitBlend,a.currentClip,a.playbackFlags,a.attackSpeed,a.changed,a.completionFallback,
        a.observedOverrideCount,a.reblockOnOverrideDrop)==
        std::tie(b.current,b.pendingPriority,b.alternate,b.transitionLocked,b.blocked,b.blendOverride,b.blendFromNeutral,
        b.blendFromNonzeroClip,b.previousExitBlend,b.currentClip,b.playbackFlags,b.attackSpeed,b.changed,b.completionFallback,
        b.observedOverrideCount,b.reblockOnOverrideDrop);
}
bool sameChannels(const CombatActionChannels& a,const CombatActionChannels& b)noexcept{
    return std::tie(a.primary,a.secondary,a.auxiliary,a.targeted,a.target,a.steering,a.primaryMarker,a.attackMode,
        a.controlMode,a.controlVariant,a.controlRequested,a.controlRestricted,a.attackApproachMode,a.attackRequestLocked,
        a.comboRequestLocked,a.followupRequested,a.action,a.approachFrames,a.counterWindowFrames)==
        std::tie(b.primary,b.secondary,b.auxiliary,b.targeted,b.target,b.steering,b.primaryMarker,b.attackMode,
        b.controlMode,b.controlVariant,b.controlRequested,b.controlRestricted,b.attackApproachMode,b.attackRequestLocked,
        b.comboRequestLocked,b.followupRequested,b.action,b.approachFrames,b.counterWindowFrames);
}
}
void CombatReactionState::advance(float delta,std::optional<uint8_t> geometryState){
    validState(*this);require(std::isfinite(delta)&&delta>=0&&delta<=1e6f,"Invalid native reaction tick delta");
    //3990b8 and399140..248. The coordinator hold has its own earlier update.
    if(guardTimer2a0>0)guardTimer2a0-=delta;
    countdown(normalCount190,timer194,delta);countdown(guardCount198,timer19c,delta);
    countdown(airborneCount1a0,timer1a4,delta);
    // An absent geometry component skips this reset entirely.
    if(geometryState&&(*geometryState<2||*geometryState>=7)){airborneCount1a0=0;timer1a4=0;}
}
std::array<float,2> combatReactionAngles(CombatTargetPosition attacker,CombatTargetPosition target,Vec4 q){
    for(float value:{attacker.x,attacker.y,attacker.z,target.x,target.y,target.z})require(std::isfinite(value),"Invalid reaction actor position");
    float norm=0;for(float value:q){require(std::isfinite(value),"Invalid reaction actor orientation");norm+=value*value;}
    require(std::isfinite(norm)&&std::abs(norm-1.f)<=.001f,"Reaction orientation must preserve source unit quaternion");
    const auto [x,y,z,w]=q;
    // Same original1ea360/VU720 matrix as primary-facing, including passive
    // orientation and the mixed-axis plus sign. Do not normalize the input.
    const float row1z=2.f*y*z+2.f*w*x,row2x=2.f*x*z+2.f*w*y,row2z=(1.f-2.f*x*x)-2.f*y*y;
    const float cosine=std::cos(-std::asin(std::clamp(row1z,-1.f,1.f)));
    float heading=0;if(cosine!=0){heading=std::acos(std::clamp(row2z/cosine,-1.f,1.f));if(row2x*cosine>0)heading=-heading;}
    const float dx=target.x-attacker.x,dz=target.z-attacker.z;
    require(std::isfinite(dx)&&std::isfinite(dz),"Reaction actor displacement overflow");
    return {heading,std::atan2(dx,dz)};
}
namespace {
void validateImpulse(const CombatGroundImpulseState& s,const CombatGroundImpulseContext& c){
    for(const auto& vector:{s.velocity,s.integral,s.displacement})for(float value:vector)
        require(std::isfinite(value)&&std::abs(value)<=1e8f,"Invalid native impulse vector");
    require(std::isfinite(s.fractionalTicks)&&s.fractionalTicks>=0&&s.fractionalTicks<1,
        "Invalid native impulse clock");
    require(std::isfinite(c.mass)&&c.mass>=0&&c.mass<=1e8f&&std::isfinite(c.drag)&&std::abs(c.drag)<=1e6f,
        "Invalid native impulse physical properties");
    require(c.geometryState<=1&&!c.ownerMovementBlocked&&!(s.flags&0x20),
        "Untranslated airborne/blocked/frozen physical impulse state");
    require(s.velocity[1]==0,"Grounded impulse cannot discard live vertical velocity");
}
void stepImpulseVelocity(Vec3& v,float physicalDrag,bool ground){
    if(ground){v[0]*=std::bit_cast<float>(0x3f3d70a4u);v[2]*=std::bit_cast<float>(0x3f3d70a4u);}
    else{
        const float scaled=std::bit_cast<float>(0x3991a2b4u)*std::bit_cast<float>(0x44752a8fu);
        v[1]+=2.f*scaled; //2b2180..1ac; source gravity global370ae0.
    }
    const float square=(v[0]*v[0]+v[1]*v[1])+v[2]*v[2];
    const float dragProduct=physicalDrag*square;
    const float dragScaled=std::bit_cast<float>(0x3e428f5cu)*dragProduct;
    const float drag=std::bit_cast<float>(0x3991a2b4u)*dragScaled;
    const float factor=std::max(1.f-drag,0.f);
    for(float& value:v)value*=factor;
    const float length=std::sqrt((v[0]*v[0]+v[1]*v[1])+v[2]*v[2]);
    if(length<.05f){v[0]=0;v[2]=0;}
}
float recoilPhaseSpeed(const CombatScriptedRecoil& s,float drag){
    if(s.geometryState<2||s.geometryState>5)return 1;
    auto p=s.position,v=s.impulse.velocity;uint32_t steps=0;
    //2b2660 is a look-ahead integration of COPIES. Rising stops at velocityY0;
    // falling stops at floorY0. It does not consume the live impulse or RNG.
    while((s.geometryState==2||s.geometryState==4)?v[1]<0:p[1]<0){
        for(size_t axis=0;axis<3;++axis)p[axis]+=v[axis];
        stepImpulseVelocity(v,drag,false);
        require(++steps<=4096,"Native recoil phase prediction exceeded budget");
    }
    return s.phaseLengths[s.geometryState-2]/float(std::max(steps,1u));
}
}
CombatGroundImpulsePlan prepareCombatGroundImpulse(const CombatTechniqueParameter& p,float yaw,float modifier,
        const CombatGroundImpulseContext& context,const CombatGroundImpulseState& state){
    validateImpulse(state,context);
    require(std::isfinite(p.extent10)&&std::abs(p.extent10)<=1e6f&&p.angle06<=65535&&
        std::isfinite(yaw)&&std::abs(yaw)<=1e6f&&std::isfinite(modifier)&&std::abs(modifier)<=1e6f,
        "Invalid native impulse source parameters");
    CombatGroundImpulsePlan plan;plan.before=state;plan.after=state;plan.yaw=yaw;
    plan.pitch=-float(p.angle06)*std::bit_cast<float>(0x3c8efa35u);
    plan.force=std::min(p.extent10,10.f)*20.f;
    if(plan.force>std::bit_cast<float>(0x3a83126fu))plan.force+=20.f*modifier;
    // Zero mass marks pending skip, which39b510/2b2ab0 clears without replacing
    // the existing velocity/integral. It is not zeroing the prior motion.
    if(context.mass==0){plan.after.flags=uint8_t(plan.after.flags&~0x10u);return plan;}
    // Source1e8e60 returns sin/cos pairs. The polar source direction has +Z
    // forward, then yaw sends X=sin(yaw)*horizontal. Ground consumption clearsY.
    const float horizontal=std::cos(-plan.pitch)*plan.force;
    const float inverseMass=1.f/context.mass;
    plan.after.velocity={std::sin(yaw)*horizontal*inverseMass,0,std::cos(yaw)*horizontal*inverseMass};
    for(float value:plan.after.velocity)require(std::isfinite(value)&&std::abs(value)<=1e8f,"Native impulse velocity overflow");
    //2b2cc0 sets pending3 and world-direction2.2b2ab0 clears3, copies2->1.
    plan.after.flags=uint8_t((state.flags&~uint8_t(0x1e))|6);
    plan.after.integral={0,0,0};plan.after.fractionalTicks=0;
    // Source displacement10 is NOT cleared until the next physical update.
    plan.applied=true;return plan;
}
Vec3 advanceCombatGroundImpulse(CombatGroundImpulseState& state,const CombatGroundImpulseContext& context,float delta){
    validateImpulse(state,context);require(std::isfinite(delta)&&delta>=0&&delta<=1024,"Invalid native impulse delta");
    auto next=state;const auto previous=next.integral;next.fractionalTicks+=delta;
    const uint32_t steps=uint32_t(next.fractionalTicks); // EE CVT.W.S truncates this nonnegative finite range.
    for(uint32_t i=0;i<steps;++i){
        for(size_t axis=0;axis<3;++axis)next.integral[axis]+=next.velocity[axis];
        //2b2140 ground mode1. Preserve each source single-precision operation.
        stepImpulseVelocity(next.velocity,context.drag,true);
        next.fractionalTicks-=1.f;
    }
    for(size_t axis=0;axis<3;++axis)next.displacement[axis]=next.integral[axis]-previous[axis];
    validateImpulse(next,context);state=next;return next.displacement;
}
CombatGroundImpulseState prepareCombatScriptGroundVelocity(Vec3 local,float yaw,const CombatGroundImpulseContext& context){
    for(float v:local)require(std::isfinite(v)&&std::abs(v)<=1e6f,"Invalid native script velocity");
    require(std::isfinite(yaw)&&std::abs(yaw)<=1e6f&&local[1]==0,"Untranslated vertical script velocity");
    CombatGroundImpulseState result;
    //2b2f34..54: X'=X*cos(yaw)+Z*sin(yaw), Z'=-X*sin(yaw)+Z*cos(yaw).
    const float sine=std::sin(yaw),cosine=std::cos(yaw);
    result.velocity={local[0]*cosine+local[2]*sine,0,-local[0]*sine+local[2]*cosine};
    // The certified script control2 sets pending direction2; consuming it
    // copies2->1 and clears pending3, resetting the integral and fraction.
    result.flags=6;validateImpulse(result,context);return result;
}
void validateCombatScriptPhysicalState(const CombatGroundImpulseState& state,const CombatGroundImpulseContext& context){
    require(context.geometryState<=6,"Untranslated scripted physical state");
    auto ground=state;auto c=context;ground.velocity[1]=0;c.geometryState=0;
    validateImpulse(ground,c);
    require(std::isfinite(state.velocity[1])&&std::abs(state.velocity[1])<=1e8f,"Invalid scripted vertical velocity");
    require(context.geometryState>=2||state.velocity[1]==0,"Grounded scripted owner retained vertical speed");
}
CombatScriptedRecoil prepareCombatImpactRecoil(const CombatGroundImpulsePlan& plan,float first,
        std::array<float,4> ends,const CombatGroundImpulseContext& context,float relativeHeight,unsigned airborneHits){
    require(plan.applied&&context.mass>0&&context.geometryState==0,"Invalid contact fall impulse");
    CombatScriptedRecoil result;
    result.impulse=plan.after;
    // 39c690..790: scale successive airborne hits before mass, not
    // successive strikes against a grounded opponent.
    constexpr float factors[]{1,.9f,.7f,.6f,.5f,.4f};
    const float factor=airborneHits<std::size(factors)?factors[airborneHits]:0;
    result.impulse.velocity[0]*=factor;result.impulse.velocity[2]*=factor;
    const float vertical=std::sin(plan.pitch)*plan.force*factor/context.mass;
    if(vertical>=0&&relativeHeight>=0)return result; // No upward force; play the authored fall at 1x.
    result.position[1]=relativeHeight;
    result.impulse.velocity[1]=vertical;
    result.geometryState=vertical<0?2:3;
    auto active=context;active.geometryState=result.geometryState;
    validateCombatScriptPhysicalState(result.impulse,active);
    const bool bounce=ends[2]!=-1||ends[3]!=-1;
    if(!bounce)result.impulse.flags&=~uint8_t(2);
    for(size_t i=0;i<4;++i){
        if(!bounce&&i>=2){result.phaseLengths[i]=1;continue;}
        require(ends[i]>first&&ends[i]-first<=65535,"Invalid contact fall phase");
        result.phaseLengths[i]=ends[i]-first;first=ends[i];
    }
    result.motionSpeed=recoilPhaseSpeed(result,context.drag);
    return result;
}
CombatScriptedRecoil prepareCombatScriptedRecoil(Vec3 local,float yaw,Vec3 position,float first,
        std::array<float,4> ends,const CombatGroundImpulseContext& context,uint32_t flags,float last){
    require((flags&0x20000u)&&!(flags&0x80000u),"Scripted recoil needs certified physical movement/flat floor");
    require(context.geometryState<=1&&std::isfinite(local[1])&&local[1]<0&&local[1]>=-1000,
        "Scripted recoil requires a grounded rising impulse");
    for(float value:position)require(std::isfinite(value)&&std::abs(value)<=1e6f,"Invalid scripted recoil position");
    require(position[1]<=0&&std::isfinite(first)&&first>=-65535&&first<=65535,"Invalid recoil floor/pose origin");
    require(std::isfinite(last)&&last>=0&&last<=65535&&ends.back()<=last,"Recoil phase exceeds resident motion range");
    CombatScriptedRecoil result;result.position=position;auto horizontal=local;horizontal[1]=0;
    result.impulse=prepareCombatScriptGroundVelocity(horizontal,yaw,context);result.impulse.velocity[1]=local[1];result.geometryState=2;
    for(size_t i=0;i<4;++i){require(std::isfinite(ends[i])&&ends[i]>first&&ends[i]<=65535,"Invalid authored recoil phase range");
        result.phaseLengths[i]=ends[i]-first;first=ends[i];}
    result.motionSpeed=recoilPhaseSpeed(result,context.drag);return result;
}
void advanceCombatScriptedRecoil(CombatScriptedRecoil& state,const CombatGroundImpulseContext& context,float delta){
    auto c=context;c.geometryState=state.geometryState;validateCombatScriptPhysicalState(state.impulse,c);
    require(state.geometryState<=5&&std::isfinite(state.motionSpeed)&&state.motionSpeed>0&&state.motionSpeed<=65535,"Invalid scripted recoil phase");
    for(float value:state.position)require(std::isfinite(value)&&std::abs(value)<=1e8f,"Invalid scripted recoil anchor");
    for(float value:state.phaseLengths)require(std::isfinite(value)&&value>0&&value<=65535,"Invalid scripted recoil phase length");
    require(std::isfinite(delta)&&delta>=0&&delta<=1024,"Invalid scripted recoil delta");
    auto next=state;const auto previous=next.impulse.integral;next.impulse.fractionalTicks+=delta;
    const auto steps=uint32_t(next.impulse.fractionalTicks);
    for(uint32_t i=0;i<steps;++i){
        const auto delta=next.impulse.velocity;
        for(size_t axis=0;axis<3;++axis)next.impulse.integral[axis]+=delta[axis];
        // The previous landing flag affects one physical step, then2b1be0
        // clears it AFTER movement. Clearing it before integration loses the
        // source's single grounded-drag step at the start of the bounce.
        stepImpulseVelocity(next.impulse.velocity,context.drag,next.geometryState<2||(next.impulse.flags&1));
        if((next.geometryState==2||next.geometryState==4)&&next.impulse.velocity[1]>=0){
            ++next.geometryState;
            //2b22a0 changes phase before28ae60 applies this frame's delta to
            // the actor anchor, so prediction intentionally uses the old Y.
            next.motionSpeed=recoilPhaseSpeed(next,context.drag);
        }
        for(size_t axis=0;axis<3;++axis)next.position[axis]+=delta[axis];
        next.impulse.flags&=~uint8_t(1);
        //2b1d70..1e30: first landing bounces exactly once for control2;
        // second landing stops the physical owner through2b24d0(state0).
        if(-next.position[1]<std::bit_cast<float>(0x3dcccccdu)&&(next.geometryState==3||next.geometryState==5)){
            ++next.landings;next.impulse.velocity[0]*=.5f;next.impulse.velocity[2]*=.5f;
            if(next.geometryState==3&&(next.impulse.flags&2)){next.impulse.velocity[1]*=-.5f;next.geometryState=4;}
            else{next.impulse.velocity={};next.geometryState=0;}
            next.motionSpeed=recoilPhaseSpeed(next,context.drag);
            next.impulse.flags|=1;
        }
        next.impulse.fractionalTicks-=1;
    }
    for(size_t axis=0;axis<3;++axis)next.impulse.displacement[axis]=next.impulse.integral[axis]-previous[axis];
    if(next.geometryState==0)next.impulse.displacement={}; //2b24d0 resets the outgoing delta on landing.
    c.geometryState=next.geometryState;validateCombatScriptPhysicalState(next.impulse,c);state=next;
}
CombatNormalReactionPlan prepareNormalCombatReaction(const CombatContactResult& contact,const CombatTechniqueParameter& p,
        const CombatNormalReactionContext& context,const CombatReactionState& state){
    validState(state);CombatNormalReactionPlan plan;plan.countersAfter=state;
    if(contact.rejection!=CombatContactRejection::None)return plan;
    require(contact.hit.has_value()&&contact.hit->accepted,"Missing accepted native contact result");
    const auto& hit=*contact.hit;
    require(p.damageKind==1&&p.flags02<=255&&p.property18<=65535&&p.resource04<=65535&&p.property03<=255&&
        std::all_of(p.effects.begin(),p.effects.end(),[](uint32_t value){return value==0;}),"Untranslated normal reaction parameter");
    require(!context.airborne,"Native airborne normal reaction is unresolved");
    plan.accepted=true;plan.missed=hit.missed;plan.damageKind=uint8_t(p.damageKind);plan.computedDamage=hit.computedDamage;
    if(hit.missed){plan.sound=CombatReactionSoundRequest{17,220,64};return plan;}
    require((hit.hp.died&&hit.target.hp==0)||(!hit.hp.died&&hit.target.hp>0),"Inconsistent lethal hit result");
    require(hit.computedDamage>=0&&hit.target.stats.maxHp>0,"Invalid normal reaction damage/HP");
    require(contact.initialReaction<=1,"Native knockdown/guard reaction is unresolved");
    auto kind=contact.initialReaction;
    //39bec0..bf58 uses calculated damage BEFORE HP protection, not hpLost.
    if(!context.rootAttackerStatus80&&kind==1&&float(hit.computedDamage)<.05f*float(hit.target.stats.maxHp))kind=0;
    if(hit.hp.died){
        //39c3a0..400: no generic HP==0 victory. The selected actor must play
        // its actual16/17 fallback; a dedicated19 death has another lifecycle.
        plan.kind=CombatNormalReactionKind::LethalKnockdown;plan.recordKind=5;
        plan.preferredVariant=side(context.targetYaw,context.attackDirectionYaw);
        plan.knockdownYaw=context.attackDirectionYaw+(plan.preferredVariant==0?std::bit_cast<float>(0x40490fdbu):0.f);
    }else plan.kind=CombatNormalReactionKind(kind);
    if(!hit.hp.died&&kind==1){
        //39c7d0..858: with grounded physical geometry, ordinary kind1 stays
        // ordinary only when the policy object's word4 bit1 is set. Otherwise
        // source promotes to knockdown2 (or suppresses viaAction2c1). Neither
        // branch may be silently represented by a stagger. Physical-component
        // absence skips the entire force/policy block39c638..898.
        if(context.targetGeometryPresent)require(context.targetGeometryFlags.has_value()&&
            (*context.targetGeometryFlags&2u),"Unresolved grounded reaction geometry policy");
        plan.preferredVariant=side(context.targetYaw,context.attackDirectionYaw);
        //39caa8 signed SLTI; a negative/sentinel index would address unrelated
        // source data. Do not turn malformed live state into an invented row.
        require(state.normalCount190<=INT32_MAX,"Invalid native stagger table index");
        const auto row=combatStaggerTiming(state.normalCount190);
        plan.blendFrames=float(row.blend);plan.holdFrames=float(row.blend+row.hold);plan.exitBlendFrames=float(row.exit);
    }
    if(hit.criticalApplied)plan.effect=CombatReactionEffectRequest{5,0,0};
    else if(p.resource04&&p.property03)plan.effect=CombatReactionEffectRequest{0,p.resource04,p.property03};
    if(p.property18!=65535)plan.sound=CombatReactionSoundRequest{p.property18,112,64};
    //39d490..d530: even zero/protected damage refreshes this counter. Misses
    // skipped this entire branch at39d310. Guard and airborne remain separate.
    plan.countersAfter.timer194=75;increment(plan.countersAfter.normalCount190);
    return plan;
}
CombatReactions::CombatReactions(CombatActions& actions,CombatTravelTransition& category,CombatReactionState& state)
    :actions_(actions),category_(category),state_(state){validState(state);category_.bindMotionCoordinator(actions_.motionCoordinator());}
const CombatActionMotionState& CombatReactions::motionCoordinator()const noexcept{return actions_.motionCoordinator();}
void CombatReactions::bindAttackTransition(CombatAttackTransition& attack,CombatAttackTransitionHost& host){
    require(&attack.motionCoordinator()==&actions_.motionCoordinator()&&&attack.categoryOwner()==&category_,
        "Reaction interruption must share the actual attack coordinator/category");
    require(!attack_||attack_==&attack,"Reaction attack owner cannot be rebound");
    attack_=&attack;attackHost_=&host;
}
CombatReactionSubmission CombatReactions::prepareRequest(const CombatNormalReactionPlan& plan,const CombatActionPolicy& policy,
        const CombatActionContext& context,const CombatReactionOutput& output)const{
    validState(state_);CombatReactionSubmission submission;submission.owner_=this;submission.before_=actions_.state();
    submission.beforeCategory_=category_.state();submission.beforeReaction_=state_;
    const bool lethal=plan.kind==CombatNormalReactionKind::LethalKnockdown;
    require(plan.recordKind==(lethal?5:3),"Reaction record kind must be resolved by native submission");
    submission.outcome_.recordKind=plan.recordKind;
    if(!plan.accepted||plan.missed||plan.kind==CombatNormalReactionKind::None||(!lethal&&plan.holdFrames==0))return submission;
    require(lethal||(plan.kind==CombatNormalReactionKind::Stagger&&plan.preferredVariant<=1&&plan.blendFrames>0&&
        std::isfinite(plan.holdFrames)&&plan.holdFrames>0&&std::isfinite(plan.exitBlendFrames)&&plan.exitBlendFrames>=0),
        "Invalid native stagger plan");
    auto& motion=actions_.motionCoordinator();
    const uint8_t requested=lethal?16:15;
    if(lethal)require(plan.preferredVariant<=1&&std::isfinite(plan.knockdownYaw)&&
        !output.hasReactionMotion(19,0),"Dedicated death motion/removal needs its native lifecycle");
    if(!actions_.canTransition(policy,context,requested)){
        submission.outcome_.result=CombatReactionRequestResult::PermissionDenied;return submission;
    }
    require(motion.current==1||motion.current==2||motion.current==3||motion.current==4||motion.current==6||motion.current==15,"Native knockdown interruption is unresolved");
    if(motion.current==4){
        require(attack_&&attackHost_,"Attack interruption requires its exit owner");
        if(!attack_->prepare(requested,{},*attackHost_)){
            submission.outcome_.result=CombatReactionRequestResult::OutputRejected;return submission;
        }
    }
    require((motion.playbackFlags&~7u)==0,"Unsupported native reaction playback flags");
    uint8_t variant=plan.preferredVariant;
    const uint8_t base=lethal?16:24;
    if(!output.hasReactionMotion(base,variant)){variant^=1;
        if(!output.hasReactionMotion(base,variant)){submission.outcome_.result=CombatReactionRequestResult::MissingMotion;return submission;}}
    if(lethal){
        //3922f0: force a full knockdown, append the authored downed loop. The
        // direct-owner count2->1 stages state17; elapsed time does not do so.
        require(output.hasReactionMotion(17,variant),"Missing authored downed loop for lethal fallback");
        const float rate=context.halveMotionSpeed?.5f:1.f;
        submission.batch_.motion=CombatActionMotionRequest{16,variant,16,motion.playbackFlags|0x01000001u,rate,4,false,0,0};
        const float followBlend=motion.blendOverride||motion.blendFromNeutral||
            (motion.blendFromNonzeroClip&&motion.currentClip!=0)?8.f:0.f;
        submission.batch_.queuedMotion=CombatActionMotionRequest{17,variant,16,motion.playbackFlags|0x80u,rate,followBlend,true,0,0};
        submission.batch_.knockdownYaw=plan.knockdownYaw;
        submission.requested_=16;submission.fallback_=17;
    }else submission.batch_.motion=CombatActionMotionRequest{24,variant,15,motion.playbackFlags|0x81u,
        context.halveMotionSpeed?.5f:1.f,plan.blendFrames,false,0,1};
    const auto& channels=actions_.state_.channels;
    submission.batch_.stopLocomotion=channels.primary||(channels.secondary>0&&channels.secondary<5);
    if(!output.canApplyReaction(submission.batch_)){submission.outcome_.result=CombatReactionRequestResult::OutputRejected;return submission;}
    submission.hold_=plan.holdFrames;submission.exitBlend_=plan.exitBlendFrames;
    submission.outcome_={CombatReactionRequestResult::Submitted,4};return submission;
}
bool CombatReactions::canCommitRequest(const CombatReactionSubmission& s)const noexcept{
    const auto& current=actions_.state();const auto& before=s.before_;
    return s.owner_==this&&sameMotion(current.motion,before.motion)&&sameChannels(current.channels,before.channels)&&
        current.controlActive==before.controlActive&&current.controlDesired==before.controlDesired&&current.controlDelay==before.controlDelay&&
        category_.state()==s.beforeCategory_&&state_==s.beforeReaction_;
}
CombatReactionRequestOutcome CombatReactions::commitRequest(const CombatReactionSubmission& s,CombatReactionOutput& output)noexcept{
    if(!canCommitRequest(s))return {CombatReactionRequestResult::OutputRejected,3};
    if(s.outcome_.result!=CombatReactionRequestResult::Submitted)return s.outcome_;
    output.commitReaction(s.batch_);
    auto& motion=actions_.motionCoordinator();motion.pendingPriority=s.requested_;motion.completionFallback=s.fallback_;
    motion.changed=true;motion.observedOverrideCount=0;motion.previousExitBlend=s.exitBlend_;state_.holdFrames=s.hold_;
    //39cb18->397d30(full=1), after successful direct motion submission.
    auto& channels=actions_.state_.channels;bool clearTarget=false;
    if(channels.primary){channels.primary=0;channels.primaryMarker=false;clearTarget=true;}
    if(channels.secondary>0&&channels.secondary<5){channels.secondary=0;clearTarget=true;}
    if(channels.auxiliary){channels.auxiliary=0;clearTarget=true;}
    if(channels.targeted){channels.targeted=0;clearTarget=true;}
    if(clearTarget){channels.steering=-1;channels.target=-1;}
    return s.outcome_;
}
CombatReactionRequestOutcome CombatReactions::request(const CombatNormalReactionPlan& plan,const CombatActionPolicy& policy,
        const CombatActionContext& context,CombatReactionOutput& output){
    return commitRequest(prepareRequest(plan,policy,context,output),output);
}
bool CombatReactions::commitPending(CombatReactionOutput& output){
    auto& motion=actions_.motionCoordinator();const uint8_t requested=motion.pendingPriority;
    if(requested!=15&&requested!=16&&requested!=17)return false;
    const bool downed=requested==17;
    require(downed?(motion.current==16&&motion.observedOverrideCount==1):
        (motion.current==1||motion.current==2||motion.current==3||motion.current==4||motion.current==6||motion.current==15),"Untranslated native reaction transition");
    if(motion.current!=requested){
        CombatReactionBatch batch;batch.transition=CombatReactionTransition{motion.current,requested,std::numeric_limits<float>::max(),true};
        if(!output.canApplyReaction(batch))return false;
        std::optional<CombatAttackTransitionPlan> exit;
        if(motion.current==4){
            require(attack_&&attackHost_,"Attack interruption lost its exit owner");
            exit=attack_->prepare(requested,{},*attackHost_);
            if(!exit||!attack_->canCommit(*exit))return false;
        }
        output.commitReaction(batch);
        if(exit)require(attack_->commit(*exit,*attackHost_),"Prevalidated attack interruption rejected");
        if(motion.current==2){state_.guardCount198=0;state_.timer19c=0;} //3971f0..204.
        auto next=category_.state();if(!category_.player_){next.retainedCategory=0;next.resumeState=255;}
        next.outputCategory=requested==15?8:requested==16?9:10;
        next.facingTolerance=std::numeric_limits<float>::max();next.transitionMarker=0;category_.applyState(next);
    }
    motion.current=requested;motion.pendingPriority=255;motion.blendOverride=false;return true;
}
CombatReactionAdvance CombatReactions::advanceHold(float delta,const CombatReactionPlaybackObservation& current,
        const CombatActionContext& context,CombatReactionOutput& output){
    validState(state_);require(std::isfinite(delta)&&delta>=0&&delta<=1e6f,"Invalid stagger hold delta");
    if(state_.holdFrames<=0)return CombatReactionAdvance::Nothing;
    auto& motion=actions_.motionCoordinator();require(motion.current==15||motion.pendingPriority==15,"Stagger hold lost its action owner");
    const float next=state_.holdFrames-delta;
    if(next>0){state_.holdFrames=next;return CombatReactionAdvance::Waiting;}
    //391af8..b64 restarts actual current clip at0, full end, no loop, no blend.
    // It samples current rate and again passes391a10, so slow status can halve
    // an already-adjusted rate. Do not replace this with authored speed1.
    require(current.baseClip==24&&current.variant<=1&&(current.flags&~0x01000007u)==0&&
        std::isfinite(current.speed)&&current.speed>=0&&current.speed<=1000,"Unresolved stagger release playback observation");
    CombatReactionBatch batch;
    batch.motion=CombatActionMotionRequest{current.baseClip,current.variant,15,current.flags|0x01000001u,
        context.halveMotionSpeed?current.speed*.5f:current.speed,0,true,0,0};
    if(!output.canApplyReaction(batch))return CombatReactionAdvance::OutputRejected;
    output.commitReaction(batch);state_.holdFrames=0;motion.observedOverrideCount=0;
    return CombatReactionAdvance::Released;
}
bool CombatReactions::commitRecovery(CombatReactionOutput& output){
    auto& motion=actions_.motionCoordinator();if(motion.pendingPriority!=1)return false;
    require(motion.current==15&&motion.observedOverrideCount==0&&state_.holdFrames<=0,
        "Native stagger recovery before actual playback completion");
    require(!motion.blocked&&!motion.reblockOnOverrideDrop&&!motion.blendFromNonzeroClip&&(motion.playbackFlags&~7u)==0,
        "Native special stagger recovery is unresolved");
    CombatReactionBatch batch;batch.transition=CombatReactionTransition{15,1,category_.authoredTolerance_,false};
    batch.returnToIdle=true;batch.idleFlags=motion.playbackFlags;
    if(!output.canApplyReaction(batch))return false;
    output.commitReaction(batch);
    auto next=category_.state();if(!category_.player_){next.retainedCategory=next.outputCategory;next.resumeState=15;}
    next.outputCategory=1;next.facingTolerance=category_.authoredTolerance_;next.transitionMarker=0;category_.applyState(next);
    motion.current=1;motion.pendingPriority=255;motion.blendOverride=false;return true;
}
}
