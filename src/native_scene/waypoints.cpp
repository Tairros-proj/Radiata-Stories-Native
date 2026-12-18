#include "waypoints.h"
#include <fstream>
#include <iomanip>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace radiata::scene {
namespace {
constexpr float pi=3.14159265358979323846f;
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void finite(Vec3 p){for(float v:p)require(std::isfinite(v)&&std::abs(v)<=1e8f,"Invalid waypoint vector");}
float length(Vec3 p){return std::sqrt(p[0]*p[0]+p[1]*p[1]+p[2]*p[2]);}
float smooth(float t){t=std::clamp(t,0.f,1.f);return t*t*(3-2*t);}
}
WaypointPath WaypointPath::load(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=256*1024,"Waypoint file exceeds budget");std::ifstream in(path);std::string magic;size_t n;unsigned grounded;
    require(bool(in>>magic>>n>>grounded)&&(magic=="RADIATA_WAYPOINTS_V1"||magic=="RADIATA_WAYPOINTS_V2")&&n>0&&n<=256&&grounded<=1,"Invalid waypoint header");
    WaypointPath result;result.grounded=grounded!=0;
    if(magic=="RADIATA_WAYPOINTS_V2"){
        unsigned steer;require(bool(in>>steer)&&steer<=1,"Invalid waypoint steering");result.steer=steer!=0;
    }
    for(size_t i=0;i<n;++i){Waypoint p;require(bool(in>>p.position[0]>>p.position[1]>>p.position[2]>>p.speed>>p.arrival>>std::quoted(p.action)),"Truncated waypoint file");result.points.push_back(std::move(p));}
    require(!(in>>magic),"Trailing waypoint file");WaypointFollower check(result);return result;
}
WaypointFollower::WaypointFollower(WaypointPath path):path_(std::move(path)){
    require(!path_.points.empty()&&path_.points.size()<=256,"Invalid waypoint count");
    for(const auto& p:path_.points){finite(p.position);require(std::isfinite(p.speed)&&p.speed>=0&&p.speed<=1000&&std::isfinite(p.arrival)&&p.arrival>=0&&p.arrival<=65535&&
        p.action.size()<=256&&p.action.find('\0')==p.action.npos,"Invalid waypoint policy");}
}
void WaypointFollower::turn(Vec3 position,float yaw,float distance,float ticks){
    const auto& p=current().position;const float goal=std::atan2(p[0]-position[0],p[2]-position[2]);
    const float angle=std::remainder(goal-yaw,2*pi);headingFirst_=yaw;headingLast_=yaw+angle;
    headingDuration_=distance<.01f*ticks||std::abs(angle)>=pi*.5f?6.f:15.f+30.f*std::abs(angle)/pi;
    if(distance>=.01f*ticks&&std::abs(angle)<pi*.5f&&distance>5.f*ticks){headingDuration_*=ticks/distance;
        if(headingDuration_<1){headingDuration_=1;headingFirst_=headingLast_;}}
    headingTime_=0;plannedDistance_=distance;replan_=false;
}
void WaypointFollower::start(Vec3 position,float yaw,Vec3 previousDelta){
    finite(position);finite(previousDelta);require(std::isfinite(yaw),"Invalid initial waypoint heading");
    index_=0;active_=true;settling_=false;replan_=true;headingFirst_=headingLast_=yaw;headingDuration_=headingTime_=0;
    turn(position,yaw,length(previousDelta),1);
}
WaypointStep WaypointFollower::step(float ticks,Vec3 position,float yaw,Vec3 delta){
    finite(position);finite(delta);require(std::isfinite(yaw)&&std::isfinite(ticks)&&ticks>0&&ticks<=1,"Invalid waypoint simulation step");
    WaypointStep result;result.position=position;result.yaw=yaw;if(!active_)return result;
    // The source's policy-zero vector controller uses linear interpolation
    // (21f5b0/21f810), unlike its policy-0x100 Hermite heading controller.
    auto settle=[&]{settleTime_=std::min(settleDuration_+.1f,settleTime_+ticks);const float u=settleDuration_>0?std::clamp(settleTime_/settleDuration_,0.f,1.f):1;
        for(size_t a=0;a<3;++a)result.position[a]=settleFirst_[a]+(settleLast_[a]-settleFirst_[a])*u;
        result.holdTranslation=!current().action.empty();
        if(settleTime_>=settleDuration_+.1f)active_=false;};
    if(settling_){settle();return result;}
    auto difference=[&]{Vec3 d;for(size_t a=0;a<3;++a)d[a]=current().position[a]-position[a];if(path_.grounded)d[1]=0;return d;};
    auto d=difference();float distance=length(d),stepDistance=length(delta);
    // The source consumes at most one arrival per authored update. Coincident
    // points therefore keep their own gait/callback boundary, not a while-skip.
    if(distance<=current().arrival){
        if(index_+1==path_.points.size()){
            settling_=true;settleFirst_=position;settleLast_=current().position;
            if(path_.grounded)settleLast_[1]=position[1];
            settleDuration_=distance/std::max(1.f,stepDistance);settleTime_=0;
            if(!current().action.empty()){result.actionChanged=true;result.action="idle";result.speed=1;result.holdTranslation=true;}
            settle();return result;
        }
        ++index_;d=difference();distance=length(d);replan_=true;
        result.actionChanged=!current().action.empty();result.action=current().action;result.speed=current().speed;
    }
    // Use the current heading for this displacement, then advance/replan the
    // turn controller. This mirrors the separate source controller update.
    const float heading=headingFirst_+(headingLast_-headingFirst_)*smooth(headingDuration_>0?headingTime_/headingDuration_:1);
    const float pitch=path_.grounded?0.f:-std::atan2(d[1],std::hypot(d[0],d[2]));
    const float cy=std::cos(heading),sy=std::sin(heading),cp=std::cos(pitch),sp=std::sin(pitch);
    const float y=cp*delta[1]-sp*delta[2],z=sp*delta[1]+cp*delta[2];
    result.position={position[0]+cy*delta[0]+sy*z,position[1]+y,position[2]-sy*delta[0]+cy*z};
    if(path_.steer){result.yaw=heading;result.steering=true;}
    headingTime_+=ticks;
    if(replan_||headingTime_>=headingDuration_+.1f||stepDistance-plannedDistance_>=4*ticks)turn(position,heading,stepDistance,ticks);
    return result;
}
}
