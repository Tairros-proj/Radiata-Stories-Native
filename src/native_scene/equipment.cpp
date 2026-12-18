#include "equipment.h"
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <stdexcept>

namespace radiata::scene {
namespace {void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}}
void EquipmentController::validate(const EquipmentBinding& b,const Bindings& bindings)const{
    require(b.owner<scene_.nodes.size()&&b.prop<scene_.nodes.size()&&b.mount<scene_.nodes.size(),"Invalid native equipment binding");
    require(b.owner!=b.prop&&scene_.nodes[b.owner].parent==-1&&scene_.nodes[b.prop].parent==-1,"Equipment requires distinct logical actor roots");
    const auto category=bindings.find({b.owner,b.category});
    require(category==bindings.end()||category->second.size()<2,"Native equipment category exceeds two source slots");
    size_t total=0;
    for(const auto& [key,items]:bindings){total+=items.size();
        for(const auto& prior:items)require(prior.prop!=b.prop,"Equipment prop has multiple owners/categories/slots");}
    require(total<4096,"Native equipment bindings exceed budget");
    // A mount belongs to this owner's explicitly supplied skeleton, never to
    // an unrelated actor or the prop itself. No name-derived offsets exist.
    bool found=false;size_t remaining=scene_.nodes.size();
    for(int32_t node=int32_t(b.mount);node>=0;node=scene_.nodes[size_t(node)].parent){
        require(size_t(node)<scene_.nodes.size()&&remaining--,"Invalid equipment mount hierarchy");
        if(size_t(node)==b.owner){found=true;break;}
    }
    require(found&&b.mount!=b.owner,"Equipment mount is not an owner bone");
}
void EquipmentController::bind(EquipmentBinding binding){
    require(present_.empty(),"Cannot change equipment bindings after activation");
    validate(binding,bindings_);bindings_[{binding.owner,binding.category}].push_back(binding);
}
void EquipmentController::load(const std::filesystem::path& path){
    require(present_.empty(),"Cannot load equipment bindings after activation");
    require(std::filesystem::file_size(path)<=1024*1024,"Equipment catalog exceeds budget");
    std::ifstream input(path);std::string magic;uint64_t count;
    require(bool(input>>magic>>count)&&magic=="RADIATA_EQUIPMENT_V1"&&count<=4096,"Invalid native equipment catalog");
    auto staged=bindings_;
    for(uint64_t index=0;index<count;++index){
        std::string owner,prop,mount;uint64_t category,model;
        require(bool(input>>std::quoted(owner)>>category>>std::quoted(prop)>>model>>std::quoted(mount))&&
            !owner.empty()&&owner.size()<=256&&!prop.empty()&&prop.size()<=256&&!mount.empty()&&mount.size()<=256&&
            category<=std::numeric_limits<uint32_t>::max()&&model<=std::numeric_limits<uint32_t>::max(),"Invalid native equipment row");
        EquipmentBinding binding{scene_.find(owner),uint32_t(category),scene_.find(prop),uint32_t(model),scene_.find(mount)};
        validate(binding,staged);staged[{binding.owner,binding.category}].push_back(binding);
    }
    require(!(input>>magic),"Trailing native equipment catalog data");bindings_=std::move(staged);
}
void EquipmentController::show(double tick,size_t owner,uint32_t category){
    require(std::isfinite(tick)&&tick>=0&&tick<=1e9,"Invalid native equipment tick");
    const Key key{owner,category};const auto found=bindings_.find(key);
    require(found!=bindings_.end(),"Unbound native equipment owner/category");
    // Original297ab0 returns immediately when the equipment already exists.
    // Repeating show must not reset motion, placement, model or visibility.
    if(present_.contains(key))return;
    // Both source slots are one category operation. Reject every missing model
    // and every planned dynamic-parent cycle before selecting either model.
    // Catalog row order remains the original first-slot/second-slot order.
    for(const auto& binding:found->second)
        require(animation_.hasModel(binding.prop,binding.model),"Unbound native equipment model");
    std::map<size_t,int32_t> plannedParents;
    for(const auto& binding:found->second){
        plannedParents[binding.prop]=int32_t(binding.mount);
        size_t remaining=scene_.nodes.size();
        for(int32_t node=int32_t(binding.mount);node>=0;){
            require(size_t(node)<scene_.nodes.size()&&remaining--&&size_t(node)!=binding.prop,"Cyclic native equipment attachment");
            const auto planned=plannedParents.find(size_t(node));
            node=planned==plannedParents.end()?animation_.attachmentParent(size_t(node),tick):planned->second;
        }
    }
    for(const auto& binding:found->second){
        animation_.selectModel(tick,binding.prop,binding.model);
        animation_.attach(tick,binding.prop,binding.mount,false);
        animation_.position(tick,binding.prop,{0,0,0});
        animation_.rotation(tick,binding.prop,{0,0,0});
        animation_.enable(tick,binding.prop,true);
    }
    present_.insert(key);
}
void EquipmentController::hide(double tick,size_t owner,uint32_t category){
    require(std::isfinite(tick)&&tick>=0&&tick<=1e9,"Invalid native equipment tick");
    const Key key{owner,category};const auto found=bindings_.find(key);
    require(found!=bindings_.end(),"Unbound native equipment owner/category");
    if(!present_.contains(key))return;
    for(const auto& b:found->second){
        animation_.enable(tick,b.prop,false);
        animation_.attach(tick,b.prop,std::nullopt,false);
    }
    present_.erase(key);
}
}
