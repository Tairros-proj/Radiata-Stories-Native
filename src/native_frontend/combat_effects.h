#pragma once
#include "asset_profiles.h"
#include "combat_battle_state.h"
#include <memory>
namespace radiata::scene {class AnimationController;}

namespace radiata::frontend {
class CombatVisuals;
class SceneAudio;
// Fixed-tick effect instances are separate from the simulation's actors.
// All drawables/pools are bound before animation or GPU allocation. A draw
// (including particle catch-up) only samples the recorded instance history.
class CombatEffects {
public:
    CombatEffects(const AssetProfiles&,scene::Scene&,bool includeSwings=true);
    CombatEffects(const AssetProfiles&,scene::Scene&,const char* attackCatalog,const char* casts=nullptr);
    ~CombatEffects();
    void advance(const CombatVisuals&,uint64_t tick,bool cinematic);
    void bindAttacks(const AssetProfiles&,scene::Scene&,const char* catalog);
    void advanceAttacks(const scene::AnimationController&,uint64_t tick);
    // Projectile travel and cast damage windows are simulated by the caller.
    // Only the visual instance and its own sound schedule live here.
    uint64_t cast(unsigned actor,uint64_t tick,scene::Vec3 position,float yaw,bool tracked,unsigned owner=0,float roll=0);
    // One motion at the current position of a socket, without inheriting
    // its rotation. The effect's duration is independent of its owner's.
    void onset(unsigned actor,uint64_t tick,size_t socket);
    uint64_t track(uint64_t id,uint64_t tick,scene::Vec3 position,float yaw,bool end=false,bool burst=true,
                   float releaseSpeed=0,float releaseLimit=0,bool followBurst=false);
    void layer(unsigned actor,unsigned clip,unsigned age,uint64_t tick,scene::Vec3 position,float yaw);
    void sound(SceneAudio&,uint64_t tick);
    void impact(const CombatVisuals&,const scene::CombatBattleState&,const scene::CombatBattleEvent&);
    void apply(scene::Frame&,const CombatVisuals&)const;
    void impactAt(uint64_t tick,uint64_t sequence,scene::Vec3 position,float yaw,bool critical=false);
    void apply(scene::Frame&,const scene::Scene&,size_t camera)const;
    void presented(float tick);
    void finish();
    size_t nodeCount()const;
    size_t meshCount()const;
    struct Counts {uint64_t swings=0,hits=0,retired=0,overflows=0,casts=0,bursts=0,cues=0;};
    Counts counts()const;
private:
    CombatEffects(const AssetProfiles&,scene::Scene&,bool includeSwings,unsigned impacts);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
