#include "aim.h"
#include "pose_matrix.h"
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <set>
#include <stdexcept>

namespace radiata::scene {
namespace {
using namespace DirectX;
constexpr float pi=3.14159265358979323846f;
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
XMMATRIX mathLoad(const Matrix& m){return XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(m.data()));}
XMVECTOR mathLoad(const Vec4& q){return XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(q.data()));}
void store(Matrix& m,FXMMATRIX v){XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(m.data()),v);}
float wrap(float v){v=std::remainder(v,2*pi);return v<=-pi?v+2*pi:v;}
}
void AimController::Axis::update(float target,bool smooth,float delta){
    if(!smooth){value=first=last=target;clock=15;return;}
    // Source 29cc30 restarts only after a >0.01-radian target change, then
    // samples BEFORE incrementing. This is a linear chase, not an easing curve.
    if(std::abs(last-target)>.01f){first=value;last=target;clock=0;}
    if(clock<15){value=first+(last-first)*clock/15;clock+=delta;}
}
void AimController::define(AimDefinition d){
    require(!started_&&owners_.size()<256&&!owners_.contains(d.actor)&&d.actor<scene_.nodes.size()&&d.look<scene_.nodes.size(),"Invalid/duplicate aim actor");
    require(d.bones.size()<=7&&std::isfinite(d.minimumPitch)&&std::isfinite(d.maximumPitch)&&std::isfinite(d.maximumYaw)&&
        d.minimumPitch>=-pi&&d.minimumPitch<=d.maximumPitch&&d.maximumPitch<=pi&&d.maximumYaw>=0&&d.maximumYaw<=pi,"Invalid aim limits");
    auto parent=scene_.nodes[d.look].parent;std::set<size_t> unique;
    for(const auto& bone:d.bones){require(parent>=0&&bone.node==size_t(parent)&&bone.node!=d.actor&&unique.insert(bone.node).second&&
        std::isfinite(bone.yawWeight)&&bone.yawWeight>=0&&bone.yawWeight<=1,"Invalid aim bone chain");parent=scene_.nodes[bone.node].parent;}
    bool owned=false;for(int32_t node=int32_t(d.look);node>=0;node=scene_.nodes[node].parent)owned|=size_t(node)==d.actor;
    require(owned,"Aim anchor is outside actor");
    for(const auto& [actor,other]:owners_)for(const auto& bone:other.definition.bones)require(!unique.contains(bone.node),"Overlapping aim bones");
    const auto actor=d.actor;Owner o;o.definition=std::move(d);owners_.emplace(actor,std::move(o));
}
void AimController::load(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=1024*1024,"Aim catalog too large");std::ifstream in(path);std::string magic,actor,look;size_t count=0;
    require(bool(in>>magic>>count)&&magic=="RADIATA_AIM_V1"&&count<=256,"Invalid aim catalog");auto staged=*this;
    for(size_t i=0;i<count;++i){AimDefinition d;size_t bones=0;int axis=0;
        require(bool(in>>std::quoted(actor)>>std::quoted(look)>>axis>>d.minimumPitch>>d.maximumPitch>>d.maximumYaw>>bones)&&axis>=0&&axis<=1&&bones<=7,"Invalid aim definition");
        d.actor=scene_.find(actor);d.look=scene_.find(look);d.yawAroundZ=axis!=0;
        for(size_t j=0;j<bones;++j){std::string node;float weight;require(bool(in>>std::quoted(node)>>weight),"Truncated aim chain");d.bones.push_back({scene_.find(node),weight});}
        staged.define(std::move(d));
    }
    require(!(in>>magic),"Trailing aim catalog data");owners_.swap(staged.owners_);
}
void AimController::setWeights(double tick,size_t actor,std::span<const float> weights){
    require(std::isfinite(tick)&&tick>=0&&tick<=1e9&&(!started_||tick>=tick_)&&owners_.contains(actor),"Invalid/unbound aim weights");
    auto& o=owners_.at(actor);
    require(weights.size()<=7&&o.chains.size()<65536&&(o.chains.empty()||tick>=o.chains.back().at),"Invalid aim chain timeline");
    Chain chain{tick,{}};
    auto parent=scene_.nodes[o.definition.look].parent;
    for(float weight:weights){
        require(parent>=0&&size_t(parent)!=actor&&std::isfinite(weight)&&weight>=0&&weight<=1,"Invalid aim chain replacement");
        chain.bones.push_back({size_t(parent),weight});
        parent=scene_.nodes[parent].parent;
    }
    // Sample weights at render time as well as simulation time: particle
    // anchors can still request a head pose from before a script change.
    if(!o.chains.empty()&&o.chains.back().at==tick)o.chains.back()=std::move(chain);
    else o.chains.push_back(std::move(chain));
}
void AimController::request(double tick,size_t actor,const AimRequest& r){
    require(std::isfinite(tick)&&tick>=0&&tick<=1e9&&(!started_||tick>=tick_)&&owners_.contains(actor),"Invalid/unbound aim request");
    require(r.kind==AimKind::Reset||r.kind==AimKind::Angles||r.kind==AimKind::Node,"Invalid aim kind");
    for(float f:{r.pitch,r.yaw,r.offsetPitch,r.offsetYaw,r.duration})require(std::isfinite(f),"Nonfinite aim request");
    require(std::abs(r.pitch)<=2*pi&&std::abs(r.yaw)<=2*pi&&std::abs(r.offsetPitch)<=2*pi&&std::abs(r.offsetYaw)<=2*pi&&
        (r.duration==-1||(r.duration>0&&r.duration<=65535))&&(r.kind!=AimKind::Node||r.target<scene_.nodes.size()),"Invalid aim request extent");
    auto& o=owners_.at(actor);const auto smooth=o.request.smooth;o.request=r;
    if(r.kind==AimKind::Reset)o.request.smooth=smooth;
    o.at=tick;o.active=true;
}
void AimController::update(double tick,const Frame& frame){
    require(std::isfinite(tick)&&tick>=0&&tick<=1e9&&(!started_||tick==tick_||tick==tick_+1)&&frame.hierarchy.size()==scene_.nodes.size(),"Invalid aim update");
    if(started_&&tick==tick_)return;
    for(auto& [actor,o]:owners_){if(!o.active)continue;const auto& r=o.request;float pitch=o.desired[0],yaw=o.desired[1];
        if(r.kind==AimKind::Reset)pitch=yaw=0;
        else if(r.kind==AimKind::Angles){pitch=r.pitch;yaw=r.yaw;} // Explicit angles are not clamped by the source.
        else if(r.kind==AimKind::Node&&(r.duration<0||tick-o.at<r.duration)){
            const auto& from=frame.hierarchy[o.definition.look];const auto& to=frame.hierarchy[r.target];const auto& root=frame.hierarchy[actor];
            const float x=to[12]-from[12],y=to[13]-from[13],z=to[14]-from[14];
            const auto targetPitch=std::atan2(y,std::hypot(x,z)),targetYaw=wrap(std::atan2(x,z)-std::atan2(root[8],root[10]));
            // A target directly behind, or an expired tracking request, leaves
            // the last target intact. Only an explicit reset releases it.
            if(std::abs(targetYaw)<=2.79252672f){pitch=std::clamp(targetPitch+r.offsetPitch,o.definition.minimumPitch,o.definition.maximumPitch);
                yaw=std::clamp(targetYaw+r.offsetYaw,-o.definition.maximumYaw,o.definition.maximumYaw);}
        }
        // Reset preserves the owner's prior smoothing mode (2d2278), rather
        // than treating the command's unused duration as a new interpolation.
        o.desired={pitch,yaw,0};o.pitch.update(pitch,r.smooth,1);o.yaw.update(yaw,r.smooth,1);
        require(o.history.size()<65536,"Aim history budget exceeded");o.history.push_back({tick,o.pitch,o.yaw,r.smooth});
    }
    tick_=tick;started_=true;
}
Vec3 AimController::angles(size_t actor)const{const auto& o=owners_.at(actor);return {o.pitch.value,o.yaw.value,0};}
void AimController::apply(double tick,Frame& frame,std::span<const LocalPose> local)const{
    require(local.size()==scene_.nodes.size()&&frame.nodes.size()==local.size()&&frame.hierarchy.size()==local.size(),"Invalid aim pose");
    if(!started_)return;require(std::isfinite(tick)&&tick>=0&&tick<=tick_+1,"Aim render timeline mismatch");
    std::map<size_t,Vec4> overrides;
    for(const auto& [actor,o]:owners_){if(!o.active)continue;
        auto found=std::upper_bound(o.history.begin(),o.history.end(),tick,[](double at,const Snapshot& s){return at<s.at;});
        if(found==o.history.begin())continue;const auto& snap=*--found;auto pitch=snap.pitch,yaw=snap.yaw;
        // Fractional rendering interpolates the existing chase only. It must
        // not retarget against a second evaluation or advance simulation.
        const auto fraction=float(std::clamp(tick-snap.at,0.0,1.0));
        const auto p=snap.smooth&&pitch.clock<15?pitch.first+(pitch.last-pitch.first)*std::max(0.f,pitch.clock-1+fraction)/15:pitch.value;
        const auto y=snap.smooth&&yaw.clock<15?yaw.first+(yaw.last-yaw.first)*std::max(0.f,yaw.clock-1+fraction)/15:yaw.value;
        auto chain=std::upper_bound(o.chains.begin(),o.chains.end(),tick,[](double at,const Chain& c){return at<c.at;});
        const auto& bones=chain==o.chains.begin()?o.definition.bones:(--chain)->bones;
        for(size_t i=0;i<bones.size();++i){const auto& b=bones[i];if(b.yawWeight==0)continue;const auto& pose=local[b.node];
            auto q=pose.rotationDriven?XMQuaternionConjugate(XMQuaternionRotationRollPitchYaw(pose.euler[0],pose.euler[1],pose.euler[2])):mathLoad(pose.rotation);
            q=detail::poseRotation(q);
            if(i==0){const auto axis=XMVector3TransformNormal(XMVectorSet(0,1,0,0),XMMatrixRotationQuaternion(XMQuaternionConjugate(q)));
                q=XMQuaternionMultiply(XMQuaternionRotationAxis(axis,p),q);}
            // Source 1ea830 uses -X/-Y/+Z Euler axes; its neck branch chooses
            // X or Z using RCAD bit4. Keep this model convention explicit.
            const auto axis=o.definition.yawAroundZ?XMVectorSet(0,0,1,0):XMVectorSet(1,0,0,0);
            q=XMQuaternionNormalize(XMQuaternionMultiply(XMQuaternionRotationAxis(axis,(o.definition.yawAroundZ?-1.f:1.f)*b.yawWeight*y),q));
            Vec4 out;XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(out.data()),q);overrides.emplace(b.node,out);
        }
    }
    if(overrides.empty())return;
    // Recompose bones and descendants once. Geometry stays resident, and the
    // base animation/transition pose remains untouched for the next tick.
    std::vector<bool> affected(local.size());
    for(size_t i=0;i<local.size();++i){const auto parent=scene_.nodes[i].parent;const auto override=overrides.find(i);
        affected[i]=override!=overrides.end()||(parent>=0&&affected[parent]);if(!affected[i])continue;
        const auto& pose=local[i];auto q=override!=overrides.end()?XMQuaternionConjugate(mathLoad(override->second)):
            pose.rotationDriven?XMQuaternionRotationRollPitchYaw(pose.euler[0],pose.euler[1],pose.euler[2]):XMQuaternionConjugate(mathLoad(pose.rotation));
        auto world=XMMatrixScaling(pose.scale[0],pose.scale[1],pose.scale[2])*XMMatrixRotationQuaternion(detail::poseRotation(q))*XMMatrixTranslation(pose.position[0],pose.position[1],pose.position[2]);
        if(parent>=0)world=world*mathLoad(frame.hierarchy[parent]);
        store(frame.hierarchy[i],world);
        store(frame.nodes[i].world,detail::geometryWorld(scene_.nodes[i],world));
    }
}
}
