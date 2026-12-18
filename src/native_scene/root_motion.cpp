#include "root_motion.h"
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace radiata::scene {
namespace {
using namespace DirectX;
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
XMVECTOR load(Vec4 q){return XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(q.data()));}
Vec4 store(FXMVECTOR q){Vec4 result;XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(result.data()),q);return result;}
Vec4 unit(Vec4 q){
    for(float v:q)require(std::isfinite(v),"Nonfinite root rotation");
    const auto v=load(q);const auto length=XMVectorGetX(XMVector4LengthSq(v));
    require(length>1e-12f&&std::isfinite(length),"Degenerate root rotation");
    return store(XMQuaternionNormalize(v));
}
}
RootMotionTrack::RootMotionTrack(const Scene& motion,size_t node){
    require(node<motion.nodes.size(),"Invalid native locomotion node");
    rest_={motion.nodes[node].position,unit(motion.nodes[node].rotation)};
    for(float v:rest_.position)require(std::isfinite(v),"Nonfinite locomotion bind position");
    bool position=false,quaternion=false;bool axes[3]{};size_t keyCount=0;
    auto count=[&](size_t n){require(n>0&&n<=65536&&keyCount+n<=262144,"Locomotion curve budget exceeded");keyCount+=n;};
    for(const auto& c:motion.channels){
        if(c.node!=int32_t(node)||(c.property!=Property::Position&&c.property!=Property::Rotation))continue;
        count(c.keys.size());float previous=-1;
        for(const auto& k:c.keys){require(std::isfinite(k.time)&&k.time>=0&&k.time<=1e9f&&k.time>previous,"Invalid locomotion key times");previous=k.time;
            for(const auto& v:{k.value,k.incoming,k.outgoing})for(float f:v)require(std::isfinite(f),"Nonfinite locomotion curve");}
        if(c.property==Property::Position){require(!position&&c.dimensions==3,"Conflicting locomotion position");position=true;}
        else{require(c.axis<3&&!axes[c.axis]&&c.dimensions==1,"Conflicting locomotion rotation");axes[c.axis]=true;}
        channels_.push_back(c);duration_=std::max(duration_,c.keys.back().time);
    }
    for(const auto& c:motion.quaternions)if(c.node==node){
        require(!quaternion&&!axes[0]&&!axes[1]&&!axes[2]&&!c.keys.empty(),"Conflicting locomotion quaternion");
        count(c.keys.size());float previous=-1;
        for(const auto& k:c.keys){require(std::isfinite(k.time)&&k.time>=0&&k.time<=1e9f&&k.time>previous&&
            std::isfinite(k.incoming)&&std::isfinite(k.outgoing),"Invalid locomotion quaternion keys");previous=k.time;unit(k.value);}
        quaternion=true;quaternions_.push_back(c);duration_=std::max(duration_,c.keys.back().time);
    }
    require(position||quaternion||axes[0]||axes[1]||axes[2],"Locomotion node has no transform curves");
}
RootMotionSample RootMotionTrack::sampleAt(float tick)const{
    require(std::isfinite(tick)&&tick>=0&&tick<=1e9f,"Invalid locomotion sample time");
    auto result=rest_;Vec3 euler{};bool rotated=false;
    for(const auto& c:channels_){const auto value=sample(c,tick);
        if(c.property==Property::Position)result.position=value;
        else{euler[c.axis]=value[0];rotated=true;}}
    if(rotated)result.rotation=store(XMQuaternionConjugate(XMQuaternionRotationRollPitchYaw(euler[0],euler[1],euler[2])));
    for(const auto& c:quaternions_)result.rotation=sample(c,tick);
    for(float v:result.position)require(std::isfinite(v),"Invalid sampled locomotion position");
    result.rotation=unit(result.rotation);return result;
}
RootMotionDelta RootMotionTrack::between(float first,float last)const{
    require(last>=first,"Locomotion samples must be chronological; seek with reset");
    const auto a=sampleAt(first),b=sampleAt(last);RootMotionDelta result;
    // Source's MoveBox controller subtracts consecutive positions, then
    // removes the CURRENT sample's yaw. Keep vertical motion untouched.
    XMFLOAT4X4 m;XMStoreFloat4x4(&m,XMMatrixRotationQuaternion(XMQuaternionConjugate(load(b.rotation))));
    const auto yaw=std::atan2(m._31,m._33);const float c=std::cos(yaw),s=std::sin(yaw);
    const float x=b.position[0]-a.position[0],z=b.position[2]-a.position[2];
    result.translation={c*x-s*z,b.position[1]-a.position[1],s*x+c*z};
    // XMQuaternionMultiply(a,b) returns b*a. The original setter computes
    // inverse(previous) * current, not the reverse order.
    result.rotation=unit(store(XMQuaternionMultiply(load(b.rotation),XMQuaternionConjugate(load(a.rotation)))));
    return result;
}
void RootMotionCursor::reset(float tick){track_.sampleAt(tick);tick_=tick;primed_=true;}
RootMotionDelta RootMotionCursor::advance(float tick){
    if(!primed_){reset(tick);return {};}
    const auto delta=track_.between(tick_,tick);tick_=tick;return delta;
}
RootMotionPlayback::RootMotionPlayback(std::shared_ptr<const RootMotionTrack> track,RootMotionPlaybackOptions o,Vec3 previousVelocity)
    :track_(std::move(track)),options_(o),previousVelocity_(previousVelocity),remaining_(o.repeats){
    require(bool(track_),"Missing locomotion track");
    require(std::isfinite(o.first)&&std::isfinite(o.last)&&std::isfinite(o.speed)&&std::isfinite(o.blend)&&
        o.first>=0&&o.last>=o.first&&o.speed>=0&&o.speed<=1000&&o.blend>=0&&o.blend<=65535&&
        o.repeats>=-1&&o.repeats<=65535&&!(o.first>0&&o.blend>0)&&!(o.first==o.last&&o.repeats!=0),"Invalid locomotion playback range");
    for(float v:previousVelocity_)require(std::isfinite(v),"Invalid preceding locomotion velocity");
    cursor_=o.blend>0?-o.blend:o.first;finished_=cursor_==o.last;
    const auto a=track_->sampleAt(o.first),b=track_->sampleAt(o.first+1);
    for(size_t i=0;i<3;++i)targetVelocity_[i]=b.position[i]-a.position[i];
}
void RootMotionPlayback::setSpeed(float speed){
    require(std::isfinite(speed)&&speed>=0&&speed<=1000,"Invalid locomotion playback speed");
    options_.speed=speed;
}
RootMotionDelta RootMotionPlayback::step(float ticks){
    require(std::isfinite(ticks)&&ticks>=0&&ticks<=1,"Locomotion requires bounded simulation steps");
    auto cursor=cursor_;auto remaining=remaining_;auto finished=finished_;
    double advance=double(ticks)*options_.speed;RootMotionDelta result;unsigned budget=0;
    while(advance>0&&!finished){
        require(++budget<=4096,"Locomotion cycle catch-up budget exceeded");
        if(cursor<0){
            const auto consumed=std::min(-cursor,advance),end=cursor+consumed;
            if(options_.translation&&options_.blendTranslation){
                auto velocity=[&](float t){const auto u=std::clamp(-t/options_.blend,0.f,1.f);const auto w=u*u*(3-2*u);Vec3 v;
                    for(size_t i=0;i<3;++i)v[i]=targetVelocity_[i]+(previousVelocity_[i]-targetVelocity_[i])*w;return v;};
                const auto a=velocity(float(cursor)),b=velocity(float(end));
                for(size_t i=0;i<3;++i)result.translation[i]+=(a[i]+b[i])*.5f*float(consumed);
            }
            advance-=consumed;cursor=end;
            if(cursor<0)break;
        }
        if(cursor>=options_.last){
            if(remaining==0){finished=true;break;}
            if(remaining>0)--remaining;cursor=options_.first;
        }
        if(advance<=0)break;
        const auto consumed=std::min(double(options_.last)-cursor,advance),end=cursor+consumed;
        const auto delta=track_->between(float(cursor),float(end));
        if(options_.translation)for(size_t i=0;i<3;++i)result.translation[i]+=delta.translation[i];
        if(options_.rotation)result.rotation=unit(store(XMQuaternionMultiply(load(delta.rotation),load(result.rotation))));
        advance-=consumed;cursor=end;
        if(cursor==options_.last&&remaining==0)finished=true;
    }
    cursor_=cursor;remaining_=remaining;finished_=finished;
    if(ticks>0)for(size_t i=0;i<3;++i)velocity_[i]=result.translation[i]/ticks;
    return result;
}
}
