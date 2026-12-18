#include "combat_stats.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

namespace radiata::scene {
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
int32_t maximum(const CombatRosterStats& r){
    const int64_t sum=int64_t(r.maxHpBase)+r.maxHpAdditive;
    require(sum>=std::numeric_limits<int32_t>::min()&&sum<=std::numeric_limits<int32_t>::max(),"Combat max HP arithmetic overflow");
    return int32_t(std::clamp<int64_t>(sum,0,r.maxHpCeiling));
}
void roster(const CombatRosterStats& r){
    require(r.currentHp>=0&&r.maxHpCeiling>=0&&r.volty<=255&&r.level<=255&&r.defenseElement<=7,"Invalid combat roster fields");
    for(size_t i=0;i<4;++i)require(r.base[i]>=-32768&&r.base[i]<=32767&&r.additive[i]>=-32768&&r.additive[i]<=32767,"Invalid signed combat attribute");
    (void)maximum(r);
}
void equipment(std::span<const CombatEquipmentStats> items){
    require(items.size()<=4,"Combat equipment budget exceeded");
    std::array<unsigned,4> counts{};std::set<uint32_t> ids;
    for(const auto& e:items){
        require(e.item>0&&e.item<1024&&e.category>=1&&e.category<=3&&ids.insert(e.item).second,"Invalid or duplicate combat equipment");
        require(++counts[e.category]<=(e.category==3?2u:1u),"Duplicate combat equipment category");
        require(e.attackBonus<=255&&e.defenseBonus<=255&&e.attackElement<=7&&e.defenseElement<=7&&e.packedResistances<=0xfffff&&
                std::isfinite(e.weaponFloatC4)&&(e.weaponFloatC4==-20||e.weaponFloatC4==0||e.weaponFloatC4==20),"Invalid combat equipment stats");
        require(e.category==1||(!e.attackBonus&&!e.attackElement&&e.weaponFloatC4==0),"Weapon stats on nonweapon item");
        require(e.category==2||(!e.defenseBonus&&!e.defenseElement),"Armor stats on nonarmor item");
        require(e.category!=1||!e.packedResistances,"Resistance fields on weapon item");
        require(e.effect==0||e.effect==0x201a||e.effect==0x201c||e.effect==0x2071,"Unsupported combat equipment effect");
        require(e.effect||!e.parameter,"Parameter without combat equipment effect");
    }
}
uint32_t attribute(const CombatRosterStats& r,size_t i){return uint32_t(std::clamp(r.base[i]+r.additive[i],0,999));}
int32_t signedHalf(uint32_t value){const uint32_t low=value&65535u;return low<32768u?int32_t(low):int32_t(low)-65536;}
void skills(std::span<const CombatSkillStats> values){
    require(values.size()<=1,"Multiple selected active combat skills");
    for(const auto& s:values){
        require(s.skill>=1&&s.skill<=50&&s.tier>=1&&s.tier<=5,"Invalid selected combat skill");
        require(s.effect==0xc020||s.effect==0xc028,"Unsupported selected combat skill effect");
    }
}
template<class T>void number(std::istream& in,T& value){
    if constexpr(std::is_unsigned_v<T>){in>>std::ws;require(in.peek()!='-',"Negative unsigned combat stats field");}
    require(bool(in>>value),"Truncated combat stats catalog");
}
void label(std::istream& in,const char* expected){std::string token;number(in,token);require(token==expected,"Invalid combat stats record tag");}
std::vector<CombatStatDefinition> read(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=1024*1024,"Combat stats catalog exceeds budget");
    std::ifstream in(path);require(bool(in),"Cannot open combat stats catalog");std::string magic;number(in,magic);
    require(magic=="RADIATA_COMBAT_STATS_V1"||magic=="RADIATA_COMBAT_STATS_V2","Invalid combat stats catalog");const bool v2=magic=="RADIATA_COMBAT_STATS_V2";
    uint32_t count=0;number(in,count);require(count>0&&count<=304,"Invalid combat stats actor count");
    std::vector<CombatStatDefinition> records;records.reserve(count);
    for(uint32_t i=0;i<count;++i){
        label(in,"actor");CombatStatDefinition d;auto& r=d.seed;uint32_t innate=0,itemCount=0;
        number(in,d.actor);number(in,d.activeEffects);number(in,r.currentHp);number(in,r.maxHpBase);number(in,r.maxHpAdditive);number(in,r.maxHpCeiling);
        number(in,r.volty);number(in,r.level);number(in,r.defenseElement);number(in,r.packedResistances);number(in,innate);
        require(innate<=1,"Invalid innate resistance flag");r.useInnateResistances=innate!=0;
        for(size_t n=0;n<4;++n){number(in,r.base[n]);number(in,r.additive[n]);}
        number(in,itemCount);require(itemCount<=4,"Combat equipment budget exceeded");
        for(uint32_t j=0;j<itemCount;++j){
            label(in,"item");CombatEquipmentStats e;
            number(in,e.item);number(in,e.category);number(in,e.attackBonus);number(in,e.defenseBonus);number(in,e.attackElement);number(in,e.defenseElement);
            number(in,e.weaponFloatC4);number(in,e.packedResistances);number(in,e.effect);number(in,e.parameter);d.equipment.push_back(e);
        }
        if(v2){label(in,"skills");uint32_t count=0;number(in,count);require(count<=1,"Multiple selected active combat skills");
            for(uint32_t j=0;j<count;++j){label(in,"skill");CombatSkillStats s;number(in,s.skill);number(in,s.tier);number(in,s.effect);number(in,s.parameter);d.skills.push_back(s);}}
        records.push_back(std::move(d));
    }
    std::string tail;require(!(in>>tail),"Trailing combat stats catalog data");return records;
}
}
CombatRosterStats applyEquipmentStatEffects(const CombatRosterStats& seed,std::span<const CombatEquipmentStats> items){
    roster(seed);equipment(items);auto result=seed;
    // Source2e92a0 stores the signed low half of request+14, then2e9450/70/80
    // adds it through SH to the chosen signed additive. Preserve SH wrapping.
    for(const auto& e:items){
        if(!e.effect)continue;
        const size_t index=e.effect==0x201a?0:e.effect==0x201c?2:3;
        result.additive[index]=signedHalf(uint32_t(result.additive[index]+signedHalf(e.parameter)));
    }
    return result;
}
CombatRosterStats applySkillStatEffects(const CombatRosterStats& input,std::span<const CombatSkillStats> values){
    roster(input);skills(values);auto result=input;
    for(const auto& s:values)if(s.effect==0xc020)
        result.additive[3]=signedHalf(uint32_t(result.additive[3]+signedHalf(s.parameter)));
    // C028 affects only the live modifier block on battle activation, not the
    // roster. Its separate contribution is published by catalog.effective().
    return result;
}
EffectiveCombatStats calculateCombatStats(const CombatRosterStats& r,std::span<const CombatEquipmentStats> items,uint32_t activeEffects){
    roster(r);equipment(items);require((activeEffects&~CombatDefenseZeroEffect)==0,"Unresolved combat active effect mask");
    EffectiveCombatStats out;out.currentHp=r.currentHp;out.maxHp=maximum(r);out.volty=r.volty;out.level=r.level;
    out.baseS=attribute(r,0);out.baseV=attribute(r,1);out.baseD=attribute(r,2);out.baseL=attribute(r,3);
    uint32_t weapon=0,armor=0;out.defenseElement=r.defenseElement;
    std::array<uint32_t,4> packed{};size_t packedCount=0;
    if(r.useInnateResistances)packed[packedCount++]=r.packedResistances;
    for(const auto& e:items){
        if(e.category==1){weapon=e.attackBonus;out.attackElement=e.attackElement;out.weaponFloatC4=e.weaponFloatC4;}
        else {packed[packedCount++]=e.packedResistances;if(e.category==2){armor=e.defenseBonus;out.defenseElement=e.defenseElement;}}
    }
    // Source3bb330/460 and3bb4c0: integer division after base-pair clamping.
    out.attack=std::min(999u,out.baseS+weapon);
    out.defense=(activeEffects&CombatDefenseZeroEffect)?0:std::min(999u,armor+out.baseV+out.baseD/2+out.baseL/5);
    out.secondaryA4=out.flatDamageA8=out.baseD/10+out.baseL/20;out.secondaryAc=out.baseL/8;
    constexpr std::array<uint32_t,4> decoded{0,25,50,100};
    for(uint32_t i=0;i<11;++i){
        // Source SRLV masks shift to5bits. Slot0 reads bits30..31 from seed;
        // the20-bit equipment field always contributes0 to that slot.
        const uint32_t shift=(2*(i-1))&31;
        for(size_t n=0;n<packedCount;++n)out.equipmentResistances[i]=std::max(out.equipmentResistances[i],decoded[(packed[n]>>shift)&3]);
    }
    return out;
}
CombatRosterStats initializeCombatRoster(const CombatRosterStats& seed,bool restoreHpAndVolty){
    roster(seed);auto out=seed;const auto hp=maximum(seed);
    if(out.currentHp==0)out.currentHp=std::min(1,hp); //3bbed8..3bbf88
    if(restoreHpAndVolty){out.currentHp=hp;out.volty=50;} //3b07a0..3b08e8
    return out;
}
CombatStatsCatalog::CombatStatsCatalog(const std::filesystem::path& path):CombatStatsCatalog(read(path)){}
CombatStatsCatalog::CombatStatsCatalog(std::vector<CombatStatDefinition> records){
    require(!records.empty()&&records.size()<=304,"Invalid combat stats actor count");
    for(auto& record:records){
        require(record.actor>0&&record.actor<=304,"Invalid personal combat actor");
        (void)calculateCombatStats(applySkillStatEffects(applyEquipmentStatEffects(record.seed,record.equipment),record.skills),record.equipment,record.activeEffects);
        require(definitions_.emplace(record.actor,std::move(record)).second,"Duplicate combat stat actor");
    }
}
const CombatStatDefinition& CombatStatsCatalog::definition(uint32_t actor)const{
    const auto found=definitions_.find(actor);require(found!=definitions_.end(),"Unbound combat stat actor");return found->second;
}
EffectiveCombatStats CombatStatsCatalog::equipped(uint32_t actor)const{
    const auto& d=definition(actor);return calculateCombatStats(applyEquipmentStatEffects(d.seed,d.equipment),d.equipment,d.activeEffects);
}
EffectiveCombatStats CombatStatsCatalog::effective(uint32_t actor)const{
    const auto& d=definition(actor);auto result=calculateCombatStats(applySkillStatEffects(applyEquipmentStatEffects(d.seed,d.equipment),d.skills),d.equipment,d.activeEffects);
    for(const auto& s:d.skills)if(s.effect==0xc028)result.skillElementResistanceContributions[4]=signedHalf(s.parameter);
    return result;
}
}
