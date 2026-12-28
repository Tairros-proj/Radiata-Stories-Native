#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <istream>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>

namespace radiata::frontend {
// 2e03d0: one ailment on a living actor. Protection has an independent clock.
struct RoadConditions {
    enum : unsigned {Paralyze=1,Confuse,Freeze,Blaze,Petrify,Poison,Bind,Blind,Curse};
    std::array<unsigned,11> resist{},skill{},duration{};
    std::array<int,5> elementResistance{};
    // Selected personal skill, not a weapon proc or a party-wide buff.
    unsigned passive=0,rankValue=0,cureTicks=0;
    unsigned selection=0,tier=0,wins=0,formations=0;
    std::array<unsigned,5> parameters{};
    using Counters=std::map<uint32_t,uint32_t>;
    // One counter per owner and selected skill. Saves from before skill
    // reflection use the actual disc rank and partially earned count.
    uint32_t skillKey(unsigned actor)const{return 0x5b000000u|(selection<<16)|actor;}
    RoadConditions trained(const Counters& journal,unsigned actor)const{
        auto c=*this;
        if(!selection)return c;
        auto it=journal.find(skillKey(actor));
        if(it==journal.end())return c;
        const auto saved=it->second;
        const unsigned rank=saved>>16;
        if(rank<tier||rank>5||(saved&255)>160||((saved>>8)&255)>100)return c;
        c.tier=rank;c.wins=saved&255;c.formations=(saved>>8)&255;
        c.rankValue=parameters[rank-1];
        if(passive==0x6b)c.skill.fill(c.rankValue);
        else if(passive>=0x62&&passive<0x6b)c.skill[passive-0x61]=c.rankValue;
        for(auto& v:c.elementResistance)if(v)v=int(c.rankValue);
        return c;
    }
    // Equipment, roster and HUD each already contain the starting tier.
    // Only the difference from that tier can be added to these records.
    int delta(unsigned code)const{
        return passive==code?int(rankValue)-int(parameters[baseTier-1]):0;
    }
    unsigned baseTier=1;
    std::array<int,4> statChange(unsigned hour)const{
        auto stat=attributeBonus(hour);
        stat[0]+=delta(0x1a);stat[1]+=delta(0x1f);
        stat[2]+=delta(0x1c);stat[3]+=delta(0x20);
        return stat;
    }
    RoadConditions reflect(Counters& journal,unsigned actor,bool alive,bool hero,bool formed)const{
        auto c=trained(journal,actor);
        if(!selection||actor>304||(!alive&&!hero))return c;
        const auto flag=[](unsigned bit){return 0x53000000u|bit;};
        auto publish=[&](unsigned begin,unsigned width,unsigned value){
            for(unsigned i=0;i<width;++i)journal[flag(begin+i)]=(value>>i)&1;
        };
        const auto skillBit=0x708+3*(selection-1);
        if(formed&&!hero){
            c.formations=std::min(100u,c.formations+1);
            if(c.formations>=15&&selection<40){
                bool known=false;
                for(unsigned i=0;i<3;++i){
                    auto f=journal.find(flag(skillBit+i));
                    known|=f!=journal.end()&&f->second;
                }
                if(!known)publish(skillBit,3,1);
            }
        }
        c.wins=std::min(160u,c.wins+1);
        if(c.tier<5&&c.wins>=2*c.tier+5){
            ++c.tier;c.wins=0;
            if(hero&&selection<40)publish(skillBit,3,c.tier);
        }
        if(hero&&selection<40)publish(0xfa0+8*(selection-1),8,c.wins);
        journal[skillKey(actor)]=(c.tier<<16)|(c.formations<<8)|c.wins;
        return trained(journal,actor);
    }
    // 3c5898..3c5a58 reapplies each distinct selected skill at the
    // highest participating tier. Do not overwrite the personal record.
    using Shared=std::array<std::pair<unsigned,unsigned>,4>;
    Shared linked{};
    int bonus(unsigned program)const{
        if(linked[0].first)for(const auto& [id,value]:linked)if(id==program)return int(value);
        return passive==program?int(rankValue):0;
    }
    bool rolls(unsigned program,unsigned draw)const{return draw<unsigned(bonus(program));}
    int absorbed(int damage)const{return damage>0?damage*bonus(0x18)/100:0;}
    // 2e8e70, 2e9450. Only the conditional attributes are absent from
    // the extracted base stats. Always use a fresh roster, never save them.
    std::array<int,4> attributeBonus(unsigned hour)const{
        const int all=bonus(hour>=6&&hour<18?0x23:0x24);
        return {all+bonus(0x19),all,all,all};
    }
    float impulseBonus()const{return std::bit_cast<float>(unsigned(bonus(0x3f)));}
    // 396a38 checks the full price. The issuer's discount applies only
    // after acceptance; the charge, not the discount, rounds up.
    int voltyCharge(unsigned price)const{
        return int(.99f+float(price)*(float(100-bonus(0x70))/100.f));
    }
    unsigned permanentImmunity=0,weaponEffect=0;
    float weaponPower=0;
    unsigned current=0,left=0,immunity=0,elapsed=0;
    bool canTransmit(unsigned actionKind,unsigned guardMode)const{
        return !guardMode&&!actionKind&&current&&current<10&&bonus(0x4a);
    }
    unsigned struggle=0;
    float lastHeading=0;
    bool has(unsigned id)const{return id==61?immunity!=0:current&&current==id;}
    // Active battle ticks only. Poison is a level roll, not a percentage of
    // the HP bar. Never advance the battle RNG on the intervening frames.
    template<class Random>
    int periodicDamage(unsigned level,int maximum,Random& random)const{
        if(!elapsed)return 0;
        if(has(Poison)&&elapsed%180==0)return int((level+4)/5+random.modulo(3));
        if(has(Blaze)&&elapsed%60==0)return (maximum+99)/100;
        return 0;
    }
    // Resolve an existing disable before the incoming strike's own procs.
    // A proper knockdown clears it immediately; otherwise the recovery roll
    // begins at 180 ticks. Poison, paralysis and curse do not use this path.
    template<class Random>
    bool recoverOnContact(bool knockdown,bool special,Random& random){
        switch(current){
        case Confuse:case Freeze:case Blaze:case Petrify:case Bind:case Blind:{
            const bool recovered=!special&&elapsed>=180&&random.modulo(100)<25;
            return (knockdown||recovered)&&apply(19);
        }
        default:return false;
        }
    }
    // 39fb14..39fc50 and 3a0468..3a0580. Berserker changes who can
    // be caught in a sweep, not who the AI pursues. Mode 0 stays locked.
    unsigned contactMode(unsigned mode)const{
        return mode>1&&(bonus(0x19)||has(Confuse))?2u:mode;
    }
    bool blocks(unsigned id)const{
        return !id||id>10||immunity||(permanentImmunity&(1u<<id))||
               current==id||has(Petrify);
    }
    bool apply(unsigned effect,unsigned ticks=0){
        effect&=4095;
        if(effect==61)immunity=ticks;
        if(effect==61||effect==19||(effect>=10&&effect<=18&&current==effect-9)){
            const bool changed=current!=0||effect==61;
            current=elapsed=left=cureTicks=0;return changed;
        }
        if(effect>9||blocks(effect))return false;
        current=effect;elapsed=struggle=cureTicks=0;lastHeading=0;
        left=ticks?ticks:duration[effect];
        if(!left)left=std::numeric_limits<unsigned>::max();
        return true;
    }
    void advance(){
        if(immunity)--immunity;
        if(current){
            // 2e8a10: arm on first observation of a new ailment, then
            // clear it at the deadline. No timer runs while healthy.
            if(const auto timer=bonus(0x36)){
                if(!cureTicks)cureTicks=unsigned(std::bit_cast<float>(unsigned(timer)));
                else if(!--cureTicks){apply(19);return;}
            }
            ++elapsed;if(left&&!--left)apply(19);
        }
    }
    static std::map<unsigned,RoadConditions> load(std::istream& in){
        const auto require=[](bool ok){if(!ok)throw std::runtime_error("Invalid battle conditions");};
        unsigned count;std::string magic;
        require(bool(in>>magic>>count)&&magic=="RADIATA_CONDITIONS_V4"&&count&&count<=2048);
        RoadConditions base;
        for(unsigned i=1;i<=9;++i)require(bool(in>>base.duration[i])&&base.duration[i]<=36000);
        std::map<unsigned,RoadConditions> rows;
        while(count--){
            RoadConditions c=base;
            unsigned actor,skill,power,chance;
            require(bool(in>>actor>>c.weaponEffect>>power>>skill>>chance)&&actor&&actor<65536&&skill<=10&&chance<=100);
            c.weaponPower=std::bit_cast<float>(power);
            require(std::isfinite(c.weaponPower));
            if(skill==10)c.skill.fill(chance);
            else c.skill[skill]=chance;
            for(unsigned i=1;i<=10;++i)require(bool(in>>c.resist[i])&&c.resist[i]<=100);
            unsigned element,reduction;
            require(bool(in>>element>>reduction)&&element<c.elementResistance.size()&&
                    reduction<=100&&bool(element)==bool(reduction));
            c.elementResistance[element]=int(reduction);
            require(bool(in>>c.passive>>c.rankValue)&&c.passive<=4095);
            require(bool(in>>c.selection>>c.tier)&&c.selection<=50&&c.tier<=5);
            for(auto& x:c.parameters)require(bool(in>>x));
            require(bool(in>>c.wins>>c.formations)&&c.wins<=160&&c.formations<=100);
            require(bool(c.selection)==bool(c.tier)&&bool(c.tier)==bool(c.passive));
            if(c.selection){
                c.baseTier=c.tier;
                require(actor<=304&&c.parameters[c.tier-1]==c.rankValue);
            }
            for(auto value:c.parameters){
                if(c.passive==0x36){
                    const float delay=std::bit_cast<float>(value);
                    require(delay>=1&&delay<=36000&&delay==std::floor(delay));
                }else if(c.passive==0x3f){
                    const float impulse=std::bit_cast<float>(value);
                    require(impulse>=0&&impulse<=2);
                }else require(value<=(c.passive==0x6c?9999u:100u));
            }
            require(rows.emplace(actor,c).second);
        }
        require(!(in>>magic));
        return rows;
    }
};
}
