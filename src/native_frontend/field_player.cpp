#include "field_player.h"
#include "field_gear.h"
#include "field_notice.h"
#include "../native_scene/camera.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <DirectXMath.h>
#include <DirectXCollision.h>

namespace radiata::frontend {
namespace {
void check(bool v,const char* s){if(!v)throw std::runtime_error(s);}
float planar(scene::Vec3 a,scene::Vec3 b){return std::hypot(a[0]-b[0],a[2]-b[2]);}
}
FieldInput FieldInput::sample(uint32_t held,uint32_t pressed,const GamepadFrame& pad,bool dialogue){
    using namespace PadButton;
    const bool ready=pad.connected&&pad.ready;
    // Enter and Space are the host's combined Start+Cross confirm alias.
    const bool hostConfirm=(pressed&(Start|Cross))==(Start|Cross);
    if(ready){held|=pad.buttons;pressed|=pad.pressed;}
    float x=float(bool(held&Right))-float(bool(held&Left));
    float y=float(bool(held&Down))-float(bool(held&Up));
    if(ready&&!(held&Directions)){
        const auto left=pad.hasFieldStick?pad.fieldLeft:pad.left;
        x=left.x;y=left.y;
    }
    const float length=std::max(1.f,std::hypot(x,y));
    // Field dispatch (387fd0, 388948, 3889e4) gives Circle priority.
    // The talk handler (2f266c) and menus use Cross to advance instead.
    const bool interact=(pressed&Circle)!=0||hostConfirm;
    const bool cross=(pressed&Cross)!=0;
    return {x/length,y/length,dialogue?cross:interact,!dialogue&&cross&&!interact};
}
FieldPlayer::FieldPlayer(const AssetProfiles& assets,const std::filesystem::path& config,
    scene::AnimationController& animation,scene::FaceAnimator& faces,uint32_t map,uint32_t point,FieldProgress progress,
    std::optional<EventPlacement> placement):animation_(animation),faces_(faces),progress_(std::move(progress)){
    talk_.load(assets);
    challenges_.load(assets.resolve("Config/resident-challenges.txt").path);
    const auto& world=animation.scene();
    std::ifstream in(assets.resolve(config).path);
    std::string magic,node,camera,label;unsigned maps,actors;
    check(bool(in>>magic>>maps>>actors>>music_>>std::quoted(node)>>model_>>std::quoted(graph_)>>walk_>>run_)
        &&(magic=="RADIATA_FIELDS_V2"||magic=="RADIATA_FIELDS_V3")&&maps>0&&maps<=256&&actors<=512&&walk_>0&&run_>=walk_&&run_<128,"Invalid native field catalog");
    const bool district=magic=="RADIATA_FIELDS_V2";
    if(!district)authoredShotNear_=world.nodes.at(world.find("StoryCamera")).nearPlane;
    kick_.load(assets.resolve(district?"Config/field-kicks.txt":"Config/escort-kicks.txt").path);
    kick_.loadEffects(assets);
    if(district){
        doors_.load(assets.resolve("Config/field-doors.txt").path,animation_);
    }else doors_.load(assets.resolve("Config/escort-doors.txt").path,animation_);
    doors_.loadKnocks(assets,animation_,!district);
    actor_=world.find(node);
    const auto facing=animation.motionFacing(graph_);
    check(facing.has_value(),"Field movement graph lacks turning data; update native assets");
    facing_=*facing;
    for(unsigned i=0;i<maps;++i){
        unsigned id,hidden;
        check(bool(in>>id>>std::quoted(label)>>std::quoted(camera)>>hidden)&&hidden<=256,"Invalid native field definition");
        auto root=world.find("Map/"+std::to_string(id)),eye=world.find(camera);
        size_t aim=world.nodes.at(eye).cameraTarget;
        Area a{scene::FieldMesh(assets.resolve("Config/field-"+std::to_string(id)+"-mesh.txt").path),root,eye,aim,label};
        a.authoredNear=world.nodes[eye].nearPlane;
        check(a.mesh.map()==id&&world.nodes.at(eye).fov>0&&aim<world.nodes.size(),"Invalid field camera or mesh");
        for(const auto& c:world.channels)if(c.property==scene::Property::Position&&c.dimensions==3&&!c.keys.empty()){
            if(c.node==eye)a.eyeKeys=&c;
            if(c.node==aim)a.aimKeys=&c;
        }
        if(!district){
            a.rails.push_back({eye,aim,a.eyeKeys,a.aimKeys});
            const auto prefix=world.nodes[root].name+"/RailCam";
            for(size_t i=0;i<world.nodes.size();++i){
                const auto& n=world.nodes[i];
                if(i==eye||!n.name.starts_with(prefix)||n.fov<=0||n.cameraTarget>=world.nodes.size())continue;
                Area::Rail rail{i,n.cameraTarget,nullptr,nullptr};
                for(const auto& c:world.channels)if(c.property==scene::Property::Position&&c.dimensions==3&&!c.keys.empty()){
                    if(c.node==i)rail.eye=&c;
                    if(c.node==rail.target)rail.aim=&c;
                }
                a.rails.push_back(rail);
            }
        }
        for(unsigned j=0;j<hidden;++j){
            check(bool(in>>std::quoted(node))&&node.starts_with(world.nodes[root].name+"/"),"Invalid scenery cutaway");
            a.hidden.push_back(world.find(node));
        }
        check(areas_.emplace(id,std::move(a)).second,"Duplicate native field");
    }
    if(!district)loadFieldCameras(assets);
    // A message may speak through a model that isn't a resident on this
    // map. Dialogue uses the field lens, not the combat close-up tuple.
    {
        for(size_t root=0;root<world.nodes.size();){
            auto end=root+1;
            while(end<world.nodes.size()&&world.nodes[end].parent>=0)++end;
            if(world.nodes[root].name.starts_with("Actor/"))portraitRoots_.emplace_back(root,end);
            root=end;
        }
        std::ifstream portraits(assets.resolve("Config/field-portraits.txt").path);
        unsigned count;
        check(bool(portraits>>magic>>count)&&magic=="RADIATA_FIELD_PORTRAITS_V1"&&count<=512,
              "Invalid field portrait catalog");
        bool playerBound=false;
        while(count--){
            unsigned id,model;scene::Vec3 tuple;
            check(bool(portraits>>id>>model>>tuple[0]>>tuple[1]>>tuple[2])&&id&&model&&
                  std::abs(tuple[0])<320&&tuple[1]>0&&tuple[1]<240&&tuple[2]>0&&tuple[2]<1024,
                  "Invalid field portrait lens");
            // A generic speaker can be a particular EVD instance (e.g.
            // Heavy Guardsman 1064:102). Do not borrow a different guard.
            const auto name="Actor/"+std::to_string(id&65535)+":"+std::to_string(id>>16);
            if(district&&name!=world.nodes[actor_].name)continue;
            const auto owner=world.find(name);
            check(animation_.hasModel(owner,model),"Unavailable field portrait rig");
            if(owner==actor_){
                check(!playerBound&&model==model_,"Unexpected player portrait rig");
                playerBound=true;
            }else check(!partyPortraits_.contains(owner),"Duplicate field portrait rig");
            auto& r=owner==actor_?playerPortrait_:partyPortraits_[owner];
            r.actor=owner;r.model=model;r.motion="cast/"+std::to_string(id)+"/"+std::to_string(model);
            r.portrait.bind(world,owner,name+"/Model/"+std::to_string(model),tuple);
        }
        check(playerBound&&!(portraits>>magic),"Missing player or trailing field portraits");
    }
    for(unsigned i=0;i<actors;++i){
        Resident r{};
        scene::Vec3 tuple{};
        check(bool(in>>r.map>>std::quoted(node)>>r.model>>std::quoted(r.motion)
            >>r.position[0]>>r.position[1]>>r.position[2]>>r.yaw>>r.radius>>r.cue
            >>tuple[0]>>tuple[1]>>tuple[2]>>r.talkReach>>r.talkLow>>r.talkHigh)
            &&areas_.contains(r.map)&&r.radius>=0&&r.talkReach>0&&r.talkReach<=32767&&r.talkLow<=r.talkHigh,"Invalid field resident");
        r.actor=world.find(node);
        if(r.cue&&tuple[2]>0)r.portrait.bind(world,r.actor,node+"/Model/"+std::to_string(r.model),tuple);
        residents_.push_back(std::move(r));
    }
    check(!(in>>magic),"Trailing native field data");
    if(district){
    std::filesystem::path eventPath;
    try{eventPath=assets.resolve("Config/field-events.txt").path;}
    catch(const std::runtime_error& e){
        if(std::string_view(e.what())!="Missing asset: Config/field-events.txt")throw;
    }
    if(!eventPath.empty()){
        std::ifstream catalog(eventPath);unsigned count;
        check(bool(catalog>>magic>>count)&&(magic=="RADIATA_FIELD_EVENTS_V1"||magic=="RADIATA_FIELD_EVENTS_V2")&&count<=1024,"Invalid field event catalog");
        for(unsigned i=0;i<count;++i){
            uint32_t area,door;FieldEvent event;
            check(bool(catalog>>area>>door>>event.file>>event.script)&&
                  (magic=="RADIATA_FIELD_EVENTS_V1"||(catalog>>event.requiredFlag&&event.requiredFlag&&event.requiredFlag<8000))&&areas_.contains(area)&&door&&
                  event.file&&event.file<=65535&&event.script&&event.script<=65535&&
                  !talk_.gate(area,door)&&events_.emplace(std::make_pair(area,door),event).second,
                  "Invalid or ambiguous field event");
        }
        check(!(catalog>>magic),"Trailing field event data");
    }
    loadSupports(assets);
    std::ifstream facing(assets.resolve("Config/field-facing.txt").path);
    for(const auto& part:RoomFacing::read(facing,world)){
        auto root=part.mesh;
        while(world.nodes[root].parent>=0)root=world.nodes[root].parent;
        auto area=std::find_if(areas_.begin(),areas_.end(),[&](const auto& pair){return pair.second.root==root;});
        check(area!=areas_.end(),"Invalid facing area");
        area->second.facing.push_back(part);
    }
    unsigned volumes;
    check(bool(facing>>volumes)&&volumes<=maps,"Invalid field volume count");
    for(unsigned i=0;i<volumes;++i){
        unsigned mapId;
        check(bool(facing>>mapId)&&areas_.contains(mapId)&&!areas_.at(mapId).occlusion,"Invalid field volume owner");
        areas_.at(mapId).occlusion.emplace(world,assets.resolve("Config/field-"+std::to_string(mapId)+"-occlusion.txt").path);
    }
    check(!(facing>>magic),"Trailing facing data");
    }
    const auto base=config.stem().string();
    check(base.ends_with("-fields"),"Invalid field component");
    const auto prefix=base.substr(0,base.size()-6);
    std::ifstream music(assets.resolve(config.parent_path()/(prefix+"field-music.txt")).path);
    unsigned tunes;
    check(bool(music>>magic>>tunes)&&magic=="RADIATA_FIELD_MUSIC_V1"&&tunes<=maps,"Invalid field music");
    for(unsigned i=0;i<tunes;++i){
        unsigned id,track;
        check(bool(music>>id>>track)&&areas_.contains(id)&&musicByMap_.emplace(id,track).second,"Invalid area track");
    }
    if(!district){
        earth_.load(assets);
        transport_.load(assets.resolve("Config/field-transports.txt").path,world);
        earth_.restoreIntroductions(progress_);
        loadLifts(assets);
        loadLadders(assets);
        std::ifstream obstacles(assets.resolve("Config/escort-obstacles.txt").path);
        unsigned count;
        check(bool(obstacles>>magic>>count)&&magic=="RADIATA_FIELD_OBSTACLES_V1"&&count<=1024,
              "Invalid field obstacle catalog");
        std::set<std::pair<uint32_t,uint32_t>> groups;
        while(count--){
            unsigned id,group,faces;
            Obstacle obstacle;
            check(bool(obstacles>>id>>std::quoted(node)>>obstacle.flag>>group>>faces)&&
                  areas_.contains(id)&&node.starts_with("Map/"+std::to_string(id)+"/")&&
                  obstacle.flag&&obstacle.flag<8192&&group<=255&&groups.emplace(id,group).second&&
                  faces&&faces<=4096,"Invalid field obstacle");
            obstacle.node=world.find(node);
            obstacle.faces.resize(faces);
            for(auto& face:obstacle.faces)for(auto& p:face)for(auto& v:p)
                check(bool(obstacles>>v)&&std::isfinite(v)&&std::abs(v)<1e7,"Invalid obstacle geometry");
            areas_.at(id).obstacles.push_back(std::move(obstacle));
        }
        check(!(obstacles>>magic),"Trailing field obstacles");
        std::ifstream data(assets.resolve("Config/field-item-data.txt").path);
        unsigned n;
        check(bool(data>>magic>>n)&&magic=="RADIATA_FIELD_ITEMS_V1"&&n<=1024,"Invalid item database");
        for(unsigned i=0;i<n;++i){
            std::string label,description,brief;
            unsigned id,category,tile,palette,heal,flags;
            check(bool(data>>id>>category>>tile>>palette>>heal>>flags>>std::quoted(label)
                           >>std::quoted(brief)>>std::quoted(description))
                  &&itemNames_.emplace(id,label).second,"Invalid field item");
        }
    }
    {
    std::ifstream rest(assets.resolve(district?"Config/field-rest.txt":"Config/escort-rest.txt").path);
    unsigned count;
    check(bool(rest>>magic>>count)&&magic=="RADIATA_REST_V1"&&count<=256,"Invalid field rest sites");
    for(unsigned i=0;i<count;++i){
        RestSite s;unsigned id,contact;
        rest>>id>>contact>>std::quoted(s.flag)>>std::quoted(s.motion);
        for(auto p:{&s.start,&s.wake,&s.end})rest>>p->position[0]>>p->position[1]>>p->position[2]>>p->yaw;
        check(bool(rest>>s.hour>>s.dark>>s.light>>s.wait>>s.variable>>s.increment)&&s.hour<24&&s.dark&&s.light&&contact&&
            areas_.contains(id)&&sites_.emplace(std::make_pair(id,contact),s).second,"Invalid flag binding");
        for(auto n:{"1","2","3"})check(animation_.motionDuration(s.motion+n)&&animation_.motionDuration(s.flag+n),"Missing rest motion");
    }
    if(district){
        rest>>std::ws;
        if(!rest.eof()){
            check(calendar_.read(rest)&&areas_.contains(calendar_.room),"Invalid room event calendar");
            calendar_.observe(progress_);
        }
    }
    }
    if(!district){
        unsigned count;
        std::ifstream flags(assets.resolve(config.parent_path()/(prefix+"flags.txt")).path);
        check(bool(flags>>magic>>count)&&magic=="RADIATA_SAVE_FLAGS_V1"&&count<=maps,"Invalid outdoor flags");
        for(unsigned i=0;i<count;++i){
            RestSite s;unsigned id,contact;
            auto& p=s.placement;
            check(bool(flags>>id>>contact>>std::quoted(node)>>s.model>>std::quoted(s.flag)
                       >>p.position[0]>>p.position[1]>>p.position[2]>>p.yaw)&&areas_.contains(id)&&contact,"Invalid flag placement");
            s.owner=world.find(node);
            for(auto n:{"1","2","3"})check(animation_.motionDuration(s.flag+n).has_value(),"Missing flag clip");
            auto [at,added]=sites_.emplace(std::make_pair(id,contact),s);
            if(!added){
                auto& bed=at->second;
                check(!bed.model&&!bed.motion.empty()&&bed.flag==s.flag,"Mismatched inn flag");
                bed.owner=s.owner;bed.model=s.model;bed.placement=s.placement;
            }
        }
        check(!(flags>>magic),"Trailing save flag data");
        std::ifstream road(assets.resolve(config.parent_path()/(prefix+"events.txt")).path);
        check(bool(road>>magic>>count)&&magic=="RADIATA_ROAD_EVENTS_V2"&&count<=1024,"Invalid road events");
        for(unsigned i=0;i<count;++i){
            uint32_t area,contact;FieldEvent event;
            check(bool(road>>area>>contact>>event.file>>event.script>>event.requiredFlag)&&areas_.contains(area)&&
                  event.requiredFlag&&event.requiredFlag<=65535&&event.file&&event.script&&contact&&
                  events_.emplace(std::make_pair(area,contact),event).second,"Invalid road trigger");
        }
        check(bool(road>>count)&&count<=1024,"Invalid road gate count");
        for(unsigned i=0;i<count;++i){
            uint32_t area,contact;RoadGate g;
            check(bool(road>>area>>contact>>g.flag>>g.selector>>g.yes>>g.no)&&areas_.contains(area)
                  &&areas_.at(area).mesh.exit(contact)&&g.flag&&g.flag<=65535&&g.selector<=65535&&g.yes&&g.no&&
                  gates_.emplace(std::make_pair(area,contact),g).second,"Invalid road gate");
        }
        if(road>>magic){
            check(magic=="RADIATA_LANDMARKS_V1"&&bool(road>>count)&&count<=1024,"Invalid landmark list");
            std::set<std::pair<unsigned,unsigned>> seen;
            while(count--){
                Landmark p{};unsigned id;
                check(bool(road>>p.map>>id>>p.model)&&areas_.contains(p.map)&&id&&p.model&&
                      seen.emplace(p.map,id).second,"Invalid landmark identity");
                p.actor=world.find("Actor/"+std::to_string(id&65535)+":"+std::to_string(id>>16));
                for(float& v:p.pose.position)check(bool(road>>v)&&std::isfinite(v),"Invalid landmark location");
                check(bool(road>>p.pose.yaw)&&std::isfinite(p.pose.yaw),"Invalid landmark angle");
                landmarks_.push_back(p);
            }
            if(road>>magic){
                check(magic=="RADIATA_ARRIVALS_V1"&&bool(road>>count)&&count<=areas_.size(),"Invalid arrival list");
                std::set<unsigned> timed;
                while(count--){
                    unsigned area,hold,fade;
                    check(bool(road>>area>>hold>>fade)&&areas_.contains(area)&&timed.insert(area).second&&
                          hold&&hold<=3600&&fade&&fade<=3600,"Invalid arrival timing");
                    areas_.at(area).arrivalHold=hold;
                    areas_.at(area).arrivalFade=fade;
                    areas_.at(area).scriptedArrival=true;
                }
                if(road>>magic){
                    check(magic=="RADIATA_GATE_GUARDS_V1"&&bool(road>>count)&&count<=gates_.size(),
                          "Invalid road gate guards");
                    while(count--){
                        unsigned area,contact,n;
                        check(bool(road>>area>>contact>>n)&&n&&n<=64,"Invalid road guard count");
                        auto gate=gates_.find({area,contact});
                        check(gate!=gates_.end()&&gate->second.guards.empty(),"Invalid guarded road gate");
                        while(n--){
                            unsigned flag,value;
                            check(bool(road>>flag>>value)&&flag&&flag<=65535&&value<=1&&
                                  gate->second.guards.emplace(flag,value!=0).second,"Invalid road guard");
                        }
                    }
                    check(!(road>>magic),"Trailing road event data");
                }
            }
        }
        population_.load(assets.resolve(config.parent_path()/(prefix+"encounters.txt")).path,
                         assets.resolve(config.parent_path()/(prefix+"populations.txt")).path,world);
        // Resident presence, pose, animation and held tools remain entirely
        // owned by the population scheduler. Only register an interaction
        // target for each map/actor pair; never instantiate another actor.
        std::map<std::pair<uint32_t,uint32_t>,size_t> scheduled;
        for(const auto& duty:talk_.duties()){
            const auto [it,created]=scheduled.emplace(std::pair{duty.map,duty.actor},residents_.size());
            if(created){
                Resident r{};
                const auto name="Actor/"+std::to_string(duty.actor)+":0";
                r.actor=world.find(name);r.model=duty.model;r.map=duty.map;
                r.portrait.bind(world,r.actor,name+"/Model/"+std::to_string(r.model),duty.lens);
                r.radius=duty.radius;r.talkReach=duty.reach;r.talkLow=duty.low;r.talkHigh=duty.high;
                residents_.push_back(std::move(r));
            }
            auto& r=residents_.at(it->second);
            check(areas_.contains(duty.map)&&duty.model==r.model,"Unknown scheduled target");
            r.duties.push_back(&duty);
        }
    }
    // The scene-global clock also contains door animations. Sample the
    // active camera rail independently, leaving unrelated doors at rest.
    animation.timeline(0,0,0);
    for(size_t i=0;i<world.nodes.size();++i)if(world.nodes[i].parent<0&&world.nodes[i].name.starts_with("Actor/"))
        animation.enable(0,i,false);
    animation.selectModel(0,actor_,model_);
    animation.enable(0,actor_,true);
    enter(map,point,0,placement);
}
uint32_t FieldPlayer::denial(uint32_t trigger)const{
    if(const auto notice=doors_.lockedNotice(map(),trigger))return notice;
    const auto gate=gates_.find({map(),trigger});
    if(gate==gates_.end())return talk_.gate(map(),trigger);
    const auto bit=[&](uint32_t flag){
        auto i=progress_.counters.find(FieldProgress::storyKey(flag));
        return i!=progress_.counters.end()&&i->second!=0;
    };
    // Legacy mission saves recorded 240..242 only. Derive the two
    // milestones without mutating the journal or ignoring an explicit zero.
    const auto active=[&](uint32_t flag){
        if(progress_.counters.contains(FieldProgress::storyKey(flag)))return bit(flag);
        if(flag==4532||flag==249)return bit(242);
        if(flag==4754)return !bit(241)&&(bit(242)||bit(240));
        if(flag==4538)return bit(240);
        return false;
    };
    const auto& g=gate->second;
    if(!active(g.flag))return 0;
    for(const auto& [flag,required]:g.guards)if(active(flag)!=required)return 0;
    return !g.selector||active(g.selector)?g.yes:g.no;
}
void FieldPlayer::loadSupports(const AssetProfiles& assets){
    // Pre-support packages contain world-space placements only. A present
    // override must still obey the same map and actor ownership rules.
    std::ifstream in;
    try{in.open(assets.resolve("Config/field-supports.txt").path);}
    catch(const std::runtime_error& e){
        if(std::string_view(e.what())=="Missing asset: Config/field-supports.txt")return;
        throw;
    }
    const auto& world=animation_.scene();
    std::string tag,actor,node;
    uint32_t count;
    check(bool(in>>tag>>count)&&tag=="RADIATA_FIELD_SUPPORTS_V1"&&count<=residents_.size(),
          "Invalid field support catalog");
    for(uint32_t i=0;i<count;++i){
        uint32_t map;
        check(bool(in>>map>>std::quoted(actor)>>std::quoted(node))&&areas_.contains(map),
              "Invalid resident support binding");
        const auto resident=std::find_if(residents_.begin(),residents_.end(),[&](const Resident& r){
            return r.map==map&&world.nodes[r.actor].name==actor;
        });
        check(resident!=residents_.end()&&!resident->support,"Absent or duplicate supported resident");
        const size_t support=world.find(node);
        size_t root=support;
        while(world.nodes[root].parent>=0)root=world.nodes[root].parent;
        check(root==areas_.at(map).root&&support!=root,"Support belongs to a different room");
        resident->support=support;
    }
    check(!(in>>tag),"Trailing field support data");
}
bool FieldPlayer::startFieldEvent(uint32_t contact){
    if(cue_||earth_.active())return false;
    cue_=earth_.trigger(map(),contact,progress_);
    if(!cue_)return false;
    speaker_=nullptr;page_=0;pages_=1;doorArmed_=false;
    return true;
}
void FieldPlayer::stageCue(uint64_t tick,uint32_t previous,const scene::FieldEntry* landing){
    shotStart_=tick;shotStep_=0;shotClose_=0;shotPause_=shotPoll_=UINT64_MAX;
    holdingShot_=closingShot_=false;shotWaits_.clear();
    const auto& before=earth_.stage(previous);
    const auto& after=earth_.stage(cue_);
    if(!after.empty())transport_.release(animation_,tick);
    if(before.empty()&&after.empty())return;
    const auto* shot=earth_.shot(cue_);
    const auto* last=earth_.shot(previous);
    const bool continuous=shot&&shot->continuous;
    if(continuous&&!previous&&earth_.scriptedRoom()){
        // A room activation binds a fresh projector. A focal multiplier
        // left by a preceding hall cut is not part of the new lens.
        const auto& world=animation_.scene();
        const auto eye=world.find("StoryCamera");
        animation_.cameraFov(tick,eye,world.nodes[area_->camera].fov);
        animation_.cameraParameter(tick,eye,scene::LensProperty::Zoom,1,0);
        animation_.cameraParameter(tick,eye,scene::LensProperty::Scale,1,0);
    }
    const bool relinquish=after.empty()&&last&&last->continuous;
    if(!continuous)releaseShotFaces();
    const bool fadingOut=relinquish&&earth_.transferring();
    if(continuous!=bool(last&&last->continuous)||(shotAim_&&after.empty())){
        animation_.aim().resetRequests();shotAim_=false;
    }
    if(after.empty()){
        if(!fadingOut&&!shotMasked_.empty())stageCast(tick,{});
        vibration_.clear();
        if(shotBackdrop_){
            animation_.enable(tick,*shotBackdrop_,false);
            animation_.enable(tick,area_->root,true);
            shotBackdrop_.reset();
        }
        // The camera and leader remain at the exit until black. The doorway
        // route can end beyond the floor; never use it as a save position.
        if(!fadingOut)shotCamera_.reset();
        shotFades_.clear();
        shotDrops_.clear();
        shotGrounded_.clear();
        shotTethers_.clear();
        shotApron_.clear();
        propTransfers_.clear();
        if(relinquish&&!fadingOut){
            // A same-map handoff should not put the player back on their
            // old entry mark or discard the final scripted facing.
            // On a skip, never return control at a partially walked path
            // or in the middle of a stunt. An explicit exit pose (if any)
            // still overrides the final staged mark in finishCue().
            const auto p=landing?landing->position:animation_.localPosition(actor_,tick);
            const auto q=animation_.orientation(actor_,tick);
            if(area_->mesh.contains(p)){
                const auto grounded=area_->mesh.move(p,{});
                if(std::abs(grounded[1]-p[1])<32.f){
                    pose_.position=grounded;
                    pose_.yaw=landing?landing->yaw:std::atan2(2*(q[0]*q[2]-q[3]*q[1]),1-2*(q[0]*q[0]+q[1]*q[1]));
                }
            }
        }
        // Release riders before removing their parent. A later map may
        // reuse the same actor root as a pedestrian or a scheduled NPC.
        for(const auto& [id,pose]:before){
            const auto root=animation_.scene().find("Actor/"+std::to_string(id)+":0");
            const auto parent=animation_.attachmentParent(root,tick);
            if(parent>=0&&shotProps_.contains(size_t(parent)))animation_.attach(tick,root,{},false);
        }
        for(const auto root:shotProps_){
            if(!animation_.waypointsComplete(root))animation_.stopWaypoints(tick,root);
            if(animation_.attachmentParent(root,tick)>=0)animation_.attach(tick,root,{},false);
            animation_.unloadActor(tick,root);
        }
        shotProps_.clear();
        if(relinquish)animation_.enable(tick,actor_,true);
        if(shotPlayerMotion_){
            action_="idle";animation_.requestMotionState(tick,graph_,{action_,true});
            shotPlayerMotion_=false;
        }
    }
    // Dialogue temporarily owns the same actor roots as the field. Keep
    // Jack's live floor and save coordinates separate from authored cuts.
    auto node=[&](uint32_t id){return animation_.scene().find("Actor/"+std::to_string(id)+":0");};
    for(const auto& [id,pose]:before)if(!after.contains(id)){
        const auto root=node(id);
        if(!animation_.waypointsComplete(root))animation_.stopWaypoints(tick,root);
        if(id!=1)animation_.enable(tick,root,false);
    }
    for(const auto& [id,pose]:after){
        if(id==1)continue;
        if(continuous&&before.contains(id))continue;
        const auto root=node(id);
        if(!before.contains(id)){
            const auto& actor=partyPortraits_.at(root);
            animation_.selectModel(tick,root,actor.model);
            // The blocking table reserves roots for the whole shot. A
            // delayed appearance is not permission to draw at its final
            // mark while the preceding rail is still running.
            bool visible=true;
            if(continuous)for(const auto& a:shot->start){
                if(a.actor!=id||a.kind!=EarthStory::StageAction::Visible)continue;
                visible=!a.replace||a.at==0;
                break;
            }
            animation_.enable(tick,root,visible);
            animation_.requestMotionState(tick,actor.motion,{"idle",true});
        }
        animation_.position(tick,root,pose.position);
        animation_.rotation(tick,root,{0,pose.yaw,0});
    }
    if(!fadingOut&&(!continuous||before.empty())){
        const auto live=pose_;
        place(tick,after.empty()?live:after.at(1));
        rail(tick);
        pose_=live;
    }
    stageTick(tick);
}
void FieldPlayer::stageCast(uint64_t tick,const std::vector<uint32_t>& permitted){
    // EVD 39 only borrows visibility. Never restart a shift or enable a
    // resident that was absent before the cut. Population is already paused
    // by stagedScene(); equipped children inherit the owning root's gate.
    const auto& world=animation_.scene();
    std::set<std::string> allowed;
    for(auto id:permitted)
        allowed.insert("Actor/"+std::to_string(id&65535)+":"+std::to_string(id>>16));
    std::erase_if(shotMasked_,[&](size_t root){
        if(!allowed.empty()&&!allowed.contains(world.nodes[root].name))return false;
        animation_.enable(tick,root,true);
        return true;
    });
    if(allowed.empty())return;
    const auto frame=animation_.evaluate(tick);
    for(const auto& range:portraitRoots_){
        const auto root=range.first;
        const auto& name=world.nodes[root].name;
        if(!frame.nodes[root].visible||allowed.contains(name))continue;
        // Particle actors are controlled by the effects script. Children of a
        // character bone follow their parent, unlike actors seated on scenery.
        const auto id=std::stoul(name.substr(6));
        if(id>=4001&&id<=4299)continue;
        const auto parent=animation_.attachmentParent(root,tick);
        if(parent>=0&&world.nodes[parent].name.starts_with("Actor/"))continue;
        animation_.enable(tick,root,false);
        shotMasked_.insert(root);
    }
}
void FieldPlayer::releaseShotFaces(){
    // Stage actions survive dialogue boundaries. Do not leave an expression,
    // tracked glance or held eyelid on a model reused after a skip or exit.
    for(const auto model:shotFaces_){
        const auto& key=animation_.scene().nodes[model].name;
        faces_.resumeEyes(key);
        faces_.eyes(key,0,0,0);
        faces_.endSpeech(key);
        faces_.request(key,0,7,22);
    }
    shotFaces_.clear();
}
void FieldPlayer::stageAction(uint64_t tick,const EarthStory::StageAction& a){
    using A=EarthStory::StageAction;
    const auto& world=animation_.scene();
    auto move=[&](size_t node){
        if(a.linear)animation_.positionKeys(tick,node,{{a.duration,a.b,{},{}}},true,scene::PathTangents::Linear);
        else if(a.duration)animation_.positionCurve(tick,node,animation_.localPosition(node,tick),a.b,a.duration);
        else animation_.position(tick,node,a.b);
    };
    switch(a.kind){
    case A::CastList:
        // A release immediately before the map switch is behind black on
        // disc. The field renders its fade after the last acknowledgement,
        // so retain that mask until stageCue/enter perform the handoff.
        if(!a.cast.empty()||!shotClose_||a.at!=earth_.shot(cue_)->tail)
            stageCast(tick,a.cast);
        return;
    case A::Audio:shotAudio_.push_back(a.audio);return;
    case A::Screen:shotScreen_=ScreenFade{a.duration,a.replace};return;
    case A::Shake:vibration_.start(tick,a.vibration);return;
    case A::ShakeClear:vibration_.clear(a.vibration.mask);return;
    case A::CameraStop:animation_.resetCameraMovement(tick,world.find("StoryCamera"));return;
    case A::Apron:
        check(a.model==map(),"Cinematic entrance surface belongs to another map");
        shotApron_=a.apron;
        return;
    case A::Backdrop:
        if(shotBackdrop_)animation_.enable(tick,*shotBackdrop_,false);
        animation_.enable(tick,area_->root,false);
        shotBackdrop_=world.find("Map/"+std::to_string(a.model));
        animation_.enable(tick,*shotBackdrop_,true);
        return;
    case A::Eye:
        shotCamera_=world.find("StoryCamera");
        animation_.positionCurve(tick,*shotCamera_,a.a,a.b,a.duration);return;
    case A::Wall:animation_.enable(tick,world.find(a.path),a.replace,true);return;
    case A::Lens:
        animation_.cameraParameter(tick,world.find("StoryCamera"),scene::LensProperty(a.model),a.a[0],a.a[1],
                                   a.replace?std::optional<float>(a.a[2]):std::nullopt);
        return;
    case A::Cut:
    case A::Camera:{
        const auto eye=world.find("StoryCamera");
        shotCamera_=eye;
        animation_.position(tick,eye,a.a);
        animation_.position(tick,world.find("StoryAim"),a.b);
        if(a.kind==A::Cut)return;
        animation_.cameraParameter(tick,eye,scene::LensProperty::Scale,a.scale,0);
        animation_.cameraParameter(tick,eye,scene::LensProperty::Zoom,a.zoom,0);
        return;
    }
    case A::Rail:shotCamera_.reset();return;
    case A::Aim:animation_.positionCurve(tick,world.find("StoryAim"),a.a,a.b,a.duration);return;
    case A::Pan:move(world.find("StoryCamera"));return;
    case A::Look:move(world.find("StoryAim"));return;
    default:break;
    }
    const auto node=world.find("Actor/"+std::to_string(a.actor&65535)+":"+std::to_string(a.actor>>16));
    switch(a.kind){
    case A::Show:
        if(shotProps_.insert(node).second){
            animation_.selectModel(tick,node,a.model);
            animation_.opacity(tick,node,1);
        }
        animation_.enable(tick,node,true);
        break;
    case A::Place:
        if(auto i=shotDrops_.find(node);i!=shotDrops_.end()){
            auto& drop=i->second;
            if(drop.tick==tick&&a.duration>0&&a.b[1]>animation_.localPosition(node,tick)[1]){
                drop.floor=a.b[1];drop.duration=a.duration;
                const auto prefix=world.nodes[node].name+"/";
                for(size_t n=0;n<world.nodes.size();++n)
                    if(n==node||world.nodes[n].name.starts_with(prefix))drop.nodes.push_back(n);
            }else shotDrops_.erase(i);
        }
        // As for ScriptOp::Position, an instantaneous cut moves both
        // dynamics samples along with the actor. Child offsets and paths
        // aren't world-space jumps and must keep their normal simulation.
        if(placedRoot_&&!a.duration&&!a.linear&&animation_.attachmentParent(node,tick)<0){
            const auto old=animation_.localPosition(node,tick);
            placedRoot_(node,{a.b[0]-old[0],a.b[1]-old[1],a.b[2]-old[2]});
        }
        move(node);break;
    case A::Rotate:
        // Field stage tables retain the disc's 0x2d body angles. As in
        // native_aim.command for story bytecode, native roll has the opposite
        // sign. Convert before parenting so detach inherits the same pose.
        animation_.rotation(tick,node,{a.a[0],a.a[1],-a.a[2]});
        break;
    case A::Visible:animation_.enable(tick,node,a.replace);break;
    case A::TurnTo:
        animation_.turnTo(tick,node,world.find("Actor/"+std::to_string(a.model)+":0"),0,a.speed,a.blend,
                          a.duration==65535?-1:a.duration);
        break;
    case A::Expression:case A::EyeTarget:case A::EyeTrack:case A::EyeResume:{
        const auto& key=world.nodes[node].name;
        shotFaces_.insert(animation_.poseOwner(node));
        if(a.kind==A::Expression)faces_.request(key,a.facial.preset,a.facial.blink,a.facial.mouth,a.speed*.5f);
        else if(a.kind==A::EyeTarget)faces_.eyes(key,a.a[0],a.a[1],a.speed);
        else if(a.kind==A::EyeTrack)faces_.trackEyes(key);
        else faces_.resumeEyes(key);
        break;
    }
    case A::Head:case A::Face:case A::Gaze:{
        shotAim_=true;
        scene::AimRequest r;
        if(a.kind==A::Gaze){
            r.smooth=a.replace;
            r.duration=a.duration==65535?-1:a.duration;
        }
        if(a.kind==A::Face||(a.kind==A::Gaze&&a.model)){
            r.kind=scene::AimKind::Node;
            auto target=world.find("Actor/"+std::to_string(a.model)+":0");
            r.target=animation_.aim().lookNode(animation_.poseOwner(target));
        }else{
            r.kind=scene::AimKind::Angles;r.pitch=a.a[0];r.yaw=a.a[1];
        }
        animation_.aim().request(tick,animation_.poseOwner(node),r);
        break;
    }
    case A::TurnRate:animation_.seedTurnRate(node,a.speed);break;
    case A::Turn:
        animation_.turn(tick,node,a.a,a.speed,a.blend);
        break;
    case A::MovePoint:{
        // SC28 explicit point speed is independent of root motion, with no
        // heading write or gait request. Capture the live mark at launch.
        const auto from=animation_.localPosition(node,tick);
        const float span=std::hypot(planar(from,a.b),from[1]-a.b[1])/a.speed;
        if(span>0)animation_.positionKeys(tick,node,{{span,a.b,{},{}}},true,scene::PathTangents::Linear);
        else animation_.position(tick,node,a.b);
        break;
    }
    case A::Floor:
        if(a.replace)shotGrounded_.insert(node);
        else shotGrounded_.erase(node);
        break;
    case A::Tether:{
        const auto lead=world.find("Actor/"+std::to_string(a.model&65535)+":"+std::to_string(a.model>>16));
        shotTethers_[node]={lead,a.scale,a.speed,a.turn};
        break;
    }
    case A::Route:
        if(node==actor_)shotPlayerMotion_=true;
        animation_.prepareWaypoints(tick,a.path);
        animation_.startWaypoints(tick,node);
        break;
    case A::StopRoute:
        // The next pose can be set on this same tick. Stop the follower
        // before replacing its motion, or it will keep writing the root.
        animation_.stopWaypoints(tick,node);
        break;
    case A::State:case A::StateBlend:{
        if(node==actor_)shotPlayerMotion_=true;
        scene::MotionStateRequest request{a.model==3?"walk":"idle",a.replace,a.travel,a.turn};
        if(a.kind==A::StateBlend)request.blend=a.blend;
        animation_.requestMotionState(tick,a.path,request);
        break;
    }
    case A::Attach:{
        shotDrops_.erase(node);
        const int previous=animation_.attachmentParent(node,tick);
        const auto next=world.find(a.path);
        if(previous>=0&&size_t(previous)!=next&&shotProps_.contains(node)){
            // EVD replaces the parent and local grip in one tick. Capture
            // the outgoing pose before either changes. Initial pickups and
            // detach/drop commands are not hand-to-hand transfers.
            auto frame=animation_.evaluate(tick);
            blendPropTransfers(frame,tick);
            propTransfers_.erase(node);
            if(frame.nodes.at(node).visible){
                PropTransfer swap{tick,frame.hierarchy.at(node),{node}};
                const auto prefix=world.nodes[node].name+"/";
                for(size_t n=0;n<world.nodes.size();++n)
                    if(world.nodes[n].name.starts_with(prefix))swap.nodes.push_back(n);
                propTransfers_.emplace(node,std::move(swap));
            }
        }
        animation_.attach(tick,node,next,false);break;
    }
    case A::Detach:
        propTransfers_.erase(node);
        if(shotProps_.contains(node)&&animation_.attachmentParent(node,tick)>=0)
            shotDrops_[node]=ShotDrop{tick};
        animation_.attach(tick,node,{},true);break;
    case A::Fade:shotFades_[node]={tick,a.first,a.last,a.duration};break;
    case A::Grow:animation_.scaleCurve(tick,node,a.a,a.b,a.duration);break;
    case A::Wait:shotWaits_.insert(node);break;
    case A::Idle:animation_.requestMotionState(tick,a.path,{"idle",a.replace});break;
    case A::Clip:{
        if(node==actor_)shotPlayerMotion_=true;
        scene::MotionRequest r;
        r.first=a.first;r.last=a.last;r.blend=a.blend;r.speed=a.speed;
        r.replace=a.replace;r.repeats=a.repeats;r.rootTranslation=a.travel;r.rootRotation=a.turn;
        animation_.requestMotion(tick,a.path,r);
        break;
    }
    default:throw std::runtime_error("Unsupported field shot command");
    }
}
void FieldPlayer::advanceShotMovement(uint64_t tick){
    // The source tests background contact after root motion. Use the current
    // surface on slopes, without changing XZ or triggering field contacts.
    auto floor=[&](size_t node,scene::Vec3 p){
        if(shotBackdrop_||!shotGrounded_.contains(node))return p;
        if(area_->mesh.contains(p)){
            const auto y=area_->mesh.move(p,{})[1];
            if(std::abs(y-p[1])<32.f)p[1]=y;
        }else{
            // SC2F can follow RLF support outside the player perimeter.
            // Restrict those extra triangles to a single cinematic only.
            auto edge=[&](scene::Vec3 a,scene::Vec3 b){
                return (b[0]-a[0])*(p[2]-a[2])-(b[2]-a[2])*(p[0]-a[0]);
            };
            float nearest=32.f,height=p[1];
            for(const auto& [a,b,c]:shotApron_){
                const float u=edge(b,c),v=edge(c,a),w=edge(a,b);
                if(u<0||v<0||w<0||u+v+w<1e-5f)continue;
                const float y=(u*a[1]+v*b[1]+w*c[1])/(u+v+w);
                if(const float delta=std::abs(y-p[1]);delta<nearest){nearest=delta;height=y;}
            }
            p[1]=height;
        }
        return p;
    };
    for(const auto node:shotGrounded_){
        if(shotTethers_.contains(node)||animation_.attachmentParent(node,tick)>=0)continue;
        const auto original=animation_.localPosition(node,tick);
        const auto p=floor(node,original);
        if(original!=p)animation_.position(tick,node,p);
    }
    for(const auto& [node,line]:shotTethers_){
        // SC2A connects two roots, not a rigid parent transform. In radius
        // mode a reversing lead can leave slack, and in follow mode a rate
        // applies once per frame, even during dialogue and camera waits.
        const auto target=animation_.localPosition(line.lead,tick);
        const auto original=animation_.localPosition(node,tick);
        const float length=std::hypot(planar(target,original),target[1]-original[1]);
        if(length<1e-5f)continue;
        const float radius=line.pullOnly?std::min(line.radius,length):line.radius;
        const float step=(1-radius/length)*line.gain;
        scene::Vec3 p=original;
        for(size_t i=0;i<3;++i)p[i]+=(target[i]-p[i])*step;
        p=floor(node,p);
        if(original!=p)animation_.position(tick,node,p);
        if(line.pullOnly){
            const float yaw=std::atan2(target[0]-p[0],target[2]-p[2]);
            const float pitch=std::atan2(p[1]-target[1],planar(target,p));
            animation_.rotation(tick,node,{pitch,yaw,0});
        }
    }
}
void FieldPlayer::stageTick(uint64_t tick,bool textClosed){
    const auto* shot=earth_.shot(cue_);
    if(!shot)return;
    std::erase_if(propTransfers_,[&](const auto& pair){
        return tick>=pair.second.tick+PropTransfer::duration;
    });
    std::erase_if(shotDrops_,[&](const auto& pair){
        const auto& [node,drop]=pair;
        return tick>drop.tick+drop.duration&&animation_.turnComplete(node);
    });
    // An EVD wait suspends script time, not motion time. Test the owning
    // controller once per simulation tick, even if Confirm is pressed too.
    if(tick==shotPause_)return;
    auto run=[&](const auto& actions,uint64_t& start){
        using A=EarthStory::StageAction;
        while(shotStep_<actions.size()&&actions[shotStep_].at<=tick-start){
            const auto& a=actions[shotStep_];
            if(a.kind==A::WaitText){
                // The first interval is part of the authored shot. Poll
                // on that same cadence, even with an early acknowledgement.
                if(shotPoll_==UINT64_MAX)shotPoll_=tick;
                const auto waited=tick-shotPoll_;
                const bool acknowledged=(textClosed||closingShot_)&&waited%a.period==0;
                if(waited<a.timeout&&!acknowledged){
                    ++start;shotPause_=tick;
                    break;
                }
                shotPoll_=UINT64_MAX;
            }else if(a.kind==A::WaitCamera){
                const auto& world=animation_.scene();
                if(!animation_.positionComplete(world.find("StoryCamera"),tick)||
                   !animation_.positionComplete(world.find("StoryAim"),tick)){
                    ++start;shotPause_=tick;
                    break;
                }
            }else if(a.kind==A::WaitMotion||a.kind==A::WaitTurn||a.kind==A::WaitPath){
                const auto node=animation_.scene().find("Actor/"+std::to_string(a.actor)+":0");
                if(!(a.kind==A::WaitMotion?animation_.eventMotionReady(node,tick):
                    a.kind==A::WaitTurn?animation_.turnComplete(node):animation_.waypointsComplete(node))){
                    ++start;shotPause_=tick;
                    break;
                }
            }else stageAction(tick,a);
            ++shotStep_;
        }
        // StoryScene updates head tracking once, after the tick's root
        // motion has advanced. Continuous shots need no work until a gaze.
        if(shotAim_&&tick%300==0)animation_.aim().trimFieldHistory();
        return shotPause_!=tick;
    };
    const auto elapsed=tick-shotStart_;
    if(!shotClose_){
        holdingShot_=elapsed<shot->lead;
        if(!run(shot->start,shotStart_))return;
        if(closingShot_&&elapsed>=shot->lead+shot->release){
            // A held final loop is ready once its queued pickup/gesture
            // finishes; it must never wait for an infinite loop to end.
            for(auto id:shotWaits_)if(!animation_.eventMotionReady(id,tick))return;
            shotClose_=tick;shotStep_=0;
        }
    }
    if(shotClose_){
        const auto tail=tick-shotClose_;
        if(!run(shot->close,shotClose_))return;
        if(tail>=shot->tail){finishCue(tick);return;}
    }
    for(auto i=shotFades_.begin();i!=shotFades_.end();){
        const auto& f=i->second;
        const float fraction=std::min(1.f,float(tick-f.tick)/f.duration);
        animation_.opacity(tick,i->first,f.first+fraction*(f.last-f.first));
        if(fraction>=1)i=shotFades_.erase(i);
        else ++i;
    }
}
void FieldPlayer::skipScene(uint64_t tick){
    // Collapse only persistent commands from the remaining, selected
    // branch. Do not play skipped sounds, clips, dialogue or camera moves.
    // A stage can carry its score over a map change (the pub, for example).
    using A=EarthStory::StageAction;
    using S=EarthStory::StageAudio;
    std::map<uint32_t,S> score;
    bool resume=false;
    std::optional<scene::FieldEntry> landing;
    const auto* opening=earth_.shot(cue_);
    const bool foreignSet=shotBackdrop_.has_value();
    std::optional<float> yaw;
    earth_.seekEnd(cue_,progress_,[&](uint32_t cue){
        const auto& stage=earth_.stage(cue);
        if(!stage.empty()&&!foreignSet)landing=stage.at(1);
        const auto* shot=earth_.shot(cue);
        if(!shot)return;
        // Staged snapshots contain absolute marks, not animated turns.
        // Include the entire current shot here: a turn may already be
        // underway when the prompt opens, or have completed before it.
        for(const auto* list:{&shot->start,&shot->close})
            for(const auto& a:*list)if(a.actor==1){
                if(a.kind==A::Rotate||a.kind==A::Turn)yaw=a.a[1];
                if(a.kind==A::Route||a.kind==A::TurnTo)yaw.reset();
            }
        auto pending=[&](const auto& actions,size_t first){
            for(size_t i=first;i<actions.size();++i){
                const auto& a=actions[i];
                if(a.kind==A::Wall)stageAction(tick,a);
                if(a.kind!=A::Audio||a.audio.op==S::Effect)continue;
                if(a.audio.op==S::ResumeField)resume=true;
                else{
                    if(a.audio.op==S::Music)resume=false;
                    score[a.audio.source]=a.audio;
                }
            }
        };
        if(cue!=cue_||!shotClose_)pending(shot->start,cue==cue_?shotStep_:0);
        pending(shot->close,cue==cue_&&shotClose_?shotStep_:0);
    });
    for(const auto& [_,audio]:score)shotAudio_.push_back(audio);
    if(resume)shotAudio_.push_back({S::ResumeField});
    shotScreen_.reset();
    page_=0;pages_=1;
    // A borrowed map is scenery only. Never ground an actor using those
    // coordinates on the live map, even if their X/Z happen to overlap.
    if(foreignSet&&opening&&opening->continuous)landing=pose_;
    else if(landing&&yaw)landing->yaw=*yaw;
    finishCue(tick,landing?&*landing:nullptr);
}
void FieldPlayer::finishCue(uint64_t tick,const scene::FieldEntry* landing){
    const auto previous=cue_;
    cue_=earth_.advance(progress_);
    stageCue(tick,previous,landing);
    if(earth_.battle()){
        encounter_=earth_.battle();
        speaker_=nullptr;
        return;
    }
    if(!earth_.active())speaker_=nullptr;
    if(auto item=earth_.takeItem()){
        kick_.showItem(item,itemNames_.at(item));
        rewardAge_=rewardDelay_=0;
    }
    if(auto destination=earth_.takeTransfer()){
        if(earth_.takeWake()){
            // The party notice belongs to the outgoing event. Defer the
            // bundle switch until both the notice and roster change finish.
            check(!cue_&&!doors_.waitingForReply(),"Invalid overnight transfer");
            nextField_=destination;
            transferAt_=tick+12;
            return;
        }
        check(!cue_&&areas_.contains(destination->map),"Invalid story exit");
        if(doors_.waitingForReply()){
            // The event owns the original transfer, but it still has a
            // physical handle motion and a hinge wait after the final page.
            check(opening_&&opening_->map==destination->map&&opening_->point==destination->point,
                  "Door reply and entrance disagree");
            doors_.resumeEntry(tick,pose_);
            std::cout<<"field_door_reply_end tick="<<tick<<" target="<<opening_->map<<'\n';
        }else{
            pending_=destination;transferAt_=tick+12;
        }
    }
    if(auto point=earth_.takePose()){place(tick,*point);rail(tick);}
    if(!stagedScene()&&!pending_&&!encounter_)transport_.sync(animation_,tick,map(),progress_);
}
void FieldPlayer::updateObstacles(uint64_t tick,bool force){
    for(auto& obstacle:area_->obstacles){
        auto it=progress_.counters.find(FieldProgress::storyKey(obstacle.flag));
        const bool closed=it==progress_.counters.end()||!it->second;
        if(force||closed!=obstacle.closed)animation_.enable(tick,obstacle.node,closed,true);
        obstacle.closed=closed;
    }
}
void FieldPlayer::enter(uint32_t id,uint32_t point,uint64_t tick,std::optional<EventPlacement> placement){
    shotGrounded_.clear();
    shotTethers_.clear();
    shotApron_.clear();
    releaseShotFaces();
    if(!shotMasked_.empty())stageCast(tick,{});
    transport_.release(animation_,tick);
    vibration_.clear();
    if(shotAim_){animation_.aim().resetRequests();shotAim_=false;}
    challenges_.reset();
    speaker_=nullptr;
    shotCamera_.reset();
    area_=&areas_.at(id);
    entry_=point;
    kick_.reset();
    kick_.restore(animation_,tick,id,progress_.claimed);
    rewardDelay_=rewardAge_=0;
    // Bind residents, doors and the rail at the landing, before tick zero.
    // The arrival marker is still validated and carried in future saves.
    if(placement){
        area_->mesh.marker(point);
        check(area_->mesh.contains(placement->pose.position),"Event exits outside field");
        pose_=placement->pose;
    }else pose_=area_->mesh.entry(point);
    enterLift(tick);
    ladder_=nullptr;
    const auto& scene=animation_.scene();
    for(size_t n=0;n<scene.nodes.size();++n){
        const auto& node=scene.nodes[n];
        if(node.parent<0&&node.name.starts_with("Map/"))animation_.enable(tick,n,n==area_->root);
    }
    for(auto n:area_->hidden)animation_.enable(tick,n,false,true);
    updateObstacles(tick,true);
    for(const auto& p:landmarks_)animation_.enable(tick,p.actor,false);
    for(const auto& p:landmarks_)if(p.map==id){
        animation_.selectModel(tick,p.actor,p.model);
        animation_.position(tick,p.actor,p.pose.position);
        animation_.rotation(tick,p.actor,{0,p.pose.yaw,0});
        animation_.enable(tick,p.actor,true);
    }
    litFlag_=nullptr;
    for(const auto& [key,site]:sites_)if(site.model)animation_.enable(tick,site.owner,false);
    for(const auto& [key,site]:sites_)if(site.model&&key.first==id){
        animation_.selectModel(tick,site.owner,site.model);
        animation_.enable(tick,site.owner,true);
        animation_.position(tick,site.owner,site.placement.position);
        animation_.rotation(tick,site.owner,{0,site.placement.yaw,0});
        scene::MotionRequest loop;loop.repeats=-1;
        animation_.requestMotion(tick,site.flag+"1",loop);
    }
    if(!visits_)population_.bindResponses(kick_.responses());
    population_.enter(animation_,tick,area_->mesh,progress_,pose_.position);
    updateResidents(tick);
    for(auto& r:residents_)if(r.duties.empty()&&(r.map!=id||!talk_.active(r.cue,progress_)))animation_.enable(tick,r.actor,false);
    for(auto& r:residents_){
        if(!r.duties.empty()||r.map!=id||!talk_.active(r.cue,progress_))continue;
        animation_.selectModel(tick,r.actor,r.model);
        animation_.enable(tick,r.actor,true);
        // Placements are world-space, including on a return visit. Remove
        // the old parent before positioning an actor shared between rooms.
        if(animation_.attachmentParent(r.actor,tick)>=0)animation_.attach(tick,r.actor,{},false);
        animation_.position(tick,r.actor,r.position);
        animation_.rotation(tick,r.actor,{0,r.yaw,0});
        // Resident op 26:34 preserves that pose relative to the moving
        // support. The seated loop keeps its own clock and skeletal tracks.
        if(r.support)animation_.attach(tick,r.actor,r.support,true);
        scene::MotionRequest loop;loop.repeats=-1;
        animation_.requestMotion(tick,r.motion,loop);
    }
    animation_.position(tick,actor_,pose_.position);
    animation_.rotation(tick,actor_,{0,pose_.yaw,0});
    action_="idle";
    animation_.requestMotionState(tick,graph_,{action_,true});
    if(visits_)doors_.arrive(animation_,tick,id,point);
    doors_.automatic(animation_,tick,area_->mesh,pose_.position,progress_,true);
    rail(tick);
    doorArmed_=!area_->mesh.exit(area_->mesh.trigger(pose_.position));
    arrived_=tick;++visits_;arrivalClockHoldUntil_=0;
    if(!placement||!placement->sameMap){
        if(startFieldEvent(0))stageCue(tick,0);
        else if(visits_>1)calendarEvent(tick,FieldCalendar::Source::Arrival);
    }
    if(!stagedScene())transport_.sync(animation_,tick,id,progress_);
    std::cout<<"field_enter map="<<id<<" point="<<point<<" tick="<<tick<<" x="<<pose_.position[0]<<" z="<<pose_.position[2]<<" camera="<<area_->camera<<" rail="<<bool(area_->aimKeys)<<'\n';
}
namespace {
// The field camera tracks the actor's root, not a point on one world
// axis. In particular, two doors on a bend may share almost the same Z.
// 2c05f0 -> 2bf790: bracket the nearest target key and recursively
// refine the nearest of ten equally spaced times inside that bracket.
float nearestRailTime(const scene::Channel& track,const scene::Vec3& position){
    const auto& keys=track.keys;
    auto distance2=[](const scene::Vec3& a,const scene::Vec3& b){
        const float x=a[0]-b[0],y=a[1]-b[1],z=a[2]-b[2];
        return x*x+y*y+z*z;
    };
    size_t nearest=0;
    float best=distance2(keys.front().value,position);
    for(size_t i=1;i<keys.size();++i){
        const auto cost=distance2(keys[i].value,position);
        if(cost<best){nearest=i;best=cost;}
    }
    float lo=keys[nearest?nearest-1:0].time,hi=keys[std::min(nearest+1,keys.size()-1)].time;
    float winner=keys[nearest].time;
    for(int pass=0;pass<20&&hi>lo;++pass){
        std::array<float,10> times;
        std::array<scene::Vec3,10> points;
        size_t pick=0;
        for(size_t i=0;i<10;++i){
            times[i]=std::lerp(lo,hi,float(i)/9);
            points[i]=scene::sample(track,times[i]);
            if(!i||distance2(points[i],position)<distance2(points[pick],position))pick=i;
        }
        winner=times[pick];
        const size_t left=pick?pick-1:0,right=std::min(pick+1,size_t(9));
        lo=times[left];hi=times[right];
        if(hi-lo<.08f&&distance2(points[left],points[right])<.16f)break;
    }
    return winner;
}
}
std::optional<float> FieldPlayer::Area::Selector::height(scene::Vec3 p)const{
    const auto cross=[](scene::Vec3 u,scene::Vec3 v,scene::Vec3 w){
        return (double(v[0])-u[0])*(w[2]-u[2])-(double(v[2])-u[2])*(w[0]-u[0]);
    };
    const double area=cross(a,b,c);
    if(std::abs(area)<1e-6)return {};
    const double x=cross(b,c,p)/area,y=cross(c,a,p)/area,z=1-x-y;
    if(std::min({x,y,z})< -1e-6)return {};
    return float(a[1]*x+b[1]*y+c[1]*z);
}
void FieldPlayer::loadFieldCameras(const AssetProfiles& assets){
    std::ifstream in(assets.resolve("Config/field-cameras.txt").path);
    std::string magic;unsigned count;
    check(bool(in>>magic>>count)&&magic=="RADIATA_FIELD_CAMERAS_V1"&&count&&count<=65535,"Invalid camera regions");
    const auto& nodes=animation_.scene().nodes;
    while(count--){
        unsigned map,camera,frames;
        check(bool(in>>map>>camera>>frames)&&areas_.contains(map)&&camera&&camera<=255&&frames<=255,
              "Invalid field camera selector");
        auto& a=areas_.at(map);
        const auto name="Map/"+std::to_string(map)+"/RailCam"+(camera<10?"0":"")+std::to_string(camera)+"@";
        const auto found=std::find_if(a.rails.begin(),a.rails.end(),[&](auto& rail){
            return nodes[rail.camera].name.starts_with(name);
        });
        check(found!=a.rails.end(),"Missing selected field rail");
        // 2bfda0: RLF2 group 2 contact +0x18: low byte = rail, byte 2
        // = blend time. Zero means sixty native ticks; 255 means hard cut.
        Area::Selector zone{size_t(found-a.rails.begin()),frames==255?0:frames?frames:60};
        for(auto point:{&zone.a,&zone.b,&zone.c})for(float& x:*point)
            check(bool(in>>x)&&std::isfinite(x)&&std::abs(x)<1e7f,"Invalid camera triangle");
        a.selectors.push_back(zone);
    }
    check(!(in>>magic),"Trailing camera selector data");
}
void FieldPlayer::rail(double at,bool follow){
    railRoot_=pose_.position;
    auto& a=*area_;
    const auto& nodes=animation_.scene().nodes;
    const auto active=a.camera;
    unsigned duration=60;
    if(!follow)transition_={};
    if(a.rails.size()>1){
        const Area::Rail* selected=nullptr;
        float closest=1e30f;
        // The rail identifier is a property of a camera footprint, not a
        // nearest point on the lens curve. Compare height on overlapping
        // surfaces. A gap between regions keeps the last active selector.
        for(const auto& zone:a.selectors)if(auto y=zone.height(railRoot_)){
            const float distance=std::abs(*y-railRoot_[1]);
            if(distance>=closest)continue;
            closest=distance;selected=&a.rails[zone.rail];duration=zone.ticks;
        }
        if(!selected&&(!follow||a.selectors.empty())){
            for(const auto& r:a.rails){
                const auto target=r.aim?scene::sample(*r.aim,nearestRailTime(*r.aim,railRoot_)):nodes[r.target].position;
                const auto cost=std::hypot(planar(target,railRoot_),target[1]-railRoot_[1]);
                if(cost>=closest)continue;
                closest=cost;selected=&r;
            }
        }
        if(selected){
            a.camera=selected->camera;a.target=selected->target;
            a.eyeKeys=selected->eye;a.aimKeys=selected->aim;
            a.authoredNear=nodes[a.camera].nearPlane;
        }
    }
    RailPose view{nodes[a.camera].position,nodes[a.target].position,nodes[a.camera].fov,a.authoredNear};
    auto& eye=view.eye;auto& aim=view.aim;
    if(a.aimKeys){
        const float time=nearestRailTime(*a.aimKeys,railRoot_);
        if(a.eyeKeys)eye=scene::sample(*a.eyeKeys,time);
        aim=scene::sample(*a.aimKeys,time);
    }
    auto& blend=transition_;
    if(follow&&active!=a.camera){
        blend.first=blend.current;blend.start=at;blend.ticks=duration;
    }
    // 2bf530 / 2bf2d0: two zero-tangent endpoints drive the transition
    // clock. Retarget on every step and allow reversal during a blend.
    if(blend.ticks){
        const float u=float(std::clamp((at-blend.start)/blend.ticks,0.,1.));
        const float t=u*u*(3-2*u);
        for(unsigned i=0;i<3;++i){
            eye[i]=std::lerp(blend.first.eye[i],eye[i],t);
            aim[i]=std::lerp(blend.first.aim[i],aim[i],t);
        }
        view.fov=std::lerp(blend.first.fov,view.fov,t);
        view.nearPlane=std::lerp(blend.first.nearPlane,view.nearPlane,t);
        if(u>=1)blend.ticks=0;
    }
    if(a.aimKeys||!a.selectors.empty()){
        animation_.position(at,a.camera,eye);animation_.position(at,a.target,aim);
        if(a.rails.size()>1&&(!follow||active!=a.camera||blend.current.fov!=view.fov))
            animation_.cameraFov(at,a.camera,view.fov);
    }
    blend.current=view;
    const float d=planar(eye,aim);check(d>0,"Vertical field camera has no input plane");
    forward_={(aim[0]-eye[0])/d,0,(aim[2]-eye[2])/d};
    // The current field volumes use fixed cameras, rigid static owners
    // and instantaneous transitions. Sample on entry or rail movement.
    if(area_->occlusion&&(!area_->occlusion->ticks()||a.aimKeys))
        area_->occlusion->step(animation_.evaluate(at),scene::sourceCameraWorld(eye,aim));
}
float cinematicNear(const scene::Scene& scene,const scene::Frame& frame,size_t camera,size_t root){
    // Event viewport is 576 source units wide. Projector distance
    // divided by 16 is independent of the PC window resolution.
    float nearZ=18.f/std::tan(frame.cameraFov.at(camera)*.5f);
    // A room can be exported as a single draw. For a close wall
    // crossing, clip through its front surface rather than hiding the
    // draw (which would also remove the wall behind the actors).
    using namespace DirectX;
    auto point=[&](size_t n){const auto& m=frame.nodes[n].world;return XMVectorSet(m[12],m[13],m[14],1);};
    const auto eye=point(camera),aim=point(scene.nodes[camera].cameraTarget);
    const float reach=XMVectorGetX(XMVector3Length(aim-eye));
    const float limit=std::min(reach*.62f,nearZ*1.8f);
    if(limit<=nearZ)return nearZ;
    for(size_t i=root+1;i<scene.nodes.size()&&scene.nodes[i].parent>=0;++i){
        const auto& node=scene.nodes[i];
        if(!frame.nodes[i].visible||node.mesh<0)continue;
        const auto& mesh=scene.meshes[node.mesh];
        if(!mesh.bones.empty())continue;
        const auto world=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(frame.nodes[i].world.data()));
        if(std::abs(XMVectorGetX(XMMatrixDeterminant(world)))<1e-10f)continue;
        const auto inv=XMMatrixInverse(nullptr,world);
        const auto from=XMVector3TransformCoord(eye,inv);
        const auto to=XMVector3TransformCoord(aim,inv);
        const auto direction=XMVector3Normalize(to-from);
        const float scale=reach/XMVectorGetX(XMVector3Length(to-from));
        auto vertex=[&](size_t j){const auto& v=mesh.vertices[mesh.indices[j]].position;return XMVectorSet(v[0],v[1],v[2],1);};
        for(size_t j=0;j+2<mesh.indices.size();j+=3){
            const auto a=vertex(j),b=vertex(j+1),c=vertex(j+2);
            float t;
            if(!TriangleTests::Intersects(from,direction,a,b,c,t)||t*scale>=limit)continue;
            const auto normal=XMVector3Normalize(XMVector3Cross(XMVector3TransformNormal(b-a,world),XMVector3TransformNormal(c-a,world)));
            if(std::abs(XMVectorGetY(normal))<.6f)nearZ=std::max(nearZ,t*scale+2.f);
        }
    }
    return nearZ;
}
float FieldPlayer::fieldNear(const scene::Frame& frame)const{
    if(shotCamera_&&earth_.scriptedRoom()&&!frame.cameraFov.empty()){
        return cinematicNear(animation_.scene(),frame,*shotCamera_,area_->root);
    }
    if(shotCamera_)return authoredShotNear_;
    return transition_.ticks?transition_.current.nearPlane:area_->authoredNear;
}
// A prop released into a downward placement can finish turning after the
// pivot reaches its destination. Support the lowest visible rim in Y-down
// space without changing either EVD curve, the hand pose or the shot clock.
void FieldPlayer::supportDroppedProps(scene::Frame& frame)const{
    for(const auto& [root,drop]:shotDrops_){
        if(drop.nodes.empty()||!frame.nodes[root].visible)continue;
        const auto& scene=animation_.scene();
        float lift=0;
        for(auto n:drop.nodes){
            const auto mesh=scene.nodes[n].mesh;
            if(mesh<0||!frame.nodes[n].visible)continue;
            const auto& m=frame.nodes[n].world;
            for(const auto& v:scene.meshes[mesh].vertices){
                const auto& a=v.position;
                lift=std::max(lift,a[0]*m[1]+a[1]*m[5]+a[2]*m[9]+m[13]-drop.floor);
            }
        }
        if(lift>0)for(auto n:drop.nodes){
            frame.nodes[n].world[13]-=lift;
            frame.hierarchy[n][13]-=lift;
        }
    }
}
void FieldPlayer::blendPropTransfers(scene::Frame& frame,double tick)const{
    using namespace DirectX;
    // Render-only: keep ownership, event polling and the sound on the
    // authored tick. Ease to the live receiving socket, not a frozen target.
    auto read=[](const scene::Matrix& m){
        return XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(m.data()));
    };
    for(const auto& [root,swap]:propTransfers_){
        const float u=float((tick-swap.tick)/PropTransfer::duration);
        if(u<0||u>=1||!frame.nodes.at(root).visible)continue;
        const auto from=read(swap.outgoing),to=read(frame.hierarchy.at(root));
        XMVECTOR s0,q0,p0,s1,q1,p1;
        if(!XMMatrixDecompose(&s0,&q0,&p0,from)||!XMMatrixDecompose(&s1,&q1,&p1,to)||
           std::abs(XMVectorGetX(XMMatrixDeterminant(to)))<1e-8f)continue;
        const float weight=u*u*(3-2*u);
        const auto pose=XMMatrixAffineTransformation(XMVectorLerp(s0,s1,weight),XMVectorZero(),
                            XMQuaternionSlerp(q0,q1,weight),XMVectorLerp(p0,p1,weight));
        const auto delta=XMMatrixInverse(nullptr,to)*pose;
        auto apply=[&](scene::Matrix& m){
            XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(m.data()),read(m)*delta);
        };
        for(auto n:swap.nodes){
            apply(frame.nodes[n].world);
            apply(frame.hierarchy[n]);
        }
    }
}
void FieldPlayer::applyCameraVibration(scene::Frame& frame,double tick)const{
    // Add offsets to a render copy after evaluating the authored tracks.
    // Drawing twice, pausing or crossing a cut must not advance the phase.
    const auto offsets=vibration_.sample(tick);
    if(!offsets.active)return;
    const auto eye=camera();
    auto translate=[&](size_t n,const scene::Vec3& d){
        for(unsigned axis=0;axis<3;++axis){
            frame.nodes.at(n).world[12+axis]+=d[axis];
            frame.hierarchy.at(n)[12+axis]+=d[axis];
        }
    };
    translate(eye,offsets.eye);
    translate(animation_.scene().nodes.at(eye).cameraTarget,offsets.target);
}
void FieldPlayer::applyFacing(scene::Frame& frame)const{
    if(shotCamera_&&(area_->scriptedArrival||earth_.scriptedRoom())&&stagedScene()){
        // A reverse angle may put the eye behind a gate panel. Remove
        // obstructing map draws for this frame only, not the whole map
        // or the cast. Test in mesh space so this works on moving doors.
        using namespace DirectX;
        const auto& scene=animation_.scene();
        auto point=[&](size_t node){
            const auto& p=frame.nodes.at(node).world;
            return XMVectorSet(p[12],p[13],p[14],1);
        };
        const auto eye=point(*shotCamera_),aim=point(scene.nodes[*shotCamera_].cameraTarget);
        const auto reach=XMVectorGetX(XMVector3Length(aim-eye));
        if(earth_.scriptedRoom()){
            const float plane=18.f/std::tan(frame.cameraFov.at(*shotCamera_)*.5f);
            const auto axis=XMVector3Normalize(aim-eye);
            // A close foreground actor intersecting the projector must
            // not leave a disembodied patch of armour over a reverse shot.
            // Keep the rig live (including any hand attachment).
            for(auto [root,end]:portraitRoots_){
                if(!frame.nodes[root].visible||!partyPortraits_.contains(root))continue;
                const auto d=point(root)-eye;
                const float depth=XMVectorGetX(XMVector3Dot(axis,d));
                const float x=XMVectorGetX(d),z=XMVectorGetZ(d);
                if(reach<=plane*3||depth>=plane*2||x*x+z*z>=plane*plane*4)continue;
                for(size_t n=root;n<end;++n)frame.nodes[n].visible=false;
            }
        }
        if(area_->scriptedArrival&&reach>100.f)for(size_t i=0;i<scene.nodes.size();++i){
            const auto& node=scene.nodes[i];
            if(!frame.nodes[i].visible||node.mesh<0||!node.name.starts_with("Map/"))continue;
            const auto& mesh=scene.meshes[node.mesh];
            if(!mesh.bones.empty())continue;
            const auto world=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(frame.nodes[i].world.data()));
            if(std::abs(XMVectorGetX(XMMatrixDeterminant(world)))<1e-10f)continue;
            const auto inv=XMMatrixInverse(nullptr,world);
            const auto from=XMVector3TransformCoord(eye,inv),target=XMVector3TransformCoord(aim,inv);
            const auto ray=XMVector3Normalize(target-from);
            const float length=XMVectorGetX(XMVector3Length(target-from));
            auto vertex=[&](size_t j){
                const auto& p=mesh.vertices[mesh.indices[j]].position;
                return XMVectorSet(p[0],p[1],p[2],1);
            };
            for(size_t j=0;j+2<mesh.indices.size();j+=3){
                const auto a=vertex(j),b=vertex(j+1),c=vertex(j+2);
                float hit;
                if(!TriangleTests::Intersects(from,ray,a,b,c,hit)||hit>=.85f*length)continue;
                const auto normal=XMVector3Normalize(XMVector3Cross(
                    XMVector3TransformNormal(b-a,world),XMVector3TransformNormal(c-a,world)));
                if(std::abs(XMVectorGetY(normal))>.6f)continue;
                if(frame.geometryOpacity.empty())frame.geometryOpacity.assign(frame.nodes.size(),1);
                frame.geometryOpacity[i]=0;
                break;
            }
        }
    }
    if(area_->occlusion){
        if(frame.geometryOpacity.empty())frame.geometryOpacity.assign(frame.nodes.size(),1);
        const auto& opacity=area_->occlusion->opacities();
        for(size_t i=0;i<opacity.size();++i)frame.geometryOpacity[i]*=opacity[i];
    }
    RoomFacing::apply(area_->facing,frame,camera());
}
std::vector<RoomFacing> RoomFacing::read(std::istream& facing,const scene::Scene& world){
    std::string magic;unsigned faces;
    check(bool(facing>>magic>>faces)&&magic=="RADIATA_FIELD_FACING_V1"&&faces<=world.nodes.size(),"Invalid facing catalog");
    std::vector<RoomFacing> entries;
    for(unsigned i=0;i<faces;++i){
        std::string mesh,owner;unsigned fade;
        check(bool(facing>>std::quoted(mesh)>>std::quoted(owner)>>fade)&&fade<2,"Invalid facing selector");
        const auto index=world.find(mesh),anchor=world.find(owner);
        check(mesh.starts_with("Map/")&&(index==anchor||world.nodes[index].parent==anchor),"Invalid facing owner");
        entries.push_back({index,anchor,fade!=0});
    }
    return entries;
}
void RoomFacing::apply(const std::vector<RoomFacing>& parts,scene::Frame& frame,size_t camera){
    if(parts.empty())return;
    if(frame.geometryOpacity.empty())frame.geometryOpacity.assign(frame.nodes.size(),1);
    // FSS visibility selectors: the owner's local +Z is the visible
    // side. Door leaves may inherit their frame's facing even while open.
    const auto& eye=frame.hierarchy.at(camera);
    for(const auto& part:parts){
        // The facing plane belongs to the drawable, including its local
        // geometry offset (e.g. the underside projection in the small tower).
        // Attached pieces still follow the owning drawable, not their own pivot.
        const auto& matrix=frame.nodes[part.owner].world;
        float distance=0,length=0,dot=0;
        for(int j=0;j<3;++j){
            const float ray=eye[12+j]-matrix[12+j];
            distance+=ray*ray;length+=matrix[8+j]*matrix[8+j];dot+=ray*matrix[8+j];
        }
        const float factor=dot<=0?0.f:!part.fade?1.f:std::min(1.f,4*dot/std::sqrt(distance*length));
        frame.geometryOpacity[part.mesh]*=factor;
    }
}
FieldInput FieldPlayer::direction(float dx,float dz)const{
    const float length=std::max(1.f,std::hypot(dx,dz));
    return {(dx*forward_[2]-dz*forward_[0])/length,-(dx*forward_[0]+dz*forward_[2])/length,false};
}
void FieldPlayer::place(uint64_t tick,scene::FieldEntry pose){
    pose_=pose;
    animation_.position(tick,actor_,pose_.position);
    animation_.rotation(tick,actor_,{0,pose_.yaw,0});
}
void FieldPlayer::restore(const FieldSave& s){
    check(s.map==map()&&entry_==s.point&&area_->mesh.contains(s.pose.position)&&
        sites_.contains({s.map,area_->mesh.interaction(s.pose.position)}),"Unavailable field save location");
    // beginField already constructed us with this journal. enter() may have
    // initialized newly discovered spawn pools for a legacy save; restoring
    // its original counters again would discard those seeds and exclusions.
    place(0,s.pose);
    doors_.automatic(animation_,0,area_->mesh,s.pose.position,progress_,true);
    rail(0);
}
void FieldPlayer::snapshot(FieldSave& s)const{
    s.map=map();s.point=entry_;s.pose=pose_;s.progress=progress_;
}
void FieldPlayer::leaveFlag(bool rest){
    if(!flag_||sleeping())return;
    if(rest&&!saveOnly()){
        sleep_=Approach;
        // EVD 800/5 applies the flag's own 30-tick alpha envelope,
        // separate from the full-screen night fade. The two contacts
        // share this owner. Never animate an unrelated default node.
        if(flag_->model)for(unsigned i=0;i<=30;++i)
            animation_.tint(updated_+i,flag_->owner,{1,1,1,1.f-i/30.f});
    }
    else flag_=nullptr;
}
void FieldPlayer::updateFlag(uint64_t tick){
    if(sites_.empty())return;
    // A save flag is a Confirm task. On Fort Helencia's approach, a wider
    // camera region precedes and fully covers the flag's activation area.
    const auto site=sites_.find({map(),area_->mesh.interaction(pose_.position)});
    const RestSite* next=site==sites_.end()?nullptr:&site->second;
    scene::MotionRequest loop;loop.repeats=-1;
    if(next!=litFlag_){
        if(litFlag_)animation_.requestMotion(tick,litFlag_->flag+"1",loop);
        litFlag_=next;igniteAt_=tick+3;
    }
    if(litFlag_&&tick==igniteAt_){
        animation_.requestMotion(tick,litFlag_->flag+"2",{});
        loop.replace=false;
        animation_.requestMotion(tick,litFlag_->flag+"3",loop);
    }
}
void FieldPlayer::loadLadders(const AssetProfiles& assets){
    std::ifstream input(assets.resolve("Config/escort-ladders.txt").path);
    std::string token;
    unsigned count;
    check(bool(input>>token>>count)&&token=="RADIATA_FIELD_LADDERS_V1"&&count<=1024,"Invalid ladder table");
    while(count--){
        uint32_t id,contact;Ladder l;
        check(bool(input>>id>>contact>>l.approach>>l.pivot>>l.landing>>l.item
             >>std::quoted(l.bank[0])>>std::quoted(l.bank[1])>>l.clips[0]>>l.clips[1]>>l.clips[2]
             >>l.blend>>l.repeats>>l.transfer.map>>l.transfer.point)
             &&areas_.contains(id)&&contact&&l.blend>=0&&l.blend<=30&&l.repeats>0&&l.repeats<100,
             "Invalid ladder binding");
        const auto& mesh=areas_.at(id).mesh;
        (void)mesh.entry(l.approach);
        (void)mesh.marker(l.pivot); // Authored at the edge, beyond the walk mesh.
        (void)mesh.entry(l.landing);
        const auto exit=mesh.exit(contact);
        check(exit?(exit->map==l.transfer.map&&exit->point==l.transfer.point):(!l.transfer.map&&!l.transfer.point),
              "Ladder transfer mismatch");
        for(const auto& key:l.bank)for(auto clip:l.clips)
            check(animation_.motionDuration(key+std::to_string(clip)).value_or(0)>0,"Missing ladder motion");
        check(ladders_.emplace(std::make_pair(id,contact),l).second,"Duplicate ladder contact");
    }
    check(!(input>>token),"Trailing ladder records");
}
bool FieldPlayer::useLadder(uint64_t tick){
    const auto found=ladders_.find({map(),area_->mesh.floorContact(pose_.position)});
    if(found==ladders_.end())return false;
    const auto& l=found->second;
    // US 2c90d0..2c92c8: 05.89/25a0 tests the direction towards a
    // point with a 45 x 2 degree half-angle, not the door's yaw.
    const auto& p=pose_.position;
    const auto q=area_->mesh.marker(l.pivot).position;
    if((q[0]-p[0])*std::sin(pose_.yaw)+(q[2]-p[2])*std::cos(pose_.yaw)<0)return false;
    // The map's conditional barriers govern access. Neither standing on
    // a contact nor completing a climb changes the mission journal.
    ladder_=&l;
    ladderPhase_=LadderPhase::Approach;
    ladderTick(tick);
    return true;
}
void FieldPlayer::ladderTick(uint64_t tick){
    const auto& l=*ladder_;
    switch(ladderPhase_){
    case LadderPhase::Approach:
        if(walkTo(tick,area_->mesh.entry(l.approach)))ladderPhase_=LadderPhase::Mount;
        return;
    case LadderPhase::Mount:
        if(!walkTo(tick,area_->mesh.marker(l.pivot)))return;
        // Queue the authored MoveBox tracks. The same playback clock
        // advances the hand poses, vertical travel and repeated rungs.
        for(unsigned i=0;i<3;++i){
            scene::MotionRequest m;
            m.replace=i==0;m.blend=i==0?l.blend:0;
            m.repeats=i==1?l.repeats:0;
            m.rootTranslation=true;m.blendTranslation=false;
            // 02.00/02 skips over the first load on equality (US
            // 2ca180 -> 2c9fd0 -> 2ca250), not on a failed comparison.
            animation_.requestMotion(tick,l.bank[equippedItem_==l.item?1:0]+std::to_string(l.clips[i]),m);
        }
        ladderPhase_=LadderPhase::Traverse;
        action_="climb";
        return;
    case LadderPhase::Traverse:
        pose_.position=animation_.localPosition(actor_,tick);
        if(animation_.ownedDirectMotions(actor_))return;
        ladderPhase_=LadderPhase::Leave;
        return;
    case LadderPhase::Leave:
        if(!walkTo(tick,area_->mesh.entry(l.landing)))return;
        ladder_=nullptr;
        action_="idle";animation_.requestMotionState(tick,graph_,{action_,true});
        // Some paired events also transfer across maps. Never create a
        // pending handoff to an area outside the active scene bundle.
        if(l.transfer.map&&areas_.contains(l.transfer.map)){
            pending_=l.transfer;transferAt_=tick+exitFade();
        }
        return;
    }
}
void FieldPlayer::loadLifts(const AssetProfiles& assets){
    std::ifstream input(assets.resolve("Config/escort-lifts.txt").path);
    std::string token;
    unsigned count;
    check(bool(input>>token>>count)&&token=="RADIATA_FIELD_LIFTS_V1"&&count<=areas_.size(),"Invalid lift table");
    const auto& scene=animation_.scene();
    while(count--){
        uint32_t id;Lift lift;
        check(bool(input>>id>>std::quoted(token)>>lift.variable>>lift.initial
              >>lift.contact[0]>>lift.contact[1]>>lift.board[0]>>lift.board[1]
              >>lift.start>>lift.stop>>lift.forced)&&areas_.contains(id)&&lift.initial>=1&&lift.initial<=2&&lift.forced<=2
              &&lift.variable<65536&&token.starts_with("Map/"+std::to_string(id)+"/"),"Invalid lift binding");
        lift.node=scene.find(token);
        auto control=scene.control(lift.node);
        check(control!=nullptr,"Missing lift markers");
        for(int i=0;i<3;++i){
            lift.frame[i]=scene::markerTime(*control,float(1+2*i)).value_or(-1);
            check(i?lift.frame[i]>lift.frame[i-1]:lift.frame[i]>=0,"Invalid lift phase");
        }
        for(const auto& c:scene.channels)if(c.node==lift.node&&c.property==scene::Property::Position)lift.travel=&c;
        for(int i:{0,1}){
            (void)areas_.at(id).mesh.marker(lift.board[i]);
            (void)areas_.at(id).mesh.entry(lift.contact[i]);
        }
        check(lift.travel&&lifts_.emplace(id,lift).second,"Missing or duplicate lift track");
    }
    check(!(input>>token),"Trailing lift records");
}
void FieldPlayer::enterLift(uint64_t tick){
    liftPhase_=LiftPhase::Free;
    auto it=lifts_.find(map());
    if(it==lifts_.end())return;
    const auto& l=it->second;
    const auto saved=progress_.counters.find(0x56000000u|l.variable);
    const auto floor=l.forced?l.forced:(saved==progress_.counters.end()?l.initial:saved->second);
    liftFloor_=(floor==2);
    scene::ClipRequest req;req.first=req.last=l.frame[liftFloor_];req.descendants=req.sharedRange=true;
    animation_.play(tick,l.node,req);
}
bool FieldPlayer::useLift(uint64_t tick){
    const auto found=lifts_.find(map());
    if(found==lifts_.end())return false;
    const auto& l=found->second;
    const auto at=area_->mesh.floorContact(pose_.position);
    if(at!=l.contact[0]&&at!=l.contact[1])return false;
    const unsigned floor=at==l.contact[1];
    if(floor!=liftFloor_)moveLift(tick,LiftPhase::Call);
    else liftPhase_=LiftPhase::Board;
    return true;
}
void FieldPlayer::moveLift(uint64_t tick,LiftPhase phase){
    const auto& l=lifts_.at(map());
    scene::ClipRequest req;req.first=l.frame[liftFloor_];req.last=l.frame[liftFloor_+1];
    req.descendants=req.sharedRange=true;
    animation_.play(tick,l.node,req);
    liftPhase_=phase;liftDestination_=1-liftFloor_;
    liftEnd_=tick+uint64_t(std::ceil(req.last-req.first));
    liftSound_={map(),l.start,100};
    action_="idle";animation_.requestMotionState(tick,graph_,{action_,true});
}
void FieldPlayer::liftTick(uint64_t tick){
    const auto& l=lifts_.at(map());
    if(liftPhase_==LiftPhase::Board){
        if(walkTo(tick,area_->mesh.marker(l.board[liftFloor_])))moveLift(tick,LiftPhase::Ride);
        return;
    }
    if(liftPhase_==LiftPhase::Leave){
        if(walkTo(tick,area_->mesh.entry(l.contact[liftFloor_]))){
            action_="idle";animation_.requestMotionState(tick,graph_,{action_,true});
            liftPhase_=LiftPhase::Free;
        }
        return;
    }
    if(liftPhase_==LiftPhase::Ride){
        const auto first=scene::sample(*l.travel,l.frame[liftFloor_]);
        const auto last=scene::sample(*l.travel,l.frame[liftFloor_+1]);
        const auto now=scene::sample(*l.travel,animation_.animationTime(l.node,double(tick)));
        auto p=area_->mesh.marker(l.board[liftFloor_]);
        const auto end=area_->mesh.marker(l.board[liftDestination_]);
        check(std::abs(last[1]-first[1])>1.f,"Lift has no vertical travel");
        const float t=std::clamp((now[1]-first[1])/(last[1]-first[1]),0.f,1.f);
        for(int i=0;i<3;++i)p.position[i]+=(end.position[i]-p.position[i])*t;
        place(tick,p);
    }
    if(tick<liftEnd_)return;
    liftFloor_=liftDestination_;
    progress_.counters[0x56000000u|l.variable]=liftFloor_+1;
    liftSound_={map(),l.stop,100};
    liftPhase_=liftPhase_==LiftPhase::Ride?LiftPhase::Leave:LiftPhase::Free;
}
bool FieldPlayer::walkTo(uint64_t tick,const scene::FieldEntry& target){
    const auto& p=pose_.position;const auto& t=target.position;
    const auto distance=planar(p,t);
    if(distance<=walk_){place(tick,target);return true;}
    if(action_!="walk"){action_="walk";animation_.requestMotionState(tick,graph_,{action_,true});}
    const float dx=t[0]-p[0],dz=t[2]-p[2];
    place(tick,{{p[0]+dx*walk_/distance,t[1],p[2]+dz*walk_/distance},std::atan2(dx,dz)});
    return false;
}
bool FieldPlayer::calendarEvent(uint64_t tick,FieldCalendar::Source source){
    if(!calendar_.dispatch(progress_,map(),source))return false;
    event_=FieldEvent{calendar_.file,calendar_.script,calendar_.armed};
    // A return through a door and a deliberate rest are already black.
    // Only an awake, in-room interruption starts its own screen fade.
    if(source==FieldCalendar::Source::Control){
        action_="idle";
        animation_.requestMotionState(tick,graph_,{action_,false});
        transferAt_=tick+exitFade();
    }else transferAt_=tick;
    std::cout<<"field_calendar map="<<map()<<" file="<<event_->file<<" script="<<event_->script
             <<" source="<<int(source)<<" tick="<<tick<<'\n';
    return true;
}
void FieldPlayer::resumeWake(){
    check(!sleeping()&&!cue_&&!flag_&&!updated_,"Wake requires a clean field arrival");
    for(const auto& [key,s]:sites_)if(key.first==map()&&!s.motion.empty()){
        check(!flag_||flag_->motion==s.motion,"Ambiguous wake site");
        flag_=&s;
    }
    check(flag_!=nullptr,"Missing bed on overnight transfer");
    action_="rest";sleep_=ForcedWake;until_=0;
    if(flag_->model)animation_.tint(0,flag_->owner,{1,1,1,0});
}
void FieldPlayer::restTick(uint64_t tick){
    const auto& s=*flag_;
    auto clip=[&](int n,bool loop=false){
        scene::MotionRequest m;m.repeats=loop?-1:0;m.blend=loop?4:12;
        m.rootTranslation=true;m.rootRotation=true;
        const auto name=s.motion+std::to_string(n);
        animation_.requestMotion(tick,name,m);
        return uint64_t(std::ceil(*animation_.motionDuration(name)+m.blend));
    };
    switch(sleep_){
    case Approach:
        if(walkTo(tick,s.start)){
            action_="rest";until_=tick+clip(1);sleep_=LieDown;
        }
        break;
    case LieDown:
        if(tick>=until_){clip(2,true);restEvent_=Darken;until_=tick+s.dark;sleep_=Fading;}
        break;
    case Fading:
    case ForcedWake:
        if(tick>=until_){
            if(sleep_==Fading&&calendarEvent(tick,FieldCalendar::Source::Sleep)){
                flag_=nullptr;sleep_=Awake;
                return;
            }
            auto& c=progress_.clock;
            const int day=(c[0]+int(c[1]>=int(s.hour)))%365;
            c={day,int(s.hour),0,0,0};
            calendar_.observe(progress_);
            place(tick,s.wake);clip(2,true);
            restEvent_=Wake;until_=tick+s.light+s.wait;sleep_=Waking;
        }
        break;
    case Waking:
        if(tick>=until_){until_=tick+clip(3);sleep_=Rise;}
        break;
    case Rise:
        if(tick>=until_){
            const auto frame=animation_.evaluate(tick);
            const auto& root=frame.hierarchy.at(actor_);
            pose_.position={root[12],root[13],root[14]};
            if(s.model)for(unsigned i=0;i<=30;++i)
                animation_.tint(tick+i,s.owner,{1,1,1,i/30.f});
            sleep_=Leave;
        }
        break;
    case Leave:
        if(walkTo(tick,s.end)){
            action_="idle";animation_.requestMotionState(tick,graph_,{action_,true});
            flag_=nullptr;sleep_=Awake;
            startFieldEvent(UINT32_MAX);
            std::cout<<"field_rest finished=1 hour="<<progress_.clock[1]<<" tick="<<tick<<'\n';
        }
        break;
    default:break;
    }
}
void FieldPlayer::updateResidents(uint64_t tick){
    const auto& clock=progress_.clock;
    const unsigned now=(clock[1]*60+clock[2])*60+clock[3];
    std::optional<scene::Frame> supported;
    for(auto& r:residents_){
        if(r.duties.empty())continue;
        const auto previous=r.cue;
        r.cue=0;
        if(r.map!=map())continue;
        const auto assignment=population_.assignment(r.actor,r.map,progress_);
        if(assignment==RoadPopulation::Assignment::Elsewhere)continue;
        for(const auto* d:r.duties)if(assignment==RoadPopulation::Assignment::Override||(now>=d->start&&now<d->end)){
            // Party members may be assigned to a non-interactive gate
            // rather than a room on this day. Don't project hidden roots
            // into targeting or collision.
            if(d->actor==2||d->actor==3||d->actor==68){
                const auto active=progress_.counters.find(FieldProgress::storyKey(272));
                if(active==progress_.counters.end()||!active->second)continue;
            }
            r.cue=d->cue;
            if(r.cue!=previous&&respondsToKick(r))challenges_.assigned(r.map,r.cue,progress_);
            if(animation_.attachmentParent(r.actor,tick)<0){
                r.position=animation_.localPosition(r.actor,tick);
            }else{
                // Seated workers follow their table/bed, but nearest()
                // and player avoidance both test in field coordinates.
                // Sample the hierarchy once, not once per supported NPC.
                if(!supported)supported=animation_.evaluate(tick);
                const auto& world=supported->hierarchy.at(r.actor);
                r.position={world[12],world[13],world[14]};
            }
            break;
        }
    }
}
bool FieldPlayer::respondsToKick(const Resident& r)const{
    if(!r.cue||!talk_.respondsToKick(r.cue))return false;
    if(r.duties.empty())return true;
    const auto assignment=population_.assignment(r.actor,r.map,progress_);
    return assignment==RoadPopulation::Assignment::Normal||
           (assignment==RoadPopulation::Assignment::Override&&challenges_.acceptsOverride(r.map,r.cue));
}
const FieldPlayer::Resident* FieldPlayer::nearest(bool kicked)const{
    const Resident* best=nullptr;
    auto origin=pose_.position;
    const auto dx=std::sin(pose_.yaw),dz=std::cos(pose_.yaw);
    if(kicked){origin[0]+=dx*55;origin[2]+=dz*55;}
    float distance=kicked?67.f:32768.f;
    for(const auto& r:residents_){
        if(r.map!=map()||!r.cue||shotMasked_.contains(r.actor)||!talk_.active(r.cue,progress_))continue;
        const float dy=origin[1]-r.position[1];
        if(kicked?std::abs(dy)>100:(dy<r.talkLow||dy>r.talkHigh))continue;
        if(kicked&&!respondsToKick(r))continue;
        const float d=planar(origin,r.position);
        if(d>=distance||(!kicked&&d>r.talkReach))continue;
        // 387a20..387c18: talk narrows from +/-45 to +/-35 degrees
        // at 150 units. Kick still tests the forward offset and hemisphere.
        const float dot=(r.position[0]-pose_.position[0])*dx+(r.position[2]-pose_.position[2])*dz;
        if(dot<(kicked?0.f:d*(d<150.f?.70710678f:.81915204f)))continue;
        best=&r;distance=d;
    }
    return best;
}
void FieldPlayer::interact(uint64_t tick,const Resident& r,bool kicked){
    cue_=0;
    if(kicked){
        if(!respondsToKick(r))return;
        const auto reply=challenges_.kick(r.map,r.cue,{r.position,r.yaw},progress_);
        if(reply){
            award_=0;
            cue_=*reply;
            if(!cue_)return;
        }
    }
    if(!kicked&&!r.duties.empty()){
        constexpr auto nextDay=0x55000007u;
        if(auto it=progress_.counters.find(0x55010000);it!=progress_.counters.end()){
            // Compare the same saved timer used by EarthStory::poll.
            // This branch input is transient, not another persisted bit.
            progress_.counters[nextDay]=uint32_t(progress_.clock[0])!=it->second;
        }
        cue_=earth_.interact(r.duties.front()->actor,map(),progress_);
        progress_.counters.erase(nextDay);
        if(cue_)award_=0;
    }
    if(!cue_)cue_=talk_.interact(r.cue,kicked,progress_,&award_);
    if(!cue_)return;
    speaker_=&r;
    pose_.yaw=std::atan2(r.position[0]-pose_.position[0],r.position[2]-pose_.position[2]);
    animation_.rotation(tick,actor_,{0,pose_.yaw,0});
    std::cout<<"field_talk map="<<map()<<" cue="<<cue()<<" kicked="<<kicked<<'\n';
}
void FieldPlayer::resolveEncounter(bool victory){
    check(encounter_!=nullptr,"No road encounter to finish");
    if(encounter_->challenger){
        check(encounter_==challenges_.pending()&&speaker_,"Wrong returning challenge");
        cue_=challenges_.finish(progress_,victory);
        page_=0;pages_=1;
    }else if(earth_.battle()){
        check(encounter_==earth_.battle(),"Wrong pending event battle");
        cue_=earth_.resolveBattle(victory,progress_);
        page_=0;pages_=1;speaker_=nullptr;
        if(cue_)stageCue(updated_,0);
    }else{
        if(victory&&encounter_->flag)progress_.counters[encounter_->progressKey()]=1;
        if(victory)population_.retire(animation_,updated_,*encounter_);
    }
    encounter_=nullptr;safeUntil_=updated_+120;
}
void FieldPlayer::tick(uint64_t tick,FieldInput input,std::span<const scene::Vec4> guests){
    if(encounter_)return;
    restEvent_=NoEvent;updated_=tick;
    kick_.resumeProps(animation_,tick);
    // The reference field camera reads the last grounded root before
    // this tick's movement. Also sample once on stopping, even if an
    // interaction owns the next tick. Entry and load snap immediately.
    const bool staged=stagedScene();
    if(!staged&&((railRoot_!=pose_.position&&(area_->aimKeys||!area_->selectors.empty()))||
                 transition_.ticks))rail(tick,true);
    if(tick)++progress_.playTicks;
    animation_.advanceMotions(tick);
    updateObstacles(tick);
    doors_.automatic(animation_,tick,area_->mesh,pose_.position,progress_);
    updateFlag(tick);
    if(tick>600&&tick%300==0)animation_.discardHistoryBefore(double(tick)-300);
    if(input.skipScene&&canSkipScene()){skipScene(tick);return;}
    if(staged){
        const auto locked=staging();
        advanceShotMovement(tick);
        stageTick(tick,input.confirm&&!locked);
        if(locked||staging())return;
    }
    if(sleeping()){restTick(tick);return;}
    if(riding()){liftTick(tick);return;}
    if(climbing()){ladderTick(tick);return;}
    if(flag_||shopping_||event_||choosing())return;
    // During a door reply the ordinary dialogue timeline owns input.
    // No alignment, entry animation or map fade can run until it closes.
    if(doors_.active()&&!doors_.waitingForReply()){
        if(doors_.tick(animation_,tick,pose_,graph_,camera())){
            check(opening_.has_value(),"Door opened without a destination");
            pending_=opening_;opening_.reset();transferAt_=tick+exitFade();
            std::cout<<"field_door_open tick="<<tick<<" target="<<pending_->map<<" fade="<<exitFade()<<'\n';
        }
        if(doors_.waitingForReply()){
            check(opening_&&startFieldEvent(openingContact_),"Door missing invitation event");
            std::cout<<"field_door_reply tick="<<tick<<" cue="<<cue_<<'\n';
        }
        if(auto response=doors_.takeResponse())cue_=response;
        place(tick,pose_);
        if(!pending_)return;
    }
    if(pending_){
        if(tick>=transferAt_){
            const auto destination=*pending_;pending_.reset();
            enter(destination.map,destination.point,tick);
            // Overlay 28:3874c8 sets flag 99 on exit. Task 0 of each
            // destination owns the barrier, fade and any extra wait
            // before clearing 99. This is a transient clock hold, not a
            // saved flag or a new pause on initial handoff / Continue.
            arrivalClockHoldUntil_=tick+area_->arrivalHold;
        }
        return;
    }
    // System banners own input and the field clock. A transfer happens
    // first: never play a notice underneath the destination's fade-in.
    if(const auto notice=earth_.pendingNotice()){
        if(tick<arrived_+13)return;
        const auto duration=FieldNotice::timeout(notice);
        if(input.confirm&&announcementAge_>=10)
            announcementAge_=std::max(announcementAge_,duration-FieldNotice::closing(notice));
        if(++announcementAge_>=duration){
            earth_.closeNotice();
            announcementAge_=0;
        }
        return;
    }
    // The event interpreter, inventory/flag screens and field dialogue
    // pause world time. Physical movement, kicks and standing idle do not.
    if(tick>arrivalClockHoldUntil_&&!cue_&&!rewardDelay_&&kick_.message().empty())progress_.advanceClock();
    calendar_.observe(progress_);
    if(visits_>1&&tick<arrived_+8)return;
    if(menuAvailable()){
        if(tick>arrivalClockHoldUntil_&&!showingWallet()&&kick_.message().empty()&&
           calendarEvent(tick,FieldCalendar::Source::Control))return;
        if(const auto call=earth_.poll(progress_)){
            cue_=call;speaker_=nullptr;page_=0;pages_=1;doorArmed_=false;
            action_="idle";
            animation_.requestMotionState(tick,graph_,{action_,false});
            return;
        }
    }
    if(!staged)if(auto contact=population_.advance(animation_,tick,area_->mesh,progress_,pose_.position,tick>safeUntil_&&menuAvailable(),pose_.yaw)){
        encounter_=contact;action_="idle";
        animation_.requestMotionState(tick,graph_,{action_,true});
        return;
    }
    updateResidents(tick);
    auto position=pose_.position;
    if(!staged&&menuAvailable()){
        if(const auto warning=transport_.advance(animation_,tick,progress_,position)){
            cue_=warning;page_=0;pages_=1;speaker_=nullptr;
            recallBlocked_=0;recallClosed_=false;
            action_="run";
            scene::MotionStateRequest gait{action_,true};gait.extractTranslation=true;gait.blend=12;
            animation_.requestMotionState(tick,graph_,gait);
            return;
        }
        // Test a moving body against an idle player as well as vice versa.
        // The scripted recall above clears player collision until control
        // returns; do not push Jack away from his forced destination.
        if(transport_.active()){
            const auto clear=transport_.constrain(area_->mesh,position,position);
            if(clear!=position){
                position=clear;
                place(tick,{position,pose_.yaw});
            }
        }
    }
    if(transport_.warning(cue_)){
        // Transport task 2 requests 89/C2 once, starts Jack's return and
        // only then waits for speech. The timeline reports either a fresh
        // acknowledgement or timeout here. Keep the movement lock in cue_
        // but stop publishing the line through cue() as soon as it closes.
        recallClosed_|=input.confirm;
        if(transport_.recallNeeded(position)&&recallBlocked_<90){
            const auto p=transport_.location();
            const float target=std::atan2(p[0]-position[0],p[2]-position[2]);
            const float turn=std::remainder(target-pose_.yaw,6.283185307f);
            pose_.yaw+=std::clamp(turn,-facing_.rate,facing_.rate);
            const auto stride=animation_.extractedTranslation(actor_);
            const float step=std::abs(turn)<facing_.tolerance?std::hypot(stride[0],stride[2]):0;
            const auto next=area_->mesh.move(position,{step*std::sin(pose_.yaw),0,step*std::cos(pose_.yaw)});
            if(planar(next,position)<.05f)++recallBlocked_;else recallBlocked_=0;
            place(tick,{next,pose_.yaw});
            return;
        }
        if(action_!="idle"){
            action_="idle";
            animation_.requestMotionState(tick,graph_,{action_,true});
        }
        input.confirm=recallClosed_;
    }
    if(cue_){
        // A resident can open a window on the contact frame. Its kick
        // has already spent the hit; retire the recovery while reading,
        // so the first action after the page closes is never swallowed.
        if(kick_.active())kick_.tick(animation_,tick,map(),position,pose_.yaw,false,graph_,
                                    progress_.claimed,progress_.inventory,false,camera());
        // NPC rewards interrupt the conversation, not the kick contact.
        // The original wallet opens showing the previous balance, changes
        // after 30 ticks, then holds the final total before resuming.
        if(walletSince_){
            if(award_&&tick>=*walletSince_+30){
                const auto paid=FieldTalk::grant(progress_,award_);
                award_=0;
                std::cout<<"field_credit tick="<<tick<<" amount="<<paid<<" wallet="<<balance()<<'\n';
            }
            if(award_)return;
            if(rolling_<balance()&&(input.confirm||(tick-*walletSince_)%2==0)){
                const uint32_t left=balance()-rolling_;
                uint32_t increment=1;
                while(increment<left/10)increment*=10;
                credit_=input.confirm?left:std::min(left,increment);rolling_+=credit_;
            }
            if(rolling_!=balance())return;
            if(!walletDone_)walletDone_=tick+30;
            if(tick<walletDone_+8)return;
            walletSince_.reset();
            input.confirm=true;
        }else if(input.confirm&&award_){
            walletSince_=tick;rolling_=balance();walletDone_=0;
            std::cout<<"field_wallet tick="<<tick<<" balance="<<balance()<<'\n';
            return;
        }
        if(input.confirm&&++page_>=pages_){
            if(const auto* battle=challenges_.pending()){
                // The encounter is armed on contact but starts only once
                // the last page closes. Keep the same speaker for task 299.
                page_=cue_=0;pages_=1;
                kick_.reset();action_="idle";
                animation_.requestMotionState(tick,graph_,{action_,true});
                encounter_=battle;
                return;
            }
            shopExit_=speaker_?talk_.shopExit(speaker_->cue,cue_):0;
            shopping_=shopExit_!=0;
            if(!shopping_&&!earth_.active())speaker_=nullptr;
            page_=0;pages_=1;
            if(earth_.active()){
                if(earth_.shot(cue_)){closingShot_=true;stageTick(tick);}
                else finishCue(tick);
            }else cue_=0;
        }
        return;
    }
    if(rewardDelay_){--rewardDelay_;return;}
    if(!kick_.message().empty()){
        const auto duration=FieldNotice::timeout(rewardItem());
        ++rewardAge_;
        if(input.confirm)rewardAge_=std::max(rewardAge_,duration-FieldNotice::closing(rewardItem()));
        if(rewardAge_<duration)return;
        kick_.dismiss();input={};
    }
    if(input.confirm&&!kick_.active()&&!input.kick){
        if(useLift(tick)||useLadder(tick))return;
        const auto surface=area_->mesh.interaction(position);
        // KODS interaction triangles carry task ID in the low byte. They are operated
        // by Confirm, not on approach like a floor crossing or on a kick.
        if(surface>=256&&startFieldEvent(surface)){
            if(auto yaw=earth_.face(map(),surface)){
                pose_.yaw=*yaw;
                animation_.rotation(tick,actor_,{0,pose_.yaw,0});
            }
            action_="idle";
            animation_.requestMotionState(tick,graph_,{action_,false});
            stageCue(tick,0);
            return;
        }
        auto site=sites_.find({map(),surface});
        if(site!=sites_.end()){
            flag_=&site->second;action_="idle";
            animation_.requestMotionState(tick,graph_,{action_,true});
            std::cout<<"field_flag map="<<map()<<" contact="<<site->first.second<<'\n';
            return;
        }
        // A successful resident interaction consumes Circle before the
        // floor task. A guard beside the door must not claim a door press.
        if(const auto* r=nearest(false)){
            interact(tick,*r,false);
            if(cue_){
                action_="idle";animation_.requestMotionState(tick,graph_,{action_,false});
                return;
            }
        }
        if(auto door=doorContact()){
            const auto destination=area_->mesh.exit(door);
            action_="idle";animation_.requestMotionState(tick,graph_,{action_,false});
            if(const auto blocked=denial(door)){
                if(!doors_.start(tick,area_->mesh,door,pose_,walk_,progress_,blocked))cue_=blocked;
                return;
            }
            // Event doors have their own approach, knock and camera cues.
            // Do not also play the ordinary room-transfer animation.
            if(auto it=events_.find({map(),door});it!=events_.end()){
                if(const auto bit=it->second.requiredFlag){
                    // Legacy trainee saves predate the district flag table.
                    // After the mission starts the journal owns the value.
                    auto [at,added]=progress_.counters.try_emplace(FieldProgress::storyKey(bit),
                        !progress_.counters.contains(FieldProgress::storyKey(241)));
                    if(!at->second){
                        doors_.start(tick,area_->mesh,door,pose_,walk_,progress_,0,false);
                        return;
                    }
                    at->second=0;
                }
                event_=it->second;transferAt_=tick+exitFade();
                std::cout<<"field_event map="<<map()<<" trigger="<<door<<" file="<<event_->file<<" script="<<event_->script<<'\n';
                return;
            }
            // A scripted exterior knock does not imply that the interior
            // exists in this field bundle or that entering it is authorized.
            if(!destination||!areas_.contains(destination->map)){
                doors_.start(tick,area_->mesh,door,pose_,walk_,progress_,0,false);
            }else if(doors_.start(tick,area_->mesh,door,pose_,walk_,progress_)){
                // Gate tasks (e.g. map 20 task 9 -> 103) decide at the validated
                // floor contact, before any movement to the handle. By the hinge
                // key the root may already be outside the walkable mesh.
                // An invitation has its own post-knock reply phase instead.
                if(!doors_.scripted()&&startFieldEvent(door)){
                    doors_.yieldToEvent();
                    return;
                }
                opening_=destination;
                openingContact_=door;
                std::cout<<"field_door_action map="<<map()<<" trigger="<<door<<" tick="<<tick<<'\n';
            }
            return;
        }
    }
    if(kick_.active()||input.kick){
        const auto* target=nearest(true);
        const auto animal=target?0u:population_.kickTarget(position,pose_.yaw);
        const bool wasEmpty=kick_.message().empty();
        if(input.kick)std::cout<<"field_kick_start map="<<map()<<" x="<<position[0]<<" z="<<position[2]<<" yaw="<<pose_.yaw<<'\n';
        if(kick_.tick(animation_,tick,map(),position,pose_.yaw,input.kick,graph_,progress_.claimed,progress_.inventory,target||animal,camera())){
            action_="idle";
            if(wasEmpty&&!kick_.message().empty()){rewardDelay_=71;rewardAge_=0;}
            if(kick_.impact()&&target)interact(tick,*target,true);
            else if(kick_.impact()&&animal)population_.react(animation_,tick,animal,position,pose_.yaw);
            else if(kick_.fixture()){
                // A successful prop hit is separate from targeting an NPC.
                // Never call the witness's ordinary talk, sale or reward.
                const auto contact=EarthStory::fixture(kick_.fixture(),kick_.closing());
                for(const auto& r:residents_){
                    if(r.map!=map()||!r.cue||r.duties.empty()||
                       earth_.witness(map(),contact,r.cue)!=r.duties.front()->actor)continue;
                    if(startFieldEvent(contact))speaker_=&r;
                    break;
                }
            }
            return;
        }
    }
    const auto strength=std::hypot(input.x,input.down);
    // 388388..388550: the 90-unit stick selects ordinary family 0,
    // intermediate family 2 or fast family 1. D-pad input is full speed.
    // Field overlay 28:38870c..38877c selects family 2 after computing
    // stick pressure. Flag 334 restores family 0; neither changes the
    // request (idle versus move) or the analog playback multiplier.
    const auto forcedWalk=progress_.counters.find(FieldProgress::storyKey(0x14e));
    const bool walking=forcedWalk!=progress_.counters.end()&&forcedWalk->second;
    const std::string desired=strength<=15.f/90?"idle":walking?"walk":powerWalk_?"jog":
                              strength<=50.f/90?"walk":strength<=82.f/90?"jog":"run";
    const float dx=forward_[2]*input.x-forward_[0]*input.down;
    const float dz=-forward_[0]*input.x-forward_[2]*input.down;
    const float angle=std::atan2(dx,dz);
    const float turn=std::remainder(angle-pose_.yaw,6.2831853f);
    if(desired!=action_||animation_.motionGraphAction(actor_)!=desired){
        const bool starting=action_=="idle"&&desired!="idle";
        const bool accelerating=(action_=="walk"&&(desired=="jog"||desired=="run"))||
                                (action_=="jog"&&desired=="run");
        // Full stride rate while finishing an outgoing footfall. Releasing
        // a soft walk must not leave a slow rate on a deferred run.
        if((action_=="walk"||action_=="jog")&&!animation_.queuedMotions(actor_)&&animation_.motionSpeed(actor_).value_or(1)!=1)
            animation_.setMotionSpeed(tick,actor_,1);
        action_=desired;
        scene::MotionStateRequest gait{action_};
        gait.extractTranslation=action_!="idle";
        // Pushing a real stick to full travel crosses one or both slower
        // bands. During launch there is no outgoing footfall to finish.
        // Retarget the pre-key from the live pose and velocity, without
        // restarting its clock or cutting off a gesture. Once underway,
        // gait changes still use the authored alternate-foot boundary.
        const float elapsed=float(tick-launch_.at);
        if(accelerating&&elapsed<=launch_.blend&&launch_.blend>0&&!animation_.ownedDirectMotions(actor_)){
            gait.force=true;
            gait.blend=std::max(1.f,launch_.blend-elapsed);
        }
        animation_.requestMotionState(tick,graph_,gait);
        if(starting){
            // From rest turn during the idle-to-stride blend. Applying
            // only the mid-stride rate here would play nearly a complete
            // running step at zero displacement when facing backwards.
            const auto blend=std::max(0.f,-animation_.animationTime(actor_,tick));
            launch_={tick,blend,std::max(facing_.rate,std::abs(turn)/std::max(1.f,blend))};
        }
    }
    if(action_=="idle")return;
    const auto speed=progress_.counters.find(FieldGear::speedKey);
    if((action_=="walk"||powerWalk_||speed!=progress_.counters.end())&&!animation_.queuedMotions(actor_)&&animation_.animationTime(actor_,tick)>=0){
        const float bonus=speed==progress_.counters.end()?1.f:1.f+.01f*std::min(100u,speed->second);
        const float rate=bonus*std::min(1.f,strength*(90.f/50));
        if(animation_.motionSpeed(actor_)!=rate)animation_.setMotionSpeed(tick,actor_,rate);
    }
    const float rate=tick-launch_.at<launch_.blend?launch_.turnRate:facing_.rate;
    pose_.yaw+=std::clamp(turn,-rate,rate);
    pose_.yaw=std::remainder(pose_.yaw,6.2831853f);
    // Source 388858 -> 29dcb0 uses the selected model's turn rate.
    // 29f560 tests the remaining angle *after* turning, suppressing
    // translation (not pose playback) during large reversals.
    if(std::abs(std::remainder(angle-pose_.yaw,6.2831853f))>=facing_.tolerance){
        animation_.rotation(tick,actor_,{0,pose_.yaw,0});
        return;
    }
    // The selected action can be a full footfall ahead of the live clip.
    // Use the same MoveBox clock and transition blend as the skeleton.
    // We own steering, floor height and collision, never apply this twice.
    const auto stride=animation_.extractedTranslation(actor_);
    const float scale=std::hypot(stride[0],stride[2])/strength;
    auto next=area_->mesh.move(position,{scale*dx,0,scale*dz});
    auto avoid=[&](const scene::Vec3& center,float radius){
        if(std::abs(next[1]-center[1])>=100)return;
        const auto d=planar(next,center);
        if(d<radius&&d>.0001f){
            const float adjust=radius/d-1;
            next=area_->mesh.move(next,{(next[0]-center[0])*adjust,0,(next[2]-center[2])*adjust});
        }
    };
    for(const auto& r:residents_)
        if(r.map==map()&&r.radius>0&&(r.duties.empty()||r.cue)&&talk_.active(r.cue,progress_))avoid(r.position,r.radius);
    for(const auto& p:guests)avoid({p[0],p[1],p[2]},p[3]);
    next=transport_.constrain(area_->mesh,position,next);
    for(const auto& obstacle:area_->obstacles)if(obstacle.blocks(position,next))return;
    if(doors_.blocked(map(),position,next))return;
    const auto contact=area_->mesh.trigger(next);
    if(auto found=events_.find({map(),contact});found!=events_.end()&&found->second.requiredFlag&&!doors_.manual(map(),contact)){
        const auto flag=progress_.counters.find(FieldProgress::storyKey(found->second.requiredFlag));
        if(flag!=progress_.counters.end()&&flag->second){
            place(tick,{next,pose_.yaw});action_="idle";
            animation_.requestMotionState(tick,graph_,{action_,false});
            // field_triggers verifies a clear of this exact guard between
            // the family load and the event call. Keep the explicit zero:
            // a skipped scene or a return to the same floor cannot refire it.
            flag->second=0;
            event_=found->second;transferAt_=tick+exitFade();
            std::cout<<"road_event map="<<map()<<" trigger="<<contact<<" script="<<event_->script<<'\n';
            return;
        }
    }
    const auto exit=area_->mesh.exit(contact);
    const auto blocked=denial(contact);
    if(!exit&&!blocked)doorArmed_=true;
    if(doors_.manual(map(),contact)||ladders_.contains({map(),contact})){
        // A threshold is a usable floor, not an automatic transfer.
        // Walk up to the mesh edge and let Confirm start the door actor.
        place(tick,{next,pose_.yaw});
        distance_+=planar(position,next);
        return;
    }
    if(contact&&doorArmed_&&(exit||earth_.walkTrigger(map(),contact))&&startFieldEvent(contact)){
        action_="idle";animation_.requestMotionState(tick,graph_,{action_,false});
        if(!exit){place(tick,{next,pose_.yaw});stageCue(tick,0);}
        return;
    }
    if(blocked){
        if(doorArmed_){
            doorArmed_=false;cue_=blocked;
            action_="idle";animation_.requestMotionState(tick,graph_,{action_,false});
        }
        return;
    }
    if(exit&&doorArmed_&&areas_.contains(exit->map)){
        pending_=exit;transferAt_=tick+12;
        action_="idle";animation_.requestMotionState(tick,graph_,{action_,false});
        return;
    }
    pose_.position=exit&&!areas_.contains(exit->map)?position:next;
    distance_+=planar(position,pose_.position);
    animation_.position(tick,actor_,pose_.position);
    animation_.rotation(tick,actor_,{0,pose_.yaw,0});
}
std::string FieldPlayer::residentActor()const{
    return speaker_?animation_.scene().nodes.at(speaker_->actor).name:std::string{};
}
void FieldPlayer::pageActor(uint32_t id,uint32_t variant,bool paired,bool allowPortrait){
    pairedPortrait_=paired;
    const bool show=allowPortrait&&cue_&&!showingWallet();
    const bool explicitNpc=show&&id&&id!=1&&id!=9900;
    const auto actor=explicitNpc?animation_.scene().find("Actor/"+std::to_string(id)+":"+std::to_string(variant)):actor_;
    // A new page of the same offstage speech must not restart its motion.
    if(explicitNpc&&offstage_&&offstage_->actor==actor){portrait_=offstage_;return;}
    if(offstage_){
        animation_.enable(updated_,offstage_->actor,false);
        offstage_=nullptr;
    }
    portrait_=nullptr;
    if(!show)return;
    if(!id){portrait_=speaker_;return;}
    if(id==1||id==9900){portrait_=&playerPortrait_;return;}
    // A scheduled resident can be absent for the current hour or story
    // state. Don't mistake the schedule record for a visible actor.
    const bool visible=animation_.evaluate(updated_).nodes.at(actor).visible;
    if(visible)for(const auto& r:residents_)if(r.map==map()&&r.actor==actor&&r.cue){portrait_=&r;break;}
    if(!portrait_&&partyPortraits_.contains(actor)){
        portrait_=&partyPortraits_.at(actor);
        // A companion can also be on duty on this map. Preserve their
        // authored position and activity if already in the world.
        if(!visible){
            animation_.selectModel(updated_,actor,portrait_->model);
            animation_.requestMotionState(updated_,portrait_->motion,{"idle",true});
            animation_.enable(updated_,actor,true);
            offstage_=portrait_;
        }
    }
}
std::optional<scene::ActorInset> FieldPlayer::inset(const scene::Frame& frame)const{
    const auto* focus=shopping()?speaker_:portrait_;
    if(!focus||showingWallet()||(shopping()&&!shopPortrait_))return {};
    const auto other=focus->actor==actor_&&speaker_?speaker_->actor:actor_;
    using Mode=ActorPortrait::Placement;
    auto result=focus->portrait.inset(animation_,frame,camera(),other,shopping()?Mode::Shop:pairedPortrait_?Mode::Paired:Mode::Solo);
    if(result){
        // Equipment and carried cups are separate actor roots. Follow
        // the live hand/bone mount; never pull a dropped prop, another
        // worker's instance or a table-mounted prop into the close-up.
        const auto body=result->selected;
        bool attached=false;
        for(const auto& [root,end]:portraitRoots_){
            if(root==focus->actor||!frame.nodes[root].visible)continue;
            const auto mount=animation_.attachmentParent(root,frame.ticks);
            if(mount<0||!body[mount])continue;
            if(!attached)portraitMask_.assign(body.begin(),body.end());
            attached=true;
            std::fill(portraitMask_.begin()+root,portraitMask_.begin()+end,uint8_t(1));
        }
        if(attached)result->selected=portraitMask_;
    }
    if(offstage_==focus){
        check(result.has_value(),"Offstage speaker has no portrait anchor");
        result->portraitOnly=true;
    }
    return result;
}
void ActorPortrait::bind(const scene::Scene& world,size_t actor,const std::string& modelPath,scene::Vec3 tuple){
    const auto path=modelPath+"/";
    actor_=actor;tuple_=tuple;anchor_=body_=0;
    mask_.assign(world.nodes.size(),0);
    for(size_t j=0;j<world.nodes.size();++j)if(world.nodes[j].name.starts_with(path)){
        mask_[j]=1;
        if(world.nodes[j].name.starts_with(path+"BustupBase@"))anchor_=j;
        if(world.nodes[j].name.starts_with(path+"Bip01@"))body_=j;
    }
}
std::optional<scene::ActorInset> ActorPortrait::inset(const scene::AnimationController& animation,
        const scene::Frame& frame,size_t camera,size_t other,Placement placement)const{
    using namespace DirectX;
    if(!anchor_)return {};
    const auto& base=frame.hierarchy.at(anchor_);
    const auto inv=XMMatrixInverse(nullptr,XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(frame.hierarchy.at(actor_).data())));
    const float y=body_&&animation.query(anchor_,frame.ticks).value_or(0)>=.99f?frame.hierarchy.at(body_)[13]:base[13];
    const auto offset=XMVector3TransformCoord(XMVectorSet(base[12],y,base[14],1),inv);
    // A passenger attached to a vehicle actor is translated into its seat.
    // A map anchor (bed, stool, table) is a placement reference, not a
    // mount: the portrait must still follow the animation's BustupBase
    // signal and Bip01 height. Ignore neither just because it has a parent.
    const auto parent=animation.attachmentParent(actor_,frame.ticks);
    const bool mounted=parent>=0&&animation.scene().nodes.at(parent).name.starts_with("Actor/");
    const auto center=(mounted?XMVectorSetY(offset,0):offset)+XMVectorSet(0,-tuple_[1],0,0);
    const auto view=inv*XMMatrixLookAtRH(center+XMVectorSet(0,0,tuple_[2],0),center,XMVectorSet(0,-1,0,0));
    // 2eb8b0: a solo speaker uses its side of the camera. For an
    // exchange compare the two origins in view space, before perspective.
    // Shop portraits belong to the merchant UI rather than the conversation.
    const auto lens=scene::cameraMatrices(animation.scene(),frame,camera,640,448);
    const XMFLOAT4X4 cameraView(lens.view.data());
    const auto screenX=[&](size_t actor){
        const auto& h=frame.hierarchy.at(actor);
        const auto p=XMVector3TransformCoord(XMVectorSet(h[12],h[13],h[14],1),XMLoadFloat4x4(&cameraView));
        return XMVectorGetX(p);
    };
    const bool right=placement!=Placement::Shop&&screenX(actor_)>=(placement==Placement::Paired?screenX(other):0.f);
    const float width=placement==Placement::Shop?250.f:320.f;
    const float origin=320+tuple_[0]*640/192;
    const float cx=right?width-origin:origin,focal=320/std::tan(XM_PI/12),fy=focal*480/448,n=focal*576/10240;
    auto projection=XMMatrixPerspectiveOffCenterRH(-cx*n/focal,(width-cx)*n/focal,-240*n/fy,80*n/fy,n,16700000);
    const float left=right?1-width/640:0;
    scene::ActorInset result{{},{left,160.f/480,left+width/640,1},mask_,1};
    XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(result.viewProjection.data()),view*projection);
    return result;
}
}
