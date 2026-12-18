#pragma once
#include "scene.h"
#include "../native_renderer/canvas.h"
#include <stdexcept>

namespace radiata::scene {
// The authored camera saw a 640x448 raster on a 4:3 display. A wider
// display adds space at the sides without changing the vertical lens.
// This transform depends on display shape, never on render resolution.
class ViewLayout {
    float scale_=1;
public:
    enum Anchor {Left,Center,Right};
    static constexpr float original=4.f/3;
    ViewLayout()=default;
    explicit ViewLayout(float aspect){
        if(!(aspect>=original&&aspect<=4))throw std::invalid_argument("Invalid gameplay display aspect");
        scale_=original/aspect;
    }
    float scaleX()const{return scale_;}
    float logicalWidth()const{return 640.f/scale_;}
    void place(Vec4& bounds,Anchor anchor)const{
        if(scale_==1)return;
        const float origin=anchor==Left?0.f:anchor==Right?1.f:.5f;
        for(unsigned i:{0u,2u})bounds[i]=origin+(bounds[i]-origin)*scale_;
    }
    void place(std::span<gpu::CanvasSprite> sprites,Anchor anchor)const{
        if(scale_==1)return;
        for(auto& s:sprites)if(!s.coverViewport)place(s.bounds,anchor);
    }
};
}
