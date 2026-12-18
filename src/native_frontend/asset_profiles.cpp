#include "asset_profiles.h"
#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace radiata::frontend {
namespace {
bool inside(const std::filesystem::path& parent,const std::filesystem::path& child){
    auto p=parent.begin(),c=child.begin();
    for(;p!=parent.end();++p,++c){
        if(c==child.end())return false;
#ifdef _WIN32
        if(_wcsicmp(p->c_str(),c->c_str())!=0)return false;
#else
        if(*p!=*c)return false;
#endif
    }
    return c!=child.end();
}
void safe(const std::filesystem::path& logical){
    if(logical.empty()||logical.is_absolute()||logical.has_root_path())throw std::runtime_error("Asset path must be package-relative");
    for(const auto& part:logical){const auto s=part.generic_string();
        if(s.empty()||s=="."||s==".."||s.find(':')!=s.npos||s.back()=='.'||s.back()==' ')
            throw std::runtime_error("Unsafe asset path: "+logical.generic_string());
    }
}
}
std::string_view profileName(AssetProfile profile){
    switch(profile){case AssetProfile::Original:return "Original";case AssetProfile::Custom:return "Custom";}
    throw std::runtime_error("Unknown asset profile");
}
AssetProfile parseProfile(std::string_view name){
    std::string lower(name);std::transform(lower.begin(),lower.end(),lower.begin(),[](unsigned char c){return char(std::tolower(c));});
    if(lower=="remastered"||lower=="original"||lower=="remaster")return AssetProfile::Remastered;
    if(lower=="custom")return AssetProfile::Custom;
    throw std::runtime_error("Textures must be Original or Custom");
}
AssetProfiles::AssetProfiles(std::filesystem::path packageRoot,AssetProfile selected):root(std::filesystem::canonical(packageRoot)),mode(selected){
    profileName(mode);
    const auto data=std::filesystem::canonical(root/"data");
    if(!inside(root,data)||!std::filesystem::is_directory(data))throw std::runtime_error("Missing or unsafe data asset folder");
    root=data;
    const auto original=std::filesystem::canonical(root/"Original");
    if(!inside(root,original)||!std::filesystem::is_directory(original))throw std::runtime_error("Missing or unsafe Original asset folder");
}
std::filesystem::path AssetProfiles::locate(AssetProfile profile,const std::filesystem::path& logical)const{
    safe(logical);
        const auto base=root/(profile==AssetProfile::Custom?"Custom":"Original"),candidate=base/logical;
        // Canonicalize before the existence test: a broken/external junction
        // must not disguise an unsafe override as an ordinary missing file.
        const auto resolvedBase=std::filesystem::weakly_canonical(base);
        const auto resolved=std::filesystem::weakly_canonical(candidate);
        if(!inside(root,resolvedBase)||!inside(resolvedBase,resolved))throw std::runtime_error("Asset escapes its profile: "+logical.generic_string());
        if(!std::filesystem::exists(resolved))return {};
        if(!std::filesystem::is_regular_file(resolved))throw std::runtime_error("Asset is not a file: "+logical.generic_string());
        return resolved;
}
ResolvedAsset AssetProfiles::resolve(const std::filesystem::path& logical)const{
    if(mode==AssetProfile::Custom){auto file=locate(mode,logical);if(!file.empty()){++overrides;return {std::move(file),false};}}
    auto file=locate(AssetProfile::Original,logical);if(file.empty())throw std::runtime_error("Missing asset: "+logical.generic_string());
    ++originals;return {std::move(file),true};
}
ResolvedAsset AssetProfiles::resolveMovie(const std::filesystem::path& logical)const{
    safe(logical);
    if(mode==AssetProfile::Custom&&logical.extension()==".pss"){
        std::filesystem::path selected;
        for(const auto* extension:{".pss",".mp4",".mkv",".webm"}){
            auto candidate=logical;candidate.replace_extension(extension);auto found=locate(mode,candidate);
            if(found.empty())continue;
            if(!selected.empty())throw std::runtime_error("Ambiguous movie override; keep one format for "+logical.generic_string());
            selected=std::move(found);
        }
        if(!selected.empty()){++overrides;return {std::move(selected),false};}
    }
    return resolve(logical);
}
}
