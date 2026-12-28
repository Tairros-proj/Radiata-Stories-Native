#include "field_doors.h"
#include "asset_profiles.h"
#include "field_save.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

namespace radiata::frontend {
namespace {
void check(bool value,const char* why){if(!value)throw std::runtime_error(why);}
}
void FieldDoors::load(const std::filesystem::path& path,const scene::AnimationController& animation){
    std::ifstream in(path);
    std::string magic,name;
    uint32_t count;
    check(bool(in>>magic>>count>>std::quoted(name))&&
          (magic=="RADIATA_FIELD_DOORS_V2"||magic=="RADIATA_FIELD_DOORS_V3"||magic=="RADIATA_FIELD_DOORS_V4")&&
          count<=4096&&doors_.empty(),"Invalid field door catalog");
    actor_=animation.scene().find(name);
    for(uint32_t i=0;i<count;++i){
        uint32_t map,trigger;
        Door d;
        auto& p=d.stand.position;
        check(bool(in>>map>>trigger>>std::quoted(name)>>std::quoted(d.motion)
              >>p[0]>>p[1]>>p[2]>>d.stand.yaw>>d.settle>>d.blend>>d.contact
              >>d.first>>d.last>>d.fade>>d.sound.bank>>d.sound.cue>>d.facingYaw>>d.halfAngle)
              &&trigger&&trigger<=100&&std::abs(d.facingYaw)<=3.141593f&&d.halfAngle>0&&d.halfAngle<=3.141593f
              &&d.first>=0&&d.last>d.first&&d.last<=65535
              &&d.fade&&d.fade<=600&&d.settle<=600&&d.blend<=600&&d.contact
              &&d.contact<animation.motionDuration(d.motion).value_or(0),"Invalid field door animation");
        d.node=animation.scene().find(name);
        check(doors_.emplace(std::make_pair(map,trigger),std::move(d)).second,"Duplicate field door");
    }
    if(magic!="RADIATA_FIELD_DOORS_V2"){
        check(bool(in>>count)&&count<=1024,"Invalid automatic gate count");
        std::set<std::pair<uint32_t,uint32_t>> groups,contacts;
        std::set<size_t> movers;
        for(uint32_t i=0;i<count;++i){
            Gate g;
            uint32_t map,group,n;
            std::array<uint32_t,3> markers;
            check(bool(in>>map>>g.contact>>std::quoted(name)>>group>>g.lock
                        >>markers[0]>>markers[1]>>markers[2]
                        >>g.sound.bank>>g.sound.cue>>g.sound.volume>>n)
                  &&map&&map<=65535&&name.starts_with("Map/"+std::to_string(map)+"/")
                  &&g.contact&&g.contact<256&&g.lock<8192&&group<=255&&n&&n<=4096
                  &&g.sound.bank==map&&g.sound.cue&&g.sound.volume&&g.sound.volume<=127
                  &&groups.emplace(map,group).second&&contacts.emplace(map,g.contact).second
                  &&!manual(map,g.contact),"Invalid automatic gate binding");
            g.node=animation.scene().find(name);
            const auto control=animation.scene().control(g.node);
            check(control&&movers.insert(g.node).second,"Missing or duplicate gate mover");
            for(size_t k=0;k<markers.size();++k){
                g.frame[k]=scene::markerTime(*control,float(markers[k])).value_or(-1);
                check(g.frame[k]>=0&&(!k||g.frame[k]>g.frame[k-1]),"Invalid automatic gate markers");
            }
            g.faces.resize(n);
            for(auto& face:g.faces)for(auto& p:face)for(auto& v:p)
                check(bool(in>>v)&&std::isfinite(v)&&std::abs(v)<1e7,"Invalid automatic gate overlap");
            gates_[map].push_back(std::move(g));
        }
        if(magic=="RADIATA_FIELD_DOORS_V4"){
            check(bool(in>>count)&&count<=1024,"Invalid entry gate count");
            for(uint32_t i=0;i<count;++i){
                EntryGate g;
                uint32_t map;
                std::array<uint32_t,3> markers;
                std::string source;
                check(bool(in>>map>>std::quoted(name)>>markers[0]>>markers[1]>>markers[2]
                              >>g.opens>>g.shuts>>g.sound.bank>>g.sound.cue>>g.sound.volume>>std::quoted(source))
                      &&map&&map<=65535&&name.starts_with("Map/"+std::to_string(map)+"/")
                      &&g.opens<g.shuts&&g.shuts<=86400,"Invalid entry gate");
                if(g.sound.cue){
                    check(g.sound.bank==map&&g.sound.volume&&g.sound.volume<=127&&
                          source.starts_with("Map/"+std::to_string(map)+"/"),"Invalid gate source");
                    g.source=animation.scene().find(source);
                }else check(!g.opens&&g.shuts==86400&&!g.sound.bank&&!g.sound.volume&&source.empty(),
                            "Missing gate clock source");
                g.node=animation.scene().find(name);
                const auto control=animation.scene().control(g.node);
                check(control&&movers.insert(g.node).second,"Missing or duplicate entry gate mover");
                for(size_t k=0;k<markers.size();++k){
                    g.frame[k]=scene::markerTime(*control,float(markers[k])).value_or(-1);
                    check(g.frame[k]>=0&&(!k||g.frame[k]>g.frame[k-1]),"Invalid entry gate markers");
                }
                check(entry_.emplace(map,g).second,"Duplicate entry clock");
            }
        }
    }
    check(!(in>>magic),"Trailing field door data");
}
bool FieldBarrier::blocks(scene::Vec3 from,scene::Vec3 to)const{
    if(!closed)return false;
    // Clip the entire stride against the overlay. Only test the supported
    // floor, not another level directly above or below a blocked tunnel.
    auto side=[](const auto& a,const auto& b,const auto& p){
        return (b[0]-a[0])*(p[2]-a[2])-(b[2]-a[2])*(p[0]-a[0]);
    };
    bool crosses=false;
    for(const auto& t:faces){
        const float winding=side(t[0],t[1],t[2]);
        if(std::abs(winding)<1e-5f)continue;
        float first=0,last=1;
        for(unsigned i=0;i<3;++i){
            const auto& a=t[i];
            const auto& b=t[(i+1)%3];
            const float before=side(a,b,from)/winding,after=side(a,b,to)/winding;
            if(before<0&&after<0){last=-1;break;}
            if(before<0)first=std::max(first,before/(before-after));
            else if(after<0)last=std::min(last,before/(before-after));
        }
        if(last<first||last<=0)continue;
        const scene::Vec3 point{from[0]+(to[0]-from[0])*first,from[1]+(to[1]-from[1])*first,
                                from[2]+(to[2]-from[2])*first};
        float height=0;
        for(unsigned i=0;i<3;++i)height+=t[i][1]*side(t[(i+1)%3],t[(i+2)%3],point)/winding;
        if(std::abs(point[1]-height)>=80)continue;
        // A reciprocal spawn can be inside the overlay. Don't trap it
        // there; after leaving it cannot cross back into the barrier.
        if(first==0)return false;
        crosses=true;
    }
    return crosses;
}
bool FieldDoors::blocked(uint32_t map,scene::Vec3 from,scene::Vec3 to)const{
    const auto it=gates_.find(map);
    if(it!=gates_.end())for(const auto& gate:it->second)if(gate.blocks(from,to))return true;
    return false;
}
void FieldDoors::automatic(scene::AnimationController& animation,uint64_t tick,const scene::FieldMesh& mesh,
                           scene::Vec3 position,const FieldProgress& progress,bool entering){
    if(entering){sound_={};moving_.reset();}
    if(auto it=entry_.find(mesh.map());it!=entry_.end()){
        auto& gate=it->second;
        const auto& c=progress.clock;
        const auto now=uint32_t((c[1]*60+c[2])*60+c[3]);
        const bool open=gate.opens<=now&&now<gate.shuts;
        if(moving_&&animation.complete(gate.node,tick))moving_.reset();
        if(entering||(!moving_&&open!=gate.open)){
            // Policy 0x1e resolves the markers on the parent and applies
            // that range to both leaves. Enter silently at the endpoint;
            // only a live clock crossing plays a stroke and its loop.
            scene::ClipRequest clip;
            clip.descendants=clip.sharedRange=true;
            clip.last=gate.frame[open?1:2];
            clip.first=entering?clip.last:gate.frame[open?0:1];
            animation.play(tick,gate.node,clip);
            gate.open=open;
            if(!entering&&gate.sound.cue)moving_=MovingSound{gate.sound,gate.source};
        }
    }
    const auto found=gates_.find(mesh.map());
    if(found==gates_.end())return;
    for(auto& gate:found->second){
        const auto bit=progress.counters.find(FieldProgress::storyKey(gate.lock));
        const bool locked=gate.lock&&bit!=progress.counters.end()&&bit->second;
        const bool occupied=!locked&&mesh.occupies(position,gate.contact);
        auto play=[&](unsigned first,unsigned last){
            scene::ClipRequest clip;
            clip.first=gate.frame[first];clip.last=gate.frame[last];
            animation.play(tick,gate.node,clip);
        };
        if(entering){
            // A spawn already on the plate holds marker 2 silently. Never
            // carry an unfinished clip across a transfer or Continue.
            gate.state=occupied?Gate::Open:Gate::Shut;
            gate.closed=!occupied;
            play(occupied?1:0,occupied?1:0);
            continue;
        }
        if(gate.state==Gate::Opening||gate.state==Gate::Closing){
            // EVD waits on the mover, then releases collision and polls the
            // volume. No reversal in the middle of either authored stroke.
            if(!animation.complete(gate.node,tick))continue;
            gate.state=gate.state==Gate::Opening?Gate::Open:Gate::Shut;
            gate.closed=gate.state==Gate::Shut;
        }
        if(occupied==(gate.state==Gate::Open))continue;
        gate.closed=true;
        gate.state=occupied?Gate::Opening:Gate::Closing;
        play(occupied?0:1,occupied?1:2);
        sound_=gate.sound;
    }
}
void FieldDoors::loadKnocks(const AssetProfiles& assets,const scene::AnimationController& animation,bool exterior){
    std::ifstream in;
    try{in.open(assets.resolve(exterior?"Config/escort-knocks.txt":"Config/field-knocks.txt").path);}
    catch(const std::runtime_error& e){
        if(std::string_view(e.what())=="Missing asset: Config/field-knocks.txt")return;
        throw;
    }
    std::string magic;
    uint32_t count,beats;
    check(bool(in>>magic>>count>>std::quoted(knock_.motion)>>knock_.blend>>beats)
        &&magic==(exterior?"RADIATA_EXTERIOR_KNOCKS_V1":"RADIATA_FIELD_KNOCKS_V1")
        &&count<=(exterior?4096:doors_.size())&&beats&&beats<=64
        &&knock_.blend>=0&&knock_.blend<=120,"Invalid door gesture header");
    if(exterior)actor_=animation.scene().find("Actor/1:0");
    effects_.load(assets);
    auto readBeats=[&](Knock& knock,uint32_t n,bool fromRequest){
        const auto duration=animation.motionDuration(knock.motion).value_or(0);
        for(uint32_t i=0;i<n;++i){
            Knock::Beat b{};
            check(bool(in>>b.frame>>b.sound.bank>>b.sound.cue>>b.sound.volume>>std::quoted(b.effect)),
                  "Truncated door impact");
            // EVD request waits include pre-roll. HFAS contacts already use
            // motion-local frames. Convert both to the same skeletal clock.
            if(fromRequest)b.frame-=knock.blend;
            check(b.frame>=0&&b.frame<duration&&(!i||b.frame>knock.beats.back().frame)
                &&b.sound.cue&&b.sound.volume<=127&&!b.effect.empty(),"Invalid door impact");
            animation.scene().find("FieldFX/"+b.effect);
            knock.beats.push_back(std::move(b));
        }
    };
    readBeats(knock_,beats,false);
    for(uint32_t i=0;i<count;++i){
        uint32_t map,trigger,reply;
        float yaw;
        if(exterior){
            Door d;
            check(bool(in>>map>>trigger>>d.stand.yaw>>d.facingYaw>>d.halfAngle)&&map&&trigger&&
                  std::abs(d.stand.yaw)<=6.284f&&std::abs(d.facingYaw)<=3.141593f&&
                  d.halfAngle>0&&d.halfAngle<=3.141593f,"Invalid outdoor knock");
            d.knocks=d.exterior=true;
            check(doors_.emplace(std::make_pair(map,trigger),std::move(d)).second,"Duplicate outdoor knock");
            continue;
        }
        check(bool(in>>map>>trigger>>reply>>yaw)&&reply<=1&&std::abs(yaw)<=6.284f
               &&doors_.contains({map,trigger}),"Unknown door gesture binding");
        auto& door=doors_.at({map,trigger});
        check(!door.knocks,"Duplicate door gesture binding");
        door.knocks=true;door.knocksBeforeResponse=reply!=0;door.responseYaw=yaw;
    }
    if(!(in>>magic))return;
    check(exterior&&magic=="RADIATA_DOOR_REPLIES_V1"&&bool(in>>count)&&count<=doors_.size(),
          "Unknown door invitation table");
    for(uint32_t i=0;i<count;++i){
        Reply r;
        uint32_t map,trigger;
        float yaw;
        check(bool(in>>map>>trigger>>r.guard>>yaw>>r.marker>>std::quoted(r.knock.motion)>>r.knock.blend>>beats)
              &&doors_.contains({map,trigger})&&!doors_.at({map,trigger}).exterior
              &&r.guard&&r.guard<8000&&std::abs(yaw)<=6.284f&&r.marker&&r.knock.blend>=0&&r.knock.blend<=120
              &&beats&&beats<=64,"Invalid door invitation");
        readBeats(r.knock,beats,true);
        auto& d=r.door;
        d=doors_.at({map,trigger});d.knocks=true;d.responseYaw=yaw;d.settle=0;
        check(bool(in>>std::quoted(d.motion)>>d.blend>>d.contact>>d.fade>>d.sound.bank>>d.sound.cue>>d.sound.volume)
              &&d.blend<=120&&d.contact>d.blend&&d.contact-d.blend<animation.motionDuration(d.motion).value_or(0)
              &&d.fade&&d.fade<=600&&d.sound.cue&&d.sound.volume<=127,"Invalid invited entry");
        d.contact-=d.blend;
        check(replies_.emplace(std::pair{map,trigger},std::move(r)).second,"Duplicate door invitation");
    }
    if(!(in>>magic))return;
    uint32_t prompts;
    check(magic=="RADIATA_HALL_CONTACTS_V1"&&bool(in>>count>>prompts)&&count<=doors_.size()&&prompts<=4096,
          "Unknown hall interaction table");
    for(uint32_t i=0;i<count;++i){
        uint32_t map,trigger;
        float yaw;
        check(bool(in>>map>>trigger>>yaw)&&doors_.contains({map,trigger})&&std::abs(yaw)<=6.284f,
              "Unknown hall door gesture");
        auto& door=doors_.at({map,trigger});
        check(!door.knocks&&!door.exterior,"Duplicate hall door gesture");
        door.knocks=true;door.responseYaw=yaw;
    }
    for(uint32_t i=0;i<prompts;++i){
        uint32_t map,trigger;
        Door prompt;
        check(bool(in>>map>>trigger>>prompt.notice>>prompt.facingYaw>>prompt.halfAngle)&&map&&trigger&&
              std::abs(prompt.facingYaw)<=3.141593f&&prompt.halfAngle>0&&prompt.halfAngle<=3.141593f,
              "Invalid hall contact");
        prompt.promptOnly=true;
        check(doors_.emplace(std::pair{map,trigger},std::move(prompt)).second,"Duplicate hall contact");
    }
    check(!(in>>magic),"Trailing door gesture data");
}
bool FieldDoors::manual(uint32_t map,uint32_t trigger)const{
    return doors_.contains({map,trigger});
}
uint32_t FieldDoors::lockedNotice(uint32_t map,uint32_t trigger)const{
    auto it=doors_.find({map,trigger});
    return it==doors_.end()?0:it->second.notice;
}
uint32_t FieldDoors::probe(const scene::FieldMesh& mesh,const scene::FieldEntry& pose)const{
    // 38736c..3874a8: 100+n preloads a destination but never runs its
    // door task. Only the actual floor strip can run the task's yaw test.
    const auto contact=mesh.floorContact(pose.position);
    const auto it=doors_.find({mesh.map(),contact});
    if(it==doors_.end())return 0;
    const auto& d=it->second;
    const float delta=std::remainder(pose.yaw-d.facingYaw,6.28318531f);
    return std::abs(delta)<=d.halfAngle?contact:0;
}
bool FieldDoors::start(uint64_t tick,const scene::FieldMesh& mesh,uint32_t trigger,const scene::FieldEntry& pose,
                       float walkSpeed,const FieldProgress& state,uint32_t response,bool allowEntry){
    const auto i=doors_.find({mesh.map(),trigger});
    if(active_||i==doors_.end()||probe(mesh,pose)!=trigger)return false;
    // A response-only contact has no hinge. A real hinge leading to a
    // nonresident map may finish a knock, but never begin the entry clip:
    // there is no matching transfer for the field owner to commit.
    if(i->second.promptOnly||(!allowEntry&&!i->second.knocks))return false;
    if(response&&!i->second.knocksBeforeResponse)return false;
    check(walkSpeed>0,"Invalid door approach speed");
    reply_=nullptr;
    active_=&i->second;
    knockOnly_=!allowEntry;
    if(allowEntry&&!response)if(auto it=replies_.find(i->first);it!=replies_.end()){
        const auto flag=state.counters.find(FieldProgress::storyKey(it->second.guard));
        if(flag!=state.counters.end()&&flag->second){
            auto& r=it->second;
            r.door.stand=mesh.marker(r.marker);
            active_=&r.door;reply_=&r;
        }
    }
    walkSpeed_=walkSpeed*(reply_?1.f:walkRate);
    deferred_=response;response_=0;nextBeat_=0;
    aligning_=playing_=opened_=false;
    if(active_->knocks){
        phase_=Phase::Turn;began_=tick;from_=pose;
        const float yaw=response||reply_?active_->responseYaw:active_->stand.yaw;
        turnAngle_=std::remainder(yaw-pose.yaw,6.28318531f);
    }else approach(tick,pose);
    return true;
}
void FieldDoors::resumeEntry(uint64_t tick,const scene::FieldEntry& pose){
    check(waitingForReply(),"Door reply not pending");
    approach(tick,pose);
}
void FieldDoors::approach(uint64_t tick,const scene::FieldEntry& pose){
    phase_=Phase::Entry;began_=tick;from_=pose;
    const auto& target=active_->stand;
    const float dx=target.position[0]-pose.position[0],dz=target.position[2]-pose.position[2];
    const float distance=std::hypot(dx,dz);
    approach_=uint32_t(std::ceil(distance/walkSpeed_));
    walkYaw_=distance>walkSpeed_?std::atan2(dx,dz):target.yaw;
}
bool FieldDoors::tick(scene::AnimationController& animation,uint64_t tick,scene::FieldEntry& pose,
                      const std::string& graph,size_t camera){
    if(!active_||waitingForReply())return false;
    const auto& d=*active_;
    const auto& knock=reply_?reply_->knock:knock_;
    if(phase_==Phase::Turn){
        // The knock happens at the field contact, not at the subsequent
        // walk-through marker. Turn in place as the locomotion blend ends.
        const auto elapsed=tick-began_;
        const auto turn=std::max(1u,uint32_t(std::ceil(std::abs(turnAngle_)/.4f)));
        pose.yaw=from_.yaw+turnAngle_*std::min(1.f,float(elapsed)/turn);
        if(elapsed<turn||animation.animationTime(actor_,tick)<0)return false;
        scene::MotionRequest r;
        r.blend=knock.blend;
        animation.requestMotion(tick,knock.motion,r);
        phase_=Phase::Knock;
        std::cout<<"field_knock motion="<<knock.motion<<" tick="<<tick<<" response="<<deferred_<<'\n';
    }
    if(phase_==Phase::Knock){
        // Both contacts belong to the skeletal clip's own clock. The door
        // must not start swinging (or the response open) on either hit.
        const auto frame=animation.animationTime(actor_,tick);
        if(nextBeat_<knock.beats.size()&&frame>=knock.beats[nextBeat_].frame){
            const auto& b=knock.beats[nextBeat_++];
            sound_=b.sound;
            effects_.play(animation,tick,camera,b.effect);
        }
        if(!animation.complete(actor_,tick))return false;
        animation.requestMotionState(tick,graph,{"idle",true});
        if(reply_){
            phase_=Phase::Reply;
            return false;
        }
        if(deferred_||d.exterior||knockOnly_){
            response_=std::exchange(deferred_,0u);
            active_=nullptr;
            return false;
        }
        approach(tick,pose);
    }
    const auto elapsed=tick-began_;
    // Move to the handle before facing the door. The marker's Y is
    // offset from the floor and isn't the character's grounded height.
    auto turnToward=[&](float yaw){
        pose.yaw+=std::clamp(std::remainder(yaw-pose.yaw,6.28318531f),-.4f,.4f);
    };
    if(elapsed<approach_){
        if(!aligning_){
            animation.requestMotionState(tick,graph,{"walk",true,false,false,reply_?1.f:walkRate,4.f});
            aligning_=true;
        }
        const float u=float(elapsed)/approach_;
        for(int i:{0,2})pose.position[i]=std::lerp(from_.position[i],d.stand.position[i],u);
        turnToward(walkYaw_);
        return false;
    }
    if(!playing_){
        pose.position=d.stand.position;
        pose.position[1]=from_.position[1];
        turnToward(d.stand.yaw);
        if(elapsed<approach_+d.settle||(reply_&&std::abs(std::remainder(pose.yaw-d.stand.yaw,6.28318531f))>.001f)){
            if(aligning_||!approach_&&!elapsed)animation.requestMotionState(tick,graph,{"idle",true});
            aligning_=false;
            return false;
        }
        scene::MotionRequest r;
        pose.yaw=d.stand.yaw;
        r.rootTranslation=true;
        r.rootRotation=reply_!=nullptr;
        r.blend=float(d.blend);
        animation.requestMotion(tick,d.motion,r);
        playing_=true;
    }else{
        pose.position=animation.localPosition(actor_,tick);
        if(reply_){
            const auto q=animation.orientation(actor_,tick);
            pose.yaw=std::atan2(2*(q[0]*q[2]-q[3]*q[1]),1-2*(q[0]*q[0]+q[1]*q[1]));
        }
    }
    // Use the motion cursor, not the number of rendered frames, for the
    // script's contact wait. A blend or a dropped render must not move it.
    if(!opened_&&animation.animationTime(actor_,tick)>=d.contact){
        scene::ClipRequest clip;
        clip.first=d.first;clip.last=d.last;
        animation.play(tick,d.node,clip);
        sound_=d.sound;opened_=true;
        return true;
    }
    return false;
}
void FieldDoors::arrive(scene::AnimationController& animation,uint64_t tick,uint32_t map,uint32_t point){
    active_=nullptr;reply_=nullptr;
    const auto i=doors_.find({map,point});
    if(i==doors_.end()||i->second.exterior||i->second.promptOnly)return;
    const auto& d=i->second;
    // The mirrored animation already contains the authored closing arc.
    scene::ClipRequest clip;
    clip.first=(d.first+d.last)*.5f;clip.last=d.last;
    animation.play(tick,d.node,clip);
}
}
