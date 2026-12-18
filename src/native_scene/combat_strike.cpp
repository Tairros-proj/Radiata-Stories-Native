#include "combat_strike.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void validate(const CombatStrikeSchedule& s){
    require(!s.motion.empty()&&s.motion.size()<=512&&!s.events.empty()&&s.events.size()<=4096&&
        !s.cleanup.empty()&&s.cleanup.size()<=64,"Invalid native strike schedule");
    for(char c:s.motion)require(c>=32&&c<127&&c!='\\'&&c!='"',"Invalid native strike motion");
    int32_t previous=-524288;
    for(bool cleanup:{false,true})for(const auto& e:cleanup?s.cleanup:s.events){
        require(e.frame>=-524288&&e.frame<=524287&&(cleanup||e.frame>=previous),"Invalid strike frame order");
        require(e.sourceOffset>=12&&e.sourceOffset<=0x1000000&&e.sourceOffset%4==0,"Invalid strike provenance");
        require((e.kind==CombatStrikeKind::SetParameter&&e.parameter<255)||
            (e.kind==CombatStrikeKind::ClearGeometry&&e.parameter==255)||
            (e.kind==CombatStrikeKind::Control3&&e.parameter<=255),"Invalid native strike operation");
        require(!cleanup||(e.kind==CombatStrikeKind::ClearGeometry&&e.frame==0),"Invalid strike cleanup");
        if(!cleanup)previous=e.frame;
    }
}
CombatStrikeKind kind(const std::string& v){
    if(v=="set")return CombatStrikeKind::SetParameter;
    if(v=="clear")return CombatStrikeKind::ClearGeometry;
    require(v=="control3","Invalid strike operation name");return CombatStrikeKind::Control3;
}
}
CombatStrikeCatalog::CombatStrikeCatalog(std::vector<CombatStrikeSchedule> rows){
    require(!rows.empty()&&rows.size()<=4096,"Invalid strike catalog count");
    for(auto& row:rows){validate(row);const auto key=row.motion;
        require(schedules_.emplace(key,std::move(row)).second,"Duplicate strike motion");}
}
CombatStrikeCatalog::CombatStrikeCatalog(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=4*1024*1024,"Strike catalog exceeds budget");
    std::ifstream in(path);std::string header;uint32_t count=0;
    require(bool(in>>header>>count)&&header=="RADIATA_COMBAT_STRIKES_V1"&&count>0&&count<=4096,"Invalid strike catalog header");
    for(uint32_t i=0;i<count;++i){CombatStrikeSchedule row;uint32_t n=0,c=0;
        require(bool(in>>std::quoted(row.motion)>>n>>c)&&n>0&&n<=4096&&c>0&&c<=64,"Invalid strike catalog row");
        for(bool cleanup:{false,true})for(uint32_t j=0;j<(cleanup?c:n);++j){CombatStrikeEvent e;std::string op;
            require(bool(in>>e.frame>>op>>e.parameter>>e.sourceOffset),"Truncated strike event");e.kind=kind(op);
            (cleanup?row.cleanup:row.events).push_back(e);}
        validate(row);const auto key=row.motion;require(schedules_.emplace(key,std::move(row)).second,"Duplicate strike motion");}
    std::string extra;require(!(in>>extra),"Trailing strike catalog data");
}
const CombatStrikeSchedule& CombatStrikeCatalog::schedule(const std::string& motion)const{
    const auto i=schedules_.find(motion);require(i!=schedules_.end(),"Unresolved native strike motion");return i->second;
}
CombatStrikeTimeline::CombatStrikeTimeline(const CombatStrikeSchedule& s):schedule_(s){validate(s);}
std::vector<CombatStrikeEvent> CombatStrikeTimeline::begin(float frame){
    require(!active_&&std::isfinite(frame)&&frame<=0,"Invalid strike begin; positive seek is unresolved");
    std::vector<CombatStrikeEvent> result;
    for(const auto& e:schedule_.events)if(float(e.frame)==frame)result.push_back(e);
    frame_=frame;active_=true;return result;
}
std::vector<CombatStrikeEvent> CombatStrikeTimeline::advance(float frame){
    require(active_&&std::isfinite(frame)&&frame>=frame_,"Invalid strike timeline advance");
    std::vector<CombatStrikeEvent> result;
    for(const auto& e:schedule_.events)if(frame_<float(e.frame)&&float(e.frame)<=frame)result.push_back(e);
    frame_=frame;return result;
}
std::vector<CombatStrikeEvent> CombatStrikeTimeline::finish(){
    if(!active_)return{};active_=false;return schedule_.cleanup;
}
float combatStrikeEnvelopeAngle(const CombatTechniqueParameter& p){
    require(p.angle0a<=65535,"Invalid strike angle");
    return float(p.angle0a)*std::bit_cast<float>(uint32_t(0x3c8efa35));
}
CombatStrikeEffect combatSetStrikeParameter(const CombatStrikeState& state,const CombatTechniqueParameter& p,float weapon){
    require(p.index<255&&p.flags02<=255&&p.flags0e<=255&&p.property08<=65535&&p.angle0a<=65535&&
        std::isfinite(weapon),"Invalid strike activation inputs");
    CombatStrikeEffect r;r.state=state;r.state.activeParameter=int32_t(p.index);
    float radius=p.property08==65535?std::bit_cast<float>(uint32_t(0x4e6e6b28)):float(p.property08);
    radius=std::max(radius,std::bit_cast<float>(uint32_t(0x3dcccccd)));
    if(p.flags02&4)radius=std::max(radius+weapon,0.f);
    require(std::isfinite(radius),"Nonfinite strike envelope");
    r.envelopeRadius=radius;r.envelopeAngle=combatStrikeEnvelopeAngle(p);
    r.state.handleFlags=(state.handleFlags&~0xffc00000u)|((p.flags0e>>2)<<22);
    r.setAction6e=true;return r;
}
CombatStrikeEffect combatClearStrikeGeometry(const CombatStrikeState& state){
    CombatStrikeEffect r;r.state=state;r.state.handleFlags&=~0xffc00000u;r.clearTargetCooldowns=true;return r;
}
CombatStrikeState combatResetStrikeParameter(const CombatStrikeState& state){auto r=state;r.activeParameter=-1;return r;}
}
