#pragma once
#include <algorithm>
#include <cstdint>

namespace radiata::frontend {
// Initial client area only. Never constrain resizing or the render target.
struct LaunchSize {uint32_t width,height;};
constexpr LaunchSize initialWindowSize(uint32_t workWidth,uint32_t workHeight,
                                       uint32_t frameWidth,uint32_t frameHeight){
    // Leave room for the frame, taskbar and desktop on smaller monitors.
    // Use whole 8:5 units to keep the 1920x1200 shape on narrow displays.
    const auto available=[](uint32_t extent,uint32_t frame){
        return extent>frame?extent-frame:0u;
    };
    const auto w=available(workWidth,frameWidth);
    const auto h=available(workHeight,frameHeight);
    const auto units=std::min({240u,(w-w/10)/8,(h-h/10)/5});
    return units?LaunchSize{units*8,units*5}:LaunchSize{640,448};
}
}
