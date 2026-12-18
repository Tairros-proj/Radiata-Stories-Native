#include "combat_ground_playback.h"
#include <cmath>
#include <stdexcept>

namespace radiata::frontend {
CombatVisualGroundPlayback::CombatVisualGroundPlayback(CombatVisuals& visuals,const CombatGroundClearance& clearance)
    :visuals_(visuals),clearance_(clearance){}
void CombatVisualGroundPlayback::bind(uint32_t handle,uint32_t actor,const uint32_t& flags){
    if(!handle||!visuals_.spawnedModel(actor)||!bindings_.emplace(handle,Binding{actor,&flags}).second)
        throw std::runtime_error("Invalid/duplicate ground movement owner");
}
void CombatVisualGroundPlayback::at(double tick){
    if(!std::isfinite(tick)||tick<0||tick<tick_||tick!=std::floor(tick)||tick!=visuals_.timelineTime())
        throw std::runtime_error("Ground output requires current shared simulation tick");
    tick_=tick;
}
bool CombatVisualGroundPlayback::canApplyGroundDisplacement(uint32_t handle,const scene::Vec3& delta)const{
    return resolveStep(handle,delta).has_value();
}
std::optional<CombatVisualGroundPlayback::Step> CombatVisualGroundPlayback::resolveStep(uint32_t handle,const scene::Vec3& delta)const{
    const auto found=bindings_.find(handle);if(found==bindings_.end()||tick_<0||tick_!=visuals_.timelineTime())return {};
    for(float v:delta)if(!std::isfinite(v)||std::abs(v)>1e8f)return {};
    if(delta[1]!=0)return {};
    const auto& binding=found->second;const auto node=visuals_.actor(binding.actor);
    // A zero physical delta does not require floor clearance and must not
    // rebase a moving animation anchor to its current rendered root position.
    if(delta==scene::Vec3{})return Step{node,{},{}};
    //2981f8 resourceword8 bit17 gates physical displacement. Disabled paths
    // need their own explicit source consumption policy, not dropped movement.
    if(!(*binding.resourceFlags&(1u<<17)))return {};
    if(visuals_.animation().attachmentParent(node,tick_)!=-1)return {};
    const auto frame=visuals_.frame(tick_);const auto& world=frame.hierarchy.at(node);
    for(size_t i=0;i<3;++i)if(!std::isfinite(world[12+i]+delta[i]))return {};
    const auto accepted=clearance_.resolve(frame,binding.actor,delta);
    if(!accepted)return {};
    return Step{node,{world[12],world[13],world[14]},*accepted};
}
void CombatVisualGroundPlayback::commitGroundDisplacement(uint32_t handle,const scene::Vec3& delta)noexcept{
    if(!tryMove(handle,delta))std::terminate();
}
std::optional<scene::Vec3> CombatVisualGroundPlayback::tryMove(uint32_t handle,const scene::Vec3& delta){
    const auto step=resolveStep(handle,delta);
    if(!step)return {};
    const auto& [node,from,accepted]=*step;
    //28b180 converts world displacement to an anchor-local pending vector;
    // its later position update transforms it back. Independent native anchors
    // store world placement directly, so the two inverse transforms cancel.
    if(accepted!=scene::Vec3{})visuals_.animation().position(tick_,node,{from[0]+accepted[0],from[1],from[2]+accepted[2]});
    return accepted;
}
}
