#include "combat_travel_settings.h"
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
}
CombatTravelSettings::CombatTravelSettings(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=1024*1024,"Native travel settings exceed budget");
    std::ifstream in(path);std::string signature;int64_t count=0;
    require(bool(in>>signature>>count)&&signature=="RADIATA_COMBAT_TRAVEL_SETTINGS_V1"&&count>0&&count<=1024,
            "Invalid native travel settings header");
    for(int64_t i=0;i<count;++i){int64_t actor=0,model=0;CombatTravelModelSettings settings;auto& profile=settings.profile;
        require(bool(in>>actor>>model>>profile.facingRate>>settings.facingTranslationTolerance)&&actor>0&&actor<0x1000000&&model>0&&model<256&&
            std::isfinite(profile.facingRate)&&profile.facingRate>=0&&profile.facingRate<=3.14159265359f&&
            std::isfinite(settings.facingTranslationTolerance)&&settings.facingTranslationTolerance>=0,
            "Invalid native travel model settings");
        for(auto& value:profile.capabilities){int64_t flag=0;
            require(bool(in>>flag)&&flag>=0&&flag<=31&&(flag&3)<=2,"Invalid native travel capabilities");value=uint8_t(flag);}
        require(profiles_.emplace(std::pair{uint32_t(actor),uint32_t(model)},settings).second,"Duplicate native travel model settings");
    }
    require(!(in>>signature),"Trailing native travel settings");
}
const CombatTravelProfile& CombatTravelSettings::profile(uint32_t actor,uint32_t model)const{
    const auto found=profiles_.find({actor,model});require(found!=profiles_.end(),"Missing selected-model travel settings");return found->second.profile;
}
float CombatTravelSettings::facingTolerance(uint32_t actor,uint32_t model)const{
    const auto found=profiles_.find({actor,model});require(found!=profiles_.end(),"Missing selected-model travel settings");return found->second.facingTranslationTolerance;
}
}
