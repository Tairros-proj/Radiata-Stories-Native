#pragma once
#include "field_save.h"
#include "asset_profiles.h"
#include <algorithm>
#include <array>
#include <fstream>
#include <iomanip>
#include <map>

namespace radiata::frontend {
// Resource 23, word at +0x14 (already carried by field-item-data).
// Quantities remain aggregated in old and new saves. A bank's occupied
// rows, not its number of distinct keys, determine whether a grant fits.
struct BagRule {
    unsigned flags=0;
    bool individual()const{return flags&0x100000;}
    bool special()const{return flags&0x100;}
    bool discardable()const{return flags&0x8000;}
    bool usable(bool combat)const{return flags&(combat?0x400:0x200);}
    unsigned slots(unsigned n)const{return individual()?n:unsigned(n!=0);}
    unsigned limit()const{return special()?10u:100u;}
    unsigned maxCopies()const{return individual()?limit():99u;}
    template<class Table>
    static unsigned used(const Table& table,const std::map<unsigned,unsigned>& stock,bool special){
        unsigned n=0;
        for(const auto& [id,count]:stock){
            if(!id||!count||!table.contains(id))continue;
            BagRule row{table.at(id).flags};
            if(row.special()==special)n+=row.slots(count);
        }
        return n;
    }
    template<class Table>
    static unsigned space(const Table& table,const std::map<unsigned,unsigned>& stock,unsigned id){
        if(!id||!table.contains(id))return 0;
        const BagRule row{table.at(id).flags};
        const auto n=stock.contains(id)?stock.at(id):0u;
        if(!row.individual()&&n)return 99u-std::min(99u,n);
        const auto free=row.limit()-std::min(row.limit(),used(table,stock,row.special()));
        return row.individual()?free:(free?99u:0u);
    }
};
class BagCatalog {
public:
    explicit BagCatalog(const AssetProfiles& assets){
        std::ifstream in(assets.resolve("Config/field-item-data.txt").path);
        std::string tag,a,b,c;
        unsigned n,id,cat,tile,palette,heal,flags;
        if(!(in>>tag>>n)||tag!="RADIATA_FIELD_ITEMS_V1"||n>1024)throw std::runtime_error("Invalid bag table");
        while(n--){
            if(!(in>>id>>cat>>tile>>palette>>heal>>flags>>std::quoted(a)>>std::quoted(b)>>std::quoted(c))||
               id>=1024||!rules_.emplace(id,BagRule{flags}).second)throw std::runtime_error("Invalid bag row");
        }
    }
    unsigned space(const std::map<unsigned,unsigned>& stock,unsigned id)const{
        return BagRule::space(rules_,stock,id);
    }
    unsigned space(const FieldSave& state,const std::array<unsigned,4>& slots,unsigned id)const{
        auto bag=state.progress.inventory;
        for(auto [key,n]:state.itemChanges){
            if(key.first!=1||!rules_.contains(key.second))continue;
            if(n<0&&rules_.at(key.second).individual())continue;
            auto& total=bag[key.second];
            total=unsigned(std::clamp<int64_t>(int64_t(total)+n,0,100));
        }
        for(auto item:slots)if(item){
            auto grant=state.itemChanges.find({1,item});
            if(grant==state.itemChanges.end()||grant->second<=0)++bag[item];
        }
        return space(bag,id);
    }
private:
    std::map<unsigned,BagRule> rules_;
};
struct BagRemoval {
    unsigned id=0,count=0,flags=0;
    // Do not consume a later grant, an equipped scripted copy, or an item
    // moved into a slot while a quantity/confirmation dialog was visible.
    unsigned expectedLoose=0,reserved=0;
    int expectedDelta=0;
    bool apply(FieldSave& state)const{
        BagRule rule{flags};
        if(!id||!count||!rule.discardable()||(rule.individual()&&count!=1))return false;
        auto& stock=state.progress.inventory;
        auto it=state.itemChanges.find({1,id});
        int delta=it==state.itemChanges.end()?0:it->second;
        unsigned n=stock.contains(id)?stock.at(id):0;
        if(n!=expectedLoose||delta!=expectedDelta)return false;
        const int64_t available=int64_t(n)+(rule.individual()?std::max(0,delta):delta)-reserved;
        if(available<count)return false;
        auto loose=std::min(n,count);
        if(count>loose)it->second-=int(count-loose);
        stock[id]=n-loose;
        return true;
    }
};
}
