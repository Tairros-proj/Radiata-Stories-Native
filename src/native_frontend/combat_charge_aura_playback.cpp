#include "combat_charge_aura_playback.h"
#include <DirectXMath.h>
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <stdexcept>

namespace radiata::frontend {
namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
uint32_t number(std::istream& in,uint32_t limit=UINT32_MAX){uint64_t n=0;in>>std::ws;
    require(in.peek()!='-'&&bool(in>>n)&&n<=limit,"Invalid charge aura integer");return uint32_t(n);}
std::string text(std::istream& in){std::string value;require(bool(in>>std::quoted(value))&&value.size()<4096,"Invalid charge aura string");return value;}
float scalar(std::istream& in){float value;require(bool(in>>value)&&std::isfinite(value)&&value>0&&value<1000,"Invalid charge aura scale/duration");return value;}
}
struct CombatChargeAuraPlayback::Impl {
    struct Life {double start=0,end=std::numeric_limits<double>::infinity();};
    struct Instance {size_t root=0;uint32_t model=0;std::string enter,loop;std::vector<size_t> nodes;std::vector<Life> history;bool live=false,retired=true;};
    struct Owner {uint32_t fighter=0;size_t root=0;float scale=1,fade=20;std::vector<Instance> instances;};
    CombatVisuals& visuals;CombatChargeAuraCallbacks callbacks;
    std::vector<Owner> owners;std::vector<size_t> roots;double latest=-1;
    Impl(CombatVisuals& value,CombatChargeAuraCallbacks cb):visuals(value),callbacks(std::move(cb)){}
    static const Life* life(const Instance& instance,double tick){
        const auto after=std::upper_bound(instance.history.begin(),instance.history.end(),tick,[](double t,const Life& value){return t<value.start;});
        return after==instance.history.begin()?nullptr:&*(after-1);
    }
};
CombatChargeAuraPlayback::CombatChargeAuraPlayback(const AssetProfiles& assets,CombatVisuals& visuals,
    const std::filesystem::path& logical,CombatChargeAuraCallbacks callbacks):impl_(std::make_unique<Impl>(visuals,std::move(callbacks))){
    auto& s=*impl_;require(s.callbacks.eligibility&&s.callbacks.floorHeight,"Charge aura is missing a live owner");
    const auto path=assets.resolve(logical).path;require(std::filesystem::file_size(path)<65536,"Oversized charge aura catalog");
    std::ifstream in(path);require(text(in)=="RADIATA_COMBAT_CHARGE_AURAS_V1","Unknown charge aura catalog");
    std::set<uint32_t> fighters,instances;
    for(uint32_t n=number(in,64);n;--n){Impl::Owner owner;owner.fighter=number(in);owner.root=visuals.actor(owner.fighter);
        owner.scale=scalar(in);owner.fade=scalar(in);require(owner.fade==20&&fighters.insert(owner.fighter).second,"Invalid/duplicate charge aura owner");
        const auto count=number(in,32);require(count>=11,"Charge aura pool cannot cover source20-tick retirement");
        for(uint32_t i=0;i<count;++i){const auto identity=number(in);Impl::Instance instance;instance.root=visuals.actor(identity);
            instance.model=number(in,255);instance.enter=text(in);instance.loop=text(in);
            require(identity!=owner.fighter&&instances.insert(identity).second&&visuals.hasModel(identity,instance.model)&&!visuals.spawnedModel(identity),"Invalid charge aura resident model");
            for(const auto& key:{instance.enter,instance.loop}){
                require(visuals.motionOwners().contains(key)&&visuals.motionOwners().at(key)==identity&&visuals.animation().motionDuration(key).value_or(0)>0,"Charge aura motion owner is missing");}
            const auto& world=visuals.world();require(world.nodes.at(instance.root).parent==-1,"Charge aura anchor must be independent");
            for(size_t node=0;node<world.nodes.size();++node){for(int32_t p=int32_t(node);p>=0;p=world.nodes.at(size_t(p)).parent){
                if(size_t(p)==instance.root){instance.nodes.push_back(node);break;}}}
            for(const auto& emitter:world.emitters)require(std::find(instance.nodes.begin(),instance.nodes.end(),emitter.node)==instance.nodes.end(),"Charge aura frame attachment requires a separate particle transform owner");
            s.roots.push_back(instance.root);owner.instances.push_back(std::move(instance));
        }
        s.owners.push_back(std::move(owner));
    }
    require(!s.owners.empty(),"Empty charge aura catalog");in>>std::ws;require(in.eof(),"Unexpected charge aura catalog suffix");
}
CombatChargeAuraPlayback::~CombatChargeAuraPlayback()=default;
const std::vector<size_t>& CombatChargeAuraPlayback::roots()const{return impl_->roots;}
void CombatChargeAuraPlayback::advance(double tick){
    auto& s=*impl_;require(std::isfinite(tick)&&tick>=0&&tick<=1e9&&std::floor(tick)==tick&&tick>=s.latest,"Invalid/backwards charge aura simulation clock");
    if(tick==s.latest)return;
    auto& animation=s.visuals.animation();
    for(auto& owner:s.owners){const bool desired=scene::combatChargeAuraEligible(s.callbacks.eligibility(owner.fighter));
        Impl::Instance* active=nullptr;
        for(auto& instance:owner.instances){
            if(instance.live){require(!active,"Duplicate active charge aura owner");active=&instance;}
            if(!instance.live&&!instance.retired&&!instance.history.empty()&&instance.history.back().end+owner.fade<=tick){
                // Sampling owns the exact fade deadline. Retire at the current
                // simulation commit, not a backdated event after another owner
                // may already have advanced this shared animation timeline.
                animation.stopMotion(tick,instance.root);animation.enable(tick,instance.root,false);instance.retired=true;}
        }
        if(!desired&&active){active->history.back().end=tick;active->live=false;}
        if(desired&&!active){
            const auto available=std::find_if(owner.instances.begin(),owner.instances.end(),[&](const auto& instance){return instance.history.empty()||instance.history.back().end+owner.fade<=tick;});
            require(available!=owner.instances.end(),"Charge aura resident pool exhausted by overlapping fades");
            animation.selectModel(tick,available->root,available->model);animation.enable(tick,available->root,true);
            scene::MotionRequest request;animation.requestMotion(tick,available->enter,request);
            request.replace=false;request.repeats=-1;animation.requestMotion(tick,available->loop,request);
            available->history.push_back({tick});available->live=true;available->retired=false;
        }
    }
    s.latest=tick;
}
size_t CombatChargeAuraPlayback::activeCount(double tick)const{
    require(std::isfinite(tick)&&tick>=0,"Invalid charge aura sample time");size_t count=0;
    for(const auto& owner:impl_->owners)for(const auto& instance:owner.instances){const auto* life=Impl::life(instance,tick);if(life&&tick<life->end+owner.fade)++count;}
    return count;
}
void CombatChargeAuraPlayback::apply(scene::Frame& frame,double tick)const{
    using namespace DirectX;const auto& s=*impl_;
    require(std::isfinite(tick)&&tick>=0&&frame.nodes.size()==s.visuals.world().nodes.size()&&frame.hierarchy.size()==frame.nodes.size(),"Invalid charge aura frame");
    for(const auto& owner:s.owners)for(const auto& instance:owner.instances){
        const auto* life=Impl::life(instance,tick);
        if(!life||tick>=life->end+owner.fade){for(const auto node:instance.nodes)frame.nodes[node].visible=false;continue;}
        auto anchor=frame.hierarchy.at(owner.root);const scene::Vec3 point{anchor[12],anchor[13],anchor[14]};
        const auto floor=s.callbacks.floorHeight(point);require(floor&&std::isfinite(*floor),"Charge aura ground query is unresolved");anchor[13]=*floor;
        const auto source=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(frame.hierarchy.at(instance.root).data()));
        XMVECTOR determinant;const auto inverse=XMMatrixInverse(&determinant,source);require(std::abs(XMVectorGetX(determinant))>1e-9f,"Singular charge aura source anchor");
        const auto target=XMMatrixScaling(owner.scale,owner.scale,owner.scale)*XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(anchor.data()));
        const auto delta=inverse*target;
        const float opacity=tick<=life->end?1.f:std::clamp(float(1-(tick-life->end)/owner.fade),0.f,1.f);
        for(const auto node:instance.nodes){auto& pose=frame.nodes[node];
            XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(pose.world.data()),XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(pose.world.data()))*delta);
            auto& hierarchy=frame.hierarchy[node];XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(hierarchy.data()),XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(hierarchy.data()))*delta);
            pose.color[3]*=opacity;
        }
    }
}
}
