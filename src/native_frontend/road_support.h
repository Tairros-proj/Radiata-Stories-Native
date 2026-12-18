#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <istream>
#include <limits>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace radiata::frontend {
// The healing target is a separate handle from the caster's enemy lock.
// Resolve once at decision entry; do not redirect the spell during its windup.
class RoadSupport {
public:
    static constexpr std::size_t none=std::size_t(-1);
    struct Health {
        int hp,maximum;
        bool player=false,busy=false; // busy: status mask 216h, not visual busy
        int volty=0;
        bool alive()const{return hp>0&&hp<=maximum;}
        unsigned percent()const{return std::max(1u,unsigned(100ull*hp/maximum));}
    };
    struct Cast {
        std::size_t target=none;
        unsigned prep=0,charge=0,clip=0,release=0,duration=0,age=0,percent=0,order=0;
        explicit operator bool()const{return target!=none;}
        // US effect 17h (2e1010..2e104c). Popup shows the original
        // amount even when the recipient has less missing HP.
        int amount(int maximum)const{return maximum>0?int(std::uint64_t(maximum)*percent/100):0;}
    };
    struct Captain {
        std::uint64_t next=0;
        std::size_t recipient=none,target=none;
    };
    struct Order {
        unsigned kind=0;
        std::size_t recipient=none,target=none;
        unsigned cost=0,duration=0,percent=0,delay=0,effect=0;
        explicit operator bool()const{return kind!=0;}
        int amount(int maximum)const{return maximum>0?int(std::uint64_t(maximum)*percent/100):0;}
    };
    // Called on entry to the free decision state only. The script resets
    // its timer on *evaluation*, not just on successful issue (3d91cc).
    Order command(Captain& state,unsigned actor,std::size_t captain,std::span<const Health> team,
                  std::uint64_t tick)const{
        const auto pos=leaders_.find(actor);
        if(pos==leaders_.end()||captain>=team.size()||!team[captain].alive()||tick<state.next)return {};
        const auto& p=pos->second;
        if(tick<p.start||team[captain].busy)return {};
        state.next=tick+(team[captain].percent()<=p.low?p.criticalWait:p.wait);
        // Stop an existing Backup when its patient is out of danger.
        if(state.recipient!=none){
            if(state.target>=team.size()||state.recipient>=team.size()||
               !team[state.target].alive()||!team[state.recipient].alive()){
                state.target=state.recipient=none;
            }else if(team[state.target].percent()>=p.safe){
                Order order{7,state.recipient,none,0,0,0,p.delay};
                state.target=state.recipient=none;
                return order;
            }
        }
        unsigned count=0,sum=0;
        std::size_t target=none;
        auto lower=[&](std::size_t a,std::size_t b){
            return std::int64_t(team[a].hp)*team[b].maximum<std::int64_t(team[b].hp)*team[a].maximum;
        };
        for(std::size_t i=0;i<team.size();++i){
            if(!team[i].alive())continue;
            ++count;
            sum+=team[i].percent();
            if(target==none||lower(i,target))target=i;
        }
        // 2017(0) computes the integer mean of individual percentages.
        if(sum/count<=p.mean&&team[captain].volty>=int(p.songCost))
            return {21,captain,none,p.songCost,0,p.percent,p.delay,p.effect};
        if(count<3||team[target].percent()>p.hurt||team[captain].volty<int(p.cost))return {};
        std::size_t recipient=none;
        for(std::size_t i=0;i<team.size();++i){
            if(i==target||i==captain||i==state.recipient||team[i].busy||!team[i].alive())continue;
            // Descending (30001) uses the inverted compare including ties.
            if(recipient==none||!lower(i,recipient))recipient=i;
        }
        if(recipient==none)return {};
        state.recipient=recipient;state.target=target;
        return {3,recipient,target,p.cost,std::numeric_limits<unsigned>::max(),0,p.delay};
    }
    void load(std::istream& in){
        std::string tag;
        unsigned count;
        check(bool(in>>tag>>count)&&tag=="RADIATA_SUPPORT_V1"&&count<=64);
        std::map<unsigned,Policy> parsed;
        while(count--){
            unsigned actor,n;
            Policy policy;
            auto& c=policy.cast;
            check(bool(in>>actor>>c.prep>>c.charge>>c.clip>>c.release>>c.duration>>c.percent>>n));
            check(actor>1&&actor<1000&&c.prep==13&&c.clip==14&&c.charge<=3600&&
                  c.release&&c.release<c.duration&&c.duration<65536&&c.percent&&c.percent<=100&&n&&n<=64);
            unsigned last=0;
            for(unsigned i=0;i<n;++i){
                Rule r{};
                check(bool(in>>r.order>>r.low>>r.high>>r.chance>>r.self>>r.other));
                check(r.low&&r.low<=r.high&&r.high<=100&&r.chance<=100&&
                      r.self<=100&&r.other<=100&&(r.self||r.other));
                if(!r.order){
                    check(r.low==last+1);last=r.high;
                }else{
                    check((r.order==2||r.order==3)&&r.low==1&&r.high==100);
                    for(const auto& prior:policy.rules)check(prior.order!=r.order);
                }
                policy.rules.push_back(r);
            }
            check(last==100&&parsed.emplace(actor,std::move(policy)).second);
        }
        check(bool(in>>tag>>count)&&tag=="RADIATA_CAPTAINS_V1"&&count<=64);
        std::map<unsigned,Leader> leaders;
        while(count--){
            unsigned actor;
            Leader p{};
            check(bool(in>>actor>>p.start>>p.wait>>p.low>>p.criticalWait>>p.safe>>p.hurt>>p.mean>>
                       p.cost>>p.songCost>>p.percent>>p.effect>>p.delay));
            check(actor>1&&actor<1000&&p.start<=3600&&p.wait&&p.wait<=3600&&p.criticalWait&&
                  p.criticalWait<=3600&&p.low<100&&p.safe>p.hurt&&p.safe<=100&&p.hurt&&p.mean<=100&&
                  p.cost<=100&&p.songCost<=100&&p.percent&&p.percent<=100&&p.effect&&p.effect<65536&&
                  p.delay<=3600&&leaders.emplace(actor,p).second);
        }
        policies_=std::move(parsed);
        leaders_=std::move(leaders);
    }
    bool has(unsigned actor)const{return policies_.contains(actor);}
    template<class Random>
    Cast choose(unsigned actor,std::size_t caster,std::span<const Health> team,Random& rng,
                std::size_t orderedTarget=none,unsigned order=2)const{
        const auto pos=policies_.find(actor);
        if(pos==policies_.end()||caster>=team.size()||!team[caster].alive())return {};
        const auto& policy=pos->second;
        const auto pct=team[caster].percent();
        const bool directed=orderedTarget!=none;
        if(directed&&(orderedTarget>=team.size()||!team[orderedTarget].alive()||!order))return {};
        for(const auto& rule:policy.rules){
            if(rule.order!=(directed?order:0)||pct<rule.low||pct>rule.high)continue;
            if(rule.chance<100&&rng()%100>=rule.chance)return {};
            auto cast=policy.cast;
            if(directed){
                cast.order=order;
                if(team[orderedTarget].percent()<(orderedTarget==caster?rule.self:rule.other))cast.target=orderedTarget;
                return cast;
            }
            if(pct<rule.self){cast.target=caster;return cast;}
            // 8000d (same team, exclude self), then 90001 (ascending
            // current/max ratio, 3ba7a0). Preserve roster order on ties.
            for(std::size_t i=0;i<team.size();++i){
                const auto& member=team[i];
                if(i==caster||!member.alive())continue;
                if(!cast||std::int64_t(member.hp)*team[cast.target].maximum<
                          std::int64_t(team[cast.target].hp)*member.maximum)cast.target=i;
            }
            if(cast&&team[cast.target].percent()<rule.other)return cast;
            return {};
        }
        return {};
    }
private:
    struct Rule {unsigned order,low,high,chance,self,other;};
    struct Policy {Cast cast{};std::vector<Rule> rules;};
    struct Leader {unsigned start,wait,low,criticalWait,safe,hurt,mean,cost,songCost,percent,effect,delay;};
    static void check(bool ok){if(!ok)throw std::runtime_error("Invalid battle support policy");}
    std::map<unsigned,Policy> policies_;
    std::map<unsigned,Leader> leaders_;
};
}
