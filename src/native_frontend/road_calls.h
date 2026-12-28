#pragma once
#include "asset_profiles.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace radiata::frontend {
// A category-three call is a separate action, not the caller's heavy attack.
// Admission is checked again at each marker by the live battle. Slots used by
// earlier markers therefore count even within a single animation.
class RoadCalls {
public:
    struct Call {
        unsigned clip{},duration{},helper{},cap{},entryClip{},entryDuration{},alertCount{};
        float alertRange{};
        unsigned lowHp{},nearLimit{},farLimit{},nearRoll{},farRoll{},alertNear{},alertFar{},lowRoll{};
        unsigned firstMarker{},pastMarker{};
        std::vector<unsigned> frames;

        bool due(unsigned age)const{return std::binary_search(frames.begin(),frames.end(),age);}
        unsigned threshold(float gap,unsigned hp,unsigned maxHp,bool alerted=false)const{
            if(!(gap>=0)||gap>=farLimit||!hp||hp>maxHp)return 100;
            if(lowHp&&uint64_t(hp)*100/maxHp<=lowHp)return gap<nearLimit?lowRoll:100;
            if(gap<nearLimit)return alerted?alertNear:nearRoll;
            return alerted?alertFar:farRoll;
        }
        bool choose(float gap,unsigned hp,unsigned maxHp,std::mt19937& rng,bool alerted=false)const{
            const auto lower=threshold(gap,hp,maxHp,alerted);
            return lower<100&&rng()%100>=lower;
        }
        template<class Free> unsigned marker(std::mt19937& rng,Free free)const{
            // Resident 2dc0c4..2dc214 shuffles ALL candidates before
            // testing them in order. A disabled point still occupies a draw.
            std::array<unsigned,32> markers{};
            const unsigned count=pastMarker-firstMarker;
            if(count>markers.size())throw std::runtime_error("Invalid call marker budget");
            for(unsigned i=0;i<count;++i){
                markers[i]=firstMarker+i;
                if(i)std::swap(markers[i],markers[rng()%(i+1)]);
            }
            for(unsigned i=0;i<count;++i)if(free(markers[i]))return markers[i];
            return 0;
        }
    };
    explicit RoadCalls(const AssetProfiles& assets){
        std::ifstream input(assets.resolve("Config/roadbattle-calls.txt").path);
        read(input);
    }
    explicit RoadCalls(std::istream& input){read(input);}
    const Call* find(unsigned actor)const{
        auto it=rules_.find(actor);
        return it==rules_.end()?nullptr:&it->second;
    }
private:
    std::map<unsigned,Call> rules_;
    void read(std::istream& input){
        auto check=[](bool valid){if(!valid)throw std::runtime_error("Invalid reinforcement catalog");};
        std::string magic;
        unsigned count;
        check(bool(input>>magic>>count)&&magic=="RADIATA_ROAD_CALLS_V1"&&count<=128);
        while(count--){
            unsigned actor,n;Call c;
            check(bool(input>>actor>>c.clip>>c.duration>>c.helper>>c.cap>>c.entryClip>>c.entryDuration
                     >>c.alertCount>>c.alertRange>>c.lowHp>>c.nearLimit>>c.farLimit
                     >>c.nearRoll>>c.farRoll>>c.alertNear>>c.alertFar>>c.lowRoll
                     >>c.firstMarker>>c.pastMarker>>n));
            check(actor>=1000&&actor<2000&&c.helper==actor&&c.cap>1&&c.cap<=10
                  &&c.clip>=25&&c.clip<=255&&c.duration&&c.duration<65536
                  &&c.entryClip&&c.entryClip<=255&&c.entryDuration&&c.entryDuration<65536
                  &&c.alertCount&&c.alertCount<=5&&std::isfinite(c.alertRange)&&c.alertRange>0&&c.alertRange<65536
                  &&c.lowHp<100&&c.nearLimit&&c.nearLimit<c.farLimit&&c.farLimit<65536
                  &&std::max({c.nearRoll,c.farRoll,c.alertNear,c.alertFar,c.lowRoll})<=100
                  &&c.firstMarker&&c.pastMarker>c.firstMarker&&c.pastMarker<65536
                  &&c.pastMarker-c.firstMarker<=32&&n&&n<=16);
            while(n--){
                unsigned age;
                check(bool(input>>age)&&age<c.duration&&(c.frames.empty()||age>c.frames.back()));
                c.frames.push_back(age);
            }
            check(rules_.emplace(actor,std::move(c)).second);
        }
        check(!(input>>magic));
    }
};
}
