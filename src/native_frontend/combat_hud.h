#pragma once
#include "asset_profiles.h"
#include "combat_battle_state.h"
#include "view_layout.h"
#include "../native_renderer/canvas.h"

namespace radiata::frontend {
// All state advances on completed battle ticks. The renderer only samples it;
// changing presentation rate never queues another hit or advances a meter.
class CombatHud {
public:
    struct Anchor {float x,y;};
    CombatHud(const AssetProfiles&,const scene::CombatHitActor& initial);
    ~CombatHud();
    void update(uint64_t tick,const scene::CombatHitActor&,bool cinematic);
    void contact(const scene::CombatBattleEvent&,bool friendly);
    void recovery(uint32_t target,int amount);
    void chain(uint32_t selectedTargetCount,bool playerHitTarget);
    using Projector=std::function<std::optional<Anchor>(uint32_t target)>;
    // Damage anchors are measured from the left edge of the expanded
    // display, in the same logical pixels as a meter or digit.
    void append(std::vector<gpu::CanvasSprite>&,const Projector&,scene::ViewLayout layout={})const;
    static std::optional<Anchor> project(const scene::Scene&,const scene::Frame&,size_t camera,size_t actor,scene::ViewLayout layout={});
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
