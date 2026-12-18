#pragma once
#include "gpu_scene.h"
#include <set>

namespace radiata::frontend {
// Guest assets live outside the story actor table and save journal.
class CharacterMods {
public:
    void load(const std::filesystem::path& folder,const std::set<std::string>& enabled,
              const scene::Scene& world,scene::GpuScene& renderer);
    void update(uint32_t map,const scene::Frame& field,double tick);
    std::span<const scene::Vec4> obstacles()const{return obstacles_;}
    void submit(uint32_t map,const scene::Frame& field,const scene::ProjectedShadows& shadows,
                double tick,scene::GpuScene& renderer);
    size_t loaded()const{return actors_.size();}
    size_t visible()const{return visible_;}
private:
    struct Actor {
        std::filesystem::path source;
        std::string id;
        uint32_t map=0;
        size_t follow=SIZE_MAX;
        float radius=0;
        scene::Scene model;
        bool removed=false;
        bool active(uint32_t area,const scene::Frame& frame)const{
            return !removed&&area==map&&(follow==SIZE_MAX||frame.nodes.at(follow).visible);
        }
    };
    std::vector<Actor> actors_;
    std::vector<scene::Vec4> obstacles_;
    size_t visible_=0;
    double nextCheck_=0;
};
}
