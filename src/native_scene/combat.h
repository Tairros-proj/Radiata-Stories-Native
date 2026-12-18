#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace radiata::scene {
// Native simulation primitives, not a reproduction of Radiata's combat rules.
// An importer/encounter owner must supply verified definitions and drive AI,
// animation, audio and scripted outcomes. This module never invents a boss
// timer, selects a Volty attack, or assigns source-game statistics.
struct CombatPoint {float x=0,z=0;};
struct CombatBounds {CombatPoint minimum,maximum;};
enum class CombatPhase {Ready,Windup,Active,Recovery,Defeated};
struct CombatAttack {
    uint32_t id=0;
    uint32_t windupTicks=0,activeTicks=0,recoveryTicks=0;
    int32_t damage=0;
    float reach=0,arcCosine=-1,movementMultiplier=0;
    bool guardable=true;
    std::string action; // Logical motion/effect binding, never an archive offset.
};
struct CombatFighter {
    uint32_t id=0,team=0;
    int32_t maximumHealth=0,minimumHealth=0,defense=0;
    CombatPoint position;
    float heading=0,radius=0,movementSpeed=0;
    float guardArcCosine=-1,guardMovementMultiplier=0;
    uint32_t guardDamagePercent=100;
    bool damageable=true;
    std::vector<uint32_t> attacks;
    // Source event setup may start below max HP. The encounter importer owns
    // its arithmetic (e.g. integer maxHP*4/10), never an actor-name branch.
    std::optional<int32_t> startingHealth;
};
struct CombatCommand {
    uint32_t fighter=0;
    CombatPoint movement; // World-space analog direction; magnitude capped at 1.
    bool guard=false;
    std::optional<uint32_t> attack; // Edge request, not a held/repeating attack.
    std::optional<uint32_t> target; // Absent means all eligible opposing fighters.
};
struct CombatState {
    CombatPoint position;
    float heading=0;
    int32_t health=0;
    bool guarding=false;
    CombatPhase phase=CombatPhase::Ready;
    std::optional<uint32_t> attack;
    uint64_t actionSequence=0,actionTick=0;
};
enum class CombatEventKind {AttackStarted,PhaseChanged,AttackFinished,Hit,Defeated};
struct CombatEvent {
    CombatEventKind kind{};
    uint64_t tick=0,actionSequence=0;
    uint32_t fighter=0,target=0;
    std::optional<uint32_t> attack;
    CombatPhase phase=CombatPhase::Ready;
    int32_t damage=0;
    bool guarded=false,scripted=false;
    std::string action;
};
struct CombatDefeatRequest {uint32_t target=0,instigator=0;std::string action;};

// One step is exactly one simulation tick, independent of rendering cadence.
// Commands are validated before mutation; fighter-ID ordering gives stable
// results irrespective of catalog/command order. Eligible hits are collected
// before damage is applied, so simultaneous attacks can defeat each other.
class CombatWorld {
public:
    CombatWorld(CombatBounds,std::vector<CombatFighter>,std::vector<CombatAttack>,uint32_t ticksPerSecond=60);
    void step(std::span<const CombatCommand> commands={});
    // Queued for the next tick. Explicit encounter-script authority bypasses
    // health floors/invulnerability; ordinary hits never do. No automatic timer.
    void requestDefeat(CombatDefeatRequest);
    const CombatState& state(uint32_t fighter)const;
    const std::vector<CombatEvent>& events()const{return events_;}
    uint64_t tick()const{return tick_;}
    uint32_t ticksPerSecond()const{return ticksPerSecond_;}
private:
    struct Fighter {
        CombatFighter definition;
        CombatState state;
        uint64_t started=0;
        std::optional<uint32_t> target;
        std::vector<uint32_t> hit;
    };
    CombatBounds bounds_;
    uint32_t ticksPerSecond_=60;
    uint64_t tick_=0;
    std::map<uint32_t,Fighter> fighters_;
    std::map<uint32_t,CombatAttack> attacks_;
    std::vector<CombatEvent> events_;
    std::map<uint32_t,CombatDefeatRequest> defeats_;
    CombatPoint bounded(CombatPoint,float radius)const;
    void phase(uint32_t,Fighter&,CombatPhase);
};
}
