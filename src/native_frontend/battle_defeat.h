#pragma once
#include "animation.h"
#include "scene_audio.h"
#include "view_layout.h"
#include <algorithm>
#include <cmath>
#include <fstream>

namespace radiata::frontend {
// The common loss event uses a plane actor with an entrance motion and
// a looping second motion. Keep both on the battle clock, not present time.
class BattleDefeat {
    struct Part {
        bool streak=false;
        scene::Vec4 rect{},uv{};
        scene::Channel position;
        scene::QuaternionChannel start,repeat;
    };
    std::vector<Part> parts_;
    scene::Channel opacity_;
    gpu::TextureHandle letters_,streak_,solid_;
    unsigned music_,volume_,stop_,fadeIn_,lead_,wait_,fadeOut_,stopOut_,hold_,intro_,loop_;
    float target_,yaw_,radius_,height_,spin_;
    uint64_t leaving_=0;
public:
    explicit BattleDefeat(const AssetProfiles& a){
        auto check=[](bool ok){if(!ok)throw std::runtime_error("Invalid common loss event");};
        std::ifstream in(a.resolve("Config/roadbattle-defeat.txt").path);
        std::string magic;
        check(bool(in>>magic>>music_>>volume_>>stop_>>fadeIn_>>lead_>>wait_>>fadeOut_>>stopOut_
                   >>hold_>>intro_>>loop_>>target_>>yaw_>>radius_>>height_>>spin_)
              &&magic=="RADIATA_ROAD_DEFEAT_V1"&&volume_<=32767&&lead_&&fadeOut_&&intro_&&loop_);
        for(auto v:{stop_,fadeIn_,lead_,wait_,fadeOut_,stopOut_,hold_,intro_,loop_})check(v<=3600);
        auto path=[&](scene::Channel& c,unsigned dimensions){
            unsigned n;check(bool(in>>n)&&n>=2&&n<256);
            c.cubic=true;c.dimensions=dimensions;c.keys.resize(n);
            for(auto& k:c.keys){
                check(bool(in>>k.time));
                for(auto row:{&k.value,&k.incoming,&k.outgoing})
                    for(unsigned i=0;i<dimensions;++i)check(bool(in>>(*row)[i]));
            }
            scene::validatePath(c.keys,false);
        };
        path(opacity_,1);
        unsigned n;check(bool(in>>n)&&n&&n<128);parts_.resize(n);
        for(auto& part:parts_){
            check(bool(in>>part.streak));
            for(auto row:{&part.rect,&part.uv})for(auto& f:*row)check(bool(in>>f));
            path(part.position,3);
            for(auto channel:{&part.start,&part.repeat}){
                check(bool(in>>n)&&n<256);channel->keys.resize(n);
                float last=-1;
                for(auto& k:channel->keys){
                    check(bool(in>>k.time)&&k.time>last);last=k.time;
                    for(auto& v:k.value)check(bool(in>>v));
                    check(bool(in>>k.incoming>>k.outgoing));
                }
            }
        }
        check(!(in>>magic));
        gpu::TextureAssets art(a.resolve("Config/roadbattle-defeat-textures.txt").path,[&a](auto& path){
            auto f=a.resolve(path);return gpu::TextureAssets::File{f.path,false};
        });
        letters_=art.find("letters");streak_=art.find("streak");check(letters_&&streak_);
        solid_=std::make_shared<const gpu::Texture>(gpu::Texture{gpu::Image{1,1,{0xffffffff}},1});
    }
    void preload(SceneAudio& audio)const{audio.prepare(1,music_,0);}
    void begin(SceneAudio& audio){
        audio.stop(0,stop_);audio.prepare(1,music_,0);audio.start(1);audio.volume(1,volume_,fadeIn_);
    }
    bool advance(uint64_t age,bool confirm,SceneAudio& audio){
        if(!leaving_&&age>=lead_+wait_&&confirm){
            leaving_=age;audio.stop(1,stopOut_);
        }
        return leaving_&&age>=leaving_+fadeOut_+hold_;
    }
    void camera(uint64_t age,scene::Vec3 actor,const scene::Vec3& startEye,const scene::Vec3& startAim,
                scene::Vec3& eye,scene::Vec3& aim)const{
        const float f=std::min(1.f,float(age)/lead_),ease=f*f*(3-2*f);
        const float at=float(age>lead_?age-lead_:0);
        const float angle=yaw_+spin_*at;
        actor[1]+=target_;
        const scene::Vec3 offset{radius_*std::sin(angle),height_,radius_*std::cos(angle)};
        for(unsigned i=0;i<3;++i){
            aim[i]=std::lerp(startAim[i],actor[i],ease);
            eye[i]=std::lerp(startEye[i],actor[i]+offset[i],ease);
        }
    }
    void withdraw(std::vector<gpu::CanvasSprite>& out,uint64_t age)const{
        if(age>=lead_)out.push_back({solid_,{0,0,1,1},{0,0,1,1},{0,0,0,std::min(1.f,float(age-lead_)/fadeOut_)},true});
    }
    bool withdrawn(uint64_t age)const{return age>=lead_+fadeOut_;}
    void append(std::vector<gpu::CanvasSprite>& out,const scene::ViewLayout& layout,uint64_t age)const{
        auto dark=[&](float alpha){
            if(alpha>0)out.push_back({solid_,{0,0,1,1},{0,0,1,1},{0,0,0,alpha},true});
        };
        dark(.52f*std::min(1.f,float(age)/lead_));
        if(age<lead_)return;
        const uint64_t elapsed=age-lead_;
        const bool looping=elapsed>=intro_;
        const float t=float(looping?(elapsed-intro_)%loop_:elapsed);
        const float alpha=std::clamp(scene::sample(opacity_,float(elapsed))[0],0.f,1.f);
        for(const auto& p:parts_){
            if(p.streak&&!looping)continue;
            auto xy=scene::sample(p.position,p.streak?t:float(elapsed));
            const auto& turn=looping?p.repeat:p.start;
            float scale=1;
            if(!turn.keys.empty()){
                const auto q=scene::sample(turn,t);
                scale=std::abs(1-2*(q[1]*q[1]+q[2]*q[2]));
                if(scale<.002f)continue;
            }
            auto b=p.rect;
            for(unsigned i:{0u,2u}){
                b[i]=.5f+(-xy[0]+scale*b[i])/640;
                b[i+1]=.5f+(xy[1]+b[i+1])/448;
            }
            layout.place(b,scene::ViewLayout::Center);
            out.push_back({p.streak?streak_:letters_,b,p.uv,{1,1,1,alpha}});
        }
        if(leaving_)dark(std::min(1.f,float(age-leaving_)/fadeOut_));
    }
};
}
