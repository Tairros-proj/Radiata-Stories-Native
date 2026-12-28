#pragma once
#include "party_growth.h"
#include <array>
#include <span>

namespace radiata::frontend {
struct RoadResultRow {
    uint32_t actor;
    int hp,maxHp;
    unsigned xp; // Earned since joining, before this battle's award.
    // Signed accessory differences and permanent food gains. The result
    // base rows already include the original accessories, but no weapons.
    std::array<int,4> adjustment{};
    unsigned ailment=0,ailmentAge=0;

    // 382398..3824c8 filters participants before awarding the full amount.
    // 3b8720 retains the controlled actor (not the party leader) or a
    // survivor. RoadBattle keeps the controlled actor in slot zero.
    unsigned afterAward(unsigned amount,bool controlled)const{
        if(!controlled&&hp<=0)return xp;
        return unsigned(std::min<uint64_t>(9999999,uint64_t(xp)+amount));
    }
};

// Presentation owns a snapshot, never the save. The caller commits the award
// once; neither a fast-forward nor replaying a render frame can grant it twice.
struct BattleResults {
    struct Card {
        unsigned actor=0,initialXp=0,finalXp=0;
        int hp=0,maxHp=0;
        bool healed=false;
        PartyGrowth::State current{},before{};
        unsigned age=0,reveal=0,leave=0;
        std::array<int,4> adjustment{};
        unsigned startingGain=0;
        unsigned ailment=0;
        std::array<unsigned,6> values(const PartyGrowth::Gains& base,const PartyGrowth::State& state)const{
            const auto value=[&](unsigned i){
                return unsigned(std::clamp(int(base.stats[i]+state.stats[i])+adjustment[i],0,999));
            };
            const auto health=unsigned(std::clamp(maxHp+int(state.hp)-int(startingGain),1,9999));
            // The result sheet pairs STR/EVA and DEF/LUCK.
            return {state.level,health,value(0),value(2),value(1),value(3)};
        }
    };
    struct Step {
        bool count=false,skip=false,level=false,dismiss=false,done=false;
    };
    std::array<Card,4> cards{};
    unsigned age=0,closing=0,award=0,remaining=0,coins=0;

    void begin(const PartyGrowth& growth,std::span<const RoadResultRow> party,
               unsigned money,unsigned experience){
        if(party.empty()||party.size()>cards.size())throw std::runtime_error("Invalid result party");
        *this={};
        award=remaining=experience;
        coins=money;
        for(unsigned i=0;i<party.size();++i){
            auto& card=cards[i];
            const auto& row=party[i];
            card.actor=row.actor;
            card.hp=row.hp;
            card.maxHp=row.maxHp;
            card.ailment=row.ailment;
            card.initialXp=row.xp;
            card.finalXp=row.afterAward(experience,i==0);
            card.current=growth.at(card.actor,card.initialXp);
            card.startingGain=card.current.hp;
            card.adjustment=row.adjustment;
        }
    }

    // Retail result module: 3f7818 starts the 30 tick lead-in; 3f7a58
    // sets the award-dependent step. 3f71d0 consumes one press to transfer
    // all remaining EXP and only allows dismissal once all cards are gone.
    Step advance(const PartyGrowth& growth,bool pressed,unsigned enterTicks,unsigned exitTicks){
        Step event{};
        if(closing){
            event.done=++closing>=exitTicks;
            return event;
        }
        if(age<30){++age;return event;}
        const bool counting=remaining!=0;
        if(counting){
            event.skip=pressed;
            event.count=!pressed;
            remaining-=pressed?remaining:std::min(remaining,std::max(1u,award/1000));
        }
        bool active=false;
        for(auto& card:cards){
            if(!card.actor)continue;
            if(counting&&card.initialXp<card.finalXp){
                const auto next=growth.at(card.actor,card.initialXp+std::min(award-remaining,card.finalXp-card.initialXp));
                if(next.level!=card.current.level){
                    // 3fb64c/3fad60: compare old and new values for 60
                    // ticks each. Fast-forward skips the old-value hold,
                    // but always lets the sheet finish sliding into place.
                    if(!card.age||card.age>=card.leave){
                        card.before=card.current;
                        card.age=0;
                        card.reveal=pressed?enterTicks:60;
                        card.leave=pressed?60:120;
                    }else if(card.age>=card.reveal){
                        card.before=card.current;
                        card.reveal=card.age+1;
                        card.leave=card.age+60;
                    }else if(pressed){
                        card.reveal=std::max(enterTicks,card.age+1);
                        card.leave=card.age+60;
                    }
                }
                card.current=next;
            }
            if(!card.leave)continue;
            if(++card.age>=card.leave+exitTicks){
                card.age=card.leave=card.reveal=0;
                continue;
            }
            active=true;
            if(card.age==card.reveal)card.healed=event.level=true;
        }
        if(!counting&&!active&&pressed){
            closing=1;
            event.dismiss=true;
        }
        return event;
    }
};
}
