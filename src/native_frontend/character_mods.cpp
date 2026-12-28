#include "character_mods.h"
#include "mod_archive.h"
#include "mod_model.h"
#include <cmath>
#include <algorithm>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <map>
#include <stdexcept>

namespace radiata::frontend {
namespace {
namespace fs=std::filesystem;
void require(bool b,const char* why){if(!b)throw std::runtime_error(why);}
bool safeFolder(const fs::path& dir){
    std::error_code ec;
    return fs::is_directory(fs::symlink_status(dir,ec))&&!ec&&fs::canonical(dir,ec)==dir&&!ec;
}
bool regular(const fs::path& path){
    std::error_code ec;
    return fs::is_regular_file(fs::symlink_status(path,ec))&&!ec;
}
bool slug(const std::string& s){
    return !s.empty()&&s.size()<=64&&s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")==s.npos;
}
}
void CharacterMods::load(const fs::path& dir,const std::set<std::string>& enabled,
                         const scene::Scene& world,scene::GpuScene& renderer){
    std::vector<Actor> selected;
    std::vector<CharacterAtlas> atlases;
    atlases.reserve(16);selected.reserve(16);
    std::map<std::string,fs::path> files;
    if(!enabled.empty()&&safeFolder(dir)){
        std::error_code ec;
        for(fs::directory_iterator it(dir,ec),end;!ec&&it!=end;it.increment(ec)){
            const auto& path=it->path();
            if(_wcsicmp(path.extension().c_str(),L".zip")||!regular(path))continue;
            const auto u8=path.filename().u8string();
            std::string name(u8.begin(),u8.end());
            if(enabled.contains(name))files.emplace(name,path);
        }
    }
    size_t total=0,tries=0;
    for(const auto& [name,path]:files){
        if(++tries>32||selected.size()>=16)break;
        try{
            ModArchive archive(path);
            auto bytes=archive.read("character.txt");
            require(!bytes.empty()&&bytes.size()<=2048,"Bad character manifest size");
            std::istringstream in(std::string(bytes.begin(),bytes.end()));
            std::string tag,model,extra;
            uint32_t actor,instance;
            Actor next;next.source=path;
            scene::Vec3 pos;float yaw;
            require(bool(in>>tag>>next.id>>model>>next.map>>actor>>instance>>pos[0]>>pos[1]>>pos[2]>>yaw>>next.radius)
                    &&!(in>>extra)&&tag=="RADIATA_CHARACTER_V1"&&slug(next.id)&&slug(model)
                    &&next.map&&next.map<=65535&&actor<=65535&&instance<=65535&&(actor||!instance),
                    "Invalid character manifest");
            for(float v:pos)require(std::isfinite(v)&&std::abs(v)<100000,"Invalid field position");
            require(std::isfinite(yaw)&&std::abs(yaw)<=360,"Invalid yaw");
            require(std::isfinite(next.radius)&&next.radius>=0&&next.radius<=100,"Invalid character radius");
            if(std::none_of(world.nodes.begin(),world.nodes.end(),[&](const auto& n){
                return n.name=="Map/"+std::to_string(next.map);
            }))continue;
            if(actor)next.follow=world.find("Actor/"+std::to_string(actor)+":"+std::to_string(instance));
            require(std::none_of(selected.begin(),selected.end(),[&](const auto& a){return next.id==a.id;}),
                    "Duplicate character id");
            auto data=archive.read(model+".rchar");
            require(total+data.size()<=48*1024*1024,"Character budget exceeded");
            CharacterAtlas atlas;
            next.model=readCharacterModel(data,&atlas);
            auto& root=next.model.nodes.front();root.position=pos;
            const float half=-yaw*.00872664626f;
            root.rotation={0,std::sin(half),0,std::cos(half)};
            total+=data.size();
            std::cout<<"character_loaded id="<<next.id<<" map="<<next.map<<" joints="<<next.model.nodes.size()<<'\n';
            selected.push_back(std::move(next));
            atlases.push_back(std::move(atlas));
        }catch(const std::exception& e){
            std::cerr<<"character_ignored archive="<<std::quoted(name)<<" reason="<<e.what()<<'\n';
        }
    }
    std::vector<scene::GuestMesh> meshes;
    for(size_t i=0;i<selected.size();++i){
        const auto& atlas=atlases[i];
        meshes.push_back({&selected[i].model.meshes.front(),atlas.width,atlas.height,atlas.pixels});
    }
    renderer.guestMeshes(meshes);
    actors_=std::move(selected);obstacles_.clear();visible_=0;nextCheck_=0;
}
void CharacterMods::update(uint32_t map,const scene::Frame& field,double tick){
    obstacles_.clear();
    const bool check=tick>=nextCheck_;
    if(check)nextCheck_=tick+30;
    for(auto& a:actors_){
        if(check&&!a.removed&&!regular(a.source))a.removed=true;
        if(!a.active(map,field)||!a.radius)continue;
        const auto& p=a.model.nodes.front().position;
        obstacles_.push_back({p[0],p[1],p[2],a.radius});
    }
}
void CharacterMods::submit(uint32_t map,const scene::Frame& field,const scene::ProjectedShadows& shadows,
                           double tick,scene::GpuScene& renderer){
    if(actors_.empty())return;
    std::vector<scene::GuestPose> poses;
    for(size_t i=0;i<actors_.size();++i){
        auto& a=actors_[i];
        if(!a.active(map,field))continue;
        auto frame=a.model.evaluate(float(tick));
        auto& p=poses.emplace_back();p.mesh=i;
        p.joints=scene::skinPalette(a.model.meshes.front(),frame);
        p.shadows=shadows.project(field,a.model.nodes.front().position);
        for(auto& s:p.shadows)s.applyFieldAmbient();
    }
    visible_=poses.size();
    renderer.guestPoses(std::move(poses));
}
}
