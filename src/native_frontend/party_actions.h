#pragma once
#include "combat_techniques.h"
#include "road_volume.h"
#include <fstream>

namespace radiata::frontend {
struct PartyActions {
    // 3dccdc -> 3b8bf8: the captain's actor query indexes status bits
    // from one. Do not send Backup to a disabled teammate.
    static bool orderBlocked(unsigned status){
        return status&&status<=10&&(0x216u&(1u<<(status-1)));
    }
    // US 2e0aa0..2e0d70, overlay 29:387b60. The source stores five
    // queued items per speaker and one depleted bit per enemy. Inventory
    // changes on contact, even before the victory tally.
    struct Theft {
        unsigned carried=0;
        bool depleted=false;
        unsigned personal=0;
        template<class Random>
        static bool succeeds(float power,int potential,int resistance,unsigned prevent,Random& rng){
            return rng.modulo(100)>=prevent&&
                   int(10.f*power)+int(rng.modulo(90))+potential-resistance>=100;
        }
        template<class Bag>
        bool take(Theft& victim,unsigned id,Bag& bag){
            if(!id||this==&victim||victim.depleted||carried>=5)return false;
            auto& count=bag[id];
            if(count>=99)return false;
            ++count;++carried;victim.depleted=true;
            return true;
        }
    };
    struct Range {unsigned lo,hi,chance,self,other,cure;};
    struct Window {unsigned open,close,parameter,tiers;};
    struct Launch {unsigned age,parameter;float yaw,pitch;std::string mount;unsigned tiers;scene::Vec3 local;};
    struct Move {
        unsigned id,clip,kind,duration,release,branch,next,projectile;
        bool self;
        std::vector<scene::CombatTechniqueParameter> params;
        std::vector<Window> windows;
        std::vector<Launch> shots;
        std::vector<RoadVolume> volumes;
        std::vector<unsigned> payload;
        unsigned effect(unsigned code)const{
            auto& e=params.front().effects;
            for(unsigned i=0;i<8;i+=2)if((e[i]&4095)==code)return e[i+1];
            return 0;
        }
        bool cures(unsigned status)const{
            if(!status)return false;
            auto& e=params.front().effects;
            for(unsigned i=0;i<8;i+=2)if((e[i]&4095)==19||(e[i]&4095)==status+9)return true;
            return false;
        }
        bool attack()const{return !windows.empty()||!shots.empty()||!volumes.empty();}
        unsigned payloadAtLaunch(const Launch& cue,unsigned tier,bool detonation)const{
            // A silent launch slot followed by damaging child slots is
            // selected at release. Keep it independent of later caster state.
            if(!detonation||cue.parameter||params.front().damageKind||params.size()<2)return cue.parameter;
            return std::min(unsigned(params.size()-1),tier==4?3u:tier==2?2u:1u);
        }
    };
    struct Policy {
        std::map<unsigned,Move> moves;
        std::vector<unsigned> ordinary,utility,spell,aid;
        std::vector<Range> rules;
        bool ranged=false; // property 6: type 1 or type 4 available
        struct Directive {
            enum Kind {Pursue,Guard,Attack,Utility} kind=Pursue;
            unsigned minimum=0,maximum=0;
        };
        // US group 2, state 0, hook 1 is identical for all recruits.
        // Hold the ordered target. Never include spells, continuations,
        // or grab releases in selector 108; selector 103 is independent.
        Directive ordered(float gap,unsigned roll)const{
            const bool close=gap<400;
            if(gap>=800)return {};
            if(roll<10){
                if(close)return {Directive::Guard,0,30};
                return ranged?Directive{Directive::Guard,0,60}:Directive{Directive::Guard,60,240};
            }
            if(roll<(close&&!ranged?90u:80u))return {Directive::Attack};
            return utility.empty()?Directive{}:Directive{Directive::Utility};
        }
    };
    unsigned charge=0;
    std::array<unsigned,3> thresholds{};
    std::array<unsigned,4> delay{};
    std::map<unsigned,Policy> profiles;
    const Move* find(unsigned actor,unsigned id)const{
        const auto i=profiles.find(actor);
        return i!=profiles.end()&&i->second.moves.contains(id)?&i->second.moves.at(id):nullptr;
    }
    template<class Strikes>
    void load(const std::filesystem::path& path,Strikes& strikes){
        std::ifstream in(path);
        auto check=[](bool ok){if(!ok)throw std::runtime_error("Invalid companion action program");};
        unsigned count;std::string tag;
        check(bool(in>>tag>>count>>charge)&&tag=="RADIATA_PARTY_ACTIONS_V2"&&count&&count<305&&charge<=3600);
        for(auto& n:thresholds)check(bool(in>>n)&&n<=65535);
        for(auto& n:delay)check(bool(in>>n)&&n<=3600);
        check(!thresholds.front()&&std::is_sorted(thresholds.begin(),thresholds.end()));
        while(count--){
            unsigned actor,n,rules;
            check(bool(in>>actor>>n>>rules)&&actor>1&&actor<=304&&n&&n<=16&&rules<=16&&!profiles.contains(actor));
            auto& profile=profiles[actor];
            profile.rules.resize(rules);
            for(auto& r:profile.rules)
                check(bool(in>>r.lo>>r.hi>>r.chance>>r.self>>r.other>>r.cure)&&r.hi<=100&&r.cure<=100&&r.chance<=100);
            while(n--){
                Move m{};
                unsigned p,w,s,v;
                check(bool(in>>m.id>>m.clip>>m.kind>>m.duration>>m.release>>m.branch>>m.next>>m.projectile>>m.self>>p>>w>>s>>v)
                    &&m.id&&m.id<=34&&m.clip<=34&&m.kind<=6&&m.duration&&m.duration<65536&&p&&p<=16&&w<=64&&s<=64&&v<=16);
                m.params.resize(p);m.windows.resize(w);m.shots.resize(s);m.volumes.resize(v);m.payload.resize(v);
                for(auto& a:m.params){
                    check(bool(in>>a.damageKind>>a.power14>>a.flags02>>a.property1a>>a.angle06>>a.extent10>>a.property18)
                          &&a.damageKind<=5&&a.power14>=0&&a.power14<=100&&a.property18<=65535);
                    for(auto& value:a.effects)check(bool(in>>value));
                }
                for(auto& a:m.windows){
                    check(bool(in>>a.open>>a.close>>a.parameter>>a.tiers)&&a.open<=a.close&&a.parameter<p&&a.tiers&&a.tiers<=7);
                    // Grab release: the hit opcode itself is on the final sample.
                    if(a.open==a.close){check(a.close==m.duration);++a.close;}
                }
                for(auto& a:m.shots){
                    check(bool(in>>a.age>>a.parameter>>a.yaw>>a.pitch>>a.mount>>a.tiers)&&a.parameter<p&&
                          std::abs(a.yaw)<7&&std::abs(a.pitch)<7&&a.tiers&&a.tiers<=7);
                    for(auto& x:a.local)check(bool(in>>x)&&std::abs(x)<10000);
                }
                for(unsigned i=0;i<v;++i){
                    check(bool(in>>m.payload[i])&&m.payload[i]<p);m.volumes[i].read(in);
                }
                if(m.kind==2||m.kind==5)profile.aid.push_back(m.id);
                if(m.kind==4)profile.spell.push_back(m.id);
                if(m.kind==1||m.kind==4)profile.ranged=true;
                if(m.kind==3)profile.utility.push_back(m.id);
                if(m.kind<=1&&m.attack())profile.ordinary.push_back(m.id);
                if(m.kind<=1||m.kind==6||m.kind==3){
                    auto& strike=strikes[{actor,m.clip}];
                    strike={};
                    strike.projectile=m.projectile;
                    strike.open=strike.close=m.duration;
                    if(w){strike.open=m.windows.front().open;strike.close=m.windows.back().close;}
                    if(s){strike.open=m.shots.front().age;strike.close=strike.open+1;}
                    strike.volumes=m.volumes;
                }
                check(profile.moves.emplace(m.id,std::move(m)).second);
            }
            check(!profile.ordinary.empty());
            for(auto& [id,m]:profile.moves)check(!m.next||(m.branch&&profile.moves.contains(m.next)));
        }
        check(!(in>>tag));
    }
};
}
