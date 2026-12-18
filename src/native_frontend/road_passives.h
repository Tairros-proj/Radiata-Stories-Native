#pragma once
#include <algorithm>
#include <cstdint>
#include <istream>
#include <set>
#include <stdexcept>
#include <string>

namespace radiata::frontend {
// Per-fighter active-battle clock. Calling this from combat update (not the
// render loop, a paused bag or the map clock) keeps each owner independent.
struct RoadPassives {
    int autoCure=0;
    unsigned displacementResistance=0;
    unsigned elapsed=0;
    unsigned recoveryLeft=0,nextPulse=0;
    // 2e4440 replaces the prior effect on the same actor. 2e5170 and
    // 2e86f0..2e87e0: first pulse is due immediately, then every 20 active
    // ticks until the exclusive deadline. Not the Auto Cure skill clock.
    void startRecovery(unsigned ticks){recoveryLeft=ticks;nextPulse=0;}
    template<class Random>
    int recoveryPulse(Random& random){
        if(!recoveryLeft)return 0;
        --recoveryLeft;
        if(nextPulse){--nextPulse;return 0;}
        nextPulse=19;
        return 1+int(random.modulo(5));
    }
    bool advance(int32_t& hp,int32_t maximum){
        if(!autoCure||hp<=0)return false;
        // 2e8870 starts unarmed. 2e88cc..2e896c sets due=now+60
        // on the first sample, then fires on strictly greater ticks.
        if(++elapsed<=61)return false;
        elapsed-=60;
        auto before=hp;
        hp=std::clamp(hp+autoCure,1,maximum);
        return before!=hp;
    }
    template<class Roster>
    static void read(std::istream& input,Roster& fighters){
        auto check=[](bool ok){
            if(!ok)throw std::runtime_error("Invalid road passive table");
        };
        std::string magic;
        if(!(input>>magic)){check(input.eof());return;} // V1/V2 before passives
        unsigned count;
        check(magic=="RADIATA_ROAD_PASSIVES_V1"&&bool(input>>count)&&count<=fighters.size());
        std::set<unsigned> seen;
        while(count--){
            unsigned actor,instance,amount,resistance;
            check(bool(input>>actor>>instance>>amount>>resistance)&&actor&&actor<=304&&
                  instance<=255&&amount<=99999&&resistance<=100&&(amount||resistance));
            const auto key=actor|(instance<<16);
            auto target=fighters.find(key);
            check(target!=fighters.end()&&seen.insert(key).second);
            target->second.passives=RoadPassives{int(amount),resistance};
        }
    }
};
}
