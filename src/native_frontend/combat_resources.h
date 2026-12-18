#pragma once
#include "asset_profiles.h"
#include "scene_services.h"
#include "combat_behavior.h"
#include "combat_completion.h"
#include "combat_damage.h"
#include "combat_stats.h"
#include "combat_techniques.h"
#include "combat_targeting.h"
#include "combat_visuals.h"
#include "combat_geometry.h"
#include "combat_boundary.h"
#include "combat_travel_settings.h"
#include "combat_strike.h"
#include "combat_speech.h"
#include <memory>

namespace radiata::frontend {
struct PreparedCombatFighter {
    scene::EffectiveCombatStats effective; // Equipment and selected skill stages.
    uint32_t initialOrderFlags=0;
    bool preventsHpDamage=false;
    std::optional<uint8_t> scriptReactionClass; // Source model RCAD selector3a, not HP.
    std::unique_ptr<scene::CombatTechniqueCatalog> techniques;
    std::unique_ptr<scene::CombatBehavior> behavior;
    std::optional<scene::CombatTechniqueCatalog::Selection> selectedTechniques;
    std::optional<scene::CombatActionProfile> actionProfile;
    std::optional<scene::CombatGeometry> geometry;
    std::optional<scene::CombatTravelProfile> travel;
    std::optional<float> facingTranslationTolerance;
};
// The cutscene hands over typed encounter data. Native catalogs and equipped
// stats are resolved before encounter overrides. This is a preparation owner,
// not a live fight, AI scheduler, collision resolver or implicit win/loss.
struct PreparedCombatResources {
    BattleHandoff handoff;
    std::unique_ptr<scene::Scene> map;
    std::unique_ptr<CombatVisuals> visuals;
    std::unique_ptr<scene::CombatActionPolicy> actionPolicy;
    std::unique_ptr<scene::CombatStrikeCatalog> strikes;
    std::unique_ptr<scene::CombatMapBoundary> boundary;
    std::unique_ptr<scene::CombatCompletion> completion;
    std::optional<scene::SpeechConditions> speechConditions;
    std::filesystem::path textureCatalog,statsCatalog;
    std::map<uint32_t,PreparedCombatFighter> fighters;
    scene::CombatSetupState state;
};
class CombatResources {
public:
    explicit CombatResources(const std::filesystem::path& catalog);
    static std::optional<CombatResources> optional(const AssetProfiles&);
    bool coversRoster(const BattleHandoff&)const;
    PreparedCombatResources prepare(const AssetProfiles&,const BattleHandoff&)const;
private:
    struct Map {std::filesystem::path scene,textures,visuals,boundary;};
    struct Fighter {std::filesystem::path techniques,behavior;};
    std::filesystem::path stats_;
    std::map<uint32_t,Map> maps_;
    std::map<uint32_t,Fighter> fighters_;
};
}
