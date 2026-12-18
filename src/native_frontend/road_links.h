#pragma once
#include "asset_profiles.h"
#include <algorithm>
#include <array>
#include <fstream>
#include <iomanip>
#include <map>
#include <stdexcept>

namespace radiata::frontend {
// A Link is one party-wide task, not four independent status effects.
// The last accepted contact on each participant replaces that slot's sample.
struct RoadLinks {
    enum Type : unsigned { None=0, Wave=1, Guard=4, Attack=10 };
    struct Definition {
        std::string label;
        std::map<unsigned,unsigned> modifiers;
    };
    std::array<Definition,11> types;
    std::string title,cancel;
    unsigned minimum=0,required=0,cap=0;
    float normal=0,blocked=0,parry=0;
    bool available=false,page=false;
    struct Active {
        struct Contact {uint64_t tick=0;int damage=0;unsigned guard=0,rank=0;};
        unsigned id=0;
        float balance=0;
        std::array<Contact,4> latest{};
        std::array<uint64_t,4> issued{};
        uint64_t through=0;
    } active;
    void load(const AssetProfiles& assets){
        std::ifstream in(assets.resolve("Config/battle-links.txt").path);
        std::string tag;unsigned count=0;
        if(!(in>>tag>>count>>minimum>>required>>normal>>blocked>>parry>>cap>>std::quoted(cancel))||
           tag!="RADIATA_BATTLE_LINKS_V1"||count!=10||minimum<2||minimum>4||required>100||
           cap!=100||!(normal>0&&blocked>0&&parry>0))throw std::runtime_error("Invalid battle Link table");
        for(unsigned i=1;i<=count;++i){
            auto& row=types[i];unsigned id,n;
            if(!(in>>id>>std::quoted(row.label)>>n)||id!=i||n>16||row.label.empty())
                throw std::runtime_error("Invalid Link definition");
            for(unsigned j=0;j<n;++j){
                unsigned key,value;
                if(!(in>>key>>value)||value>100||!row.modifiers.emplace(key,value).second)
                    throw std::runtime_error("Invalid Link modifier");
            }
        }
        std::ifstream labels(assets.resolve("Config/field-item-labels.txt").path);
        unsigned k;std::string name;
        if(labels>>tag>>count&&tag=="RADIATA_FIELD_ITEM_LABELS_V1")
            while(labels>>k>>std::quoted(name))if(k==37){title=name;break;}
        if(title.empty()||in>>tag)throw std::runtime_error("Invalid Link menu");
    }
    unsigned modifier(unsigned key)const{
        const auto& row=types.at(active.id).modifiers;
        const auto it=row.find(key);
        return it==row.end()?0:it->second;
    }
    void start(unsigned id,uint64_t tick){
        active={};active.id=id;active.through=tick;
    }
    void record(size_t slot,uint64_t tick,int damage,unsigned guard,unsigned rank){
        if(active.id&&tick>active.through&&slot<active.latest.size()&&tick>=active.latest[slot].tick)
            active.latest[slot]={tick,damage,guard,std::min(rank,cap)};
    }
    // 3c3430 awards Guard parries before 3c5a88 bills incoming damage.
    // Preserve fractional VP on the Link, separately from normal VP gains.
    void settle(int& meter,uint64_t tick){
        if(!active.id||tick<=active.through)return;
        const bool guarding=active.id==Guard;
        if(guarding)for(auto& c:active.latest)
            if(c.tick>active.through&&c.tick<=tick&&c.guard==1)active.balance+=parry;
        for(auto& c:active.latest){
            if(c.tick<=active.through||c.tick>tick||c.damage<=0)continue;
            const float cost=c.guard!=1?normal:guarding?0.f:blocked;
            active.balance-=cost*float(cap-c.rank)/float(cap);
        }
        active.through=tick;
        const int change=int(active.balance);
        active.balance-=float(change);
        meter=std::clamp(meter+change,0,100);
    }
};
}

