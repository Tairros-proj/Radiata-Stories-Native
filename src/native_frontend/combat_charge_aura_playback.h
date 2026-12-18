#pragma once
#include "combat_charge_aura.h"
#include "combat_visuals.h"
#include <functional>
#include <memory>

namespace radiata::frontend {
struct CombatChargeAuraCallbacks {
    std::function<scene::CombatChargeAuraEligibility(uint32_t)> eligibility;
    std::function<std::optional<float>(scene::Vec3)> floorHeight;
};
// A resident native effect pool per actual fighter. Source motion clips own
// art/UV/color; the action owner supplies readiness and a real floor query.
// Rendering only samples recorded lifetimes and never advances simulation.
class CombatChargeAuraPlayback {
public:
    CombatChargeAuraPlayback(const AssetProfiles&,CombatVisuals&,
        const std::filesystem::path&,CombatChargeAuraCallbacks);
    ~CombatChargeAuraPlayback();
    void advance(double tick);
    void apply(scene::Frame&,double tick)const;
    const std::vector<size_t>& roots()const;
    size_t activeCount(double tick)const;
private:
    struct Impl;std::unique_ptr<Impl> impl_;
};
}
