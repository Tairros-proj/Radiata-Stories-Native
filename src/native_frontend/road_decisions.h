#pragma once
#include "road_support.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <istream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace radiata::frontend {
// The data describes selector leaves, not an animation speed or a global
// difficulty setting. A chosen action owns its delay through completion.
class FieldDecisions {
    static void check(bool ok){if(!ok)throw std::runtime_error("Invalid combat decision table");}
    static unsigned percent(unsigned hp,unsigned maximum){
        check(maximum&&hp&&hp<=maximum);
        return std::max(1u,unsigned(uint64_t(hp)*100/maximum));
    }
public:
    RoadSupport support;
    enum class PartnerAction : unsigned { Attack=1, Guard, Retreat, Utility, ConditionalGuard, Wait };
    struct Lane {
        unsigned nearGap,farGap,begin,end;
        PartnerAction action;
        unsigned first,last;
    };
    struct Link {
        unsigned low,high,opener,next,branch,miss,hit,post;
        unsigned idleMin,idleMax,moveTicks,moveAwayGap,retreatGuard,afterAction;
        std::vector<Lane> lanes;
        // An enemy and recruit can share an actor number while using
        // different equipment, selectors and combat action pages.
        std::vector<unsigned> strikes,utilities;
        bool follow(bool landed,unsigned roll)const{return next&&roll<(landed?hit:miss);}
        const Lane* choose(float gap,unsigned roll)const{
            for(const auto& lane:lanes)
                if(gap>=lane.nearGap&&gap<lane.farGap&&roll>=lane.begin&&roll<lane.end)return &lane;
            return nullptr;
        }
    };
    enum class Action { Approach, Attack, Wait, Control, Call, Retreat, Guard };
    struct Pick {Action action;unsigned duration=0;};
    struct Range {
        unsigned wait,attack,control,idle,post;
        bool present()const{return attack||control||wait||idle||post;}
    };
    struct Profile {
        std::vector<unsigned> primary,utility;
        unsigned strike(unsigned draw)const{return primary.at(draw%primary.size());}
        bool calls(unsigned clip)const{return std::find(utility.begin(),utility.end(),clip)!=utility.end();}
        unsigned low,mode,nearLimit,farLimit,cluster,responseChance;
        unsigned guardClip,earlyDistance,earlyTicks,reactDistance,reactTicks,reactGuard,
            withdrawEnd,attackEnd,criticalAttackEnd,retreatTicks,retreatGuard,returnClip;
        float radius,retreat;
        std::array<Range,8> ranges;
        bool critical(unsigned hp,unsigned maximum)const{return mode&&percent(hp,maximum)<=low;}
        Pick select(float gap,unsigned hp,unsigned maximum,bool alert,unsigned roll,bool teammates)const{
            if(gap>=farLimit)return {Action::Approach};
            const bool lowHealth=critical(hp,maximum);
            const unsigned base=(lowHealth?4:0)+(gap<nearLimit?0:1);
            const auto& branch=ranges[base+(alert&&ranges[base+2].present()?2:0)];
            if(!branch.present())return {Action::Approach};
            if(roll<branch.wait){
                if(lowHealth&&(mode==1||mode==3))return {teammates?Action::Retreat:Action::Control};
                if(guardClip)return {Action::Guard,branch.idle};
                return {Action::Wait,branch.idle};
            }
            if(roll<branch.attack)return {Action::Attack,branch.post};
            return {roll<branch.control?Action::Control:Action::Call};
        }
    };
    const Profile* hostile(unsigned actor)const{
        auto found=foes_.find(actor);return found==foes_.end()?nullptr:&found->second;
    }
    const Link* partner(unsigned actor,unsigned hp,unsigned maximum,bool challenger=false)const{
        const auto& table=challenger?duels_:party_;
        auto found=table.find(actor);
        if(found==table.end())return nullptr;
        const auto pct=percent(hp,maximum);
        for(const auto& row:found->second)if(pct>=row.low&&pct<=row.high)return &row;
        throw std::runtime_error("Missing ally HP interval");
    }
    // Summoned monsters run the same selector interpreter on the allied side.
    void readMonster(std::istream& foes,unsigned expected=0,unsigned primary=0){
            unsigned id;
            Profile p{};
            check(bool(foes>>id>>p.low>>p.mode>>p.nearLimit>>p.farLimit>>p.cluster>>p.radius>>p.retreat));
            check(id>=1000&&id<2000&&p.low<=100&&p.mode<=3&&p.nearLimit&&p.nearLimit<p.farLimit&&
                  p.farLimit<65536&&p.cluster<=8&&p.radius>=0&&p.radius<65536&&p.retreat>=0&&p.retreat<65536);
            for(auto& r:p.ranges){
                check(bool(foes>>r.wait>>r.attack>>r.control>>r.idle>>r.post));
                check(r.wait<=r.attack&&r.attack<=r.control&&r.control<=100&&r.idle<=3600&&r.post<=3600);
            }
            check(bool(foes>>p.responseChance)&&p.responseChance<=100);
            check(bool(foes>>p.guardClip>>p.earlyDistance>>p.earlyTicks>>p.reactDistance>>p.reactTicks>>p.reactGuard
                >>p.withdrawEnd>>p.attackEnd>>p.criticalAttackEnd>>p.retreatTicks>>p.retreatGuard>>p.returnClip));
            check(p.guardClip==(p.mode==3?8u:0u)&&p.returnClip==(p.mode==3?10u:0u)&&
                p.withdrawEnd<=p.attackEnd&&p.attackEnd<=100&&p.criticalAttackEnd<=100&&
                p.earlyDistance<65536&&p.reactDistance<65536&&p.earlyTicks<=3600&&p.reactTicks<=3600&&
                p.reactGuard<=3600&&p.retreatTicks<=3600&&p.retreatGuard<=3600);
            if(p.mode==3)check(p.earlyDistance&&p.earlyTicks&&p.reactDistance&&p.reactTicks&&p.reactGuard);
            if(p.mode==1||p.mode==3)check(p.retreatTicks&&p.retreatGuard);
            if(expected){
                check(id==expected&&primary>=25&&primary<=255);
                p.primary.push_back(primary);
            }
            check(p.ranges[0].present()&&foes_.emplace(id,p).second);
    }
    void load(std::istream& foes,std::istream& allies,std::istream& options){
        std::string magic;
        unsigned n,id;
        check(bool(foes>>magic>>n)&&magic=="RADIATA_ROAD_DECISIONS_V3"&&n>0&&n<=256);
        while(n--)readMonster(foes);
        check(!(foes>>magic));
        check(bool(options>>magic>>n)&&magic=="RADIATA_ROAD_OPTIONS_V1"&&n==foes_.size());
        std::map<unsigned,bool> seen;
        while(n--){
            unsigned primary,utility,clip;
            check(bool(options>>id>>primary>>utility)&&primary&&primary<=32&&utility<=32&&
                  foes_.contains(id)&&seen.emplace(id,true).second);
            auto& profile=foes_.at(id);
            // Keep the exact source IDs: equipped actions can have gaps,
            // and selector 103's utility pool never enters selector 108.
            for(unsigned j=0;j<primary+utility;++j){
                check(bool(options>>clip)&&clip>=25&&clip<=255);
                check(std::find(profile.primary.begin(),profile.primary.end(),clip)==profile.primary.end()&&!profile.calls(clip));
                (j<primary?profile.primary:profile.utility).push_back(clip);
            }
            check(profile.primary.front()==25);
        }
        check(!(options>>magic));
        check(bool(allies>>magic>>n)&&magic=="RADIATA_PARTY_DECISIONS_V3"&&n>0&&n<=1024);
        auto readBands=[&](auto& table,bool duel){
        while(n--){
            Link r{};
            unsigned count;
            check(bool(allies>>id>>r.low>>r.high>>r.opener>>r.next>>r.branch>>r.miss>>r.hit>>r.post
                >>r.idleMin>>r.idleMax>>r.moveTicks>>r.moveAwayGap>>r.retreatGuard>>r.afterAction>>count));
            check(!r.afterAction||r.afterAction==10);
            check(id>1&&id<(duel?2000u:1000u)&&r.low&&r.low<=r.high&&r.high<=100&&(r.opener==14||r.opener==25||r.opener==26)&&
                (r.next==26?(r.branch&&r.branch<3600):(!r.next&&!r.branch&&!r.miss&&!r.hit))&&
                r.hit<=100&&r.miss<=100&&r.post<=3600);
            check(r.idleMin<=r.idleMax&&r.idleMax<=3600&&r.moveTicks&&r.moveTicks<=3600&&
                r.moveAwayGap<65536&&r.retreatGuard<=3600&&bool(r.moveAwayGap)==bool(r.retreatGuard)&&count&&count<=64);
            if(duel){
                unsigned primary,utility,clip;
                check(bool(allies>>primary>>utility)&&primary&&primary<=16&&utility<=16);
                for(unsigned i=0;i<primary+utility;++i){
                    check(bool(allies>>clip)&&clip>=25&&clip<=255);
                    check(std::find(r.strikes.begin(),r.strikes.end(),clip)==r.strikes.end()&&
                          std::find(r.utilities.begin(),r.utilities.end(),clip)==r.utilities.end());
                    (i<primary?r.strikes:r.utilities).push_back(clip);
                }
                check(r.strikes.front()==r.opener);
            }
            unsigned start=0,stop=0,roll=100;
            while(count--){
                Lane lane{};unsigned kind;
                check(bool(allies>>lane.nearGap>>lane.farGap>>lane.begin>>lane.end>>kind>>lane.first>>lane.last));
                if(roll==100){start=stop;stop=lane.farGap;roll=0;}
                check(lane.nearGap==start&&lane.farGap==stop&&start<stop&&stop<65536&&
                    lane.begin==roll&&roll<lane.end&&lane.end<=100&&kind>=1&&kind<=6&&lane.last<=3600);
                lane.action=PartnerAction(kind);
                if(kind==1)check(lane.first<65536&&bool(lane.first)==bool(lane.last));
                if(kind==2||kind==5||kind==6)check(lane.first<=lane.last&&lane.last);
                if(kind==3)check(lane.first==r.moveAwayGap&&r.retreatGuard&&lane.last);
                if(kind==4)check(!lane.first&&!lane.last);
                roll=lane.end;
                r.lanes.push_back(lane);
            }
            check(roll==100);
            table[id].push_back(std::move(r));
        }
        for(auto& [actor,rows]:table){
            std::sort(rows.begin(),rows.end(),[](const Link& a,const Link& b){return a.low<b.low;});
            unsigned last=0;
            for(auto& r:rows){check(r.low==last+1);last=r.high;}
            check(last==100);
        }
        };
        readBands(party_,false);
        support.load(allies);
        check(bool(allies>>magic>>n)&&magic=="RADIATA_DUEL_DECISIONS_V1"&&n>0&&n<=1024);
        readBands(duels_,true);
        check(!(allies>>magic));
    }
private:
    friend struct MissionProbe;
    std::map<unsigned,Profile> foes_;
    std::map<unsigned,std::vector<Link>> party_,duels_;
};
}
