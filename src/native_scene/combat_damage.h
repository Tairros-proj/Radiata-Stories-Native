#pragma once
#include <cstdint>

namespace radiata::scene {
// Source-backed arithmetic STAGES, not a complete hit resolver. Eligibility,
// reaction selection, ownership, status/equipment effects and scheduling remain
// explicit caller responsibilities. No actor-specific damage or loss timer.
struct CombatDamageStats {
    uint32_t attack=0,defense=0,flatDamage=0;
    uint32_t level=0,dexterity=0,luck=0; // Source getters88/94/98.
};
struct CombatDamageParameter {
    uint32_t kind=0;float multiplier=0;
    uint32_t attackElement=0,targetElement=0; // Already resolved; no element5.
    int32_t specialDamagePercent=0;          // Modifier block+b0 signedhalf48.
};
struct CombatDamageContext {
    uint32_t targetActionDc=0,guardMode=0,targetActionE0=0;
    bool special=false,hasRootAttacker=false,accuracyGate=false;
    int32_t criticalBonus=0; // Root attacker's modifier signedhalf4a.
};
enum class CombatDamageDraw {Accuracy,MinimumDamage,Critical,Survival,ReactiveCancellation,ContactReaction,LowRelativeDamageNotification,LowHpFractionDamageNotification,ContactExitReaction,ChipDamage};
class CombatDamageRandom {
public:
    virtual ~CombatDamageRandom()=default;
    // Source123940 convertsu32 then multiplies2f800001, so its largest float
    // is slightly ABOVE1. The provider owns actual seeded random state.
    virtual float variance()=0;
    // Must return [0,exclusiveMaximum). Invoked only on reached source branches.
    virtual uint32_t bounded(uint32_t exclusiveMaximum,CombatDamageDraw)=0;
};
struct CombatParameterDamage {
    int32_t damage=0,attackBase=0;
    uint32_t element=0;bool criticalCandidate=false,missed=false;
};
float combatElementMultiplier(uint32_t attackElement,uint32_t targetElement);
int32_t combatAccuracyThreshold(int32_t score);
CombatParameterDamage combatParameterDamage(const CombatDamageStats& attacker,
    const CombatDamageStats& target,const CombatDamageParameter&,const CombatDamageContext&,CombatDamageRandom&);
struct CombatPostDamageContext {
    bool criticalCandidate=false,attackerAction88=false,targetCancelledDamage=false;
    int32_t targetElementResistance=0; // Modifier+b0 signedhalf[resolvedElement].
};
int32_t combatPostParameterDamage(int32_t damage,const CombatPostDamageContext&);

struct CombatVoltyState {int32_t meter=0;float fraction=0;};
CombatVoltyState combatAddVolty(CombatVoltyState,float delta);
CombatVoltyState combatSetVolty(int32_t);
struct CombatVoltyGainContext {
    bool missed=false;
    int32_t attackBase=0;
    uint32_t actionMetadataByte8=0,targetTeam=0,targetDefense=0;
    int32_t attackerModifier=0,targetModifier=0; // Modifier+b0 signedhalf10.
};
struct CombatVoltyGains {float attacker=0,target=0;};
CombatVoltyGains combatDamageVoltyGains(int32_t computedDamage,const CombatVoltyGainContext&);

struct CombatHpDamageContext {
    bool characterFlag12Bit7=false,status60=false;
    int32_t survivorModifier1c=0;
    // This is original HP handler a2, NOT whether an attack is Volty. Common
    // damage handler passes false even for Volty. True bypasses9999 cap/chance.
    bool specialApplication=false;
};
// Initial order flags are copied verbatim to battle-character+10 by38a8e0.
// This supplies INITIAL state only; later source flag handlers can change it.
// BattleHandoff Participant.order[5] holds opaqueHigh, NOT packed order flags.
uint32_t combatBuildOrderFlags(uint32_t team,uint32_t leaderBits,uint32_t opaqueHigh);
bool combatOrderPreventsHpDamage(uint32_t sourceOrderFlags);
struct CombatHpDamageResult {
    int32_t hp=0,suppliedDamage=0,cappedDamage=0,hpLost=0;
    bool died=false,survivedStatus60=false,survivedModifier1c=false;
};
CombatHpDamageResult combatApplyHpDamage(int32_t hp,int32_t effectiveMaxHp,int32_t damage,
    const CombatHpDamageContext&,CombatDamageRandom&);
}
