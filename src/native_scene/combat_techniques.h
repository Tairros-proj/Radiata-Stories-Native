#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <vector>

namespace radiata::scene {
// Editable native action records. Unresolved flags retain their typed values;
// this catalog does not claim to implement collision or final damage rules.
struct CombatTechniqueParameter {
    uint32_t index=0,flags01=0,flags02=0,property03=0,resource04=0;
    uint32_t angle06=0,property08=0,angle0a=0,property0c=0,flags0e=0,damageKind=0;
    float extent10=0,power14=0;
    uint32_t property18=0,property1a=0;
    std::array<uint32_t,8> effects{};
};
struct CombatTechniqueAction {
    uint32_t id=0,flags=0;
    std::array<uint32_t,12> metadata{};
    std::vector<CombatTechniqueParameter> parameters;
};
struct CombatTechniqueSection {
    std::array<uint32_t,3> selectors{};
    std::array<uint32_t,5> defaults{};
    uint32_t actionUpperBound=0,comboCount=0;
    std::vector<uint32_t> combos;
    std::map<uint32_t,CombatTechniqueAction> actions;
};
class CombatTechniqueCatalog {
public:
    struct Selection {
        // Copies keep a selection stable after its catalog owner is released.
        std::map<uint32_t,CombatTechniqueAction> actions;
        std::vector<uint32_t> combos;
        uint32_t comboCount=0;
        std::optional<std::array<uint32_t,5>> defaults;
        std::vector<size_t> appliedSections;
        std::optional<std::array<uint8_t,13>> reactionWeights;
        const CombatTechniqueAction& action(uint32_t)const;
        const CombatTechniqueParameter& parameter(uint32_t action,uint32_t index)const;
    };
    CombatTechniqueCatalog(std::vector<CombatTechniqueSection>,bool progressDefaults=false);
    explicit CombatTechniqueCatalog(const std::filesystem::path&);
    // Authored ordering matters: a non-wildcard locks its axis, even when the
    // other axis subsequently excludes that section. A loaded action table
    // replaces, not merges, its predecessor; a zero-size combo table retains it.
    Selection select(std::array<uint32_t,3>,std::optional<std::array<uint32_t,5>> progressDefaults={})const;
    size_t sectionCount()const{return sections_.size();}
private:
    std::vector<CombatTechniqueSection> sections_;
    bool progressDefaults_=false;
    std::optional<std::array<uint8_t,13>> reactionWeights_;
    void validate()const;
};
}
