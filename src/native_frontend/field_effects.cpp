#include "field_effects.h"
#include "asset_profiles.h"
#include "camera.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <stdexcept>

namespace radiata::frontend {
namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
std::string rootName(const std::string& cue){return "FieldFX/"+cue;}
bool actorBillboard(const scene::Node& n){
    return n.name.starts_with("Actor/") && n.name.find("/BillDummy")!=std::string::npos;
}
}

void FieldEffects::load(const AssetProfiles& assets){
    const auto path=assets.resolve("Config/field-effects.txt").path;
    check(std::filesystem::file_size(path)<=128*1024,"Oversized field effect catalog");
    std::ifstream in(path);
    std::string tag,key;
    uint32_t count;
    check(bool(in>>tag>>count)&&tag=="RADIATA_FIELD_EFFECTS_V1"&&count>0&&count<=64,
          "Invalid field effect header");
    std::map<std::string,Binding> entries;
    while(count--){
        Binding b;
        check(bool(in>>key>>std::quoted(b.path)>>std::quoted(b.mount)>>std::quoted(b.facing)
                   >>b.duration>>b.offset[0]>>b.offset[1]>>b.offset[2])
            &&key.size()<=64&&key.find('/')==std::string::npos&&b.path.starts_with("Scenes/")
            &&b.mount.starts_with("Actor/")&&b.duration>0&&b.duration<=600
            &&std::all_of(b.offset.begin(),b.offset.end(),[](float v){return std::abs(v)<10000;})
            &&entries.emplace(key,std::move(b)).second,"Invalid field effect binding");
    }
    check(!(in>>tag),"Trailing field effect bindings");
    entries_=std::move(entries);
}

void FieldEffects::bind(scene::Scene& world,const AssetProfiles& assets,std::string_view only){
    FieldEffects effects;
    effects.load(assets);
    // Field props can carry a rotating light, with a separate particle
    // system moving with its socket. Preserve both authored motion clocks.
    for(size_t i=0;i<world.nodes.size();++i){
        const auto& pivot=world.nodes[i];
        if(!actorBillboard(pivot))continue;
        for(auto& n:world.nodes)if(n.mesh>=0&&n.parent==int32_t(i)){
            if(world.meshes.at(n.mesh).material.blend!=scene::Blend::Add)continue;
            n.effectSurface=n.lateTranslucent=true;
        }
        for(const auto& e:world.emitters){
            auto& n=world.nodes.at(e.node);
            if(n.parent==pivot.parent)n.effectSurface=n.lateTranslucent=true;
        }
    }
    for(const auto& [cue,b]:effects.entries_){
        if(!only.empty()&&cue!=only)continue;
        const auto path=assets.resolve(b.path).path;
        check(std::filesystem::file_size(path)<=4*1024*1024,"Oversized field effect");
        scene::Scene clip(path);
        check(!clip.motionOnly&&clip.ticksPerSecond==world.ticksPerSecond&&clip.nodes.size()<=256
            &&!clip.nodes.empty()&&clip.nodes.front().parent<0&&clip.meshes.size()<=128
            &&clip.emitters.size()<=32,"Invalid field effect scene");
        const auto root=rootName(cue);
        const auto base=uint32_t(world.nodes.size()),meshes=uint32_t(world.meshes.size());
        const auto emitterBase=uint32_t(world.emitters.size());
        scene::Node anchor;anchor.visible=false;anchor.name=root;
        world.nodes.push_back(std::move(anchor));
        for(auto& m:clip.meshes){
            check(m.bones.empty()&&m.morphs.empty(),"Field effect must be rigid");
            m.id=root+"/"+m.id;
            world.meshes.push_back(std::move(m));
        }
        for(auto& n:clip.nodes){
            n.name=root+"/"+n.name;
            n.parent+=int32_t(base+1); // source roots (-1) become children of the anchor
            if(n.mesh>=0)n.mesh+=int32_t(meshes);
            n.effectSurface=true;n.lateTranslucent=true;
            world.nodes.push_back(std::move(n));
        }
        if(!b.facing.empty())world.find(root+"/"+b.facing);
        for(auto& e:clip.emitters){
            e.id=root+"/"+e.id;
            e.rebase(base+1,emitterBase);
            world.emitters.push_back(std::move(e));
        }
        for(auto& c:clip.channels){
            check(c.node>=0&&c.property!=scene::Property::Ambient,"Unbound field effect channel");
            c.node+=int32_t(base+1);
            // Clip-local control lanes reserved by this exporter. Rebind to
            // the shared birth sampler, not a CPU-simulated particle system.
            if(c.property==scene::Property::Control){
                const auto emitter=std::find_if(world.emitters.begin()+emitterBase,world.emitters.end(),
                    [&](const auto& e){return e.node==uint32_t(c.node);});
                check(emitter!=world.emitters.end()&&c.cubic&&c.axis<=3,"Unknown field emitter control");
                if(c.axis<3)c.property=scene::Property::BirthExtent;
                else {c.property=scene::Property::BirthRadialSpeed;c.axis=0;}
            }
            world.channels.push_back(std::move(c));
        }
        for(auto& c:clip.quaternions){
            c.node+=base+1;
            world.quaternions.push_back(std::move(c));
        }
    }
}

void FieldEffects::orient(scene::Frame& frame,const scene::Scene& world,size_t camera){
    using namespace DirectX;
    auto matrix=[](const scene::Matrix& m){return XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(m.data()));};
    const auto lens=scene::cameraMatrices(world,frame,camera,640,448);
    auto facing=XMMatrixInverse(nullptr,matrix(lens.view));
    facing.r[1]=-facing.r[1];facing.r[2]=-facing.r[2];
    for(size_t i=0;i<world.nodes.size();++i){
        const auto& n=world.nodes[i];
        if(!n.effectSurface||n.mesh<0||n.parent<0||!actorBillboard(world.nodes[n.parent]))continue;
        auto& pose=frame.nodes.at(i);
        if(!pose.visible||pose.color[3]<=0)continue;
        const auto pivot=matrix(frame.hierarchy.at(n.parent));
        if(std::abs(XMVectorGetX(XMMatrixDeterminant(pivot)))<1e-8f)continue;
        facing.r[3]=pivot.r[3];
        // Undo only the animated parent basis. Keep the child's pulse,
        // its local orientation and the exact location of the attachment.
        const auto draw=matrix(pose.world)*XMMatrixInverse(nullptr,pivot)*facing;
        XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(pose.world.data()),draw);
    }
}

void FieldEffects::play(scene::AnimationController& animation,uint64_t tick,size_t camera,const std::string& cue)const{
    if(camera==SIZE_MAX)return; // controller-only tests have no rendered world
    const auto& binding=entries_.at(cue);
    const auto& scene=animation.scene();
    const auto frame=animation.evaluate(tick);
    const auto mount=animation.resolve(binding.mount);
    const auto& socket=frame.hierarchy.at(mount);
    scene::Vec3 position{socket[12],socket[13],socket[14]};
    // Command 30, offset mode 2 (2d12fc -> 2ce410) transforms a local
    // vector by the full socket basis. A unit Z offset reaches the tip of
    // the scaled foot box. The billboard itself never inherits that scale.
    for(size_t i=0;i<3;++i)if(binding.offset[i]){
        const auto axis=socket.data()+4*i;
        for(size_t j=0;j<3;++j)position[j]+=binding.offset[i]*axis[j];
    }
    const auto root=rootName(cue);
    const auto anchor=scene.find(root);
    animation.position(tick,anchor,position);
    animation.enable(tick,anchor,true);
    if(!binding.facing.empty()){
        // During a field action the rail is stationary. Keep the authored
        // rising offset in world up; only the billboard's basis faces the lens.
        const auto& eye=frame.nodes.at(camera).world;
        const auto& target=frame.nodes.at(scene.nodes.at(camera).cameraTarget).world;
        const float dx=target[12]-eye[12],dy=target[13]-eye[13],dz=target[14]-eye[14];
        animation.rotation(tick,scene.find(root+"/"+binding.facing),
                           {-std::atan2(dy,std::hypot(dx,dz)),std::atan2(dx,dz),0});
    }
    scene::ClipRequest clip;
    clip.last=binding.duration;clip.descendants=clip.sharedRange=true;
    animation.play(tick,anchor,clip);
}
}
