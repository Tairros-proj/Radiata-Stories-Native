#pragma once
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace radiata::frontend {
// GPU quality is independent of artwork selection. Retain CLI aliases.
enum class AssetProfile { Original=0, Custom=1, Remastered=Original, Remaster=Original };
std::string_view profileName(AssetProfile profile);
AssetProfile parseProfile(std::string_view name);
struct ResolvedAsset {
    std::filesystem::path path;
    bool original=true;
};

// Every game subsystem resolves the same logical path here. An absent override
// falls back to Original, never to another mod. Invalid overrides fail loudly.
// Original reads only packageRoot/data/Original. The former Remaster
// directory is never opened, even if a user has left replacement files there.
// This is independent of scenes, menus, codecs, and console resource IDs.
class AssetProfiles {
public:
    AssetProfiles(std::filesystem::path packageRoot,AssetProfile selected);
    ResolvedAsset resolve(const std::filesystem::path& logical)const;
    ResolvedAsset resolveMovie(const std::filesystem::path& logical)const;
    AssetProfile selected()const{return mode;}
    std::filesystem::path modDirectory()const{return root.parent_path()/"Mods";}
    uint64_t originalLoads()const{return originals;}
    uint64_t overrideLoads()const{return overrides;}
private:
    std::filesystem::path root;
    AssetProfile mode;
    mutable uint64_t originals=0,overrides=0;
    std::filesystem::path locate(AssetProfile profile,const std::filesystem::path& logical)const;
};
}
