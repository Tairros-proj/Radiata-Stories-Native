#pragma once
#include "healing.h"
#include <tuple>

namespace radiata::frontend {
// Effect 1015 is a property of one technique parameter. Enemy AI and
// party actions have different tables, but dispatch the same effect.
class RoadTheft {
    using Key=std::tuple<unsigned,unsigned,unsigned>;
    std::map<Key,float> moves_;
    std::map<unsigned,std::vector<unsigned>> slots_;
public:
    explicit RoadTheft(const AssetProfiles& assets){
        std::ifstream in(assets.resolve("Config/battle-theft.txt").path);
        std::string tag;unsigned moves,owners;
        if(!(in>>tag>>moves>>owners)||tag!="RADIATA_BATTLE_THEFT_V1"||!moves||moves>4096||owners>304)
            throw std::runtime_error("Invalid theft table");
        for(unsigned i=0;i<moves;++i){
            unsigned actor,clip,param;float strength;
            if(!(in>>actor>>clip>>param>>strength)||!actor||actor>=65536||clip>255||param>255||
               !(strength>0&&strength<=10)||!moves_.emplace(Key{actor,clip,param},strength).second)
                throw std::runtime_error("Invalid theft parameter");
        }
        for(unsigned i=0;i<owners;++i){
            unsigned actor,count;
            if(!(in>>actor>>count)||!actor||actor>304||!count||count>110||slots_.contains(actor))
                throw std::runtime_error("Invalid personal inventory");
            auto& slots=slots_[actor];
            for(unsigned j=0;j<count;++j){
                unsigned id;
                if(!(in>>id)||!id||id>=1024)throw std::runtime_error("Invalid personal item");
                slots.push_back(id);
            }
        }
        if(in>>tag)throw std::runtime_error("Trailing theft data");
    }
    float power(unsigned actor,unsigned clip,unsigned parameter)const{
        auto i=moves_.find({actor,clip,parameter});
        return i==moves_.end()?0.f:i->second;
    }
    // 3bbfec..3bc008 and 3bc770: preselect at spawn, not on each hit.
    unsigned personal(unsigned actor,const HealingCatalog& items,scene::CombatRandom& rng)const{
        auto p=slots_.find(actor);
        if(p==slots_.end())return 0;
        std::vector<unsigned> pool;
        for(auto id:p->second)if(items.stealable(id))pool.push_back(id);
        return pool.empty()?0:pool[rng.modulo(unsigned(pool.size()))];
    }
    // Marked possessions are split into two pools. The fixed growth
    // grants survive theft but are permanently removed on first victory;
    // sales inventory, unmarked gear and ordinary items are never here.
    template<class Grant>
    void awardGrowth(unsigned actor,const HealingCatalog& items,FieldProgress& progress,Grant grant)const{
        constexpr uint32_t spent=0x59070000u;
        auto row=slots_.find(actor);
        if(row==slots_.end()||progress.counters.contains(spent|actor))return;
        bool awarded=false;
        for(auto item:row->second)if(items.guaranteedDrop(item)){
            grant(item,1u);
            awarded=true;
        }
        if(awarded)progress.counters[spent|actor]=1;
    }
    // The final hostile's normal slot gets a separate luck contest.
    // Unlike the ordinary monster rate, item revision scales only the
    // first die. The party average excludes equipment and temporary buffs.
    static bool normalDrop(unsigned averageLuck,unsigned statusLuck,unsigned revision,
                           unsigned roll100,unsigned roll250){
        const float scale=float(100+revision)/100.f;
        return unsigned(float(averageLuck/8)+scale*float(roll100))>=statusLuck*2+roll250;
    }
};
}
