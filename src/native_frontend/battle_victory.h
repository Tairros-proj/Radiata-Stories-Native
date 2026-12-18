#pragma once
#include "animation.h"
#include "asset_profiles.h"
#include <fstream>
#include <map>

namespace radiata::frontend {
// The common battle event owns camera paths and music. Actor motion scripts
// own their own intro and repeat intervals, independent of the UI clock.
class BattleVictory {
    struct Route {unsigned limit;float y;scene::Channel eye;};
    struct Pose {unsigned slot,clip;std::vector<std::pair<unsigned,unsigned>> jumps;};
    std::vector<Route> routes_;
    std::map<unsigned,Pose> poses_;
    size_t selected_=0;
public:
    unsigned music,volume,fade,lead,hold,blur;
    explicit BattleVictory(const AssetProfiles& a){
        auto check=[](bool ok){if(!ok)throw std::runtime_error("Invalid victory event");};
        std::ifstream in(a.resolve("Config/roadbattle-victory.txt").path);
        unsigned n,last=0;std::string magic;
        check(bool(in>>magic>>music>>volume>>fade>>lead>>hold>>blur>>n)&&magic=="RADIATA_ROAD_VICTORY_V1"
            &&volume<=32767&&fade<=600&&lead<=600&&hold>0&&hold<=3600&&blur&&blur<=600&&n&&n<=64);
        routes_.resize(n);
        for(auto& r:routes_){
            unsigned k;
            check(bool(in>>r.limit>>r.y>>k)&&k>=2&&k<128&&r.limit>last&&r.limit<=100);
            last=r.limit;
            auto& c=r.eye;c.cubic=true;c.dimensions=3;c.keys.resize(k);
            for(auto& key:c.keys){
                check(bool(in>>key.time));
                for(auto v:{&key.value,&key.incoming,&key.outgoing})for(auto& f:*v)check(bool(in>>f));
            }
            scene::validatePath(c.keys,false);
        }
        check(last==100&&!(in>>magic));
        for(auto path:{"Config/roadbattle-poses.txt","Config/party-victory.txt"}){
        std::ifstream motions(a.resolve(path).path);
        check(bool(motions>>magic>>n)&&magic=="RADIATA_ROAD_VICTORY_V1"&&n&&n<256);
        while(n--){
            unsigned actor,k;Pose pose;
            check(bool(motions>>actor>>pose.slot>>pose.clip>>k)&&k&&k<32);
            pose.jumps.resize(k);unsigned start=0;
            for(auto& [from,to]:pose.jumps){
                check(bool(motions>>from>>to)&&from>start&&from<=65535&&to!=from);
                start=to;
            }
            check(start<pose.jumps.back().first&&poses_.emplace(actor,std::move(pose)).second);
        }
        check(!(motions>>magic));
        }
    }
    void setPose(unsigned actor,unsigned slot,unsigned clip,const std::vector<std::pair<unsigned,unsigned>>& jumps){
        poses_.at(actor)={slot,clip,jumps};
    }
    void choose(unsigned roll){
        selected_=0;
        while(roll>=routes_.at(selected_).limit)++selected_;
    }
    void camera(scene::Vec3 winner,float yaw,float at,scene::Vec3& eye,scene::Vec3& aim)const{
        const auto& r=routes_.at(selected_);
        aim=winner;aim[1]+=r.y;
        eye=scene::sample(r.eye,at);
        const float x=eye[0],z=eye[2];
        eye[0]=x*std::cos(yaw)+z*std::sin(yaw);
        eye[2]=z*std::cos(yaw)-x*std::sin(yaw);
        for(size_t i=0;i<3;++i)eye[i]+=aim[i];
    }
    void play(scene::AnimationController& anim,double now,unsigned actor,unsigned identity)const{
        const auto& pose=poses_.at(actor);
        auto name="combat/"+std::to_string(identity)+"/4/"+std::to_string(pose.slot)+"/"+std::to_string(pose.clip);
        scene::MotionRequest req;req.blend=3;
        for(auto [from,to]:pose.jumps){
            req.last=float(from);anim.requestMotion(now,name,req);
            req.first=float(to);req.blend=0;req.replace=false;
        }
        req.repeats=-1;anim.requestMotion(now,name,req);
    }
};
}
