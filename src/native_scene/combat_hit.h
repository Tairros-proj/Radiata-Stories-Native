#pragma once
#include "combat_damage.h"
#include "combat_stats.h"
#include "combat_techniques.h"
#include <optional>

namespace radiata::scene {
// Source3880d0..388110. nullopt means a PROVEN absent resolved root, not
// unknown ownership. Normal actors resolve to themselves. This only derives
// the accuracy-draw gate; false does not authorize an unsupported damage kind.
bool combatNormalAccuracyGate(std::optional<uint32_t> rootOrderFlags,
    const CombatTechniqueAction&,const CombatTechniqueParameter&);
// Arithmetic transaction over already-resolved source context. This layer does
// NOT detect contact, choose a reaction, execute effects, animate an attack or
// schedule AI. Unknown decisions trap instead of becoming default game rules.
enum class CombatHitEligibility {Unresolved,Rejected,Accepted};
enum class CombatHitNumericEffects {Unresolved,VerifiedNoMutation};
struct CombatHitActor {
    EffectiveCombatStats stats;
    int32_t hp=0;
    CombatVoltyState volty;
};
struct CombatHitContext {
    CombatHitEligibility eligibility=CombatHitEligibility::Unresolved;
    // Includes source status/equipment callbacks before HP, and callbacks
    // between HP and meter updates. Caller must prove neither changes numeric
    // HP/meter/modifier inputs AND needs no unmodeled RNG draw. Nonempty normal
    // attack effect lists still trap. This excludes unresolved status reflection.
    CombatHitNumericEffects interveningEffects=CombatHitNumericEffects::Unresolved;
    CombatDamageContext parameter;
    int32_t specialDamagePercent=0,targetElementResistance=0;
    bool attackerAction88=false;
    // Caller resolves original reaction classification s6==1. Its conditional
    // RNG draw is performed here, AFTER critical and BEFORE element resistance.
    bool reactiveCancellationRoll=false;
    int32_t reactiveCancellationModifier26=0;
    // These represent resolved HP status/flag conditions. specialApplication
    // must be false: common39c388 passes0 even when parameter.special is true.
    CombatHpDamageContext hp;
    uint32_t runtimeActionByte8=0,targetTeam=0;
    int32_t attackerVoltyModifier=0,targetVoltyModifier=0;
    // Optional only for legacy arithmetic-stage callers. Actual contact
    // resolution supplies this source getter;15f6f4->3ad9c0 is currentHP!=0.
    // A supplied observation is checked against target.hp, never fabricated.
    std::optional<bool> targetStats74;
    bool rootAttackerIsTarget=false;
};
enum class CombatHitNotification {RootLowRelativeDamageD4,TargetLowHpFractionDamageD5};
struct CombatHitResult {
    CombatHitActor attacker,target;
    bool accepted=false,missed=false,criticalApplied=false;
    CombatParameterDamage parameter;
    int32_t computedDamage=0;
    CombatHpDamageResult hp;
    CombatVoltyGains volty;
    // Source event requests, not already delivered callbacks. The event owner
    // dispatches these in order if present; RNG draws occur even if absent.
    std::vector<CombatHitNotification> notifications;
};
// Input actors are never mutated. A complete value result is returned only on
// success, so callers can commit HP/meters together. RNG is external mutable
// state: draws consumed before a provider/error exception CANNOT be rolled back
// here. Replay owners must snapshot their RNG if atomic replay is required.
CombatHitResult resolveCombatHit(const CombatTechniqueAction&,uint32_t parameterIndex,
    const CombatHitActor& attacker,const CombatHitActor& target,const CombatHitContext&,CombatDamageRandom&);
}
