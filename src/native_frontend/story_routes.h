#pragma once
#include "asset_profiles.h"
#include <map>
#include <optional>
#include <string>
namespace radiata::frontend {
// Native event continuation -> resident story component. Missing optional
// catalogs preserve legacy boundaries; malformed overrides never do.
class StoryRoutes {
public:
    StoryRoutes()=default;
    explicit StoryRoutes(const std::filesystem::path&);
    static StoryRoutes optional(const AssetProfiles&);
    std::optional<std::string> component(uint32_t nextEvent)const;
    std::optional<std::string> component(uint32_t file,uint32_t event)const;
    size_t size()const{return routes_.size();}
    const auto& entries()const{return routes_;}
private:
    std::map<std::pair<uint32_t,uint32_t>,std::string> routes_;
};
}
