#pragma once
#include "asset_profiles.h"
#include "combat_contacts.h"
#include "combat_locomotion.h"
#include "combat_strike.h"
#include "combat_support_geometry.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>

namespace radiata::frontend {
// One instance per scene. IDs include the high-word spawn index: configuring
// one monster's attack must never change a sibling's reach or active owner.
class RoadGeometry {
    using Point=scene::Vec3;
    struct FlightRule {
        unsigned projectile=0,kind=0;
        scene::Channel translation;
        Point offset{},center{},extents{};
        bool sphere=false;
        float speed=0,accel=0,minimum=0,limit=0;
        float pitch=0,gravity=0,bounce=0;
        unsigned burstActor=0,burstTime=0;
        Point burstCenter{};
        float burstRadius=0;
    };
    std::map<std::pair<unsigned,unsigned>,FlightRule> flights_;
    struct ShotPose { Point offset{}; float roll{}; };
    std::map<std::pair<unsigned,unsigned>,std::map<unsigned,ShotPose>> volleys_;
    struct Move {
        scene::CombatApproachSpec approach;
        float radius=0;
        unsigned mode=0,cooldown=0;
        uint8_t strikeMask=0;
        bool direct=false;
    };
    struct Actor {
        std::optional<size_t> node;
        unsigned mask=0;
        std::map<unsigned,Move> moves;
    };
    scene::CombatContactGeometry contacts_;
    scene::CombatSupportGeometry support_;
    std::map<unsigned,Actor> actors_;

    static void check(bool ok){
        if(!ok)throw std::runtime_error("Invalid field attack geometry");
    }
    void readFlights(std::istream& input,bool player=false){
        unsigned count=1;
        std::string magic;
        if(!player)check(bool(input>>magic>>count)&&magic=="RADIATA_FIELD_FLIGHTS_V1"&&count&&count<=2048);
        auto point=[&](Point& p){
            for(float& v:p)check(bool(input>>v)&&std::isfinite(v)&&std::abs(v)<=10000.f);
        };
        while(count--){
            unsigned actor,clip;
            FlightRule rule;
            check(bool(input>>actor>>clip>>rule.projectile>>rule.kind)&&actor&&actor<65536&&clip<=255&&
                  rule.projectile>=4000&&rule.projectile<5000&&rule.kind>=1&&rule.kind<=5);
            if(player)check(actor==1&&clip==75&&rule.kind==1);
            if(rule.kind==4){
                point(rule.burstCenter);
                check(bool(input>>rule.burstRadius>>rule.burstTime)&&rule.burstRadius>0&&
                      rule.burstRadius<=100000&&rule.burstTime==1);
            }else{
                point(rule.offset);point(rule.center);point(rule.extents);
                for(float v:rule.extents)check(v>0);
                check(bool(input>>rule.sphere>>rule.speed>>rule.accel>>rule.minimum>>rule.limit>>
                           rule.pitch>>rule.gravity>>rule.bounce>>rule.burstActor)&&
                      rule.speed>0&&rule.speed<=10000&&rule.accel>=-100&&rule.accel<=100&&
                      rule.minimum>=0&&(rule.accel>0?rule.minimum>=rule.speed&&rule.minimum<=10000:rule.minimum<=rule.speed)&&rule.limit>=0&&rule.limit<=10000&&
                      rule.pitch>=0&&rule.pitch<=1.571f&&rule.gravity>=0&&rule.gravity<=10000&&
                      rule.bounce>=0&&rule.bounce<1);
                check((rule.kind==1||rule.kind==5)?rule.minimum>0&&rule.limit>0:rule.gravity>0);
                if(rule.kind==5){
                    unsigned keys=0;
                    check(!rule.burstActor&&bool(input>>keys)&&keys>=2&&keys<=256);
                    auto& channel=rule.translation;
                    channel.cubic=true;channel.dimensions=3;channel.keys.resize(keys);
                    float prev=-1;
                    for(auto& k:channel.keys){
                        check(bool(input>>k.time)&&k.time>prev&&k.time<65536);
                        prev=k.time;
                        for(auto* a:{&k.value,&k.incoming,&k.outgoing})
                            for(auto& v:*a)check(bool(input>>v)&&std::abs(v)<=10000);
                    }
                    check(channel.keys.front().time==0);
                }
                if(rule.burstActor){
                    point(rule.burstCenter);
                    check(bool(input>>rule.burstRadius>>rule.burstTime)&&rule.burstRadius>0&&
                          rule.burstRadius<=10000&&rule.burstTime&&rule.burstTime<=3600);
                }
            }
            check(flights_.emplace(std::pair{actor,clip},rule).second);
        }
    }
    const Move* find(unsigned key,unsigned clip)const{
        const auto actor=actors_.find(key);
        if(actor==actors_.end())return nullptr;
        const auto move=actor->second.moves.find(clip);
        return move==actor->second.moves.end()?nullptr:&move->second;
    }
    bool bound(unsigned key)const{
        const auto actor=actors_.find(key);
        return actor!=actors_.end()&&actor->second.node.has_value();
    }
    void read(const scene::Scene& world,std::istream& input,size_t prior=0,
              const std::map<unsigned,unsigned>& models={}){
        unsigned count;
        std::string magic;
        check(bool(input>>magic>>count)&&magic=="RADIATA_FIELD_REACH_V1"&&count&&count<=1024);
        size_t boundCount=0;
        while(count--){
            unsigned key,model,mask,clips;
            int offset;
            check(bool(input>>key>>model>>mask>>offset>>clips)&&key&&key<=0xffffff&&model&&model<=255&&
                  !(mask&~44u)&&(!mask||(mask&32))&&(offset==-20||offset==0||offset==20)&&clips&&clips<=256);
            auto [position,inserted]=actors_.try_emplace(key);
            check(inserted);
            auto& actor=position->second;
            actor.mask=mask;
            // The shared reach table includes both the field and resident
            // challenge rosters. Only the current scene's rigs are loaded.
            if(auto it=models.find(key);it!=models.end())model=it->second;
            const bool exists=contacts_.hasActor(key,model);
            check(exists==support_.hasActor(key,model));
            if(exists){
                check(mask!=0);
                actor.node=world.find("Actor/"+std::to_string(key&65535)+":"+std::to_string(key>>16));
                ++boundCount;
            }
            while(clips--){
                scene::CombatTechniqueAction action;
                auto& m=action.metadata;
                auto& p=action.parameters.emplace_back();
                bool direct;
                check(bool(input>>action.id>>m[0]>>m[1]>>m[2]>>m[3]>>p.flags02>>p.property08>>
                           p.angle0a>>p.property0c>>p.flags0e>>direct)&&action.id<=255&&
                      (m[2]==0||m[2]==1||m[2]==10)&&(m[3]==0||m[3]==3)&&p.property0c<=65535);
                const auto state=scene::combatSetStrikeParameter({-1,scene::combatActivatedGeometry601Flags()},
                                                                  p,float(offset));
                const auto owners=scene::combatContactOwnerMask(12,state.state.handleFlags);
                check(!direct||!mask||(mask&owners));
                Move move{scene::combatApproachSpec(action),state.envelopeRadius.value(),m[3],
                          p.property0c,owners,direct};
                check(actor.moves.emplace(action.id,move).second);
            }
        }
        if(!prior){
            readFlights(input);
            if(input>>magic){
                unsigned sets;
                check(magic=="RADIATA_FIELD_VOLLEYS_V1"&&bool(input>>sets)&&sets&&sets<=flights_.size());
                while(sets--){
                    unsigned actor,clip,n;
                    check(bool(input>>actor>>clip>>n)&&n>=2&&n<=16);
                    const auto key=std::pair{actor,clip};
                    auto rule=flights_.find(key);
                    check(rule!=flights_.end()&&rule->second.kind==1&&rule->second.offset==Point{}&&!volleys_.contains(key));
                    auto& schedule=volleys_[key];
                    while(n--){
                        unsigned frame;
                        ShotPose pose;
                        check(bool(input>>frame)&&frame<65536&&(schedule.empty()||schedule.rbegin()->first<frame));
                        for(auto& v:pose.offset)check(bool(input>>v)&&std::abs(v)<=10000);
                        check(bool(input>>pose.roll)&&std::abs(pose.roll)<=6.284f);
                        schedule.emplace(frame,pose);
                    }
                }
            }
        }
        check(prior+boundCount==support_.size()&&!(input>>magic));
    }
    static scene::CombatTargetPosition point(const scene::Vec3& p){return {p[0],p[1],p[2]};}
public:
    RoadGeometry(const AssetProfiles& assets,const scene::Scene& world,bool challenge,
                 std::span<const std::filesystem::path> packs={},const std::map<unsigned,unsigned>& models={}):
        contacts_(world,assets.resolve(challenge?"Config/duel-contacts.txt":"Config/roadbattle-contacts.txt").path),
        support_(world,assets.resolve(challenge?"Config/duel-support.txt":"Config/roadbattle-support.txt").path){
        auto append=[&](const auto& p){
            contacts_.add(world,assets.resolve(p/"contacts.txt").path);
            support_.add(world,assets.resolve(p/"support.txt").path);
        };
        for(auto& p:packs)if(p.parent_path()!="Combat/Summons")append(p);
        std::ifstream input(assets.resolve("Config/roadbattle-reach.txt").path);
        read(world,input,0,models);
        for(auto& p:packs)if(p.parent_path()=="Combat/Summons"){
            const auto prior=support_.size();
            append(p);
            std::ifstream extra(assets.resolve(p/"reach.txt").path);
            read(world,extra,prior);
        }
    }
    // The contact owners belong to the rig; reach belongs to the equipped
    // style and the selected strike within that move, not the starting sword.
    unsigned playerFlight(std::istream& input){
        readFlights(input,true);
        const auto& rule=flights_.at({1,75});
        check(!rule.burstActor&&rule.accel==0);
        return rule.projectile;
    }
    void playerMove(const scene::CombatTechniqueAction& action,unsigned index,int offset){
        auto& actor=actors_.at(1);
        const auto& p=action.parameters.at(index);
        const auto state=scene::combatSetStrikeParameter({-1,scene::combatActivatedGeometry601Flags()},p,float(offset));
        const auto mask=scene::combatContactOwnerMask(12,state.state.handleFlags);
        check((mask&actor.mask)&&state.envelopeRadius.has_value());
        actor.moves[action.id]=Move{scene::combatApproachSpec(action),*state.envelopeRadius,
            action.metadata[3],p.property0c,mask,true};
    }
    // 0 = selected victim only. 3 = all living opposing candidates in roster
    // order, each with its own overlap and cooldown. Missing => selected only.
    unsigned targetMode(unsigned attacker,unsigned clip)const{
        const auto* move=find(attacker,clip);
        return move?move->mode:0;
    }
    unsigned cooldown(unsigned attacker,unsigned clip)const{
        const auto* move=find(attacker,clip);
        return move?move->cooldown:65535; // 0xffff lasts until the strike clears.
    }
    // Sample the decision pose before changing the actor's action. Kind 0
    // uses BOTH posed surface projections; kind 1 needs only the receiver.
    // nullopt is an unbound model/special action, never an authored miss.
    std::optional<bool> inRange(const scene::Frame& pose,unsigned attacker,unsigned target,unsigned clip,
                                Point* receiver=nullptr){
        const auto* move=find(attacker,clip);
        if(!move||!bound(attacker)||!bound(target)||move->approach.kind>1)return {};
        const auto& source=actors_.at(attacker);
        const auto& root=pose.nodes.at(*source.node).world;
        const scene::Vec3 center{root[12],root[13],root[14]};
        const auto goal=support_.query(pose,target,32,center);
        if(receiver)*receiver=goal.point;
        scene::CombatApproachGeometry geometry{point(center),point(goal.point),{},{}};
        if(!move->approach.kind){
            if(!(source.mask&4))return {};
            // 0xffff expands to a finite sentinel larger than the support
            // catalog budget. It is a global cast, not a giant RTA sphere.
            if(move->radius>1e8f)return true;
            support_.configureApproachEnvelope(attacker,move->radius,move->approach.envelopeAngle);
            const auto self=support_.query(pose,attacker,4,goal.point);
            geometry.selfSupport=point(self.point);
            geometry.selfReference=point(self.reference);
            // A zero planar ray projects to the center; a strict zero-range
            // gap test alone would make an already touching pair chase forever.
            if(std::abs(goal.point[0]-self.reference[0])<1e-5f&&
               std::abs(goal.point[2]-self.reference[2])<1e-5f)return true;
        }
        return scene::combatApproachInRange(move->approach,geometry);
    }
    // Sample the live strike frame AFTER root travel, including the currently
    // blended bones. Reuse that frame for every recipient of this window.
    std::optional<bool> strike(const scene::Frame& pose,unsigned attacker,unsigned target,unsigned clip){
        const auto* move=find(attacker,clip);
        if(!move)return {};
        if(!move->direct)return false; // A projectile/cast launch cannot itself hit.
        if(!bound(attacker)||!bound(target))return {};
        contacts_.configureEnvelope(attacker,move->radius);
        return bool(contacts_.strikeOverlap(pose,attacker,move->strikeMask,target,32,
                                           move->approach.envelopeAngle));
    }
    // Detached volumes have their own shape and timeline. Test them against
    // the entire posed hurt chain, not just the first upper-body anchor.
    template<class Intersects>
    std::optional<bool> receives(const scene::Frame& pose,unsigned target,Intersects intersects)const{
        if(!bound(target))return {};
        for(const auto& owner:contacts_.posedOwners(pose,target))if(owner.flags&32)
            for(const auto& sphere:owner.shapes)if(!(sphere.flags&16)&&intersects(sphere.center,sphere.radius))return true;
        return false;
    }
    struct Flight {
        bool active=false,expired=false,burst=false;
        unsigned burstActor=0;
        // CombatEffects adds the origin offset itself. A detonated child
        // instead starts at its parent's actual world-space origin.
        Point position{},burstOrigin{};
        float yaw=0,roll=0;
        FlightRule rule;
        Point origin{};
        float floor=0,vertical=0,speed=0,time=0,distance=0,elevation=0;
        unsigned burstAge=0;
    };
    Flight launch(unsigned key,unsigned clip,Point root,float yaw,Point target={},unsigned frame=0)const{
        Flight flight;
        if(auto it=volleys_.find({key&65535,clip});it!=volleys_.end()){
            const auto shot=it->second.find(frame);
            check(shot!=it->second.end());
            const auto& p=shot->second.offset;
            const float c=std::cos(yaw),s=std::sin(yaw);
            root={root[0]+c*p[0]+s*p[2],root[1]+p[1],root[2]+c*p[2]-s*p[0]};
            flight.roll=shot->second.roll;
        }
        flight.position=root;flight.yaw=yaw;
        const auto rule=flights_.find({key&65535,clip});
        check(rule!=flights_.end());
        flight.rule=rule->second;
        const auto& r=flight.rule;
        flight.active=true;
        flight.burstActor=r.burstActor;
        if(r.kind==4){
            // Stationary, already activated by the caster. Its separate
            // renderable layer is motion-triggered, not a projectile body.
            flight.burst=true;
            flight.burstOrigin=root;
            return flight;
        }
        if(r.kind==3)flight.position=target; // Falling rocks lock the target at launch.
        flight.floor=flight.position[1];
        if(r.kind==3)flight.position[1]+=r.offset[1];
        else flight.floor-=r.offset[1];
        flight.origin=flight.position;
        flight.vertical=r.speed*std::sin(r.pitch);
        flight.speed=r.speed*std::cos(r.pitch);
        return flight;
    }
    static void advance(Flight& f){
        if(!f.active||f.expired)return;
        const auto& r=f.rule;
        if(f.burst){
            // A launched stationary effect reaches this function on the
            // spawn tick; detonate() already sampled a travelling hit then.
            f.expired=f.burstAge++>=r.burstTime;
            return;
        }
        if(r.kind==1||r.kind==5){
            // 2bea50..2bec68: test previous displacement, then apply
            // acceleration and clamp velocity BEFORE advancing local Z.
            if(f.distance>=r.limit){f.expired=true;return;}
            f.speed=r.accel>0?std::min(r.minimum,f.speed+r.accel):std::max(r.minimum,f.speed+r.accel);
            f.distance+=f.speed;
            if(r.kind==5)f.time+=1.f;
        }else{
            // 2bf060: absolute displacement since launch (or last bounce).
            // The field battle host currently supplies a flat combat floor.
            f.distance=f.speed*f.time;
            f.position[1]=f.origin[1]+(0.5f*r.gravity*f.time-f.vertical)*f.time;
        }
        const float forward=f.distance*std::cos(f.elevation);
        if(f.elevation)f.position[1]=f.origin[1]-f.distance*std::sin(f.elevation);
        f.position[0]=f.origin[0]+forward*std::sin(f.yaw);
        f.position[2]=f.origin[2]+forward*std::cos(f.yaw);
        if(r.kind!=1&&r.kind!=5){
            f.time+=1.f/60.f;
            if(f.position[1]>=f.floor&&r.gravity*f.time>f.vertical){
                // 29a304 -> 2bed20. Stop once the rebound loses its energy.
                f.position[1]=f.floor;
                f.vertical=std::abs(f.vertical-r.gravity*f.time)*r.bounce;
                f.speed*=r.bounce;
                f.origin=f.position;
                f.time=1.f/60.f;
                f.expired=f.vertical<50.f;
            }
        }
    }
    static bool detonate(Flight& f){
        if(!f.active||!f.burstActor||f.burst)return false;
        f.burst=true;f.expired=false;f.burstAge=1;
        const auto& off=f.rule.offset;
        const float c=std::cos(f.yaw),s=std::sin(f.yaw);
        f.burstOrigin={f.position[0]+c*off[0]+s*off[2],f.position[1]+off[1],
                       f.position[2]-s*off[0]+c*off[2]};
        return true;
    }
    bool overlap(const scene::Frame& pose,const Flight& f,unsigned target)const{
        if(!f.active||f.expired)return false;
        const auto& r=f.rule;
        const auto& p=f.burst?f.burstOrigin:f.position;
        auto center=f.burst?r.burstCenter:r.center;
        if(r.kind==5&&!f.burst){
            const auto local=scene::sample(r.translation,std::fmod(f.time,r.translation.keys.back().time));
            for(unsigned i=0;i<3;++i)center[i]+=local[i];
        }
        const float c=std::cos(f.yaw),s=std::sin(f.yaw);
        return receives(pose,target,[&](const Point& q,float radius){
            const float x=q[0]-p[0],z=q[2]-p[2];
            Point local{c*x-s*z,q[1]-p[1],s*x+c*z};
            if(f.roll&&!f.burst){
                const float cr=std::cos(f.roll),sr=std::sin(f.roll);
                local={cr*local[0]+sr*local[1],cr*local[1]-sr*local[0],local[2]};
            }
            const bool sphere=f.burst||r.sphere;
            if(sphere)radius+=f.burst?r.burstRadius:r.extents[0];
            float d=0;
            for(unsigned i=0;i<3;++i){
                float v=std::abs(local[i]-center[i]);
                if(!sphere)v=std::max(0.f,v-r.extents[i]);
                d+=v*v;
            }
            return d<=radius*radius;
        }).value_or(false);
    }
};
}
