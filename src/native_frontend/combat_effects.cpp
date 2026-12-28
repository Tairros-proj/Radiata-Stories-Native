#include "combat_effects.h"
#include "combat_visuals.h"
#include "scene_audio.h"
#include "camera.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

namespace radiata::frontend {
namespace {
using namespace DirectX;
using scene::Matrix;
using scene::Vec3;
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
XMMATRIX matrix(const Matrix& m){return XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(m.data()));}
Matrix store(FXMMATRIX m){Matrix out;XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(out.data()),m);return out;}
Vec3 vector(std::istream& in){
    Vec3 result{};for(auto& v:result)require(bool(in>>v)&&std::isfinite(v)&&std::abs(v)<100000,"Invalid battle effect transform");
    return result;
}
std::ifstream catalog(const AssetProfiles& assets,const char* file,const char* magic,unsigned& count){
    count=0;std::filesystem::path path;
    try{path=assets.resolve(file).path;}
    catch(const std::runtime_error& e){if(std::string(e.what())!=std::string("Missing asset: ")+file)throw;return {};}
    require(std::filesystem::file_size(path)<=256*1024,"Combat effect catalog exceeds budget");
    std::ifstream in(path);std::string header;
    require(bool(in>>header>>count)&&header==magic&&count>0&&count<=256,"Invalid combat effect catalog");
    return in;
}
struct Swing;
struct Life {
    uint64_t start,end;
    Matrix anchor;
    const Swing* swing=nullptr;
    std::optional<uint64_t> detached,fade;
    uint64_t generation=0;
    // Integer samples survive catch-up draws; moving a projectile must not
    // drag old smoke births to its final position.
    std::vector<std::pair<uint64_t,Matrix>> path;
    std::optional<size_t> socket;
};
struct Slot {
    size_t base;
    std::deque<Life> history;
};
struct Asset {
    scene::Scene clip;
    std::vector<Slot> slots;
    std::vector<size_t> pivots;
    std::vector<int> facing;
    struct Spin {size_t node;unsigned number;float pitch,yaw;};
    std::vector<Spin> spins;
    unsigned duration=0;
};
struct Swing {
    std::string motion;
    unsigned duration=0;
    size_t owner=0,anchor=0;
    float start=0,detach=0;
    Matrix local{};
    Asset* asset=nullptr;
    std::optional<uint64_t> launched;
};
using EffectKey=std::array<uint32_t,3>;
}
struct CombatEffects::Impl {
    std::map<std::string,Asset> assets;
    std::map<EffectKey,Asset*> hits;
    std::vector<Swing> swings;
    struct Cue {unsigned frame,id,gain,extra;};
    struct Cast {
        Asset* body=nullptr;
        Asset* burst=nullptr;
        Matrix transform{};
        unsigned follow=0,actor=0,clip=0,start=0,releaseFollow=0;
        std::vector<Cue> cues;
        Matrix anchor(Vec3 p,float yaw,float roll=0)const{
            auto m=matrix(transform);
            if(roll)m=m*XMMatrixRotationZ(roll);
            return store(m*XMMatrixRotationY(yaw)*XMMatrixTranslation(p[0],p[1],p[2]));
        }
    };
    std::map<unsigned,Cast> casts;
    struct Track {Cast* cast;Life* life;float roll=0;};
    std::map<uint64_t,Track> tracks;
    std::multimap<uint64_t,Cue> pending;
    uint64_t next=0;
    Counts counts;
    size_t nodes=0,meshes=0;
    uint64_t lastEvent=0;
    // Camera tracking is simulation-owned, not part of actor animation.
    // Retain only active hit ticks until the GPU particle owner catches up.
    std::deque<std::pair<uint64_t,Matrix>> views;
    void rememberView(const CombatVisuals& visuals,uint64_t tick){
        const auto* camera=visuals.battleCamera();
        if(!camera||(!views.empty()&&views.back().first==tick))return;
        const auto& pose=camera->pose();
        auto basis=scene::sourceCameraWorld(pose.eye,pose.target);
        basis[12]=basis[13]=basis[14]=0;
        views.emplace_back(tick,basis);
    }
    bool cinematic=false;
    Asset& bind(scene::Scene& world,const AssetProfiles& profiles,const std::string& path,
                unsigned duration,unsigned capacity,const std::string& billboard={}){
        require(duration>0&&duration<=600,"Invalid combat effect duration");
        auto [it,added]=assets.try_emplace(path);auto& a=it->second;
        if(!added){require(a.duration==duration,"Inconsistent combat effect duration");return a;}
        const auto resolved=profiles.resolve(path).path;
        require(std::filesystem::file_size(resolved)<=8*1024*1024,"Oversized battle effect");
        a.clip=scene::Scene(resolved);a.duration=duration;
        // Cast-only export lanes: cone XYZ, extent XYZ, vertical speed,
        // radial speed, and scale. Apply to future births, not live slots.
        for(auto& channel:a.clip.channels)if(channel.property==scene::Property::Control){
            const auto owner=std::find_if(a.clip.emitters.begin(),a.clip.emitters.end(),
                [&](const auto& e){return int(e.node)==channel.node;});
            if(owner==a.clip.emitters.end())continue;
            require(channel.axis<=14&&channel.dimensions==1&&channel.cubic,"Invalid cast birth controller");
            if(channel.axis>=9){
                require(owner->velocity.mode==1,"Invalid vector velocity controller");
                channel.property=channel.axis<12?scene::Property::BirthVelocity:scene::Property::BirthSpread;
                channel.axis=(channel.axis-9)%3;
            }else if(channel.axis<3){
                require(owner->velocity.mode==2&&owner->shape==0,"Invalid cone controller");
                channel.property=scene::Property::BirthCone;
            }else if(channel.axis<6){
                require(owner->shape==7||owner->shape==8,"Invalid cast extent controller");
                channel.property=scene::Property::BirthExtent;channel.axis-=3;
            }else if(channel.axis==8){
                require(owner->trailPoints==0,"Invalid billboard scale controller");
                channel.property=scene::Property::BirthScale;channel.axis=0;
            }else{
                require(owner->velocity.mode==7,"Invalid cast speed controller");
                const bool vertical=channel.axis==6;
                channel.property=vertical?scene::Property::BirthVerticalSpeed:scene::Property::BirthRadialSpeed;
                channel.axis=vertical?1:0;
            }
        }
        const auto& clip=a.clip;
        require(!clip.motionOnly&&clip.ticksPerSecond==world.ticksPerSecond&&!clip.nodes.empty()&&
                (!clip.meshes.empty()||!clip.emitters.empty())&&nodes+clip.nodes.size()*capacity<=2560&&meshes+clip.meshes.size()<=512,
                "Invalid combat effect model");
        // Only one copy of each mesh/texture is uploaded. Simultaneous
        // instances have separate transforms, emission clocks and pools.
        const auto firstMesh=world.meshes.size();
        for(const auto& mesh:clip.meshes){
            require(mesh.bones.empty()&&mesh.morphs.empty(),"Battle effects must be rigid");
            world.meshes.push_back(mesh);
        }
        meshes+=clip.meshes.size();
        if(billboard=="*"){
            for(size_t i=0;i<clip.nodes.size();++i)
                if(clip.nodes[i].name.starts_with("BillDummy"))a.pivots.push_back(i);
            require(!a.pivots.empty(),"Missing billboard roots");
        }else if(!billboard.empty())a.pivots.push_back(clip.find(billboard));
        for(size_t i=0;i<clip.nodes.size();++i){
            const auto& name=clip.nodes[i].name;
            if(name.starts_with("RandomRotate0")&&name.size()>=14&&name[13]>='1'&&name[13]<='4'){
                // 39e370..39e478 replaces Z only. Recover the authored
                // pitch/yaw from the forward axis, which roll leaves intact.
                const auto& rotation=clip.nodes[i].rotation;
                const auto q=XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(rotation.data()));
                const auto forward=XMMatrixRotationQuaternion(XMQuaternionConjugate(q)).r[2];
                a.spins.push_back({i,unsigned(name[13]-'0'),std::asin(std::clamp(-XMVectorGetY(forward),-1.f,1.f)),
                                   std::atan2(XMVectorGetX(forward),XMVectorGetZ(forward))});
            }
            int facing=-1;
            if(!a.pivots.empty())for(int32_t p=int32_t(i);p>=0;p=clip.nodes.at(p).parent){
                const auto pivot=std::find(a.pivots.begin(),a.pivots.end(),size_t(p));
                if(pivot!=a.pivots.end()){facing=int(pivot-a.pivots.begin());break;}
            }
            a.facing.push_back(facing);
        }
        for(unsigned n=0;n<capacity;++n){
            const auto base=world.nodes.size();a.slots.push_back({base,{}});
            for(const auto& source:clip.nodes){
                scene::Node node;node.visible=false;node.lateTranslucent=true;node.effectSurface=true;
                node.name="CombatFX/"+path+"/"+std::to_string(n)+"/"+source.name;
                if(source.mesh>=0)node.mesh=int32_t(firstMesh)+source.mesh;
                world.nodes.push_back(std::move(node));++nodes;
            }
            const auto firstEmitter=uint32_t(world.emitters.size());
            for(auto e:clip.emitters){
                e.rebase(uint32_t(base),firstEmitter);e.rate=0;
                world.emitters.push_back(std::move(e));
            }
            for(auto channel:clip.channels)if(channel.property==scene::Property::ParticleColor){
                channel.node+=int32_t(base);world.channels.push_back(std::move(channel));
            }
        }
        return a;
    }
    Life* start(Asset& asset,uint64_t tick,const Matrix& anchor){
        auto slot=std::find_if(asset.slots.begin(),asset.slots.end(),[&](const Slot& s){
            return s.history.empty()||s.history.back().end<=tick;
        });
        // A flood of overlapping visual events must never change combat RNG
        // or steal a different hit's live particle emitter.
        if(slot==asset.slots.end()){
            ++counts.overflows;
            if(counts.overflows<=8)for(const auto& [path,bound]:assets)if(&bound==&asset){
                std::clog<<"combat_fx_capacity asset="<<path<<" tick="<<tick<<" slots="<<asset.slots.size()<<'\n';
                break;
            }
            return nullptr;
        }
        slot->history.push_back({tick,tick+asset.duration,anchor});return &slot->history.back();
    }
};
CombatEffects::CombatEffects(const AssetProfiles& assets,scene::Scene& world,bool includeSwings)
    :CombatEffects(assets,world,includeSwings,3){}
CombatEffects::CombatEffects(const AssetProfiles& assets,scene::Scene& world,bool includeSwings,unsigned impacts)
    :impl_(std::make_unique<Impl>()){
    auto& s=*impl_;unsigned count=0;std::string path,mount,extra;
    std::ifstream in;
    if(includeSwings)in=catalog(assets,"Config/combat-swings.txt","RADIATA_COMBAT_SWINGS_V1",count);
    while(count--){
        Swing swing;unsigned duration=0;
        require(bool(in>>std::quoted(swing.motion)>>std::quoted(path)>>std::quoted(mount)>>swing.start>>swing.detach>>duration)
            &&swing.start>=0&&swing.detach>swing.start&&swing.detach<=36000,"Invalid swing effect schedule");
        const auto scale=vector(in),p=vector(in),r=vector(in);
        swing.local=store(XMMatrixScaling(scale[0],scale[1],scale[2])*XMMatrixRotationRollPitchYaw(r[0],r[1],r[2])*
                          XMMatrixTranslation(p[0],p[1],p[2]));
        swing.anchor=swing.owner=world.find(mount);swing.asset=&s.bind(world,assets,path,duration,3);
        s.swings.push_back(std::move(swing));
    }
    require(!(in>>extra),"Trailing combat swing data");
    in=catalog(assets,"Config/combat-impacts.txt","RADIATA_COMBAT_IMPACTS_V1",count);
    while(count--){
        EffectKey id{};unsigned duration=0;std::string billboard;
        require(bool(in>>id[0]>>id[1]>>id[2]>>std::quoted(path)>>duration>>std::quoted(billboard)),"Invalid combat hit binding");
        // A party can land attacks on the same tick as a multi-target
        // effect. Share the mesh, never the emitters or spawn history.
        // Any simultaneous party contact can be critical, including several
        // targets of one area attack. The single duel still requests three.
        auto& asset=s.bind(world,assets,path,duration,impacts,billboard);
        require(s.hits.emplace(id,&asset).second,"Duplicate combat hit binding");
    }
    require(!(in>>extra),"Trailing combat impact data");
}
CombatEffects::CombatEffects(const AssetProfiles& assets,scene::Scene& world,const char* file,const char* casts)
    :CombatEffects(assets,world,false,12){
    bindAttacks(assets,world,file);
    if(!casts)return;
    auto& s=*impl_;unsigned count=0;
    auto in=catalog(assets,casts,"RADIATA_CAST_EFFECTS_V1",count);
    require(count!=0,"Missing cast catalog");
    std::map<unsigned,unsigned> pools;
    if((in>>std::ws).peek()=='R'){
        std::string version;
        unsigned n;
        require(bool(in>>version>>n)&&version=="RADIATA_CAST_POOLS_V1"&&n<=count,"Invalid volley pools");
        while(n--){
            unsigned key,slots;
            require(bool(in>>key>>slots)&&slots&&slots<=64&&pools.emplace(key,slots).second,"Invalid volley size");
        }
    }
    for(unsigned i=0;i<count;++i){
        unsigned key,duration,release,n;
        std::string first,last;
        require(bool(in>>key>>std::quoted(first)>>duration>>std::quoted(last)>>release)&&
                (key&65535)>=4000&&(key&65535)<5000&&!s.casts.contains(key)&&last.empty()==!release,"Invalid cast resource");
        auto& c=s.casts[key];
        const auto p=vector(in),scale=vector(in),r=vector(in);
        c.transform=store(XMMatrixScaling(scale[0],scale[1],scale[2])*XMMatrixRotationRollPitchYaw(r[0],r[1],r[2])*
                          XMMatrixTranslation(p[0],p[1],p[2]));
        std::string billboard;
        require(bool(in>>c.follow>>c.actor>>c.clip>>c.start>>std::quoted(billboard)>>n)&&
                (c.follow<=duration||(c.actor&&c.clip&&c.follow<=3600))&&n<=32,
                "Invalid cast controls");
        require(!(key>>16)||c.actor==(key>>16),"Mismatched cast owner");
        const unsigned capacity=std::max(c.actor?8u:4u,pools.contains(key)?pools.at(key):0u);
        c.body=&s.bind(world,assets,first,duration,capacity,billboard);
        // An interrupted attachment can release before a prior release fades.
        if(release)c.burst=&s.bind(world,assets,last,release,release>duration?capacity*2:capacity,billboard);
        c.cues.resize(n);
        for(auto& cue:c.cues)
            require(bool(in>>cue.frame>>cue.id>>cue.gain>>cue.extra)&&cue.frame<duration&&cue.gain<=255,
                    "Invalid cast sound");
    }
    std::string extra;
    if(in>>extra){
        unsigned count=0;
        require(extra=="RADIATA_RELEASE_FOLLOW_V1"&&bool(in>>count)&&count&&count<=s.casts.size(),
                "Invalid cast release controls");
        while(count--){
            unsigned key,follow;
            require(bool(in>>key>>follow)&&s.casts.contains(key),"Missing cast release");
            auto& c=s.casts.at(key);
            require(c.burst&&c.clip&&c.actor&&c.follow&&follow&&follow<c.burst->duration&&
                    !c.releaseFollow,"Invalid cast release clock");
            c.releaseFollow=follow;
        }
        require(!(in>>extra),"Trailing cast effects");
    }
}
void CombatEffects::onset(unsigned actor,uint64_t tick,size_t socket){
    auto& s=*impl_;
    const auto it=s.casts.find(actor);
    if(it==s.casts.end())return;
    const auto& c=it->second;
    for(auto cue:c.cues)s.pending.emplace(tick+cue.frame,cue);
    if(auto* life=s.start(*c.body,tick,c.transform)){
        life->socket=socket;
        ++s.counts.casts;
    }
}
uint64_t CombatEffects::cast(unsigned actor,uint64_t tick,Vec3 position,float yaw,bool tracked,unsigned owner,float roll){
    auto& s=*impl_;auto it=s.casts.find(actor|(owner<<16));
    if(owner&&it==s.casts.end())it=s.casts.find(actor);
    if(it==s.casts.end())return 0; // non-rendered contact tracker
    auto& c=it->second;
    for(auto cue:c.cues)s.pending.emplace(tick+cue.frame,cue);
    auto life=s.start(*c.body,tick,c.anchor(position,yaw,roll));
    if(!life)return 0;
    ++s.counts.casts;
    if(!tracked)return 0;
    life->end=UINT64_MAX;
    s.tracks.emplace(++s.next,Impl::Track{&c,life,roll});
    return s.next;
}
uint64_t CombatEffects::track(uint64_t id,uint64_t tick,Vec3 position,float yaw,bool end,bool burst,
                             float releaseSpeed,float releaseLimit,bool followBurst){
    if(!id)return 0;
    auto& s=*impl_;auto it=s.tracks.find(id);
    if(it==s.tracks.end())return 0;
    auto [c,life,roll]=it->second;
    const auto anchor=c->anchor(position,yaw,roll);
    if(!end){
        life->path.emplace_back(tick,anchor);
        return id;
    }
    life->end=tick;
    s.tracks.erase(it);
    if(burst&&c->burst)if(auto* tail=s.start(*c->burst,tick,anchor)){
        ++s.counts.bursts;
        if(followBurst){
            tail->end=UINT64_MAX;
            s.tracks.emplace(++s.next,Impl::Track{c,tail});
            return s.next;
        }
        // The second controller in a travelling release animates only
        // the visual. It must never extend the projectile hit interval.
        for(unsigned t=1;releaseLimit>0&&t<c->burst->duration;++t){
            const float d=std::min(releaseSpeed*t,releaseLimit);
            const Vec3 at={position[0]+d*std::sin(yaw),position[1],position[2]+d*std::cos(yaw)};
            tail->path.emplace_back(tick+t,c->anchor(at,yaw));
            if(d>=releaseLimit)break;
        }
    }
    return 0;
}
void CombatEffects::layer(unsigned actor,unsigned clip,unsigned age,uint64_t tick,Vec3 position,float yaw){
    for(auto& [id,c]:impl_->casts){
        if(!actor||c.actor!=actor||c.clip!=clip||age<c.start)continue;
        const auto elapsed=age-c.start;
        if(!elapsed){cast(id,tick,position,yaw,false);continue;}
        if(elapsed>c.follow+c.releaseFollow)continue;
        const auto duration=c.body->duration;
        const auto anchor=c.anchor(position,yaw);
        if(elapsed>c.follow){
            for(auto& slot:c.burst->slots)if(!slot.history.empty()){
                auto& life=slot.history.back();
                if(life.start==tick-(elapsed-c.follow))life.path.emplace_back(tick,anchor);
            }
            continue;
        }
        // Repeat the local visual clock, never its initiating audio.
        if(elapsed==c.follow&&c.burst){
            if(impl_->start(*c.burst,tick,anchor))++impl_->counts.bursts;
        }else if(elapsed< c.follow&&elapsed%duration==0)impl_->start(*c.body,tick,anchor);
        for(auto& slot:c.body->slots){
            if(slot.history.empty())continue;
            auto& life=slot.history.back();
            if(life.start!=tick-(elapsed%duration))continue;
            life.path.emplace_back(tick,anchor);
            if(c.follow>duration||c.releaseFollow)life.end=std::min(life.end,tick+c.follow-elapsed);
        }
    }
}
void CombatEffects::sound(SceneAudio& out,uint64_t tick){
    auto& s=*impl_;
    while(!s.pending.empty()&&s.pending.begin()->first<=tick){
        auto cue=s.pending.begin()->second;
        s.pending.erase(s.pending.begin());
        out.effect(0,cue.id,uint8_t(cue.gain),64,0x10000000);
        ++s.counts.cues;
    }
}
void CombatEffects::bindAttacks(const AssetProfiles& assets,scene::Scene& world,const char* file){
    auto& s=*impl_;
    require(s.swings.empty(),"Duplicate attack effect binding");
    unsigned count=0;
    auto in=catalog(assets,file,"RADIATA_ATTACK_EFFECTS_V1",count);
    struct Layer {Swing swing;std::string path,billboard;unsigned duration;};
    std::vector<Layer> layers;
    layers.reserve(count);
    for(unsigned i=0;i<count;++i){
        Swing swing;std::string path,mount,bone,billboard;unsigned duration=0;
        require(bool(in>>std::quoted(swing.motion)>>std::quoted(path)>>std::quoted(mount)
                     >>std::quoted(bone)>>std::quoted(billboard)>>swing.start>>swing.detach>>duration)&&
                swing.start>=0&&swing.detach>=swing.start&&swing.detach<=36000,"Invalid attack effect");
        const auto scale=vector(in),p=vector(in),r=vector(in);
        swing.local=store(XMMatrixScaling(scale[0],scale[1],scale[2])*XMMatrixRotationRollPitchYaw(r[0],r[1],r[2])*
                          XMMatrixTranslation(p[0],p[1],p[2]));
        swing.anchor=swing.owner=world.find(mount);
        if(!bone.empty()){
            const auto prefix=mount+"/Model/";
            for(size_t j=0;j<world.nodes.size();++j){
                const auto& name=world.nodes[j].name;
                if(name.starts_with(prefix)&&name.find("/"+bone+"@")!=std::string::npos){
                    require(swing.anchor==swing.owner,"Ambiguous attack attachment");swing.anchor=j;
                }
            }
            require(swing.anchor!=swing.owner,"Missing attack attachment");
        }
        layers.push_back({std::move(swing),std::move(path),std::move(billboard),duration});
    }
    std::string extra;require(!(in>>extra),"Trailing attack effects");
    // Reserve before binding the first copy of each mesh. A single
    // motion can spawn overlapping waves (axe spin, spear thrusts).
    // Different equipped pages cannot be played simultaneously.
    std::map<std::string,unsigned> capacities;
    for(const auto& l:layers){
        const auto at=l.swing.start;
        unsigned active=0;
        for(const auto& other:layers)
            if(l.path==other.path&&l.swing.motion==other.swing.motion&&
               other.swing.start<=at&&at<other.swing.start+other.duration)++active;
        auto& capacity=capacities[l.path];
        capacity=std::max({3u,capacity,active});
    }
    for(auto& l:layers){
        l.swing.duration=l.duration;
        // A shared effect may be stopped by different owners at different
        // times. Its asset stays shared; the lifetime belongs to this cue.
        auto found=s.assets.find(l.path);
        l.swing.asset=found!=s.assets.end()?&found->second:
            &s.bind(world,assets,l.path,l.duration,capacities.at(l.path),l.billboard);
        s.swings.push_back(std::move(l.swing));
    }
}
void CombatEffects::impactAt(uint64_t tick,uint64_t sequence,scene::Vec3 p,float yaw,bool critical){
    auto& s=*impl_;
    const auto found=s.hits.find(critical?EffectKey{5,0,0}:EffectKey{0,4001,1});
    if(found==s.hits.end()||sequence<=s.lastEvent)return;
    s.lastEvent=sequence;
    const auto matrix=XMMatrixRotationY(yaw)*XMMatrixTranslation(p[0],p[1],p[2]);
    if(auto* life=s.start(*found->second,tick,store(matrix))){
        life->generation=sequence;++s.counts.hits;
    }
}
CombatEffects::~CombatEffects()=default;
size_t CombatEffects::nodeCount()const{return impl_->nodes;}
size_t CombatEffects::meshCount()const{return impl_->meshes;}
CombatEffects::Counts CombatEffects::counts()const{return impl_->counts;}
void CombatEffects::advance(const CombatVisuals& visuals,uint64_t tick,bool cinematic){
    auto& s=*impl_;
    if(cinematic&&!s.cinematic){
        for(auto& [key,a]:s.assets)for(auto& slot:a.slots)if(!slot.history.empty())
            slot.history.back().end=std::min(slot.history.back().end,tick);
    }
    s.cinematic=cinematic;if(cinematic)return;
    for(const auto& [key,asset]:s.hits)
        if(std::any_of(asset->slots.begin(),asset->slots.end(),[&](const Slot& slot){
            return !slot.history.empty()&&slot.history.back().end>tick;
        })){s.rememberView(visuals,tick);break;}
    advanceAttacks(visuals.animation(),tick);
}
void CombatEffects::advanceAttacks(const scene::AnimationController& animation,uint64_t tick){
    auto& s=*impl_;const double at=double(tick);
    std::optional<scene::Frame> frame;
    for(auto& swing:s.swings){
        const auto generation=animation.motionGeneration(swing.owner);
        const bool playing=animation.activeMotion(swing.owner,at)==swing.motion;
        const auto clock=playing?animation.animationTime(swing.owner,at):0.f;
        if(playing&&clock>=swing.start&&swing.launched!=generation){
            swing.launched=generation;
            if(auto life=s.start(*swing.asset,tick,swing.local)){
                life->end=tick+swing.duration;
                life->generation=generation;life->swing=&swing;++s.counts.swings;
            }
        }
        for(auto& slot:swing.asset->slots){
            if(slot.history.empty())continue;
            auto& life=slot.history.back();
            if(life.end<=tick||life.detached||life.swing!=&swing)continue;
            if(playing&&generation==life.generation&&clock<swing.detach)continue;
            // op2a release retains the final placement, not the actor's
            // future transform. Interrupted swings get a short cleanup fade.
            if(!frame)frame=animation.evaluate(at);
            life.detached=tick;
            life.anchor=store(matrix(swing.local)*matrix(frame->hierarchy.at(swing.anchor)));
            if(!playing||generation!=life.generation){life.fade=tick;life.end=std::min(life.end,tick+12);}
        }
    }
}
void CombatEffects::impact(const CombatVisuals& visuals,const scene::CombatBattleState& battle,
                           const scene::CombatBattleEvent& event){
    auto& s=*impl_;
    if(event.kind!=scene::CombatBattleEventKind::HitEffect||event.sequence<=s.lastEvent||s.cinematic)return;
    s.lastEvent=event.sequence;
    const auto& key=event.effect;const auto it=s.hits.find({key.preset,key.resource,key.slot});
    if(it==s.hits.end())return;
    const auto attacker=battle.actor(event.attacker).actor,target=battle.actor(event.target).actor;
    // 39fcdc -> 38bc70 -> 39ec10: the struck surface nearest the attacker,
    // not the midpoint of the actors and not the later recoil position.
    const auto frame=visuals.sample(event.battleTime);
    const auto& root=frame.nodes.at(visuals.actor(attacker)).world;
    const auto& other=frame.nodes.at(visuals.actor(target)).world;
    require(bool(visuals.supportGeometry()),"No combat impact surface");
    // The 601 path uses the first active strike primitive when available.
    const auto origin=visuals.supportGeometry()->firstCenter(frame,attacker,event.strikeOwner)
        .value_or(Vec3{root[12],root[13],root[14]});
    const auto pos=visuals.supportGeometry()->query(frame,target,32,origin).point;
    const auto yaw=std::atan2(other[12]-root[12],other[14]-root[14])+XM_PI;
    const auto transform=XMMatrixRotationY(yaw)*XMMatrixTranslation(pos[0],pos[1],pos[2]);
    if(auto life=s.start(*it->second,uint64_t(event.battleTime),store(transform))){
        s.rememberView(visuals,life->start);
        life->generation=event.sequence;++s.counts.hits;
    }
}
void CombatEffects::apply(scene::Frame& frame,const CombatVisuals& visuals)const{
    apply(frame,visuals.world(),visuals.camera());
}
void CombatEffects::apply(scene::Frame& frame,const scene::Scene& world,size_t camera)const{
    const auto tick=uint64_t(frame.ticks);
    std::optional<Matrix> facing;
    for(const auto& [path,a]:impl_->assets)for(const auto& slot:a.slots){
        if(slot.history.empty())continue;
        const auto after=std::upper_bound(slot.history.begin(),slot.history.end(),tick,
            [](uint64_t time,const Life& life){return time<life.start;});
        if(after==slot.history.begin())continue;
        const auto& life=*std::prev(after);if(tick>=life.end)continue;
        auto anchor=matrix(life.anchor);
        if(life.socket){
            const auto& joint=frame.hierarchy.at(*life.socket);
            anchor*=XMMatrixTranslation(joint[12],joint[13],joint[14]);
        }
        if(!life.path.empty()){
            auto next=std::upper_bound(life.path.begin(),life.path.end(),tick,
                [](uint64_t time,const auto& sample){return time<sample.first;});
            if(next!=life.path.begin())anchor=matrix(std::prev(next)->second);
        }
        if(life.swing&&(!life.detached||tick<*life.detached))
            anchor=matrix(life.swing->local)*matrix(frame.hierarchy.at(life.swing->anchor));
        // Contact time is key zero. Fast emitters already release sparks
        // here, before the long strips open. Skipping that key discarded
        // one burst of births and held the rays throughout hit stop.
        const float elapsed=frame.ticks-float(life.start);
        const float opacity=life.fade&&tick>=*life.fade?std::max(0.f,1.f-float(tick-*life.fade)/12):1;
        // RandomRotate01..04 each receive an independent local roll on
        // spawn. Stateless visual noise keeps redraws and catch-up identical
        // without consuming any of the battle's decision or damage RNG.
        std::vector<scene::NodeAnimation> overrides;
        if(!a.spins.empty()){
            overrides.resize(a.clip.nodes.size());
            for(auto& n:overrides)n.ticks=elapsed;
            for(const auto [i,number,pitch,yaw]:a.spins){
                uint32_t x=uint32_t(life.generation)+number*0x9e3779b9u;
                x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;
                overrides[i].rotation=Vec3{pitch,yaw,XM_2PI*(float(x>>8)/16777216.f)};
            }
        }
        const auto local=a.clip.evaluate(elapsed,overrides);
        for(auto control:local.birthControls)if(control.property!=scene::Property::ParticleColor){
            control.node+=uint32_t(slot.base);
            frame.birthControls.push_back(control);
        }
        std::vector<Matrix> billboards;
        if(!a.pivots.empty()){
            // Only the billboard subtree follows the camera; shell emitters
            // outside it keep the world-space incoming direction.
            if(!facing){
                const auto& views=impl_->views;
                const auto found=std::lower_bound(views.begin(),views.end(),tick,
                    [](const auto& view,uint64_t time){return view.first<time;});
                if(found!=views.end()&&found->first==tick)facing=found->second;
            }
            if(!facing){
                const auto lens=scene::cameraMatrices(world,frame,camera,640,448);
                auto inverse=XMMatrixInverse(nullptr,matrix(lens.view));
                inverse.r[1]=-inverse.r[1];inverse.r[2]=-inverse.r[2];inverse.r[3]=XMVectorSet(0,0,0,1);
                facing=store(inverse);
            }
            for(auto root:a.pivots){
                const auto pivot=matrix(local.hierarchy.at(root));
                const auto position=XMVector3TransformCoord(pivot.r[3],anchor);
                billboards.push_back(store(XMMatrixTranslationFromVector(-pivot.r[3])*matrix(*facing)*XMMatrixTranslationFromVector(position)));
            }
        }
        for(size_t i=0;i<local.nodes.size();++i){
            const auto node=slot.base+i;const auto placement=a.facing[i]>=0?matrix(billboards.at(a.facing[i])):anchor;
            auto& pose=frame.nodes.at(node);pose=local.nodes[i];pose.color[3]*=opacity;
            pose.world=store(matrix(pose.world)*placement);
            frame.hierarchy.at(node)=store(matrix(local.hierarchy[i])*placement);
            if(!frame.animationTicks.empty())frame.animationTicks[node]=elapsed;
            if(!local.emissionRates.empty()){
                // Some FAS tracks (4018, flight and burst) encode "off" as
                // -1/65536. Hermite sampling also produces values between
                // this quantum and zero. Preserve validation outside it.
                const auto rate=local.emissionRates[i];
                frame.emissionRates.at(node)=rate<0&&rate>=-1.f/65536.f?0.f:rate;
            }
        }
    }
}
void CombatEffects::finish(){
    // A result screen can latch mid-swing. No future simulation tick will
    // age out that instance, and no draw may replay a partial attack.
    impl_->views.clear();
    impl_->tracks.clear();impl_->pending.clear();
    for(auto& [key,a]:impl_->assets)for(auto& slot:a.slots){
        impl_->counts.retired+=slot.history.size();
        slot.history.clear();
    }
}
void CombatEffects::presented(float tick){
    auto& views=impl_->views;
    while(!views.empty()&&views.front().first<uint64_t(tick))views.pop_front();
    for(auto& [key,a]:impl_->assets)for(auto& slot:a.slots)
        while(!slot.history.empty()&&slot.history.front().end<=uint64_t(tick)){
            slot.history.pop_front();++impl_->counts.retired;
        }
}
}
