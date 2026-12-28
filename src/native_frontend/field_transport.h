#pragma once
#include "animation.h"
#include "field_mesh.h"
#include "field_save.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace radiata::frontend {
// Route owners live in field time, separate from the scene/event cameras.
// A staged shot borrows the same actor roots, so relinquish them *before*
// the shot takes ownership, not after its first animation request.
class FieldTransport {
    struct WalkBox {float x,z,halfX,halfZ,height;};
    struct Route {
        unsigned map,flag,variable,warning,lead,cart,rider;
        scene::Vec3 hitch,seat;
        WalkBox leadBounds,cartBounds;
        float angular,rate,nearby,limit,returnAt,cone;
        size_t horseNode,cartNode,riderNode;
        std::string gait,passenger,wheels;
        std::vector<scene::Vec3> points;
        std::vector<float> distance;
        // Variable 54 is recycled after battle. Namespace it by the
        // controlling flag so old saves can't skip the departure leg.
        uint32_t key()const{return 0x5c000000u|(flag<<8)|variable;}
    };
    std::vector<Route> routes_;
    const Route* active_=nullptr;
    float walkerRadius_=0,walkerHeight_=0;
    float distance_=0,yaw_=0,wagonYaw_=0;
    scene::Vec3 location_{};
    bool moving_=false,returning_=false;
    static void check(bool ok){if(!ok)throw std::runtime_error("Invalid field transport");}
    static float wrap(float a){return std::remainder(a,6.283185307f);}
    static float planar(scene::Vec3 p,scene::Vec3 q){return std::hypot(p[0]-q[0],p[2]-q[2]);}
    static std::string graph(unsigned id){return "cast/"+std::to_string(id)+"/1";}
    // Work in each body's own X/Z plane. This keeps corner contacts round,
    // the sides free to slide, and the pole on the turning cart, not the goat.
    scene::Vec3 separation(scene::Vec3 p,const WalkBox& box,scene::Vec3 root,float yaw)const{
        if(p[1]-walkerHeight_>=root[1]||p[1]<=root[1]-box.height)return {};
        const auto s=std::sin(yaw),c=std::cos(yaw);
        const auto x=c*(p[0]-root[0])-s*(p[2]-root[2])-box.x;
        const auto z=s*(p[0]-root[0])+c*(p[2]-root[2])-box.z;
        auto dx=x-std::clamp(x,-box.halfX,box.halfX);
        auto dz=z-std::clamp(z,-box.halfZ,box.halfZ);
        const auto d=std::hypot(dx,dz);
        if(d>=walkerRadius_)return {};
        const float limit=walkerRadius_+.04f;
        if(d>0){
            dx*=limit/d-1;dz*=limit/d-1;
        }else{
            // A saved route can restore over an arrival point. Exit via
            // the nearest face rather than allowing traversal from inside.
            const auto bx=box.halfX-std::abs(x),bz=box.halfZ-std::abs(z);
            if(bx<bz)dx=std::copysign(bx+limit,x);
            else dz=std::copysign(bz+limit,z);
        }
        return {c*dx+s*dz,0,c*dz-s*dx};
    }
    void sample(scene::AnimationController& anim,double tick,bool first){
        const auto& r=*active_;
        const auto end=std::upper_bound(r.distance.begin(),r.distance.end(),distance_);
        const auto i=std::min(size_t(end-r.distance.begin()),r.distance.size()-1);
        auto p=r.points[i-1],q=r.points[i];
        const float alpha=(distance_-r.distance[i-1])/(r.distance[i]-r.distance[i-1]);
        for(int k=0;k<3;k++)location_[k]=std::lerp(p[k],q[k],alpha);
        const float goal=std::atan2(q[0]-p[0],q[2]-p[2]);
        if(first)wagonYaw_=yaw_=goal;
        else {
            yaw_=wrap(yaw_+std::clamp(wrap(goal-yaw_),-r.angular,r.angular));
            wagonYaw_=wrap(wagonYaw_+std::clamp(wrap(yaw_-wagonYaw_)*.25f,-r.angular,r.angular));
        }
        anim.position(tick,r.horseNode,location_);
        anim.rotation(tick,r.horseNode,{0,yaw_,0});
        anim.rotation(tick,r.cartNode,{0,wrap(wagonYaw_-yaw_),0});
    }
    void move(scene::AnimationController& anim,double tick,bool walking){
        if(moving_==walking)return;
        moving_=walking;
        const auto& r=*active_;
        scene::MotionStateRequest state{walking?"walk":"idle",true};
        state.extractTranslation=walking;
        anim.requestMotionState(tick,r.gait,state);
        if(walking){
            scene::MotionRequest wheels;
            wheels.speed=r.rate;wheels.repeats=-1;
            anim.requestMotion(tick,r.wheels,wheels);
        }else anim.stopMotion(tick,r.cartNode);
    }
public:
    void load(const std::filesystem::path& path,const scene::Scene& world){
        std::ifstream in(path);
        std::string header;
        unsigned count;
        check(bool(in>>header>>count>>walkerRadius_>>walkerHeight_)&&header=="RADIATA_FIELD_TRANSPORTS_V2"&&
              count&&count<=256&&walkerRadius_>0&&walkerRadius_<1000&&walkerHeight_>0&&walkerHeight_<10000);
        for(unsigned j=0;j<count;++j){
            auto& r=routes_.emplace_back();
            unsigned n;
            auto& h=r.hitch;auto& s=r.seat;
            check(bool(in>>r.map>>r.flag>>r.variable>>r.warning>>r.lead>>r.cart>>r.rider
                >>h[0]>>h[1]>>h[2]>>s[0]>>s[1]>>s[2]>>r.angular>>r.rate
                >>r.nearby>>r.limit>>r.returnAt>>r.cone>>n)&&n>=2&&n<=256&&r.flag<=65535&&r.variable<256&&
                r.angular>0&&r.rate>0&&r.nearby>0&&r.returnAt>r.nearby&&r.limit>r.returnAt&&r.cone<=180);
            for(auto b:{&r.leadBounds,&r.cartBounds})
                check(bool(in>>b->x>>b->z>>b->halfX>>b->halfZ>>b->height)&&
                      std::abs(b->x)<10000&&std::abs(b->z)<10000&&b->halfX>0&&b->halfX<10000&&
                      b->halfZ>0&&b->halfZ<10000&&b->height>0&&b->height<10000);
            auto node=[&](unsigned a){return world.find("Actor/"+std::to_string(a)+":0");};
            r.horseNode=node(r.lead);r.cartNode=node(r.cart);r.riderNode=node(r.rider);
            r.gait=graph(r.lead);r.passenger=graph(r.rider);r.wheels=graph(r.cart)+"/event-1401/1";
            for(unsigned k=0;k<n;++k){
                scene::Vec3 p;
                check(bool(in>>p[0]>>p[1]>>p[2])&&std::isfinite(p[1]));
                float segment=k?planar(p,r.points.back()):0;
                check(!k||(segment>0&&segment<100000));
                r.distance.push_back(k?r.distance.back()+segment:0);
                r.points.push_back(p);
            }
        }
        check(!(in>>header));
    }
    void release(scene::AnimationController& anim,double tick){
        if(!active_)return;
        for(size_t node:{active_->riderNode,active_->cartNode,active_->horseNode}){
            if(anim.attachmentParent(node,tick)>=0)anim.attach(tick,node,{},false);
            anim.unloadActor(tick,node);
        }
        active_=nullptr;moving_=returning_=false;
    }
    void sync(scene::AnimationController& anim,double tick,unsigned map,const FieldProgress& state){
        const Route* next=nullptr;
        for(const auto& r:routes_)if(r.map==map){
            const auto flag=state.counters.find(FieldProgress::storyKey(r.flag));
            if(flag!=state.counters.end()&&flag->second){check(!next);next=&r;}
        }
        if(next==active_)return;
        release(anim,tick);
        if(!next)return;
        active_=next;
        const auto& r=*next;
        const auto saved=state.counters.find(r.key());
        distance_=saved==state.counters.end()?0:std::min(saved->second/256.f,r.distance.back());
        for(size_t node:{r.horseNode,r.cartNode,r.riderNode}){
            if(anim.attachmentParent(node,tick)>=0)anim.attach(tick,node,{},false);
            anim.selectModel(tick,node,1);anim.opacity(tick,node,1);anim.enable(tick,node,true);
        }
        anim.attach(tick,r.cartNode,r.horseNode,false);
        anim.position(tick,r.cartNode,r.hitch);
        anim.attach(tick,r.riderNode,r.cartNode,false);
        anim.position(tick,r.riderNode,r.seat);
        anim.rotation(tick,r.riderNode,{});
        anim.requestMotionState(tick,r.passenger,{"idle",true});
        anim.requestMotionState(tick,r.gait,{"idle",true});
        sample(anim,tick,true);
    }
    unsigned advance(scene::AnimationController& anim,double tick,FieldProgress& state,scene::Vec3 player){
        if(!active_)return 0;
        const auto& r=*active_;
        const auto delta=std::hypot(planar(location_,player),location_[1]-player[1]);
        const auto heading=std::atan2(player[0]-location_[0],player[2]-location_[2]);
        const bool inFront=std::abs(wrap(heading-yaw_))<=r.cone*.01745329252f;
        if(returning_&&delta<=r.returnAt)returning_=false;
        if(delta>r.limit&&!returning_){
            move(anim,tick,false);
            returning_=true;
            return r.warning;
        }
        if(!moving_||distance_>=r.distance.back()||returning_){
            move(anim,tick,!returning_&&distance_<r.distance.back()&&!(delta<=r.nearby&&inFront));
            return 0;
        }
        if(delta<=r.nearby&&inFront){move(anim,tick,false);return 0;}
        const auto stride=anim.extractedTranslation(r.horseNode);
        distance_=std::min(r.distance.back(),distance_+std::hypot(stride[0],stride[2]));
        sample(anim,tick,false);
        state.counters[r.key()]=uint32_t(std::lround(distance_*256.f));
        if(distance_>=r.distance.back())move(anim,tick,false);
        return 0;
    }
    bool active()const{return active_!=nullptr;}
    scene::Vec3 constrain(const scene::FieldMesh& floor,scene::Vec3 origin,scene::Vec3 target)const{
        if(!active_)return target;
        const auto& r=*active_;
        const auto s=std::sin(yaw_),c=std::cos(yaw_);
        // Cart translation inherits the lead's yaw; the following cart's
        // own box uses its independently eased absolute heading.
        const scene::Vec3 hitch{location_[0]+c*r.hitch[0]+s*r.hitch[2],location_[1]+r.hitch[1],
                                location_[2]+c*r.hitch[2]-s*r.hitch[0]};
        auto point=target;
        for(int pass=0;pass<4;++pass){
            auto push=separation(point,r.cartBounds,hitch,wagonYaw_);
            if(push==scene::Vec3{})push=separation(point,r.leadBounds,location_,yaw_);
            if(push==scene::Vec3{})return point;
            const auto moved=floor.move(point,push);
            if(moved==point)break;
            point=moved;
        }
        // Walls and the other body take precedence over a failed push-out.
        return origin;
    }
    bool returning()const{return returning_;}
    bool recallNeeded(scene::Vec3 p)const{
        return returning_&&std::hypot(planar(p,location_),p[1]-location_[1])>active_->returnAt;
    }
    scene::Vec3 location()const{return location_;}
    float distance()const{return distance_;}
    bool warning(unsigned cue)const{return active_&&cue==active_->warning;}
};
}
