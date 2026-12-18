#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace radiata::frontend {
struct WorldRenderSize {uint32_t width=640,height=448;};
inline constexpr float authoredAspect=4.f/3;
// Keep projection independent of the raster (including when scaled down).
// Portrait/narrow windows fit the original frame; wide gameplay opens the
// sides of the camera instead of cropping the top or stretching UI.
class RenderQuality {
    uint32_t width_=640,height_=480,samples_=0,late_=0;
    int preset_=0;
    unsigned percent_=100;
public:
    bool configure(uint32_t width,uint32_t height,int preset){
        if(preset<0||preset>4)throw std::invalid_argument("Unknown resolution limit");
        if(!width||!height||(width==width_&&height==height_&&preset==preset_))return false;
        width_=width;height_=height;preset_=preset;percent_=100;
        samples_=late_=0;
        return true;
    }
    // All live 3D views share the client shape. Cutscenes and map
    // transitions must not resize the lens or the presenter's rectangle.
    float viewAspect()const{
        return std::clamp(float(width_)/height_,authoredAspect,4.f);
    }
    WorldRenderSize extent(float ratio=authoredAspect)const{
        constexpr WorldRenderSize bounds[]={{4096,4096},{1280,720},{1920,1080},{2560,1440},{3840,2160}};
        const auto limit=bounds[preset_];
        const auto height=std::min(float(std::min(height_,limit.height)),std::min(width_,limit.width)/ratio);
        const float pixels=height*percent_*.01f;
        return {uint32_t(std::max(1l,std::lround(pixels*ratio))),uint32_t(std::max(1l,std::lround(pixels)))};
    }
    // Do not react to individual stalls, loading pauses, or a lost window.
    // Lower the cost only after sustained missed frames. Never change time.
    bool sample(double seconds){
        if(preset_||percent_<=50||extent().height<=480||seconds<=0||seconds>.15)return false;
        if(seconds>.021)++late_;
        if(++samples_<90)return false;
        const bool overloaded=late_>=45;samples_=late_=0;
        if(overloaded)percent_=percent_==100?75:50;
        return overloaded;
    }
};
// Retain the authored 40:28 projection and logical UI coordinates. Increase
// native 3D raster detail to the letterboxed client area, capped at 2x for
// bounded cost on integrated GPUs. Forty-pixel buckets avoid reallocating
// render targets for every single pixel during a live window resize.
inline WorldRenderSize worldRenderSize(uint32_t clientWidth,uint32_t clientHeight){
    const auto units=std::clamp(std::min((clientWidth+39ull)/40,(clientHeight+27ull)/28),16ull,32ull);
    return {uint32_t(units*40),uint32_t(units*28)};
}
}
