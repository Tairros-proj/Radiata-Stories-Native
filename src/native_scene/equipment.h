#pragma once
#include "animation.h"
#include <map>
#include <set>
#include <vector>

namespace radiata::scene {
// All identities are native scene-node indices. Offline conversion resolves
// source equipment catalogs, prop models and named mount bones beforehand.
struct EquipmentBinding {
    size_t owner=0;
    uint32_t category=0;
    size_t prop=0;
    uint32_t model=0;
    size_t mount=0;
};
class EquipmentController {
public:
    EquipmentController(const Scene& scene,AnimationController& animation):scene_(scene),animation_(animation){}
    void bind(EquipmentBinding);
    void load(const std::filesystem::path&);
    void show(double tick,size_t owner,uint32_t category);
    void hide(double tick,size_t owner,uint32_t category);
    bool present(size_t owner,uint32_t category)const{return present_.contains({owner,category});}
    bool bound(size_t owner,uint32_t category)const{return bindings_.contains({owner,category});}
private:
    using Key=std::pair<size_t,uint32_t>;
    using Bindings=std::map<Key,std::vector<EquipmentBinding>>;
    const Scene& scene_;
    AnimationController& animation_;
    Bindings bindings_;
    std::set<Key> present_;
    void validate(const EquipmentBinding&,const Bindings&)const;
};
}
