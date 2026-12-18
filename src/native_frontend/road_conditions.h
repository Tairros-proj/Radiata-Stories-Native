#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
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
        require(bool(in>>magic>>count)&&magic=="RADIATA_CONDITIONS_V3"&&count&&count<=2048);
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
            if(c.passive==0x36){
                const auto duration=std::bit_cast<float>(c.rankValue);
                require(duration>=1&&duration<=36000&&duration==std::floor(duration));
            }
            if(c.passive==0x3f){
                const float impulse=c.impulseBonus();
                require(impulse>=0&&impulse<=2);
            }
            for(unsigned id:{0x18,0x19,0x23,0x24,0x3e,0x49,0x4a,0x4b,0x4c,0x4d,0x4e,0x6d,0x6e,0x6f,0x70})
                if(c.passive==id)require(c.rankValue<=100);
            require(rows.emplace(actor,c).second);
        }
        require(!(in>>magic));
        return rows;
    }
};
}
