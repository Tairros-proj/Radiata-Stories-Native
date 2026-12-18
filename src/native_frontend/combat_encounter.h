#pragma once
#include "combat_resources.h"
#include "combat_commands.h"
#include "combat_travel.h"
#include "combat_ground_playback.h"
#include "battle_input.h"
#include "combat_special.h"
#include "combat_charge_aura.h"
#include "combat_speech.h"
#include <memory>

namespace radiata::frontend {
// Explicit activation facts supplied by the battle lifecycle. The runtime
// never infers readiness from visibility, HP, or an animation name.
struct CombatEncounterActivation {
    uint32_t actor=0,handle=0;
    scene::CombatCommandProducer producer=scene::CombatCommandProducer::Behavior;
    scene::CombatActionState actions;
    scene::CombatActionContext context;
    scene::CombatTravelContext travel;
    bool statsAvailable=false,geometryContact=false;
    uint8_t lifecycle=0,geometryState=0,behaviorComboChance=0;
    uint32_t geometryFlags=0,resourceFlags=0;
    scene::CombatGroundImpulseContext physics;
    bool runBehavior=false;
};
// Owns BOTH sides of an encounter, using the same handlers regardless of
// command producer. Resources and clearance outlive this owner. Unsupported
// combat branches stop the encounter; they never become silent misses.
class CombatEncounter {
public:
    CombatEncounter(PreparedCombatResources&,const scene::CombatStatsCatalog&,
        std::vector<CombatEncounterActivation>,const CombatGroundClearance&,uint32_t randomSeed);
    ~CombatEncounter();
    CombatEncounter(const CombatEncounter&)=delete;
    CombatEncounter& operator=(const CombatEncounter&)=delete;
    bool normal(uint32_t handle,scene::CombatCommandProducer,int32_t concreteAction,uint32_t target);
    // Source player normal branch (Circle edge, selector-1). Higher-priority
    // guard/Volty/kick lanes must be arbitrated by the player controller first.
    bool playerNormal(uint32_t handle,const BattleInputFrame&,uint32_t target);
    // Device samples are queued until the next fixed update. Multiple render
    // polls merge edges; camera-relative movement uses the live battle camera.
    void submitPlayerInput(uint32_t handle,const BattleInputFrame&,uint32_t target);
    void flushPlayerInput(uint32_t handle);
    // Cinematic owner outlives this encounter. Binding does not imply that
    // source scripts, effect assets or continuation are available.
    void bindSpecial(scene::CombatSpecial&);
    // Authored AI selectors103/108 use the same selected profile and RNG as
    // the encounter's contacts, never a separate decision-test random stream.
    bool behaviorNormal(uint32_t handle,int32_t selector,uint32_t target,bool action44);
    // Exactly one authored simulation update. Render sampling never advances
    // the battle clock, counters, command ownership, or shared RNG.
    void update();
    // The cinematic owns actor poses while the shared absolute clock advances.
    void cinematicTick();
    scene::CombatSpecialEligibility specialEligibility(uint32_t actor)const;
    // Persistent charge effects use the real action/intent owner, not the
    // cinematic admission gate (which also checks target/counter windows).
    scene::CombatChargeAuraEligibility chargeAuraEligibility(uint32_t actorIdentity)const;
    const scene::CombatChargeAuraState& chargeState(uint32_t handle)const;
    scene::Frame frame()const;
    scene::CombatSpeechActor speaker(uint32_t handle)const;
    std::span<const scene::SpeechRequest> ambientRequests()const;
    std::vector<uint32_t> participants()const;
    uint64_t ticks()const;
    bool faulted()const;
    const scene::CombatBattleState& battle()const;
    scene::CombatBattleState& battle();
    const scene::CombatActionState& action(uint32_t handle)const;
    const scene::CombatBehaviorState& behavior(uint32_t handle)const;
    uint64_t randomDraws()const;
    uint64_t downedQueries()const;
    uint32_t resourceFlags(uint32_t handle)const;
private:
    struct Impl;std::unique_ptr<Impl> impl_;
};
}
