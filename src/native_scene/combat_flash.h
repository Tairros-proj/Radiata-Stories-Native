#pragma once
#include <cstdint>

namespace radiata::scene {
// Battle-manager +38 (39bd04..38; 3ceba0..3cec0c). A critical requests
// a constant 0x20808080 overlay; existing fades win without queuing it.
// Like a HUD effect it ages in unpaused ticks, including contact holds.
class CombatFlash {
    uint8_t remaining_=0,cooldown_=0;
public:
    void step(){
        if(remaining_)--remaining_;
        if(cooldown_)--cooldown_;
    }
    void critical(bool blocked){
        if(cooldown_)return;
        cooldown_=20;
        if(!blocked)remaining_=5;
    }
    bool active()const{return remaining_!=0;}
};
}
