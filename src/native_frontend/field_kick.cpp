#include "field_kick.h"
#include "asset_profiles.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

namespace radiata::frontend {
namespace {
void checkKick(bool valid,const char* message){if(!valid)throw std::runtime_error(message);}
double crossXZ(scene::Vec3 a,scene::Vec3 b,scene::Vec3 p){
    return (double(b[0])-a[0])*(double(p[2])-a[2])-(double(b[2])-a[2])*(double(p[0])-a[0]);
}
}

void FieldKick::bind(scene::Scene& world,const AssetProfiles& assets,bool escort){
    scene::Scene curves(assets.resolve(escort?"Scenes/Escort/Motions/field-reactions.rmotion":
                                             "Scenes/Trainee/Motions/field-reactions.rmotion").path);
    checkKick(curves.motionOnly&&curves.ticksPerSecond==world.ticksPerSecond,
              "Invalid field reaction motion");
    // The map already owns marker times, meshes, and parent links. Add only
    // missing local transforms to that same node so descendants inherit the
    // result, and normal clip playback controls the reaction's whole clock.
    std::vector<uint32_t> targets;
    for(const auto& node:curves.nodes){
        checkKick(node.name.starts_with("Map/"),"Invalid field reaction target");
        const auto index=world.find(node.name);
        checkKick(world.control(index)!=nullptr,"Missing field reaction markers");
        targets.push_back(static_cast<uint32_t>(index));
    }
    std::set<uint32_t> positions,rotations;
    for(const auto& c:world.channels){
        if(c.property==scene::Property::Position)positions.insert(c.node);
        if(c.property==scene::Property::Rotation)rotations.insert(c.node);
    }
    for(const auto& c:world.quaternions)rotations.insert(c.node);
    for(auto& c:curves.channels){
        checkKick(c.property==scene::Property::Position&&c.node>=0,"Unexpected field reaction curve");
        c.node=static_cast<int32_t>(targets.at(c.node));
        checkKick(positions.insert(c.node).second,"Duplicate field reaction position");
        world.channels.push_back(std::move(c));
    }
    for(auto& c:curves.quaternions){
        c.node=targets.at(c.node);
        checkKick(rotations.insert(c.node).second,"Duplicate field reaction rotation");
        world.quaternions.push_back(std::move(c));
    }
}

void FieldKick::reset(){
    start_=sound_=0;
    item_=0;
    playing_=consumed_=impact_=currency_=false;
    message_.clear();
}

void FieldKick::restore(scene::AnimationController& animation,uint64_t tick,uint32_t map,
                        const std::set<uint32_t>& claimed){
    interrupted_.clear();
    const auto group=maps_.find(map);
    if(group==maps_.end())return;
    for(const auto& event:group->second)for(const auto& clip:event.open){
        if(event.idle){
            const auto root=animation.scene().find(clip.node);
            scene::ClipRequest pose;
            pose.markers=pose.descendants=true;
            pose.mode=event.startIdle?scene::ClipMode::Loop:scene::ClipMode::Hold;
            pose.first=event.idle->first;pose.last=event.idle->last;
            animation.play(tick,root,pose);
            continue;
        }
        if(clip.first!=10||clip.last!=30)continue;
        scene::ClipRequest pose;
        pose.markers=true;
        pose.first=pose.last=claimed.contains(event.flag)?clip.last:clip.first;
        animation.play(tick,animation.scene().find(clip.node),pose);
    }
}

void FieldKick::resumeProps(scene::AnimationController& animation,uint64_t tick){
    for(auto it=interrupted_.begin();it!=interrupted_.end();){
        if(!animation.complete(it->first,tick)){++it;continue;}
        scene::ClipRequest idle;idle.markers=idle.descendants=true;
        idle.mode=scene::ClipMode::Loop;
        idle.first=it->second.first;idle.last=it->second.last;
        animation.play(tick,it->first,idle);
        it=interrupted_.erase(it);
    }
}

void FieldKick::load(const std::filesystem::path& path){
    checkKick(std::filesystem::file_size(path)<=16*1024*1024,"Oversized field kick catalog");
    std::ifstream in(path);
    std::string tag;
    uint32_t count;
    FieldKick result;
    checkKick(bool(in>>tag>>count>>std::quoted(result.motion_)>>result.blend_>>result.first_>>result.last_
        >>result.reach_>>std::quoted(result.obtained_)>>std::quoted(result.full_)>>result.swing_>>result.contact_)
        &&tag=="RADIATA_FIELD_KICKS_V2"&&count<=8192&&!result.motion_.empty()
        &&!result.obtained_.empty()&&result.swing_&&result.contact_
        &&result.blend_<=120&&result.first_<result.last_&&result.last_<=600
        &&result.reach_>0&&result.reach_<=500,"Invalid field kick header");
    std::set<std::pair<uint32_t,uint32_t>> seen;
    auto readPoint=[&](scene::Vec3& p){
        if(!(in>>p[0]>>p[1]>>p[2]))return false;
        for(float v:p)if(!std::isfinite(v)||std::abs(v)>1e7f)return false;
        return true;
    };
    for(uint32_t i=0;i<count;++i){
        uint32_t map,faces,open,close;
        Event e{};
        checkKick(bool(in>>map>>e.id>>e.flag>>e.item>>e.quantity>>std::quoted(e.name)>>faces>>open>>close)
            &&map&&map<=65535&&e.id&&e.id<=65535&&seen.emplace(map,e.id).second
            &&e.flag<=65535&&e.item<1024&&e.quantity<=99999999&&e.name.size()<=128
            &&(e.flag?(e.quantity&&!e.name.empty()):(!e.quantity&&!e.item&&e.name.empty()))
            &&faces&&faces<=4096&&open&&open<=128&&close<=128,"Invalid field kick event");
        auto readClips=[&](std::vector<Clip>& clips,uint32_t count){
            while(count--){
                Clip c{};
                checkKick(bool(in>>std::quoted(c.node)>>c.first>>c.last)&&c.node.size()<=256
                    &&c.node.starts_with("Map/"+std::to_string(map)+"/")
                    &&c.first>=0&&c.last>c.first&&c.last<=65535,"Invalid field object reaction");
                clips.push_back(std::move(c));
            }
        };
        readClips(e.open,open);readClips(e.close,close);
        if(open==2&&e.open.back().first==10&&e.open.back().last==30)
            checkKick(e.flag&&close==1&&e.open.back().node==e.close.front().node&&
                      e.close.front().first==40&&e.close.front().last==50,"Invalid chest rollback");
        for(uint32_t j=0;j<faces;++j){
            Triangle t;
            checkKick(readPoint(t.a)&&readPoint(t.b)&&readPoint(t.c)
                &&std::abs(crossXZ(t.a,t.b,t.c))>1e-6,"Invalid field kick footprint");
            if(crossXZ(t.a,t.b,t.c)<0)std::swap(t.b,t.c);
            e.footprint.push_back(t);
        }
        result.maps_[map].push_back(std::move(e));
    }
    if(in>>tag){
        checkKick(tag=="RADIATA_KICK_RESPONSES_V1"&&bool(in>>count)&&count<=1024,"Invalid kick responses");
        while(count--){
            uint32_t map,actor;Response r;
            checkKick(bool(in>>map>>actor>>r.speed>>r.range>>r.returnRange)&&map&&actor&&
                      r.speed>0&&r.speed<=8&&r.returnRange>0&&r.range>r.returnRange&&r.range<=4096&&
                      result.responses_.emplace(std::make_pair(map,actor),r).second,"Invalid kick response");
        }
        if(in>>tag){
            checkKick(tag=="RADIATA_PROP_LOOPS_V1"&&bool(in>>count)&&count<=seen.size(),"Invalid prop loops");
            while(count--){
                uint32_t map,id,first,last,initial;
                checkKick(bool(in>>map>>id>>first>>last>>initial)&&first<last&&last<=65535&&initial<=1&&
                          seen.contains({map,id}),"Invalid prop loop");
                auto& entries=result.maps_.at(map);
                auto& e=*std::find_if(entries.begin(),entries.end(),[id](const auto& event){return id==event.id;});
                checkKick(!e.idle&&!e.flag&&e.open.size()==1&&e.close.empty(),"Unexpected prop loop owner");
                e.idle=Clip{e.open.front().node,float(first),float(last)};
                e.startIdle=initial!=0;
            }
            checkKick(!(in>>tag),"Trailing field kick data");
        }
    }
    *this=std::move(result);
}

const FieldKick::Event* FieldKick::probe(uint32_t map,scene::Vec3 point)const{
    const auto found=maps_.find(map);
    if(found==maps_.end())return nullptr;
    // Kick surfaces usually extend beyond the walkable floor. Sample the
    // authored point directly, without clipping the probe to the player's mesh.
    for(const auto& event:found->second)for(const auto& t:event.footprint){
        const double a=crossXZ(t.b,t.c,point),b=crossXZ(t.c,t.a,point),c=crossXZ(t.a,t.b,point);
        if(std::min({a,b,c}) < -1e-6*(a+b+c))continue;
        const double y=(a*t.a[1]+b*t.b[1]+c*t.c[1])/(a+b+c);
        if(std::abs(y-point[1])<=reach_)return &event;
    }
    return nullptr;
}

bool FieldKick::tick(scene::AnimationController& animation,uint64_t tick,uint32_t map,
                     scene::Vec3 position,float yaw,bool pressed,const std::string& graph,
                     std::set<uint32_t>& claimed,std::map<uint32_t,uint32_t>& inventory,bool npcContact,size_t camera){
    impact_=false;fixture_=0;
    if(!playing_){
        if(!message_.empty())return true;
        if(!pressed)return false;
        checkKick(animation.motionDuration(motion_).value_or(0)>=last_,"Missing field kick motion or contact window");
        scene::MotionRequest request;
        request.blend=float(blend_);
        animation.requestMotion(tick,motion_,request);
        // Queue a return even if a dialogue pauses the field on the hit tick.
        animation.requestMotionState(tick,graph,{"idle",false});
        start_=tick;playing_=true;consumed_=false;
    }
    checkKick(tick>=start_,"Nonchronological field kick");
    const auto elapsed=tick-start_;
    if(elapsed>=blend_+animation.motionDuration(motion_).value()){
        playing_=false;
        return !message_.empty();
    }
    if(consumed_||elapsed<blend_+first_||elapsed>=blend_+last_)return true;
    consumed_=true;
    position[0]+=std::sin(yaw)*reach_;
    position[2]+=std::cos(yaw)*reach_;
    auto e=npcContact?nullptr:probe(map,position);
    sound_=(npcContact||e)?contact_:swing_;
    if(e||npcContact)effects_.play(animation,tick,camera,"contact");
    if(!e){impact_=npcContact;return true;}
    // A drawer/locker waits for *every* member of its reaction group.
    // Determine the next phase from the actual marker, not a second boolean
    // which could be lost on room re-entry or get ahead of a still-open door.
    const bool chest=e->open.size()==2&&e->open.back().first==10&&e->open.back().last==30;
    if(chest&&claimed.contains(e->flag))return true;
    const auto slot=inventory.find(e->item);
    const auto previous=slot==inventory.end()?0u:slot->second;
    const uint32_t capacity=e->item?99u:99999999u;
    const bool full=e->item&&freeSpace?e->quantity>freeSpace(e->item):
        previous>=capacity||e->quantity>capacity-previous;
    bool close=false;
    if(e->idle){
        const auto root=animation.scene().find(e->open.front().node);
        if(!interrupted_.emplace(root,*e->idle).second)return true;
    }else for(const auto& clip:e->open){
        if(!animation.complete(animation.scene().find(clip.node),tick))return true;
    }
    if(!chest)for(const auto& clip:e->close){
        if(clip.first==e->open.front().first)continue; // shared shake, not the latch
        const auto node=animation.scene().find(clip.node);
        close=animation.query(node,tick)==clip.first;
        break;
    }
    for(const auto& clip:close?e->close:e->open){
        scene::ClipRequest request;
        request.first=clip.first;request.last=clip.last;
        // The lid's opening and rollback arcs are contiguous; if the bag
        // rejects the grant let it finish both arcs and remain retryable.
        if(chest&&full&&clip.first==10)request.last=e->close.front().last;
        // Normally a marked object owns its clock. A looping prop interrupts
        // the entire idle subtree, then resumes it when this clip finishes.
        request.markers=true;
        request.replace=request.descendants=e->idle.has_value();
        animation.play(tick,animation.scene().find(clip.node),request);
    }
    std::cout<<"field_kick map="<<map<<" event="<<e->id<<" tick="<<tick<<" close="<<close<<'\n';
    if(!e->flag){fixture_=e->id;closing_=close;}
    if(close||!e->flag||claimed.contains(e->flag))return true;
    currency_=!full&&e->item==0;
    item_=e->item;
    effects_.play(animation,tick,camera,"find");
    if(full){
        item_=UINT32_MAX;
        message_=full_;
        return true;
    }
    // Share source flags across events and remember them only after the
    // transfer succeeds. Item ID zero is the field ledger's currency slot.
    inventory[e->item]=previous+e->quantity;
    claimed.insert(e->flag);
    // Both acquisitions use RMF 204/7 row 23. Currency replaces only
    // the item name with the amount; the banner supplies its crest.
    message_=obtained_+(currency_?std::to_string(e->quantity):e->name);
    if(e->item&&e->quantity>1)message_+=" x"+std::to_string(e->quantity);
    std::cout<<"field_reward flag="<<e->flag<<" item="<<e->item<<" quantity="<<e->quantity<<'\n';
    return true;
}
}
