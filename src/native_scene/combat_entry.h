#pragma once
#include "scene.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace radiata::scene {
// Common event 1/0. Capture the leader ONCE; simulation, target tracking and
// gameplay HUD do not run while the script owns the rail camera.
class CombatEntry {
    Vec3 from_{},to_{},target_{};
    float duration_=0;
    double wait_=0;
    static void check(bool ok){if(!ok)throw std::runtime_error("Invalid combat camera entry");}
public:
    double blend=0,hold=0;
    uint32_t variant=0;
    size_t camera=0,aim=0;
    static constexpr float build=15+90,release=24,dissolve=15;
    // 27b500 waits for an explicit close after the build; the rail is
    // already running during EVD 652's audio-ready wait. Use a nominal
    // source load interval for preloaded media, not the PC's disk latency.
    static constexpr float nominalClose=145;
    float angle=0;
    static constexpr float sweepAngle(uint32_t word){
        return float((word*2654435761u)>>8)*(6.28318531f/16777216.f);
    }
    double railEnd()const{return nominalClose+wait_;}
    double end()const{return railEnd()+hold+blend;}
    CombatEntry(const std::filesystem::path& path,const Scene& world,const Matrix& leader,uint32_t word){
        check(std::filesystem::file_size(path)<16384);
        std::ifstream in(path);std::string name;
        uint32_t count,bound,flag,request,first,second;
        float fov,nearZ,farZ;Vec3 center;
        check(bool(in>>name>>count>>bound>>flag>>center[0]>>center[1]>>center[2]>>request>>first>>second>>blend>>fov>>nearZ>>farZ>>hold)&&
              name=="RADIATA_COMBAT_ENTRY_V1"&&count&&count<=256&&count==bound&&flag==531&&request==60&&
              first<=600&&second<=600&&first+second>release+dissolve&&hold>=0&&hold<=60&&blend>0&&blend<=180);
        wait_=first+second;variant=word%bound;
        angle=sweepAngle(word);
        const auto rotate=[&](const Vec3& p){
            Vec3 v{};
            for(size_t j=0;j<3;++j){
                check(std::isfinite(p[j])&&std::abs(p[j])<1e5f);
                v[j]=leader[j]*p[0]+leader[4+j]*p[1]+leader[8+j]*p[2];
            }
            return v;
        };
        target_=rotate(center);
        for(size_t j=0;j<3;++j)target_[j]+=leader[12+j];
        for(uint32_t i=0;i<count;++i){
            Vec3 a,b;float t0,t1;uint32_t index;
            check(bool(in>>index>>t0>>a[0]>>a[1]>>a[2]>>t1>>b[0]>>b[1]>>b[2])&&index==i&&t0==0&&t1>0&&t1<=3600);
            a=rotate(a);b=rotate(b);
            if(index==variant){from_=a;to_=b;duration_=t1;}
        }
        check(!(in>>name));
        const auto found=std::find_if(world.nodes.begin(),world.nodes.end(),[](const Node& n){return n.name.starts_with("RailCam01@");});
        check(found!=world.nodes.end()&&std::abs(found->fov-fov)<1e-5f&&found->cameraTarget<world.nodes.size()&&
              nearZ>0&&nearZ<farZ);
        camera=size_t(found-world.nodes.begin());aim=found->cameraTarget;
    }
    void pose(Frame& frame,double at)const{
        const float u=std::clamp(float(at-build)/duration_,0.f,1.f);
        const float w=u*u*(3-2*u); // two zero-tangent camera keys
        for(size_t j=0;j<3;++j){
            frame.nodes.at(aim).world[12+j]=frame.hierarchy.at(aim)[12+j]=target_[j];
            frame.nodes.at(camera).world[12+j]=frame.hierarchy.at(camera)[12+j]=target_[j]+std::lerp(from_[j],to_[j],w);
        }
    }
};
}
