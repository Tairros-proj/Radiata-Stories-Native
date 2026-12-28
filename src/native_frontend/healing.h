#pragma once
#include "asset_profiles.h"
#include "combat_random.h"
#include "field_save.h"
#include "party_growth.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <optional>
#include <stdexcept>
#include <string>

namespace radiata::frontend {
// Shared item validation and commit for Triangle, quick items and the field.
// Unsupported programs remain visible in the bag but must not debit stock.
class HealingCatalog {
    enum Effect:unsigned {
        Heal=0x9016,Strength=0x902c,Defense=0x902e,Evasion=0x902f,Luck=0x9030,
        Life=0x9031,Growth=0x9033,Mystery=0x9034,Regenerate=0x9038,Learn=0x9056,
        Restore=0x905c,Revive=0x907c,Immunity=0x903d,Flee=0x907a,Analyze=0x907b,
        Cure=0x900a,CureAll=0x9013
    };
    struct Rule {
        unsigned effect,points,flags;
        bool all()const{return ((flags>>11)&7u)==4;}
        bool available(bool battle)const{return (flags&(battle?0x400:0x200))!=0;}
    };
    struct Personal {unsigned ceiling;std::array<unsigned,4> stats;};
    std::map<unsigned, Rule> rules_;
    std::set<unsigned> stealable_;
    std::map<unsigned,std::string> itemNames_;
    std::vector<unsigned> vulnerable_;
    std::map<unsigned, Personal> base_;
    std::filesystem::path growthPath_;
    mutable std::optional<PartyGrowth> growth_;
    static bool present(const FieldSave& s,unsigned actor) {
        return actor==1 || std::find(s.companions.begin(),s.companions.end(),actor)!=s.companions.end();
    }
    static bool injured(const scene::CombatActorStats& a) {
        return a.hp>0 && a.hp<a.maxHp;
    }
    // US 30:40ae14, 40b028..40b0e8. The cap applies to personal stats,
    // including level gains, before accessories, equipment and passives.
    std::array<unsigned,4> headroom(const FieldSave& s,unsigned actor)const{
        auto stats=base_.at(actor).stats;
        const auto xp=s.progress.counters.find(PartyGrowth::key(actor));
        if(xp!=s.progress.counters.end()&&xp->second){
            if(!growth_){
                std::ifstream in(growthPath_);
                growth_.emplace(in);
            }
            const auto gains=growth_->at(actor,xp->second);
            for(unsigned i=0;i<4;++i)stats[i]+=gains.stats[i];
        }
        for(unsigned i=0;i<4;++i)stats[i]=999-std::min(999u,stats[i]+s.progress.boost(actor,i));
        return stats;
    }
    static unsigned channel(unsigned effect){
        return effect==Strength?0:effect-Defense+1;
    }
    static unsigned learnedFlag(const Rule& r){return FieldProgress::storyKey(0x3b6+r.points);}
    static constexpr unsigned randomKey=0x59050000u;
    // 2e1768..2e181c chooses uniformly from *uncapped* stats only. Keep
    // the field stream in the journal: menu preview and commit must agree.
    static unsigned draw(FieldProgress& state,unsigned count){
        auto it=state.counters.try_emplace(randomKey,unsigned(state.playTicks)).first;
        it->second=scene::CombatRandom(it->second).next();
        return it->second%count;
    }
public:
    explicit HealingCatalog(const AssetProfiles& assets) {
        growthPath_=assets.resolve("Config/roadbattle-hud.txt").path;
        std::ifstream in(assets.resolve("Config/field-item-data.txt").path);
        std::string tag,name,brief,detail;
        unsigned count;
        if(!(in>>tag>>count)||tag!="RADIATA_FIELD_ITEMS_V1"||count>1024)
            throw std::runtime_error("Invalid item effect table");
        std::set<unsigned> seen,released;
        std::map<unsigned,std::pair<unsigned,unsigned>> effects;
        for(unsigned i=0;i<count;++i){
            unsigned id,category,tile,palette,hp,flags;
            if(!(in>>id>>category>>tile>>palette>>hp>>flags>>std::quoted(name)>>std::quoted(brief)>>std::quoted(detail))
                ||id>=1024||!seen.insert(id).second)throw std::runtime_error("Invalid item effect row");
            // 29:3bc648..3bc6bc filters the monster's reward slots by
            // the item record, not by its drop rate or inventory caption.
            if(category!=5&&(category==6||((flags>>11)&7u)!=1))stealable_.insert(id);
            itemNames_.emplace(id,name);
            // 2e0230: the player's loose stack uses item byte +16h,
            // bit 1. Unlike a monster's loot slot this includes records.
            if(id&&(flags&0x20000u))vulnerable_.push_back(id);
            if(category!=6&&category!=7)continue;
            if(((flags>>4)&15)!=category)throw std::runtime_error("Mismatched item category");
            effects.emplace(id,std::pair{flags,hp});
            if(!detail.empty())released.insert(id);
        }
        if(in>>tag)throw std::runtime_error("Trailing item effects");
        std::ifstream programs(assets.resolve("Config/field-item-effects.txt").path);
        unsigned actors=0;
        if(!(programs>>tag>>count>>actors)||tag!="RADIATA_FIELD_ITEM_EFFECTS_V1"||
           count!=effects.size()||!actors||actors>304)throw std::runtime_error("Invalid item programs");
        while(count--){
            unsigned id;Rule r{};
            if(!(programs>>id>>r.effect>>r.points>>r.flags)||!effects.contains(id)||
               effects.at(id)!=std::pair{r.flags,r.effect==Heal?r.points:0u})
                throw std::runtime_error("Item program mismatch");
            effects.erase(id);
            if(!released.contains(id))continue;
            // 30:40b4b8 reads three target bits at +20, not the label.
            const auto target=(r.flags>>11)&7u;
            switch(r.effect){
            case Heal:case Restore:
                if(!r.points||(r.effect==Heal?(r.points>99999||(target!=2&&target!=4)):
                                                (r.points!=100||target!=2)))
                    throw std::runtime_error("Unsupported healing target or value");
                break;
            case Revive:
                if(r.points||target!=2||!r.available(true)||r.available(false))
                    throw std::runtime_error("Invalid revival program");
                break;
            case Regenerate:
                if(!r.points||r.points>65535||target!=2||!r.available(true)||r.available(false))
                    throw std::runtime_error("Invalid timed healing program");
                break;
            case Strength:case Defense:case Evasion:case Luck:case Life:case Growth:case Mystery:case Learn:
                if(!r.points||r.points>=50||target!=1||r.available(true))
                    throw std::runtime_error("Invalid field item");
                break;
            case Immunity:case Flee:case Analyze:
                if(!r.available(true)||r.available(false)||r.points!=(r.effect==Immunity?3600u:0u)||
                   target!=(r.effect==Immunity?2u:r.effect==Analyze?3u:4u))
                    throw std::runtime_error("Invalid battle item");
                break;
            default:
                if(r.effect>=Cure&&r.effect<=CureAll){
                    if((target!=2&&target!=4)||r.points)throw std::runtime_error("Invalid remedy");
                }else if(r.effect>0x9000&&r.effect<Cure){
                    const auto power=std::bit_cast<float>(r.points);
                    if(target!=3||r.available(false)||!r.available(true)||!(power>0&&power<10))
                        throw std::runtime_error("Invalid powder");
                }else throw std::runtime_error("Unknown released item effect");
            }
            rules_.emplace(id,r);
        }
        while(actors--){
            unsigned actor;Personal row{};
            if(!(programs>>actor>>row.ceiling)||!actor||actor>304||!row.ceiling||row.ceiling>9999)
                throw std::runtime_error("Invalid personal attribute limit");
            for(auto& v:row.stats)if(!(programs>>v)||v>999)throw std::runtime_error("Invalid personal stat");
            if(!base_.emplace(actor,row).second)throw std::runtime_error("Duplicate personal stats");
        }
        if(programs>>tag)throw std::runtime_error("Trailing item program");
    }
    bool stealable(unsigned id)const{return stealable_.contains(id);}
    bool guaranteedDrop(unsigned id)const{return itemNames_.contains(id)&&!stealable(id);}
    unsigned personalLuck(const FieldSave& s,unsigned actor)const{return 999-headroom(s,actor)[3];}
    const std::string& itemName(unsigned id)const{return itemNames_.at(id);}
    std::vector<unsigned> theftTargets(const FieldSave& s)const{
        // 2e01a0..2e02c0 gives each occupied, unequipped stack one
        // ticket, regardless of quantity. Gear is not in the loose bag.
        std::vector<unsigned> result;
        for(auto id:vulnerable_)if(stock(s,id))result.push_back(id);
        return result;
    }
    bool loseItem(FieldSave& s,unsigned id)const{
        if(std::find(vulnerable_.begin(),vulnerable_.end(),id)==vulnerable_.end()||!stock(s,id))return false;
        debit(s,id);
        return true;
    }
    bool canUse(unsigned id,bool battle=false)const{return rules_.contains(id)&&rules_.at(id).available(battle);}
    unsigned effect(unsigned id)const{return rules_.contains(id)?rules_.at(id).effect&4095u:0;}
    bool remedy(unsigned id)const{return effect(id)>=10&&effect(id)<=19;}
    bool opponent(unsigned id)const{return rules_.contains(id)&&((rules_.at(id).flags>>11)&7u)==3;}
    bool escape(unsigned id)const{return effect(id)==(Flee&4095);}
    bool analysis(unsigned id)const{return effect(id)==(Analyze&4095);}
    unsigned protection(unsigned id)const{return rules_.contains(id)&&rules_.at(id).effect==Immunity?rules_.at(id).points:0;}
    float power(unsigned id)const{return std::bit_cast<float>(rules_.at(id).points);}
    bool validRemedy(const FieldSave& s,unsigned id,unsigned actor)const{
        const auto status=s.progress.ailment(actor);
        return status&&status<=9&&(effect(id)==19||effect(id)==status+9);
    }
    bool party(unsigned id)const{return rules_.contains(id)&&rules_.at(id).all();}
    bool book(unsigned id)const{return rules_.contains(id)&&rules_.at(id).effect==Learn;}
    unsigned amount(unsigned id)const{return rules_.contains(id)&&rules_.at(id).effect==Heal?rules_.at(id).points:0;}
    unsigned recoveryTicks(unsigned id)const{
        return rules_.contains(id)&&rules_.at(id).effect==Regenerate?rules_.at(id).points:0;
    }
    // A disabled action still has a visible stack.
    static unsigned stock(const FieldSave& s,unsigned id){
        auto stack=s.progress.inventory.find(id);
        auto grant=s.itemChanges.find({1,id});
        int64_t total=stack==s.progress.inventory.end()?0:stack->second;
        if(grant!=s.itemChanges.end())total+=grant->second;
        return unsigned(std::clamp<int64_t>(total,0,99));
    }
    unsigned quantity(const FieldSave& s,unsigned id,bool battle=false)const{return canUse(id,battle)?stock(s,id):0;}
    bool eligible(const FieldSave& s,unsigned id,unsigned actor,bool battle=false)const{
        if(!quantity(s,id,battle)||!present(s,actor))return false;
        const auto& r=rules_.at(id);
        const auto& actors=s.campaign.actors;
        if(opponent(id)||escape(id))return false; // resolved by live battle instance
        if(remedy(id)){
            for(const auto& [who,a]:actors)
                if((r.all()?present(s,who):actor==who)&&a.hp>0&&validRemedy(s,id,who))return true;
            return false;
        }
        if(r.effect==Heal){
            for(auto& [who,stats]:actors)
                if((r.all()?present(s,who):who==actor)&&injured(stats))return true;
            return false;
        }
        if(r.effect==Learn){
            auto it=s.progress.counters.find(learnedFlag(r));
            return actor==1&&(it==s.progress.counters.end()||!it->second);
        }
        if(!actors.contains(actor))return false;
        const auto& a=actors.at(actor);
        // 2e39a0..2e3b50: only a fallen, non-leader combatant.
        if(r.effect==Revive)return battle&&actor!=1&&a.hp==0&&a.maxHp>=5;
        if(a.hp<=0)return false;
        if(r.effect==Regenerate||r.effect==Immunity)return battle;
        if(r.effect==Restore)
            return actors.contains(1)&&(injured(a)||actors.at(1).volty<100);
        if(!base_.contains(actor))return false;
        if(r.effect==Life)return a.maxHp<int(base_.at(actor).ceiling);
        auto room=headroom(s,actor);
        if(r.effect==Growth||r.effect==Mystery)
            return std::any_of(room.begin(),room.end(),[](unsigned n){return n!=0;});
        return room.at(channel(r.effect))!=0;
    }
    bool debitBattle(FieldSave& s,unsigned id)const{
        if((!opponent(id)&&!escape(id))||!quantity(s,id,true))return false;
        debit(s,id);
        return true;
    }
private:
    static void debit(FieldSave& s,unsigned id){
        // Consume exactly one loose item or one story grant. Preserve zero
        // rows for seed-once items; never exchange another actor's stock.
        auto stack=s.progress.inventory.find(id);
        if(stack!=s.progress.inventory.end()&&stack->second)--stack->second;
        else --s.itemChanges.at({1,id});
    }
public:
    // Task 8 spends one stack at launch; each live recipient resolves
    // the payload against current HP/conditions on its own contact tick.
    bool homing(unsigned id)const{
        return canUse(id,true)&&(amount(id)||remedy(id)||recoveryTicks(id)||protection(id)||rules_.at(id).effect==Restore);
    }
    bool launchMedicine(FieldSave& s,unsigned id,unsigned actor)const{
        if(!homing(id)||!eligible(s,id,actor,true))return false;
        debit(s,id);
        return true;
    }
    bool receiveMedicine(FieldSave& s,unsigned id,unsigned actor)const{
        if(!homing(id)||!present(s,actor)||!s.campaign.actors.contains(actor)||s.campaign.actors.at(actor).hp<=0)return false;
        return apply(s,id,actor,true);
    }
    bool use(FieldSave& s,unsigned id,unsigned actor,bool battle=false)const{
        if(!eligible(s,id,actor,battle))return false;
        debit(s,id);
        return apply(s,id,actor,false);
    }
private:
    bool apply(FieldSave& s,unsigned id,unsigned actor,bool singleRecipient)const{
        const auto& rule=rules_.at(id);
        const bool all=rule.all()&&!singleRecipient;
        auto& actors=s.campaign.actors;
        // The battle owns the active clock. Only the item debit persists.
        if(rule.effect==Regenerate)return true;
        if(remedy(id)||rule.effect==Immunity){
            for(const auto& [who,a]:actors)
                if((all?present(s,who):actor==who)&&a.hp>0&&
                    (rule.effect==Immunity||validRemedy(s,id,who)))s.progress.setAilment(who,0);
            return true;
        }
        if(rule.effect==Heal){
            for(auto& [who,stats]:actors){
                if(!(all?present(s,who):who==actor)||!injured(stats))continue;
                stats.hp+=std::min(stats.maxHp-stats.hp,int(rule.points));
            }
        }else if(rule.effect==Revive){
            // 2e3d78 -> 29:394ff0; 29:3997a8..399804 sets maxHP * 0.2,
            // truncated. The earlier +10 (3afcd0) is not an HP restore.
            auto& a=actors.at(actor);
            a.hp=a.maxHp/5;
        }else if(rule.effect==Restore){
            actors.at(actor).hp=actors.at(actor).maxHp;
            actors.at(1).volty=100; // 30:40ae38 checks the party gauge.
        }else if(rule.effect==Learn){
            s.progress.counters[learnedFlag(rule)]=1;
        }else if(rule.effect==Life){
            // 2e19e0..2e1ab8: the maximum changes, not current HP.
            auto& hp=actors.at(actor).maxHp;
            auto gain=std::min(rule.points,base_.at(actor).ceiling-unsigned(hp));
            hp+=int(gain);
            s.progress.counters[FieldProgress::boostKey(actor,4)]+=gain;
        }else{
            auto room=headroom(s,actor);
            unsigned selected=0;
            if(rule.effect==Mystery){
                std::array<unsigned,4> pool{};
                unsigned n=0;
                for(unsigned i=0;i<4;++i)if(room[i])pool[n++]=i;
                selected=pool[draw(s.progress,n)];
            }else if(rule.effect!=Growth)selected=channel(rule.effect);
            for(unsigned i=0;i<4;++i)if(room[i]&&(rule.effect==Growth||i==selected))
                s.progress.counters[FieldProgress::boostKey(actor,i)]+=std::min(room[i],rule.points);
        }
        return true;
    }
};
}
