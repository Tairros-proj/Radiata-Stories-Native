#include "combat_techniques.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>

namespace radiata::scene {
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void byte(uint32_t value){require(value<=255,"Technique byte exceeds range");}
void half(uint32_t value){require(value<=65535,"Technique halfword exceeds range");}
uint32_t number(std::istream& in,uint32_t maximum=0xffffffffu){uint64_t n;
    require(bool(in>>n)&&n<=maximum,"Invalid native technique integer");return uint32_t(n);}
float scalar(std::istream& in){float value;require(bool(in>>value)&&std::isfinite(value),"Invalid native technique scalar");return value;}
void token(std::istream& in,const char* expected){std::string value;require(bool(in>>value)&&value==expected,"Invalid native technique structure");}
}
CombatTechniqueCatalog::CombatTechniqueCatalog(std::vector<CombatTechniqueSection> sections,bool progressDefaults)
    :sections_(std::move(sections)),progressDefaults_(progressDefaults){validate();}
CombatTechniqueCatalog::CombatTechniqueCatalog(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=8*1024*1024,"Native technique catalog exceeds budget");
    std::ifstream in(path);token(in,"RADIATA_COMBAT_TECHNIQUES_V1");
    progressDefaults_=number(in,1)!=0;const auto count=number(in,256);
    for(uint32_t i=0;i<count;++i){token(in,"section");CombatTechniqueSection s;
        for(auto& v:s.selectors)v=number(in,255);
        s.actionUpperBound=number(in,255);s.comboCount=number(in,255);
        token(in,"defaults");for(auto& v:s.defaults)v=number(in,255);
        token(in,"combos");for(uint32_t j=0;j<s.comboCount*(s.comboCount+1);++j)s.combos.push_back(number(in,255));
        token(in,"actions");const auto actions=number(in,255);
        for(uint32_t j=0;j<actions;++j){token(in,"action");CombatTechniqueAction a;a.id=number(in,65535);a.flags=number(in,255);
            for(auto& v:a.metadata)v=number(in,255);const auto parameters=number(in,255);
            for(uint32_t k=0;k<parameters;++k){token(in,"parameter");CombatTechniqueParameter p;
                p.index=number(in,255);p.flags01=number(in,255);p.flags02=number(in,255);p.property03=number(in,255);
                p.resource04=number(in,65535);p.angle06=number(in,65535);p.property08=number(in,65535);p.angle0a=number(in,65535);p.property0c=number(in,65535);
                p.flags0e=number(in,255);p.damageKind=number(in,255);p.extent10=scalar(in);p.power14=scalar(in);
                p.property18=number(in,65535);p.property1a=number(in,65535);for(auto& v:p.effects)v=number(in);
                a.parameters.push_back(p);}
            require(s.actions.emplace(a.id,std::move(a)).second,"Duplicate native technique action");}
        sections_.push_back(std::move(s));}
    std::string extra;if(in>>extra){require(extra=="reaction_weights","Trailing native technique data");
        std::array<uint8_t,13> weights{};for(auto& v:weights)v=uint8_t(number(in,255));reactionWeights_=weights;
        require(!(in>>extra),"Trailing native technique data");}validate();
}
void CombatTechniqueCatalog::validate()const{
    require(!sections_.empty()&&sections_.size()<=256,"Invalid native technique section count");
    size_t budget=0;
    for(const auto& s:sections_){for(auto v:s.selectors)byte(v);for(auto v:s.defaults)byte(v);
        byte(s.actionUpperBound);byte(s.comboCount);require(s.combos.size()==size_t(s.comboCount)*(s.comboCount+1),"Invalid native combo table extent");
        for(auto v:s.combos)byte(v);
        require((s.actionUpperBound==0)==s.actions.empty(),"Invalid native technique action extent");
        for(const auto& [id,a]:s.actions){require(id==a.id&&id<s.actionUpperBound&&a.parameters.size()<=255,"Invalid native technique action");byte(a.flags);for(auto v:a.metadata)byte(v);
            for(size_t i=0;i<a.parameters.size();++i){const auto& p=a.parameters[i];require(p.index==i,"Unresolved sparse native attack parameters");
                byte(p.flags01);byte(p.flags02);byte(p.property03);half(p.resource04);half(p.angle06);half(p.property08);half(p.angle0a);half(p.property0c);
                byte(p.flags0e);byte(p.damageKind);half(p.property18);half(p.property1a);require(std::isfinite(p.extent10)&&std::isfinite(p.power14),"Nonfinite native attack parameter");}
            budget+=a.parameters.size();require(budget<=65536,"Native attack parameter budget exceeded");}}
}
CombatTechniqueCatalog::Selection CombatTechniqueCatalog::select(std::array<uint32_t,3> key,std::optional<std::array<uint32_t,5>> progress)const{
    for(auto v:key)byte(v);if(progress)for(auto v:*progress)byte(v);
    require(progressDefaults_||!progress,"Progress defaults supplied to authored technique catalog");
    Selection result;result.reactionWeights=reactionWeights_;bool wildcard1=true,wildcard2=true;
    for(size_t i=0;i<sections_.size();++i){const auto& s=sections_[i];const auto& q=s.selectors;
        if(q[0]!=key[0]||(q[1]&&q[1]!=key[1])||(q[2]&&q[2]!=key[2]))continue;
        if(q[1])wildcard1=false;else if(!wildcard1)continue;
        if(q[2])wildcard2=false;else if(!wildcard2)continue;
        result.appliedSections.push_back(i);
        if(s.actionUpperBound)result.actions=s.actions;
        result.defaults=progressDefaults_?progress:std::optional(s.defaults);
        if(s.comboCount){result.comboCount=s.comboCount;result.combos=s.combos;}}
    require(!result.appliedSections.empty(),"No matching native technique profile");return result;
}
const CombatTechniqueAction& CombatTechniqueCatalog::Selection::action(uint32_t id)const{
    const auto found=actions.find(id);require(found!=actions.end(),"Unbound native technique action");return found->second;
}
const CombatTechniqueParameter& CombatTechniqueCatalog::Selection::parameter(uint32_t id,uint32_t index)const{
    const auto& a=action(id);require(index<a.parameters.size(),"Unbound native attack parameter");return a.parameters[index];
}
}
