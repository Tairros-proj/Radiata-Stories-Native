#pragma once
#include "scene.h"
#include <algorithm>
#include <cmath>
#include <istream>
#include <stdexcept>

namespace radiata::frontend {
// Detached cast volumes retain their own animation clock, distinct from
// projectile travel and ordinary melee on/off markers.
struct RoadVolume {
    unsigned actor=0,launch=0,open=0,close=0;
    bool targeted=false;
    unsigned sphere=0; // 0 box, 1 fixed sphere, 2 sampled radius
    bool radial()const{return sphere==2;}
    scene::Vec3 offset{},extent{};
    scene::Channel translation;
    scene::Vec3 anchor(scene::Vec3 origin,float yaw)const{
        const float c=std::cos(yaw),s=std::sin(yaw);
        return {origin[0]+c*offset[0]+s*offset[2],origin[1]+offset[1],origin[2]-s*offset[0]+c*offset[2]};
    }
    void read(std::istream& input){
        auto check=[](bool ok){if(!ok)throw std::runtime_error("Invalid attack volume");};
        auto vector=[&](scene::Vec3& v){
            for(auto& x:v)check(bool(input>>x)&&std::isfinite(x)&&std::abs(x)<1e6f);
        };
        check(bool(input>>actor));
        if(!actor)return;
        check(actor>=4000&&actor<5000&&bool(input>>launch>>open>>close>>targeted>>sphere)
              &&sphere<=2&&launch<65536&&open<close&&close<65536);
        vector(offset);vector(extent);
        for(auto x:extent)check(x>0);
        unsigned count;
        check(bool(input>>count)&&count>0&&count<=256);
        translation.cubic=true;
        translation.dimensions=3;
        translation.keys.resize(count);
        float last=-1;
        for(auto& k:translation.keys){
            check(bool(input>>k.time)&&std::isfinite(k.time)&&k.time>last);
            last=k.time;
            vector(k.value);vector(k.incoming);vector(k.outgoing);
        }
    }
    bool overlaps(unsigned age,const scene::Vec3& origin,float yaw,const scene::Vec3& target,float radius)const{
        if(age<open||age>=close)return false;
        const auto local=scene::sample(translation,float(age));
        const float c=std::cos(yaw),s=std::sin(yaw);
        const float x=target[0]-origin[0],z=target[2]-origin[2];
        scene::Vec3 d{c*x-s*z,target[1]-origin[1],s*x+c*z};
        float squared=0;
        for(size_t k=0;k<3;++k){
            const float delta=std::abs(d[k]-offset[k]-(radial()?0.f:local[k]));
            const float separation=sphere?delta:std::max(0.f,delta-extent[k]);
            squared+=separation*separation;
        }
        if(sphere)radius+=radial()?std::max(0.f,local[0]):extent[0];
        return squared<=radius*radius;
    }
};
}
