#pragma once
#include "gpu_scene.h"
#include <algorithm>
#include <cmath>
#include <istream>
#include <stdexcept>

namespace radiata::frontend::paf {
// The logical 640x480 PAF coordinates are independent of the selected
// texture resolution. A dynamic slot (text, icon) has no fixed art.
struct Slot {
    float x,y,w,h,sx,sy;
    scene::Vec4 tint;
    gpu::TextureHandle texture;
    float width()const{return w*sx;}
    float height()const{return h*sy;}
};
struct Panel {
    std::vector<Slot> slots;
    std::vector<std::array<float,2>> offsets;
    void read(std::istream& in,unsigned count,unsigned samples,const gpu::TextureAssets& art);
    Slot at(size_t index,float frame)const;
};

inline void Panel::read(std::istream& in,unsigned count,unsigned samples,const gpu::TextureAssets& art){
    auto checkUI=[](bool ok){if(!ok)throw std::runtime_error("Invalid field panel");};
    std::string token;
    checkUI(count&&count<=256&&samples&&samples<=120);
    slots.resize(count);offsets.resize(samples);
    for(auto& [x,y]:offsets)checkUI(bool(in>>x>>y)&&std::abs(x)<1024&&std::abs(y)<1024);
    checkUI(offsets.back()==std::array<float,2>{0,0});
    for(auto& s:slots){
        checkUI(bool(in>>token>>s.x>>s.y>>s.w>>s.h>>s.sx>>s.sy)
              &&std::abs(s.x)<1024&&std::abs(s.y)<1024&&s.w>0&&s.h>0&&s.w<=640&&s.h<=512
              &&s.sx>=.05f&&s.sy>=.05f);
        const float limit=token=="-"?4.f:8.f;
        checkUI(s.sx<=limit&&s.sy<=limit);
        for(auto& c:s.tint){checkUI(bool(in>>c)&&c>=0&&c<=255);c=std::min(1.f,c/128.f);}
        if(token!="-"){
            s.texture=art.find(token);
            if(!s.texture)throw std::runtime_error("Missing field panel texture: "+token);
        }
    }
}

inline Slot Panel::at(size_t index,float frame)const{
    auto s=slots.at(index);
    const auto last=offsets.size()-1;
    frame=std::clamp(frame,0.f,float(last));
    const auto n=size_t(frame);
    auto a=offsets[n],b=offsets[std::min(last,n+1)];
    s.x+=std::lerp(a[0],b[0],frame-float(n));s.y+=std::lerp(a[1],b[1],frame-float(n));
    return s;
}

// Field and merchant detail panels share their painted slots and typography.
template<class Draw,class Label>
void itemDetail(const Panel& panel,float time,const std::string& title,const std::string& description,
                const gpu::TextureHandle& picture,Draw draw,Label label){
    draw(panel.at(0,time));draw(panel.at(1,time));draw(panel.at(3,time));
    label(panel.at(2,time),title,360,28);
    label(panel.at(4,time),description,346,32);
    if(picture){
        auto art=panel.at(5,time);art.texture=picture;
        art.tint[3]=std::clamp(time/8,0.f,1.f);
        draw(art);
    }
}

// Crop moving panels and their UVs together at the logical canvas edges.
inline void clip(std::vector<scene::CanvasSprite>& out){
    size_t write=0;
    for(size_t i=0;i<out.size();++i){
        auto& s=out[i];auto& b=s.bounds;
        if(b[2]<=0||b[3]<=0||b[0]>=1||b[1]>=1)continue;
        for(int a=0;a<2;++a){
            auto& uv=s.uv;
            const float slope=(uv[a+2]-uv[a])/(b[a+2]-b[a]);
            if(b[a]<0){uv[a]-=b[a]*slope;b[a]=0;}
            if(b[a+2]>1){uv[a+2]-=(b[a+2]-1)*slope;b[a+2]=1;}
        }
        if(s.uv[0]>=s.uv[2]||s.uv[1]>=s.uv[3])continue;
        if(write!=i)out[write]=std::move(s);
        ++write;
    }
    out.resize(write);
}
}
