#pragma once
#include "combat_travel.h"
#include <filesystem>
#include <map>

namespace radiata::scene {
struct CombatTravelModelSettings {
    CombatTravelProfile profile;
    float facingTranslationTolerance=0;
};
// Offline-selected model/bank metadata. Runtime status, permissions and speed
// modifiers belong to live actors and are deliberately not stored here.
class CombatTravelSettings {
public:
    explicit CombatTravelSettings(const std::filesystem::path&);
    const CombatTravelProfile& profile(uint32_t actor,uint32_t model)const;
    float facingTolerance(uint32_t actor,uint32_t model)const;
    size_t size()const{return profiles_.size();}
private:
    std::map<std::pair<uint32_t,uint32_t>,CombatTravelModelSettings> profiles_;
};
}
