#include "card.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace radiata::frontend {
StartupCard::StartupCard(const std::filesystem::path& file){
    std::ifstream in(file);std::string magic,extra;
    if(!std::getline(in,magic)||magic!="RADIATA_CARD_V1"||!(in>>id>>fadeIn>>hold>>fadeOut>>rect[0]>>rect[1]>>rect[2]>>rect[3])||in>>extra)
        throw std::runtime_error("Invalid startup card");
    for(auto value:{fadeIn,hold,fadeOut})if(!std::isfinite(value)||value<=0||value>3600)throw std::runtime_error("Invalid startup timing");
    for(auto value:rect)if(!std::isfinite(value)||value<0||value>1)throw std::runtime_error("Invalid startup rectangle");
    if(rect[0]>=rect[2]||rect[1]>=rect[3])throw std::runtime_error("Empty startup rectangle");reset();
}
void StartupCard::reset(){tick=0;outAt=fadeIn+hold;end=outAt+fadeOut;}
void StartupCard::advance(double delta,bool skip){
    if(!std::isfinite(delta)||delta<0||delta>36000)throw std::runtime_error("Invalid startup clock");
    tick+=delta;
    if(skip&&tick>=fadeIn&&tick<outAt){outAt=tick;end=tick+std::min(15.0,fadeOut);}
}
float StartupCard::opacity()const{
    if(tick<fadeIn)return float(tick/fadeIn);
    return tick<outAt?1.0f:float(std::clamp((end-tick)/(end-outAt),0.0,1.0));
}
}
