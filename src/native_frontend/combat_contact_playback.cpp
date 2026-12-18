#include "combat_contact_playback.h"
#include <limits>
#include <stdexcept>
#include <tuple>

namespace radiata::frontend {
namespace {
bool sameContext(const scene::CombatActionContext& a,const scene::CombatActionContext& b){
    return std::tie(a.appearanceState,a.status,a.halveMotionSpeed,a.currentTarget,a.approachAdditionalFlag)==
        std::tie(b.appearanceState,b.status,b.halveMotionSpeed,b.currentTarget,b.approachAdditionalFlag);
}
bool sameOutcome(const scene::CombatReactionRequestOutcome& a,const scene::CombatReactionRequestOutcome& b){
    return a.result==b.result&&a.recordKind==b.recordKind;
}
bool sameBatch(const scene::CombatReactionBatch& a,const scene::CombatReactionBatch& b){
    if(a.motion.has_value()!=b.motion.has_value()||a.queuedMotion.has_value()!=b.queuedMotion.has_value()||
        a.knockdownYaw!=b.knockdownYaw||a.transition.has_value()!=b.transition.has_value()||
        a.stopLocomotion!=b.stopLocomotion||a.returnToIdle!=b.returnToIdle||a.idleFlags!=b.idleFlags)return false;
    if(a.motion){const auto& x=*a.motion;const auto& y=*b.motion;
        if(std::tie(x.baseClip,x.variant,x.priority,x.flags,x.speed,x.blendFrames,x.blendTranslation,x.firstFrame,x.lastFrame)!=
           std::tie(y.baseClip,y.variant,y.priority,y.flags,y.speed,y.blendFrames,y.blendTranslation,y.firstFrame,y.lastFrame))return false;}
    if(a.queuedMotion){const auto& x=*a.queuedMotion;const auto& y=*b.queuedMotion;
        if(std::tie(x.baseClip,x.variant,x.priority,x.flags,x.speed,x.blendFrames,x.blendTranslation,x.firstFrame,x.lastFrame)!=
           std::tie(y.baseClip,y.variant,y.priority,y.flags,y.speed,y.blendFrames,y.blendTranslation,y.firstFrame,y.lastFrame))return false;}
    if(a.transition){const auto& x=*a.transition;const auto& y=*b.transition;
        if(std::tie(x.previous,x.requested,x.facingTolerance,x.rebaseOrientation)!=
           std::tie(y.previous,y.requested,y.facingTolerance,y.rebaseOrientation))return false;}
    return true;
}
}
void CombatContactPlayback::bind(uint32_t handle,scene::CombatReactions& owner,
    const scene::CombatActionPolicy& policy,const scene::CombatActionContext& context,scene::CombatReactionOutput& output){
    if(!handle||!bindings_.emplace(handle,Binding{&owner,&policy,&context,&output}).second)
        throw std::runtime_error("Duplicate/invalid native contact reaction binding");
}
std::optional<scene::CombatBattleReactionReservation> CombatContactPlayback::prepareReaction(uint32_t handle,
        const scene::CombatNormalReactionPlan& plan){
    const auto found=bindings_.find(handle);if(found==bindings_.end())return {};
    auto& binding=found->second;
    // Superseding a reservation invalidates its token, even if preflight fails.
    binding.pending.reset();binding.contextBefore.reset();binding.plan.reset();binding.token=0;
    if(serial_==std::numeric_limits<uint64_t>::max())throw std::runtime_error("Native contact reservation serial exhausted");
    binding.token=++serial_;
    auto submission=binding.owner->prepareRequest(plan,*binding.policy,*binding.context,*binding.output);
    if(submission.outcome().result==scene::CombatReactionRequestResult::OutputRejected)return {};
    const auto outcome=submission.outcome();binding.contextBefore=*binding.context;binding.plan=plan;binding.pending=std::move(submission);
    return scene::CombatBattleReactionReservation{binding.token,outcome};
}
bool CombatContactPlayback::canCommitReaction(uint32_t handle,const scene::CombatBattleReactionReservation& reservation)const{
    const auto found=bindings_.find(handle);if(found==bindings_.end())return false;
    const auto& binding=found->second;
    if(!binding.pending||!binding.contextBefore||!binding.plan||binding.token!=reservation.token||
        !sameContext(*binding.contextBefore,*binding.context)||!sameOutcome(binding.pending->outcome(),reservation.outcome)||
        !binding.owner->canCommitRequest(*binding.pending))return false;
    // Revalidate source permission and resource/fallback selection as well as
    // the prepared owner. A mutable policy or disappearing preferred clip
    // must not commit stale metadata merely because another clip is available.
    const auto current=binding.owner->prepareRequest(*binding.plan,*binding.policy,*binding.context,*binding.output);
    return sameOutcome(current.outcome(),binding.pending->outcome())&&sameBatch(current.batch(),binding.pending->batch());
}
void CombatContactPlayback::commitReaction(uint32_t handle,const scene::CombatBattleReactionReservation& reservation)noexcept{
    if(!canCommitReaction(handle,reservation))std::terminate();
    auto& binding=bindings_.at(handle);
    const auto result=binding.owner->commitRequest(*binding.pending,*binding.output);
    if(result.result!=reservation.outcome.result||result.recordKind!=reservation.outcome.recordKind)std::terminate();
    binding.pending.reset();binding.contextBefore.reset();binding.plan.reset();
}
}
