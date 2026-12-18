#include "combat_geometry.h"
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string>

namespace radiata::scene {
namespace {void require(bool ok,const char* text){if(!ok)throw std::runtime_error(text);}}
CombatGeometryCatalog::CombatGeometryCatalog(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=1024*1024,"Combat geometry exceeds budget");
    std::ifstream in(path);std::string magic;uint32_t count=0;
    require(bool(in>>magic>>count)&&magic=="RADIATA_COMBAT_GEOMETRY_V1"&&count>0&&count<=1024,"Invalid combat geometry catalog");
    for(uint32_t i=0;i<count;++i){uint32_t actor=0,model=0;uint64_t policy=0;CombatGeometry value;
        require(bool(in>>actor>>model>>value.targetRadius>>policy)&&actor>0&&actor<0x1000000&&model>0&&model<256&&
                policy<=UINT32_MAX&&std::isfinite(value.targetRadius)&&value.targetRadius>=0&&value.targetRadius<=1e8f,
                "Invalid combat geometry entry");
        value.movementPolicy=uint32_t(policy);
        require(entries_.emplace(std::pair{actor,model},value).second,"Duplicate combat geometry identity");
    }
    require(!(in>>magic),"Trailing combat geometry data");
}
const CombatGeometry& CombatGeometryCatalog::geometry(uint32_t actor,uint32_t model)const{
    const auto it=entries_.find({actor,model});
    require(it!=entries_.end(),"Missing model-specific combat geometry");return it->second;
}
}
