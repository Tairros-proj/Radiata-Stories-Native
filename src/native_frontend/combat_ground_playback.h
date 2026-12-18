#pragma once
#include "combat_battle_state.h"
#include "combat_visuals.h"

namespace radiata::frontend {
// Explicit geometry boundary: the animation adapter cannot certify floors,
// walls or actor collision just because it knows an actor's current position.
// Return true only for a resolved, unobstructed movement. Contact/slide/step
// resolution belongs to a real geometry handler, never a guessed clamp here.
class CombatGroundClearance {
public:
    virtual ~CombatGroundClearance()=default;
    virtual bool clear(const scene::Frame&,uint32_t visualActor,const scene::Vec3&)const=0;
    // Native collision solvers return the accepted displacement (including a
    // wall slide or zero). Legacy validation-only hosts retain strict rejection.
    virtual std::optional<scene::Vec3> resolve(const scene::Frame& frame,uint32_t actor,const scene::Vec3& delta)const{
        return clear(frame,actor,delta)?std::optional{delta}:std::nullopt;
    }
    // Resolve the animation root-motion phase before hit/camera consumers.
    virtual void constrain(double)const{}
    // Effects which follow the ground need an actual map query, not actor Y.
    virtual std::optional<float> floorHeight(const scene::Vec3&)const{return {};}
};
class CombatVisualGroundPlayback final:public scene::CombatBattleMovementOutput {
public:
    CombatVisualGroundPlayback(CombatVisuals&,const CombatGroundClearance&);
    CombatVisualGroundPlayback(CombatVisuals&,const CombatGroundClearance&&)=delete;
    void bind(uint32_t handle,uint32_t visualActor,const uint32_t& resourceFlags);
    void bind(uint32_t,uint32_t,const uint32_t&&)=delete;
    void at(double tick);
    // Return the actual displacement, including slides and blocked steps.
    // Only accepted ground travel can supply momentum for an attack blend.
    std::optional<scene::Vec3> tryMove(uint32_t handle,const scene::Vec3&);
    bool canApplyGroundDisplacement(uint32_t,const scene::Vec3&)const override;
    void commitGroundDisplacement(uint32_t,const scene::Vec3&)noexcept override;
private:
    struct Step {size_t node;scene::Vec3 from,delta;};
    std::optional<Step> resolveStep(uint32_t,const scene::Vec3&)const;
    struct Binding {uint32_t actor;const uint32_t* resourceFlags;};
    CombatVisuals& visuals_;const CombatGroundClearance& clearance_;
    std::map<uint32_t,Binding> bindings_;double tick_=-1;
};
}
