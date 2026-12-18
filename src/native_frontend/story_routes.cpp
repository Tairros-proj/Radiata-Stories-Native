#include "story_routes.h"
#include "story_scene.h"
#include <fstream>
#include <iomanip>
#include <stdexcept>
namespace radiata::frontend {
namespace {void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}}
StoryRoutes::StoryRoutes(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=65536,"Story route catalog exceeds budget");
    std::ifstream input(path);std::string magic,name;uint64_t count;
    require(bool(input>>magic>>count)&&(magic=="RADIATA_STORY_ROUTES_V1"||magic=="RADIATA_STORY_ROUTES_V2")&&count<=256,"Invalid story route catalog");
    for(uint64_t i=0;i<count;++i){uint64_t file=500,event;
        if(magic=="RADIATA_STORY_ROUTES_V2")require(bool(input>>file)&&file>0&&file<=65535,"Invalid story event file");
        require(bool(input>>event>>std::quoted(name))&&event>0&&event<=65535,"Invalid story event route");
        const StoryBundle validated(name);require(routes_.emplace(std::make_pair(uint32_t(file),uint32_t(event)),validated.name()).second,"Duplicate story event route");}
    require(!(input>>magic),"Trailing story route data");
}
StoryRoutes StoryRoutes::optional(const AssetProfiles& assets){
    std::filesystem::path path;
    try{path=assets.resolve("Config/story-routes.txt").path;}
    catch(const std::runtime_error& error){
        // AssetProfiles intentionally distinguishes missing files from unsafe
        // paths/directories. Only this exact optional-file absence is ignored.
        if(std::string_view(error.what())=="Missing asset: Config/story-routes.txt")return {};
        throw;
    }
    return StoryRoutes(path);
}
std::optional<std::string> StoryRoutes::component(uint32_t event)const{
    return component(500,event); // Legacy single-file opening campaign.
}
std::optional<std::string> StoryRoutes::component(uint32_t file,uint32_t event)const{
    const auto found=routes_.find({file,event});return found==routes_.end()?std::nullopt:std::optional(found->second);
}
}
