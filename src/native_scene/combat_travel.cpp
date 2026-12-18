#include "combat_travel.h"
#include "combat_reaction.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void capabilities(const std::array<uint8_t,5>& values){
    for(auto value:values)require((value&~31u)==0&&(value&3u)<=2,"Invalid native travel capability");
}
void coordinator(const CombatActionMotionState& motion){
    // Reuse the shared action owner's complete coordinator validation.
    CombatActionState state;state.motion=motion;(void)CombatActions(state);
}
}
CombatTravel::CombatTravel(CombatActionMotionState& shared,CombatTravelProfile profile)
    :coordinator_(shared),profile_(profile){
    coordinator(shared);capabilities(profile.capabilities);
    require(std::isfinite(profile.facingRate)&&profile.facingRate>=0&&profile.facingRate<=3.14159265359f,
        "Unsupported selected-model native facing rate");
}
uint8_t combatTravelVariant(uint8_t status,const std::array<uint8_t,5>& available){
    capabilities(available);uint8_t variant=status==4?1:status==2?2:status==9?3:0;
    if(!(available[variant]&3u))variant=0;return variant;
}
float combatTravelSpeed(float magnitude,const CombatTravelContext& context){
    require(std::isfinite(magnitude)&&magnitude>0,"Invalid native travel direction magnitude");
    float speed=std::max(magnitude,.7f);
    int modifier=std::min(int(context.speedModifier),50);
    if(context.playerIdentityMatches&&modifier==0)modifier=20;
    if(modifier!=0)speed*=float(100+modifier)/100.f;
    if(context.status==1||context.slowEffectCount>0)speed*=.5f;
    require(std::isfinite(context.pace.stride)&&context.pace.stride>0,"Invalid native stride multiplier");
    speed*=context.pace.stride;
    require(std::isfinite(speed),"Nonfinite adjusted native travel speed");return speed;
}
std::optional<float> combatTravelRate(float requested,float primary,float secondary){
    require(std::isfinite(requested)&&std::isfinite(primary)&&std::isfinite(secondary),"Nonfinite native travel rate input");
    const float rate=primary!=0?primary:secondary!=0?secondary:requested;
    if(rate==0)return {}; // Original zero is NO override, never a native pause.
    require(rate>0&&rate<=1000,"Unsupported native travel playback rate");return rate;
}
namespace {
std::optional<float> stateMapBlend(const CombatActionMotionState& motion,uint8_t requested){
    coordinator(motion);float blend=0;
    if(motion.blendOverride)blend=8;
    else if(motion.current==15)blend=motion.previousExitBlend;
    else if(requested==1&&motion.current==17)blend=15;
    else if(requested==1&&(motion.current==2||(motion.currentClip&255u)%50==8))blend=5;
    else if(requested==3&&motion.current==2)blend=4;
    else if(motion.current==9)blend=6;
    else if(motion.current==5)blend=10;
    else if(motion.blendFromNeutral||(motion.blendFromNonzeroClip&&motion.currentClip!=0))blend=8;
    // The source mapper converts to an integer and stores a byte. Certified
    // coordinator constants are integral; reject fractional/wrapping policies
    // until their conversion contract is explicitly connected.
    require(std::isfinite(blend)&&blend>=0&&blend<=255&&blend==std::floor(blend),"Unsupported native travel transition blend");
    // Source writes FLT_MAX for zero, which leaves mapper-selected blend alone
    // (2bd4c8..d4). It does NOT force a zero-tick transition.
    return blend==0?std::optional<float>{}:blend;
}
}
std::optional<float> combatTravelBlend(const CombatActionMotionState& motion){return stateMapBlend(motion,3);}
std::optional<float> combatIdleBlend(const CombatActionMotionState& motion){return stateMapBlend(motion,1);}
CombatTravelRequestResult CombatTravel::requestDirection(const CombatTargetPosition& direction,
    const CombatActionPolicy& policy,const CombatTravelContext& context,CombatTravelOutput& output){
    coordinator(coordinator_);
    require(std::isfinite(direction.x)&&std::isfinite(direction.y)&&std::isfinite(direction.z),"Invalid native combat travel direction");
    require(context.facingTarget==CombatFacingTarget::None||context.facingTarget==CombatFacingTarget::DirectTransform||
        context.facingTarget==CombatFacingTarget::TurnController,"Invalid native combat facing target");
    // Match the source's planar float operations, including rejection rather
    // than overflowing into an invented unit-length direction.
    const float squared=direction.x*direction.x+direction.z*direction.z;
    require(std::isfinite(squared),"Native combat direction magnitude overflow");
    const float magnitude=std::sqrt(squared);
    if(magnitude<=0)return CombatTravelRequestResult::NoDirection;
    if(context.facingAllowed&&context.facingTarget!=CombatFacingTarget::None){
        CombatTravelBatch batch;CombatTravelFacing face;face.yaw=std::atan2(direction.x,direction.z);
        if(context.facingTarget==CombatFacingTarget::TurnController){
            require(std::isfinite(context.pace.turn)&&context.pace.turn>0,"Invalid native turn multiplier");
            face.maximumRadians=std::min(3.14159265359f,profile_.facingRate*context.pace.turn);
        }
        batch.facing=face;
        if(!output.applyTravel(batch))return CombatTravelRequestResult::OutputRejected;
    }
    CombatActionState snapshot;snapshot.motion=coordinator_;
    CombatActionContext permission;permission.appearanceState=context.appearanceState;
    if(!CombatActions(snapshot).canTransition(policy,permission,3))return CombatTravelRequestResult::PermissionDenied;
    const auto variant=combatTravelVariant(context.status,profile_.capabilities);
    require(variant==0,"Native combat status-variant travel graph is not implemented");
    require((profile_.capabilities[0]&3u)!=0,"Selected native combat bank has no normal travel graph");
    const uint32_t flags=coordinator_.playbackFlags|0x40u;
    require((flags&~0x47u)==0,"Unsupported native combat travel playback flags");
    pending_=CombatTravelPending{variant,flags,combatTravelSpeed(magnitude,context)};
    coordinator_.pendingPriority=3;coordinator_.changed=true;coordinator_.completionFallback=1;
    return CombatTravelRequestResult::Staged;
}
namespace {
CombatTravelCommitResult commitStateMap(CombatActionMotionState& shared,std::optional<CombatTravelPending>& pending,
    uint8_t requested,const char* action,bool sameRequest,const CombatTravelCommitContext& context,CombatTravelOutput& output){
    if(!pending)return CombatTravelCommitResult::NothingPending;
    coordinator(shared);
    if(shared.pendingPriority!=requested){pending.reset();return CombatTravelCommitResult::Superseded;}
    require(std::isfinite(context.currentPlaybackSpeed)&&context.currentPlaybackSpeed>=0&&context.currentPlaybackSpeed<=1000,
        "Invalid current native travel playback rate");
    CombatTravelBatch batch;batch.previousState=shared.current;batch.requestedState=requested;
    batch.coordinatorChanged=shared.current!=requested;batch.variant=pending->variant;
    // Source391c24 always submits priority3 to the animation manager, even
    // when the staged ACTION coordinator state is lower-priority idle1.
    const bool accepted=context.animationPendingPriority<=3;
    batch.animationSubmitted=accepted;
    if(accepted){
        const uint32_t flags=pending->flags|((context.animationOverrideActive||shared.blendFromNonzeroClip)?1u:0u);
        batch.rate=combatTravelRate(pending->speed,context.primaryRateOverride,context.secondaryRateOverride);
        if(!sameRequest||(flags&1u)){
            MotionStateRequest request;request.action=action;request.force=(flags&1u)!=0;
            request.rootTranslation=(flags&2u)!=0;request.rootRotation=(flags&4u)!=0;
            request.speed=batch.rate.value_or(context.currentPlaybackSpeed);
            request.blend=stateMapBlend(shared,requested);batch.motion=std::move(request);
        }
        if(shared.blendFromNeutral)batch.selectMotionFamily=1;
    }
    // Even a source animation-priority rejection reaches coordinator state3
    // and its change notification at391c90..cc. Keep this explicit, not hidden.
    if(!output.applyTravel(batch))return CombatTravelCommitResult::OutputRejected;
    shared.current=requested;shared.pendingPriority=255;shared.blendOverride=false;
    pending.reset();
    return accepted?CombatTravelCommitResult::Applied:CombatTravelCommitResult::AnimationPriorityRejected;
}
}
CombatTravelCommitResult CombatTravel::commit(const CombatTravelCommitContext& context,CombatTravelOutput& output){
    return commitStateMap(coordinator_,pending_,3,"walk",context.sameTravelRequest,context,output);
}
CombatIdle::CombatIdle(CombatActionMotionState& shared,CombatIdleProfile profile)
    :coordinator_(shared),profile_(profile){coordinator(shared);}
CombatTravelRequestResult CombatIdle::request(const CombatActionPolicy& policy,const CombatIdleContext& context){
    coordinator(coordinator_);CombatActionState snapshot;snapshot.motion=coordinator_;
    CombatActionContext permission;permission.appearanceState=context.appearanceState;
    if(!CombatActions(snapshot).canTransition(policy,permission,1))return CombatTravelRequestResult::PermissionDenied;
    uint8_t variant=(context.status==6||context.status==9)?1:0;
    if(variant&&!profile_.alternateMotionAvailable)variant=0;
    require(variant==0,"Native combat alternate idle graph is not implemented");
    require(profile_.normalMotionAvailable,"Selected native combat bank has no normal idle motion");
    const uint32_t flags=coordinator_.playbackFlags|0x40u;
    require((flags&~0x47u)==0,"Unsupported native combat idle playback flags");
    const float speed=(context.status==1||context.slowEffectCount>0)?.5f:1.f;
    pending_=CombatTravelPending{variant,flags,speed};
    coordinator_.pendingPriority=1;coordinator_.changed=true;coordinator_.completionFallback=1;
    return CombatTravelRequestResult::Staged;
}
CombatTravelCommitResult CombatIdle::commit(const CombatTravelCommitContext& context,CombatTravelOutput& output){
    return commitStateMap(coordinator_,pending_,1,"idle",context.sameIdleRequest,context,output);
}
CombatTravelCommitResult CombatIdle::commitCompletionFallback(const CombatTravelCommitContext& context,CombatTravelOutput& output){
    coordinator(coordinator_);
    if(coordinator_.pendingPriority!=1)return CombatTravelCommitResult::NothingPending;
    require(!pending_,"Native completion fallback conflicts with a staged idle request");
    require(coordinator_.current==4||coordinator_.current==2||coordinator_.current==6,"Unsupported native direct-motion completion state");
    require(!context.animationOverrideActive&&coordinator_.observedOverrideCount==0,
        "Native completion with remaining direct motion ownership is unresolved");
    require(!coordinator_.blocked&&!coordinator_.reblockOnOverrideDrop&&!coordinator_.blendFromNonzeroClip,
        "Native special completion neutral policy is unresolved");
    require(profile_.normalMotionAvailable,"Selected native combat bank has no completion neutral motion");
    const auto flags=coordinator_.playbackFlags;
    require((flags&~7u)==0,"Unsupported native completion neutral playback flags");
    CombatTravelBatch batch;batch.previousState=coordinator_.current;batch.requestedState=1;batch.coordinatorChanged=true;
    batch.animationPriority=1;batch.animationSubmitted=context.animationPendingPriority<=1;
    if(batch.animationSubmitted){
        // The ordinary coordinator request is already committed when391d54
        // evaluates its blend. The source clears its one-shot override first.
        auto committed=coordinator_;committed.current=1;committed.blendOverride=false;
        batch.rate=combatTravelRate(0,context.primaryRateOverride,context.secondaryRateOverride);
        if(!context.sameIdleRequest||(flags&1u)){
            MotionStateRequest request;request.action="idle";request.force=(flags&1u)!=0;
            request.rootTranslation=(flags&2u)!=0;request.rootRotation=(flags&4u)!=0;
            //2bcc34 uses the explicit request's1 unless a manager rate override
            // set372. Without a new graph request this does not change rate.
            request.speed=batch.rate.value_or(1.f);request.blend=combatIdleBlend(committed);
            batch.motion=std::move(request);
        }
        if(coordinator_.blendFromNeutral)batch.selectMotionFamily=1;
    }
    if(!output.applyTravel(batch))return CombatTravelCommitResult::OutputRejected;
    coordinator_.current=1;coordinator_.pendingPriority=255;coordinator_.blendOverride=false;
    return batch.animationSubmitted?CombatTravelCommitResult::Applied:CombatTravelCommitResult::AnimationPriorityRejected;
}
CombatTravelTransition::CombatTravelTransition(CombatTravelTransitionState state,float authoredTolerance,bool player)
    :state_(state),authoredTolerance_(authoredTolerance),player_(player){
    require(std::isfinite(state.facingTolerance)&&state.facingTolerance>=0&&
        std::isfinite(authoredTolerance)&&authoredTolerance>=0,"Invalid native movement-facing tolerance");
}
void CombatTravelTransition::bindMotionCoordinator(CombatActionMotionState& shared){
    require(!coordinator_||coordinator_==&shared,"Native transition already belongs to another action coordinator");
    if(coordinator_)return;
    require(state_.resumeState==shared.alternate,"Native action resume/alternate alias has inconsistent initial state");
    coordinator_=&shared;
}
void CombatTravelTransition::bindReactionState(CombatReactionState& state){
    require(!reaction_||reaction_==&state,"Native transition already belongs to another reaction owner");reaction_=&state;
}
void CombatTravelTransition::clearControlReaction()noexcept{
    if(reaction_){reaction_->guardCount198=0;reaction_->timer19c=0;}
}
CombatTravelTransitionState CombatTravelTransition::state()const noexcept{
    auto result=state_;if(coordinator_)result.resumeState=coordinator_->alternate;return result;
}
void CombatTravelTransition::applyState(const CombatTravelTransitionState& value)noexcept{
    state_=value;if(coordinator_)coordinator_->alternate=value.resumeState;
}
bool CombatTravelTransition::apply(uint8_t previous,uint8_t requested)noexcept{
    if(!canApply(previous,requested))return false;
    // For1<->3 all special attack/guard/recovery branches are skipped. AI clears
    // resume metadata; category1/2 restores RCAD+10 from its original action2bc
    // snapshot. 3f1e90[3]==1 skips movement reset. Marker2c3 is always cleared.
    auto next=state();if(!player_){next.retainedCategory=0;next.resumeState=255;}
    if(previous==2)clearControlReaction(); // Source3971fc/200, not ordinary hit counters.
    if(previous==6)targetActionChannels_->targeted=0; //397218..224, on EXIT, not entry.
    next.outputCategory=requested==1?1:2;next.facingTolerance=authoredTolerance_;next.transitionMarker=0;
    applyState(next);
    return true;
}
}
