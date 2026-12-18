#pragma once
#include "asset_profiles.h"

namespace radiata::frontend {
// Disc loadout selects the commands; the matching strike schedules select
// their contact and branch frames. Both practice and road use these rows.
struct PlayerChain {
    struct Link {unsigned clip=0,open=0,close=0;};
    Link first,second;
    unsigned branch=0;
    PlayerChain(const AssetProfiles&,unsigned actor);
    bool accepts(unsigned swing,unsigned frame)const{
        return swing==1&&frame>=first.open&&frame<branch;
    }
    const Link& normal(unsigned swing)const{return swing==3?second:first;}
};
}
