#pragma once
#include "cutscene_skip.h"
#include <cstdint>

namespace radiata::frontend {
// Device-specific buttons stay out of the script/menu key namespace until the
// host knows the current context. In particular keyboard Enter contains bit8
// for historical title scripts, but must never become a cutscene skip key.
inline uint32_t routeGamepadCutsceneInput(SkipPolicy policy,uint32_t pressed,uint32_t gamepadPressed){
    if(policy!=SkipPolicy::Unavailable&&(pressed&gamepadPressed&8u))
        return (pressed&~8u)|EscapeKey;
    return pressed;
}
}
