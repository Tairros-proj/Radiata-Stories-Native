#pragma once
#include "asset_profiles.h"
#include "field_save.h"
#include "party_forms.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <stdexcept>
#include <string>

namespace radiata::frontend {
// Personal equipment is not a second copy of the merchant's loose stock.
// Only Jack owns the four editable slots; companion loadouts come from
// the story equipment programs and have their own models and attack banks.
class FieldGear {
public:
    using Slots=std::array<unsigned,4>;
    using Chain=std::vector<unsigned>; // clip IDs in playback order
    struct Attack { unsigned cost=0,glyph=0;std::string name; };
    struct Row {
        unsigned category=0,editable=0,model=0,effect=0,operand=0,bits=0,buy=0,sell=0;
        unsigned cp()const{return category==1?(bits>>3&15):0;}
        unsigned family()const{return category==1?(bits>>7&15):0;}
        unsigned element()const{return category==1?(bits&7):category==2?(bits>>20&7):0;}
    };
    struct Bonus {
        std::array<int,4> stats{};
        int hp=0,regen=0;
        unsigned attack=0,defense=0,proc=0;
        float power=0;
        std::array<unsigned,11> resist{};
        std::map<unsigned,unsigned> effects;
        unsigned value(unsigned effect)const{
            auto it=effects.find(effect);
            return it==effects.end()?0:it->second;
        }
    };
    // 2e7d70, 2e7ec0, 2e6660 publish totals on the shared battle,
    // while haste and Saint's Trophy stay personal to each owner.
    struct PartyEffects {
        unsigned coins=0,items=0,experience=0,avoidAmbush=0;
        void add(const Bonus& b){
            coins+=b.value(0x2040);items+=b.value(0x2041);
            experience+=b.value(0x2075);avoidAmbush+=b.value(0x2073);
        }
        static unsigned percent(unsigned amount,unsigned rate){
            return unsigned(uint64_t(amount)*(100+rate)/100);
        }
        unsigned dagols(unsigned n)const{return std::min(99999999u,percent(n,coins));}
        unsigned xp(unsigned n)const{return std::min(9999999u,percent(n,experience));}
        // 383b74..90 and 383ca0..c0 test positive, not magnitude.
        unsigned dropChance(unsigned n)const{return items?n*2:n;}
    };
private:
    std::array<std::array<Attack,10>,4> commands_;
    std::array<std::array<unsigned,11>,4> unlock_{};
    std::map<unsigned,Row> records_;
    std::map<unsigned,Slots> actors_;
    std::map<unsigned,unsigned> elements_;
    std::map<std::pair<unsigned,unsigned>,unsigned> actions_;
    std::map<unsigned,unsigned> rear_;
    static void check(bool ok){if(!ok)throw std::runtime_error("Invalid equipment catalog");}
public:
    static constexpr unsigned slotKey(unsigned slot){return 0x5a000000u+slot;}
    static constexpr unsigned walkKey=0x5a000010u;
    static constexpr unsigned walkCarryKey=0x5a000011u;
    static constexpr unsigned speedKey=0x5a000012u;
    // Keep the debug exception in the save's private equipment namespace.
    // Event 500/5 records the issued uniform independently of manual slot edits.
    static constexpr unsigned armorOverrideKey=0x5a000013u;
    static constexpr unsigned traineeWear=339;
    static bool armorOverride(const FieldProgress& progress){
        auto it=progress.counters.find(armorOverrideKey);
        return it!=progress.counters.end()&&it->second==1;
    }
    static void setArmorOverride(FieldProgress& progress,bool enabled){
        if(enabled)progress.counters[armorOverrideKey]=1;
        else progress.counters.erase(armorOverrideKey);
    }
    static bool uniformRequired(const FieldSave& s){
        auto issued=s.equippedItems.find(1);
        return issued!=s.equippedItems.end()&&issued->second==traineeWear&&!armorOverride(s.progress);
    }
    static bool slotLocked(const FieldSave& s,unsigned slot){
        if(slot!=1||!uniformRequired(s))return false;
        // On disabling the override, keep all ownership intact. A previous
        // or debug outfit may still be changed back to the issued one.
        auto worn=s.progress.counters.find(slotKey(1));
        return worn==s.progress.counters.end()||worn->second==traineeWear;
    }
    static constexpr unsigned mirrorKey=FieldProgress::storyKey(0x392);
    static constexpr unsigned trainingKey(unsigned family){return 0x15+family;}
    // Overlay 30:3fce70..3fd050 reads five nibbles per weapon family.
    // Keep the untrimmed loadout if temporarily wielding a lower CP weapon.
    static constexpr unsigned comboKey(unsigned family){return 0x5a000020u+family;}
    const Attack& attack(unsigned family,unsigned clip)const{return commands_.at(family-1).at(clip-25);}
    Chain chain(const FieldSave& state)const{
        const auto& weapon=records_.at(current(state)[0]);
        const auto family=weapon.family(),learned=skills(state,family);
        const auto it=state.progress.counters.find(comboKey(family));
        auto code=it==state.progress.counters.end()?0xfff10u:it->second;
        unsigned left=weapon.cp();
        Chain result;
        for(unsigned i=0;i<5;++i,code>>=4){
            const unsigned move=code&15;
            if(move>=learned)break;
            const auto cost=attack(family,25+move).cost;
            if(cost>left)break;
            left-=cost;result.push_back(25+move);
        }
        if(result.empty())return {25,26};
        return result;
    }
    bool setChain(FieldSave& state,const Chain& seq)const{
        if(seq.empty()||seq.size()>5)return false;
        const auto& weapon=records_.at(current(state)[0]);
        const auto family=weapon.family(),learned=skills(state,family);
        unsigned code=0xfffff,left=weapon.cp();
        for(auto it=seq.rbegin();it!=seq.rend();++it){
            if(*it<25||*it-25>=learned)return false;
            const auto cost=attack(family,*it).cost;
            if(cost>left)return false;
            left-=cost;code=((code<<4)|(*it-25))&0xfffffu;
        }
        state.progress.counters[comboKey(family)]=code;
        return true;
    }
    // 39c4c4 -> 383420 only the player's finishing contact increments
    // practice; matching crest adds its parameter, not a stat multiplier.
    // 381820..381b14 combines the per-battle gain with the four persistent
    // event variables only on settlement. Do not unlock on a failed fight.
    unsigned train(FieldSave& state,const Slots& gear,unsigned kills)const{
        const auto family=records_.at(gear[0]).family();
        if(!kills||!family||family>unlock_.size())return 0;
        const auto multiplier=1+bonus(gear).value(0x2041+family);
        auto& earned=state.campaign.eventVariables[trainingKey(family)];
        earned=int32_t(std::min<int64_t>(INT32_MAX,std::max(0,earned)+int64_t(kills)*multiplier));
        const auto& row=unlock_[family-1];
        if(unsigned(earned)>=row.back())state.progress.counters[FieldProgress::storyKey(0x20a+family)]=1;
        return skills(state,family);
    }
    unsigned skills(const FieldSave& state,unsigned family)const{
        if(!family||family>unlock_.size())return 0;
        auto it=state.campaign.eventVariables.find(trainingKey(family));
        const auto earned=it==state.campaign.eventVariables.end()?0:std::max(0,it->second);
        const auto& row=unlock_[family-1];
        return unsigned(std::upper_bound(row.begin(),row.end()-1,unsigned(earned))-row.begin());
    }
    using Walkers=std::vector<std::pair<unsigned,unsigned>>;
    PartyForms forms;
    Walkers fieldParty(FieldProgress& state,const Slots& jack,const std::vector<uint32_t>& party)const{
        forms.remember(state,party);
        // 2e6520 sets 0x392 for the first mirror; 2e64a0 clears it
        // after the last one leaves. Do not create inactive save flags.
        bool mirror=bonus(jack).effects.contains(0x2077);
        Walkers walking;
        for(auto actor:party)if(actor!=1&&actors_.contains(actor)){
            const auto own=bonus(base(actor),actor);
            mirror|=own.effects.contains(0x2077);
            if(auto interval=own.value(0x2078))walking.emplace_back(actor,interval);
        }
        if(mirror||state.counters.contains(mirrorKey))state.counters[mirrorKey]=mirror;
        return walking;
    }
    // 2e62b8..2e6418 accumulates forward travel, not time in the field.
    // Upon reaching the threshold restore one point, reset (no remainder).
    static void walked(FieldProgress& state,scene::CombatSetupState& party,float distance,unsigned actor=1,unsigned interval=0){
        if(actor==1){
            auto it=state.counters.find(walkKey);
            interval=it==state.counters.end()?0u:it->second;
        }
        if(!interval||distance<=0||!party.actors.contains(actor))return;
        auto& owner=party.actors.at(actor);
        auto& remainder=state.counters[actor==1?walkCarryKey:0x5a010000u|actor];
        float total=std::bit_cast<float>(remainder)+distance;
        if(total<std::bit_cast<float>(interval))remainder=std::bit_cast<unsigned>(total);
        else{
            remainder=0;
            if(owner.hp<owner.maxHp)++owner.hp;
        }
    }
    explicit FieldGear(const AssetProfiles& assets):forms(assets){
        std::ifstream in(assets.resolve("Config/field-equipment.txt").path);
        std::string magic;unsigned count,actors,actions,cones;
        check(bool(in>>magic>>count>>actors>>actions>>cones)&&magic=="RADIATA_FIELD_EQUIPMENT_V4"&&count&&count<=1023&&actors&&actors<=4096&&actions<=65535&&cones<=1024);
        while(count--){
            Row r;unsigned id;
            check(bool(in>>id>>r.category>>r.editable>>r.model>>r.effect>>r.operand>>r.bits>>r.buy>>r.sell)
                  &&id&&id<1024&&r.category>=1&&r.category<=3&&r.editable<=1&&r.element()<=4&&r.sell<=r.buy
                  &&records_.emplace(id,r).second);
        }
        while(actors--){
            unsigned id,n,element;
            check(bool(in>>id>>element>>n)&&id&&id<=65535&&n<=4&&element<=4&&elements_.emplace(id,element).second);
            auto& slots=actors_[id];
            while(n--){
                unsigned item;
                check(bool(in>>item)&&records_.contains(item));
                const auto slot=records_.at(item).category-1;
                auto& selected=slots[slots[slot]?3:slot];
                check(!selected);selected=item;
            }
        }
        while(actions--){
            unsigned actor,clip,element;
            check(bool(in>>actor>>clip>>element)&&actors_.contains(actor)&&clip<=255&&element<=5&&
                  actions_.emplace(std::pair{actor,clip},element).second);
        }
        while(cones--){
            unsigned actor,angle;
            check(bool(in>>actor>>angle)&&actor&&actor<=65535&&angle<=180&&rear_.emplace(actor,angle).second);
        }
        for(auto& row:unlock_){
            for(auto& v:row)check(bool(in>>v)&&v<=65535);
            check(std::is_sorted(row.begin(),row.end()));
        }
        check(!(in>>magic)&&actors_.contains(1));
        std::ifstream combos(assets.resolve("Config/field-status-attacks.txt").path);
        check(bool(combos>>magic>>count)&&magic=="RADIATA_FIELD_ATTACKS_V2"&&count==4);
        for(unsigned i=0;i<4;++i){
            unsigned family,n;
            check(bool(combos>>family>>n)&&family==i+1&&n==10);
            for(unsigned j=0;j<n;++j){
                auto& a=commands_[i][j];
                unsigned clip;
                check(bool(combos>>clip>>a.cost>>a.glyph>>std::quoted(a.name))&&clip==25+j&&
                      a.cost&&a.cost<=15&&a.glyph<11&&!a.name.empty());
            }
        }
        check(!(combos>>magic));
    }
    // Actor group 7 task 10: the optional EVD 89 branch selects
    // battle options bit 0. 3d1f5c..3d2008 tests party-wide protection.
    bool ambush(unsigned actor,float rearAngle,unsigned protection,unsigned draw)const{
        const auto it=rear_.find(actor&65535);
        return it!=rear_.end()&&it->second&&rearAngle>=0&&rearAngle<=it->second&&draw>=protection;
    }
    unsigned element(unsigned actor,unsigned clip,unsigned weapon)const{
        auto it=actions_.find({actor,clip});
        if(it==actions_.end())return 0;
        return it->second==5?weapon:it->second;
    }
    bool fits(unsigned id,unsigned slot)const{
        if(slot>=4||(!id&&slot<2))return false;
        if(!id)return true;
        auto it=records_.find(id);
        return it!=records_.end()&&it->second.editable&&it->second.category==std::min(slot+1,3u);
    }
    bool selectable(const FieldSave& s,unsigned id,unsigned slot)const{
        return fits(id,slot)&&(slot!=1||id==traineeWear||!uniformRequired(s));
    }
    const auto& records()const{return records_;}
    const Slots& base(unsigned who=1)const{return actors_.at(who);}
    Slots current(const FieldSave& state)const{
        auto s=base();
        if(auto old=state.equippedItems.find(1);old!=state.equippedItems.end()){
            for(unsigned i=0;i<2;++i)if(fits(old->second,i))s[i]=old->second;
        }
        for(unsigned i=0;i<s.size();++i){
            auto it=state.progress.counters.find(slotKey(i));
            if(it!=state.progress.counters.end()&&fits(it->second,i))s[i]=it->second;
        }
        return s;
    }
    Bonus bonus(const Slots& slots,unsigned actor=1)const{
        Bonus b;
        b.defense=elements_.at(actor);
        for(auto id:slots)if(id){
            const auto& r=records_.at(id);
            if(r.category==1){
                b.stats[0]+=int(r.bits>>11&255);
                b.attack=r.element();b.proc=r.effect;b.power=std::bit_cast<float>(r.operand);
                check(std::isfinite(b.power));
            }else{
                if(r.category==2){b.stats[1]+=int(r.bits>>23&255);b.defense=r.element();}
                constexpr unsigned rates[]={0,25,50,100};
                for(unsigned i=1;i<=10;++i)b.resist[i]=std::max(b.resist[i],rates[r.bits>>(2*(i-1))&3]);
            }
            switch(r.effect){
            case 0x201a:b.stats[0]+=r.operand;break;
            case 0x201f:b.stats[1]+=r.operand;break;
            case 0x201c:b.stats[2]+=r.operand;break;
            case 0x2071:b.stats[3]+=r.operand;break;
            case 0x206c:b.hp+=r.operand;break;
            case 0x2037:b.regen+=std::bit_cast<int>(r.operand);break;
            default:if(r.effect)b.effects[r.effect]=r.operand;break;
            }
        }
        return b;
    }
    // A signed difference is essential: the status and battle seeds already
    // include Jack's initial weapon, uniform and two starting accessories.
    Bonus adjustment(const Slots& slots)const{
        auto now=bonus(slots);auto before=bonus(base());
        for(unsigned i=0;i<4;++i)now.stats[i]-=before.stats[i];
        now.hp-=before.hp;now.regen-=before.regen;
        return now;
    }
    std::array<int,4> accessoryAdjustment(const Slots& slots)const{
        auto original=base();
        original[2]=slots[2];original[3]=slots[3];
        return adjustment(original).stats;
    }
    bool change(FieldSave& s,unsigned slot,unsigned id)const{
        if(!selectable(s,id,slot)||!s.campaign.actors.contains(1))return false;
        auto slots=current(s);
        const auto old=slots[slot];
        if(old==id||(id&&std::find(slots.begin(),slots.end(),id)!=slots.end()))return false;
        auto& bag=s.progress.inventory;
        auto incoming=s.itemChanges.find({1,id}),outgoing=s.itemChanges.find({1,old});
        const auto loose=[&](unsigned k){return bag.contains(k)?bag.at(k):0u;};
        if(id&&!loose(id)&&(incoming==s.itemChanges.end()||incoming->second<=0))return false;
        if(old&&loose(old)>=100)return false; // weapon copies use individual rows
        const auto before=bonus(slots);
        slots[slot]=id;
        const auto after=bonus(slots);
        if(id){
            if(incoming!=s.itemChanges.end()&&incoming->second>0)--incoming->second;
            else --bag.at(id);
        }
        if(old){
            // Older saves count a story-supplied item (the uniform) in
            // itemChanges instead of loose inventory. Move it exactly once.
            if(outgoing!=s.itemChanges.end()&&outgoing->second>0)--outgoing->second;
            ++bag[old];
        }
        auto& jack=s.campaign.actors.at(1);
        jack.maxHp=std::clamp(jack.maxHp+after.hp-before.hp,1,9999);
        jack.hp=std::min(jack.hp,jack.maxHp);
        s.progress.counters[slotKey(slot)]=id;
        fieldParty(s.progress,slots,s.companions);
        if(before.value(0x2078)!=after.value(0x2078)){
            s.progress.counters[walkKey]=after.value(0x2078);
            s.progress.counters[walkCarryKey]=0;
        }
        if(before.value(0x2039)!=after.value(0x2039))
            s.progress.counters[speedKey]=after.value(0x2039);
        return true;
    }
};
}
