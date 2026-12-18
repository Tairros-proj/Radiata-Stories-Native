#pragma once
#include "menu_input.h"
#include <cstdint>

namespace radiata::frontend {
// Host-only input, deliberately outside the original 16-bit game buttons.
inline constexpr uint32_t EscapeKey=1u<<16;
enum class SkipPolicy {Unavailable,Immediate,Confirm,TitleConfirmButton};
enum class SkipResult {None,Opened,Declined,Confirmed};
// One skip/confirmation policy for rendered cutscenes and decoded movies.
// Title cards use the confirm edge only. Story playback uses Esc/Options
// to open the prompt; other input can operate an already open menu.
class CutsceneSkip {
public:
    void open(){visible=true;focus=1;++generation;}
    SkipResult input(SkipPolicy policy,uint32_t pressed,const MenuActions& mouse={});
    void layout(MenuPointer& pointer)const;
    bool active()const{return visible;}
    bool yes()const{return focus==0;}
    uint64_t context()const{return generation;}
    void reset();
    static MenuRect bounds(uint32_t item);
private:
    bool visible=false;uint32_t focus=1;uint64_t generation=1ull<<48;
};
// A monotonic, pause-aware clock for media tails and later native cutscenes.
// Audio sample clocks already freeze when the device is paused.
class PauseClock {
public:
    int64_t sample(int64_t now);
    void pause(bool value,int64_t now);
    bool paused()const{return frozen;}
private:
    bool frozen=false;int64_t last=-1,begin=0,excluded=0;
};
}
