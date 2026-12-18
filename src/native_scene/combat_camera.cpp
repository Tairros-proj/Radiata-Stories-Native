#include "combat_camera.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace radiata::scene {
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
bool finite(float v){return std::isfinite(v)&&std::abs(v)<=1e8f;}
void vector(Vec3 v){require(std::all_of(v.begin(),v.end(),finite),"Invalid native combat camera vector");}
float cross(float x,float z,float u,float v){return x*v-z*u;}
constexpr float pi=3.1415927410125732f,tau=2*pi,degree=.017453292519943295f;
float wrap(float angle){
    angle=std::fmod(angle,tau);
    return angle<0?angle+tau:angle;
}
float turn(float from,float to){
    const float delta=to-from;
    return delta>pi?delta-tau:delta< -pi?delta+tau:delta;
}
float facing(Vec3 forward,float offset){
    // 2d7094 and 389370 use Z except when exactly zero, then use Y.
    const float denominator=forward[2]==0?forward[1]:forward[2];
    require(forward[0]!=0||denominator!=0,"Degenerate native combat camera heading");
    return wrap(std::atan2(forward[0],denominator)+offset);
}
}
CombatCameraBoundary::CombatCameraBoundary(std::vector<CombatCameraSegment> edges,Vec3 origin):segments_(std::move(edges)),origin_(origin){
    vector(origin_);
    require(segments_.size()<=65535,"Oversized native combat camera boundary");
    for(const auto& e:segments_)require(std::all_of(e.first.begin(),e.first.end(),finite)&&
        std::all_of(e.last.begin(),e.last.end(),finite)&&e.first!=e.last,"Invalid native combat camera boundary segment");
}
CombatCameraBoundary::CombatCameraBoundary(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=8*1024*1024,"Native combat camera boundary exceeds file budget");
    std::ifstream in(path);std::string version;uint32_t count=0;Vec3 origin;
    require(bool(in>>version>>origin[0]>>origin[1]>>origin[2]>>count)&&version=="RADIATA_COMBAT_CAMERA_BOUNDARY_V1"&&count<=65535,
            "Invalid native combat camera boundary header");
    std::vector<CombatCameraSegment> edges(count);
    for(auto& e:edges)require(bool(in>>e.first[0]>>e.first[1]>>e.last[0]>>e.last[1]),"Truncated native combat camera boundary");
    std::string extra;require(!(in>>extra),"Trailing native combat camera boundary data");
    *this=CombatCameraBoundary(std::move(edges),origin);
}
std::optional<Vec3> CombatCameraBoundary::clip(Vec3 first,Vec3 last)const{
    vector(first);vector(last);
    first[0]-=origin_[0];first[2]-=origin_[2];last[0]-=origin_[0];last[2]-=origin_[2];
    const float dx=last[0]-first[0],dz=last[2]-first[2];
    std::optional<Vec3> result;float nearest=0;
    for(const auto& edge:segments_){
        const float ax=edge.first[0]-first[0],az=edge.first[1]-first[2];
        const float bx=edge.last[0]-first[0],bz=edge.last[1]-first[2];
        const float ex=edge.last[0]-edge.first[0],ez=edge.last[1]-edge.first[1];
        const float a=cross(dx,dz,ax,az),b=cross(dx,dz,bx,bz);
        const float c=cross(ex,ez,-ax,-az),d=cross(ex,ez,dx-ax,dz-az);
        if(!(a*b<0&&c*d<0))continue;
        const float denominator=cross(dx,dz,ex,ez);if(denominator==0)continue;
        const float along=cross(ax,az,ex,ez)/denominator;
        const float x=first[0]+dx*along,z=first[2]+dz*along;
        const float distance=std::sqrt((first[0]-x)*(first[0]-x)+(first[2]-z)*(first[2]-z));
        if(!result||distance<nearest){nearest=distance;result=Vec3{x+origin_[0],0,z+origin_[2]};}
    }
    return result;
}
void CombatCameraCapture::scriptGains(float initial,float final){
    require(initial>=0&&initial<=1&&final>=0&&final<=1,"Invalid native combat camera script gain");
    initialRetention=1-initial;retention=1-final; // 279180
}
CombatCamera::CombatCamera(Vec3 eye,Vec3 target,Vec3 forward,float offset,
        CombatCameraCapture capture,CombatCameraBoundary boundary,float authoredMapRootY):capture_(capture),boundary_(std::move(boundary)){
    vector(eye);vector(target);vector(forward);vector(capture.offset);
    require(finite(authoredMapRootY),"Invalid native combat camera authored map-root height");
    require(finite(offset)&&finite(capture.minimumY)&&finite(capture.maximumY)&&capture.minimumY<=capture.maximumY,
            "Invalid native combat camera capture bounds");
    require(std::isfinite(capture.retention)&&capture.retention>=0&&capture.retention<=1&&
        std::isfinite(capture.initialRetention)&&capture.initialRetention>=0&&capture.initialRetention<=1&&
        std::isfinite(capture.transitionTicks)&&capture.transitionTicks>=0&&capture.transitionTicks<=65535&&
        std::isfinite(capture.boundaryHeightResponse)&&capture.boundaryHeightResponse>=0&&capture.boundaryHeightResponse<=1,
        "Unsupported native combat camera capture policy");
    const float dx=eye[0]-target[0],dz=eye[2]-target[2];radius_=std::sqrt(dx*dx+dz*dz);
    require(std::isfinite(radius_)&&radius_>0&&radius_<=1e8f,"Degenerate native combat camera authored radius");
    height_=capture.absoluteHeightFromMapRoot?eye[1]-authoredMapRootY:eye[1]-target[1];
    require(finite(height_),"Invalid native combat camera authored height");
    orbit_.heading=facing(forward,offset);
    pose_={eye,target,1-capture.initialRetention,false};
}
void CombatCamera::Orbit::seek(float goal,float speed,float acceleration,float friction){
    limit=speed;drag=friction;
    // 2c1690 leaves an existing destination alone for sub-impulse changes.
    if(std::abs(turn(heading,goal))<=acceleration)return;
    destination=goal;accel=acceleration;accelerating=true;
}
void CombatCamera::Orbit::step(Vec3 focus,const CombatCameraInput& input){
    // Battle overlay 388b10/389430: aim from the previous capture node (not
    // the raw player position); an overlapping opponent has no useful yaw.
    std::optional<float> targetYaw;
    if(input.target){
        const float dx=(*input.target)[0]-focus[0],dz=(*input.target)[2]-focus[2];
        if(dx*dx+dz*dz>=1)targetYaw=wrap(std::atan2(dx,dz)+pi);
    }
    bool impulse=false;
    if(input.lockOn){
        if(targetYaw){
            if(std::abs(turn(heading,*targetYaw))<.75f*degree){
                heading=*targetYaw;velocity=0;accelerating=false;destination.reset();
            }else seek(*targetYaw,8*degree,.75f*degree,.15f*degree);
        }
    }else{
        // 388d60: stick clicks request a single turn even in Manual.
        std::optional<float> recenter;
        if((input.pressed&6)==2)recenter=targetYaw;
        if((input.pressed&6)==4&&input.forward)recenter=facing(*input.forward,pi);
        if(recenter){seek(*recenter,3*degree,.1f*degree,.04f*degree);timer=-120;}
        if(input.homing&&targetYaw){
            if(timer<0){
                timer=std::abs(stick-input.stick)>20?0:timer+1;
            }else{
                // 388e54..3891f8: latch a turn outside the dead zone, wait
                // for a sustained rear crossing rather than flipping at 180.
                const float error=std::abs(turn(destination.value_or(heading),*targetYaw));
                bool chase=velocity!=0||(error>25*degree&&error<160*degree);
                if(!chase){
                    if(error<25*degree)timer=0;
                    else chase=++timer>=120;
                }
                if(chase){
                    const float angle=std::abs(turn(heading,*targetYaw));
                    const float speed=angle>120*degree?1.5f*degree:
                        degree+.000124666374f*std::max(0.f,angle-50*degree);
                    seek(*targetYaw,speed,(angle>50*degree?.04f:.02f)*degree,.04f*degree);
                }
            }
        }
        // 389268..389338: exclusive L2/R2 overrides automatic turns.
        const auto triggers=input.held&0x300;
        if(triggers==0x100||triggers==0x200){
            timer=-120;destination.reset();accelerating=false;
            const float push=(triggers==0x200?.5f:-.5f)*degree;
            if(velocity*push<0)velocity=0;
            velocity=std::clamp(velocity+push,-2*degree,2*degree);
            drag=.1f*degree;impulse=true;
        }
    }
    stick=input.stick;
    auto settle=[&]{heading=*destination;destination.reset();velocity=0;accelerating=false;};
    // 2c0d18..2c1350: accelerate only through the distance still available
    // after braking. Drag is applied after motion, never on an impulse tick.
    if(accelerating&&destination){
        const float delta=turn(heading,*destination),distance=std::abs(delta);
        const float brake=.5f*std::abs(velocity*std::abs(velocity/drag));
        if(distance<=brake){
            velocity=std::copysign(std::sqrt(2*distance*drag),delta);
            accelerating=false;
        }else if(distance<accel)settle();
        else{
            const float push=std::copysign(std::min(accel,distance-brake),delta);
            velocity=std::clamp(velocity+push,-limit,limit);impulse=true;
        }
    }
    if(velocity!=0){
        const float previous=heading;
        heading=wrap(heading+velocity);
        if(destination){
            const float after=turn(heading,*destination),before=turn(previous,*destination);
            if(std::abs(after)<pi*.5f&&before*after<=0)settle();
        }
    }
    if(!impulse&&drag!=0){
        velocity=std::copysign(std::max(0.f,std::abs(velocity)-drag),velocity);
        if(velocity==0&&destination)settle();
    }
}
CombatCameraPose CombatCamera::step(Vec3 position,float mapRootY,const CombatCameraInput& input){
    vector(position);require(finite(mapRootY)&&ticks_<1000000000,"Invalid native combat camera tick/root height");
    if(input.target)vector(*input.target);
    if(input.forward)vector(*input.forward);
    require(finite(input.stick),"Invalid native combat camera stick sample");
    auto orbit=orbit_;orbit.step(pose_.target,input);
    // 271190 advances the scalar controller before271140 samples it.
    const float tick=float(ticks_+1);
    const float t=capture_.transitionTicks==0?1:std::clamp(tick/capture_.transitionTicks,0.f,1.f);
    // Source pooled scalar curve 1d6730 dispatches to 21f6f0: two {time,value}
    // keys interpolate linearly, without cubic tangents or smoothstep easing.
    const float start=1-capture_.initialRetention,last=1-capture_.retention;
    pose_=capturePose(position,mapRootY,orbit.heading,start+(last-start)*t);
    orbit_=orbit;++ticks_;return pose_;
}
void CombatCamera::bindCapture(Vec3 position,float mapRootY){
    vector(position);require(finite(mapRootY)&&!ticks_,"Invalid combat camera initial capture");
    pose_=capturePose(position,mapRootY,orbit_.heading,1-capture_.initialRetention);
}
CombatCameraPose CombatCamera::capturePose(Vec3 position,float mapRootY,float heading,float gain)const{
    CombatCameraPose next=pose_;next.trackingGain=gain;
    // 278ce0 loads capture+10; 278cf8 loads old target+20. 278d0c–50
    // interpolates FROM the fresh capture TO that prior position.
    for(size_t i=0;i<3;++i){const float destination=position[i]+capture_.offset[i];
        next.target[i]=destination+(pose_.target[i]-destination)*(1-gain);}
    next.target[1]=std::clamp(next.target[1],capture_.minimumY,capture_.maximumY);
    next.eye={next.target[0]+std::sin(heading)*radius_,0,next.target[2]+std::cos(heading)*radius_};
    const auto clipped=boundary_.clip(next.target,next.eye);next.clipped=bool(clipped);float height=height_;
    if(clipped){next.eye=*clipped;const float dx=next.target[0]-next.eye[0],dz=next.target[2]-next.eye[2];
        const float distance=std::sqrt(dx*dx+dz*dz);
        height*=1-capture_.boundaryHeightResponse*(1-distance/radius_);}
    next.eye[1]=height+(capture_.absoluteHeightFromMapRoot?mapRootY:next.target[1]);
    vector(next.eye);vector(next.target);return next;
}
}
