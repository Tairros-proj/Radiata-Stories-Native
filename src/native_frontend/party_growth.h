#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <iomanip>
#include <istream>
#include <map>
#include <stdexcept>
#include <string>

namespace radiata::frontend {
// Both the battle result cards and field status pages combine permanent
// personal experience with the save's earned amount, never with each other.
struct PartyGrowth {
    struct Gains {unsigned hp;std::array<unsigned,4> stats;};
    struct Member {unsigned curve,base;std::string name;std::array<Gains,99> cumulative;};
    struct State {unsigned level,left,total,hp;std::array<unsigned,4> stats;};
    static constexpr uint32_t key(uint32_t actor){return 0x58000000u|actor;}
    std::map<unsigned,Member> members;
    std::array<std::array<unsigned,99>,3> curves{};
    std::array<std::string,3> headings;

    explicit PartyGrowth(std::istream& in){
        const auto require=[](bool ok){if(!ok)throw std::runtime_error("Invalid party growth table");};
        std::string header;
        unsigned count=0;
        require(bool(in>>header>>count)&&header=="RADIATA_ROAD_HUD_V2"&&count>0&&count<=304);
        for(auto& heading:headings)require(bool(in>>std::quoted(heading))&&!heading.empty());
        for(auto& curve:curves){
            for(auto& threshold:curve)require(bool(in>>threshold));
            require(!curve.front()&&std::adjacent_find(curve.begin(),curve.end(),std::greater_equal<>())==curve.end());
        }
        std::array<unsigned,304> order{};
        for(unsigned i=0;i<count;++i){
            unsigned actor;
            Member person{};
            require(bool(in>>actor>>person.curve>>person.base>>std::quoted(person.name))&&actor&&
                    person.curve<curves.size()&&person.base<=curves[person.curve].back());
            require(!person.name.empty()&&members.emplace(actor,std::move(person)).second);
            order[i]=actor;
        }
        for(unsigned i=0;i<count;++i){
            Gains last{};
            for(auto& row:members.at(order[i]).cumulative){
                require(bool(in>>row.hp)&&row.hp>=last.hp&&row.hp<=9999);
                for(unsigned j=0;j<4;++j)
                    require(bool(in>>row.stats[j])&&row.stats[j]>=last.stats[j]&&row.stats[j]<=999);
                last=row;
            }
        }
    }
    State at(unsigned actor,unsigned earned) const {
        const auto& member=members.at(actor);
        const auto& curve=curves[member.curve];
        const unsigned total=unsigned(std::min<uint64_t>(9999999,uint64_t(member.base)+earned));
        const auto next=std::upper_bound(curve.begin(),curve.end(),total);
        const auto level=unsigned(next-curve.begin());
        const auto& gains=member.cumulative.at(level-1);
        return {level,next==curve.end()?0:*next-total,total,gains.hp,gains.stats};
    }
};
}
