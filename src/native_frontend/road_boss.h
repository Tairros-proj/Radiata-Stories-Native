#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <istream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace radiata::frontend {
// Schedules the two mine BCB families. Position, movement, contact,
// recovery, voice and damage remain owned by the shared battle handlers.
class BossDecisions {
    static void check(bool ok){if(!ok)throw std::runtime_error("Invalid boss decision table");}
public:
    enum class Action { Idle, Pursue, Guard, Attack };
    struct Pick { Action action; unsigned clip=0; };
    struct State {
        unsigned idle=0,move=0,guard=0;
        bool preparing=false;
        uint64_t observed=0;
    };
    struct Profile {
        std::vector<unsigned> primary;
        unsigned rearClip=0,guardClip=0;
        unsigned axis=0,width=0,rearGap=0,approachGap=0;
        unsigned idleLimit=0,moveTicks=0,health=0,chance=0,closeGap=0;
        unsigned firstEnd=0,secondEnd=0,crowd=0;
        unsigned nearGap=0,farGap=0,counterGap=0,counterChance=0;
        struct Lane { unsigned guardEnd,attackEnd,guardLimit; };
        std::array<Lane,2> lanes{};

        bool scanning(const State& s)const{return !s.preparing&&!s.guard;}
        bool rear(float gap,float delta)const{
            // Target filter 22 adds its axis to the caster's yaw then
            // checks the shortest angular difference against half the arc.
            constexpr float radians=.01745329252f,turn=6.28318530718f;
            return rearClip&&gap<=rearGap&&
                std::abs(std::remainder(delta-radians*axis,turn))<=radians*(width/2);
        }
        template<class Roll,class Select>
        Pick step(State& s,float gap,float delta,unsigned hp,unsigned maximum,unsigned opponents,
                  uint64_t swing,Roll& roll,Select& select)const{
            check(hp&&hp<=maximum&&opponents&&std::isfinite(gap)&&std::isfinite(delta));
            auto attack=[&](unsigned clip){s={};return Pick{Action::Attack,clip};};
            const auto random=[&](unsigned limit){return unsigned(roll()%limit);};
            if(rearClip){
                // State 0 step 0 checks the rear cone exactly once. Steps
                // 1..4 do not reroll while a movement/idle timer is active.
                if(!s.preparing){
                    if(rear(gap,delta))return attack(rearClip);
                    s.preparing=true;
                    if(gap<=approachGap)s.idle=random(idleLimit);
                    else s.move=moveTicks;
                }
                if(s.idle){--s.idle;return {Action::Idle};}
                if(s.move){--s.move;return {Action::Pursue};}
                const auto percent=std::max(1u,unsigned(uint64_t(hp)*100/maximum));
                if(percent<=health&&random(100)<chance)return attack(primary[1]);
                if(gap<=closeGap){
                    unsigned r=random(100);
                    if(r<firstEnd)return attack(primary[2]);
                    if(r<secondEnd)return attack(primary[3]);
                }
                return attack(primary[opponents>=crowd?3:2]);
            }
            // The guard program uses selector 108, not direct commands.
            // One target attack is one opportunity, not one roll per tick.
            auto strike=[&]{return attack(primary[select.next()%primary.size()]);};
            if(s.guard){
                if(swing&&swing!=s.observed&&gap<=counterGap){
                    s.observed=swing;
                    if(random(100)<counterChance)return strike();
                }
                --s.guard;
                return {Action::Guard,guardClip};
            }
            // State 0's range selector is a hook: re-evaluate it even
            // when the underlying movement step is waiting or pursuing.
            if(gap>=0&&gap<farGap){
                const auto& lane=lanes[gap<nearGap?0:1];
                unsigned r=random(100);
                if(r<lane.guardEnd){
                    s={};
                    s.guard=random(lane.guardLimit);
                    if(s.guard)--s.guard;
                    return {Action::Guard,guardClip};
                }
                if(r<lane.attackEnd)return strike();
                // Utility action unavailable: resume the underlying step.
            }
            if(!s.move&&!s.idle){
                s.idle=random(idleLimit);
                s.move=moveTicks;
            }
            if(s.idle){--s.idle;return {Action::Idle};}
            --s.move;
            return {Action::Pursue};
        }
    };
    const Profile* find(unsigned actor)const{
        auto it=profiles_.find(actor);return it==profiles_.end()?nullptr:&it->second;
    }
    void load(std::istream& in){
        std::string magic;
        unsigned count;
        check(bool(in>>magic>>count)&&magic=="RADIATA_BOSS_DECISIONS_V1"&&count&&count<=256);
        std::map<unsigned,Profile> next;
        while(count--){
            Profile p;
            unsigned actor,family,n;
            check(bool(in>>actor>>family>>n)&&actor&&actor<2000&&n&&n<=32);
            while(n--){
                unsigned clip;
                check(bool(in>>clip)&&clip>=25&&clip<35&&
                      std::find(p.primary.begin(),p.primary.end(),clip)==p.primary.end());
                p.primary.push_back(clip);
            }
            if(family==1){
                p.rearClip=p.primary[0];
                check(p.primary.size()==4&&bool(in>>p.axis>>p.width>>p.rearGap>>p.approachGap>>
                      p.idleLimit>>p.moveTicks>>p.health>>p.chance>>p.closeGap>>p.firstEnd>>p.secondEnd>>p.crowd));
                check(p.axis<=360&&p.width>=2&&p.width<=360&&p.rearGap&&p.rearGap<65536&&
                      p.closeGap&&p.closeGap<=p.approachGap&&p.approachGap<65536&&p.health&&p.health<=100&&
                      p.chance<=100&&p.firstEnd<p.secondEnd&&p.secondEnd<=100&&p.crowd&&p.crowd<=16);
            }else{
                check(family==2&&bool(in>>p.guardClip>>p.nearGap>>p.farGap)&&
                      (p.guardClip==1||p.guardClip==8)&&p.nearGap&&p.nearGap<p.farGap&&p.farGap<65536);
                for(auto& lane:p.lanes)
                    check(bool(in>>lane.guardEnd>>lane.attackEnd>>lane.guardLimit)&&lane.guardEnd<lane.attackEnd&&
                          lane.attackEnd<=100&&lane.guardLimit&&lane.guardLimit<=3600);
                check(bool(in>>p.counterGap>>p.counterChance>>p.idleLimit>>p.moveTicks)&&
                      p.counterGap&&p.counterGap<65536&&p.counterChance<=100);
            }
            check(p.idleLimit&&p.idleLimit<=3600&&p.moveTicks&&p.moveTicks<=3600&&next.emplace(actor,p).second);
        }
        check(!(in>>magic));
        profiles_.swap(next);
    }
private:
    std::map<unsigned,Profile> profiles_;
};
}
