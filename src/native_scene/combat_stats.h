#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <vector>

namespace radiata::scene {
// Values extracted from the personal roster, before equipment passives. These
// are data, not guest memory. The four source pairs are named by getter offset
// until each attribute's localized/gameplay name is independently established.
struct CombatRosterStats {
    int32_t currentHp=0,maxHpBase=0,maxHpAdditive=0,maxHpCeiling=0;
    uint32_t volty=0,level=0;
    std::array<int32_t,4> base{},additive{}; // +14/+16,+18/+1a,+1c/+1e,+20/+22
    uint32_t defenseElement=0,packedResistances=0;
    bool useInnateResistances=false; // Source stats+69==1; not party membership.
};
struct CombatEquipmentStats {
    uint32_t item=0,category=0; // 1 weapon,2 armor,3 accessory; <=2 accessories.
    uint32_t attackBonus=0,defenseBonus=0,attackElement=0,defenseElement=0;
    float weaponFloatC4=0;
    uint32_t packedResistances=0,effect=0,parameter=0;
};
struct CombatSkillStats {uint32_t skill=0,tier=0,effect=0,parameter=0;};
// Only source effect59 is admitted in this calculator. Other active effects
// must be resolved by their own handlers, not silently treated as this mask.
inline constexpr uint32_t CombatDefenseZeroEffect=1;
struct CombatStatDefinition {
    uint32_t actor=0,activeEffects=0;
    CombatRosterStats seed;
    std::vector<CombatEquipmentStats> equipment;
    std::vector<CombatSkillStats> skills; // Selected active skill, not learned list.
};
struct EffectiveCombatStats {
    int32_t currentHp=0,maxHp=0;
    uint32_t volty=0,level=0;
    uint32_t baseS=0,baseV=0,baseD=0,baseL=0;
    uint32_t attack=0,defense=0,secondaryA4=0,flatDamageA8=0,secondaryAc=0;
    uint32_t attackElement=0,defenseElement=0;
    float weaponFloatC4=0;
    std::array<uint32_t,11> equipmentResistances{}; // +c8, NOT modifier block+b0.
    // Additive contribution from selected skill to modifier+b0 signedhalf[0..4].
    // Other dynamic effects/abilities must be composed by their own handlers.
    std::array<int32_t,5> skillElementResistanceContributions{};
};
// Pure operations: callers may evaluate repeatedly without stacking passives.
// applyEquipmentStatEffects is explicitly for an unmodified seed. Unknown
// nonzero equipment effects fail closed, including different effect modes.
CombatRosterStats applyEquipmentStatEffects(const CombatRosterStats&,std::span<const CombatEquipmentStats>);
CombatRosterStats applySkillStatEffects(const CombatRosterStats&,std::span<const CombatSkillStats>);
EffectiveCombatStats calculateCombatStats(const CombatRosterStats&,std::span<const CombatEquipmentStats>,uint32_t activeEffects=0);
// Source battle-entry HP0->min(1,maxHP); optional personal actor bit13:2
// restores HP and sets Volty50. This is separate from event/encounter overrides.
CombatRosterStats initializeCombatRoster(const CombatRosterStats&,bool restoreHpAndVolty);
class CombatStatsCatalog {
public:
    explicit CombatStatsCatalog(const std::filesystem::path&);
    explicit CombatStatsCatalog(std::vector<CombatStatDefinition>);
    const CombatStatDefinition& definition(uint32_t actor)const;
    EffectiveCombatStats equipped(uint32_t actor)const;
    EffectiveCombatStats effective(uint32_t actor)const;
    const auto& definitions()const{return definitions_;}
private:
    std::map<uint32_t,CombatStatDefinition> definitions_;
};
}
