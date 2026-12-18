#pragma once
#include "scene.h"
#include <map>
#include <stdexcept>
#include <string_view>

namespace radiata::frontend {
// The outfit bank supplies clothes, bind matrices and sometimes headwear.
// Motion, expression, visibility and projected shadow belong to the live actor.
// Keep only the needed extra joints (skirt, belt, etc.), not another animated
// character and a set of face morphs for every item in inventory.
class Costume {
    static constexpr std::string_view base="Actor/1:0/Model/3/";
    static std::string_view label(const scene::Node& n){
        std::string_view key=n.name;
        key.remove_prefix(key.rfind('/')+1);
        return key.substr(0,key.rfind('@'));
    }
    struct Outfit {std::vector<size_t> meshes;bool covered=true;};
    std::map<unsigned,Outfit> outfits_;
    std::map<std::string,size_t,std::less<>> joints_;
    size_t body_=SIZE_MAX,face_=SIZE_MAX;
    unsigned selected_=0;
    void skeleton(const scene::Scene& world){
        for(size_t i=0;i<world.nodes.size();++i){
            const auto& n=world.nodes[i];
            if(!n.name.starts_with(base))continue;
            const auto key=label(n);
            if(key.starts_with("Bip01"))joints_.emplace(std::string(key),i);
            if(key=="j_body")body_=i;
            if(key=="MorphObject")face_=i;
        }
        if(body_==SIZE_MAX||face_==SIZE_MAX||!joints_.contains("Bip01 Pelvis")||!joints_.contains("Bip01 Head"))
            throw std::runtime_error("Missing costume skeleton");
    }
public:
    void bind(scene::Scene& world,scene::Scene rig,unsigned item){
        if(joints_.empty())skeleton(world);
        auto& outfit=outfits_[item];
        std::vector<size_t> bound(rig.nodes.size(),SIZE_MAX);
        const auto attach=[&](auto&& self,size_t i)->size_t{
            auto& where=bound.at(i);
            if(where!=SIZE_MAX)return where;
            const auto& source=rig.nodes.at(i);
            if(auto it=joints_.find(label(source));it!=joints_.end())return where=it->second;
            if(source.parent<0)throw std::runtime_error("Detached costume joint: "+source.name);
            auto n=source;
            n.parent=int32_t(self(self,size_t(source.parent)));
            // Portrait masks select by model prefix. Keep the original names
            // for the single arena rig, but namespace the field wardrobe.
            if(item)n.name=std::string(base)+"Costume/"+std::to_string(item)+"/"+n.name;
            n.mesh=-1;
            where=world.nodes.size();
            world.nodes.push_back(std::move(n));
            return where;
        };
        bool body=false;
        for(size_t i=0;i<rig.nodes.size();++i){
            const auto& n=rig.nodes[i];
            if(n.mesh<0)continue;
            const auto key=label(n);
            if(key=="MorphObject"){outfit.covered=false;continue;}
            if(key=="SHADOW_00")continue;
            if(key.find("_body")!=key.npos)body=true;
            const auto owner=attach(attach,i);
            auto& mesh=rig.meshes.at(n.mesh);
            if(!mesh.morphs.empty())throw std::runtime_error("Unexpected garment morphs");
            for(auto& bone:mesh.bones)bone.node=uint32_t(attach(attach,bone.node));
            world.nodes.at(owner).mesh=int32_t(world.meshes.size());
            world.meshes.push_back(std::move(mesh));
            outfit.meshes.push_back(owner);
        }
        if(!body)throw std::runtime_error("Missing costume body");
    }
    static void wear(scene::Scene& world,scene::Scene rig){
        Costume costume;
        costume.bind(world,std::move(rig),0);
        // The projected shadow is a child of j_body. Removing only its
        // drawable preserves that child and its inherited actor visibility.
        world.nodes.at(costume.body_).mesh=-1;
        if(costume.outfits_.at(0).covered)world.nodes.at(costume.face_).visible=false;
    }
    void select(unsigned item){selected_=item;}
    void apply(scene::Frame& frame)const{
        for(const auto& [id,outfit]:outfits_){
            if(id==selected_){
                frame.nodes.at(body_).visible=false;
                if(outfit.covered)frame.nodes.at(face_).visible=false;
            }else for(auto node:outfit.meshes)frame.nodes.at(node).visible=false;
        }
    }
};
}
