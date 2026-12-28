#pragma once
#include "animation.h"
#include "combat_stats.h"
#include "combat_damage.h"
#include "asset_profiles.h"
#include "field_save.h"
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <map>
#include <set>
#include <stdexcept>

namespace radiata::frontend {
struct RoadOrders {
    struct Command {
        unsigned id=0,cost=0,group=0,target=0,duration=0,visual=0,variant=0;
        std::string name,help;
        std::vector<std::array<unsigned,15>> params;
        unsigned payment()const{return id==8?100:cost;}
        bool known(const FieldProgress& p)const{
            if(id==1)return true;
            const auto it=p.counters.find(FieldProgress::storyKey(0x3b6+id));
            return it!=p.counters.end()&&it->second;
        }
    };
    struct Actor {
        unsigned order=0;
        size_t on=0;
        struct Augment {
            unsigned value=0;
            uint64_t until=0;
            unsigned at(uint64_t tick)const{return tick<until?value:0;}
        } strength,defense,speed,lastResort;
        bool hiding=false;
        enum class Bait { Approach,Face,Taunt,Withdraw };
        Bait bait=Bait::Approach;
        void clear(){order=0;on=0;hiding=false;bait=Bait::Approach;}
        void modify(scene::CombatRosterStats& stats,uint64_t tick)const{
            const auto boost=[&](int value,unsigned n){return n?std::clamp(value*(100+int(n))/100,0,999):value;};
            stats.base[0]=boost(stats.base[0],strength.at(tick)+lastResort.at(tick));
            stats.base[1]=boost(stats.base[1],defense.at(tick));
        }
    };
    struct Blast {
        unsigned actor=0,model=0,slot=0,duration=0;
        float distance=0;
        std::string path;
        struct Hit {unsigned at,index,kind;float power;unsigned sound,flags=0;};
        struct Sound {unsigned at,selector,id,gain;};
        std::vector<Hit> hits;
        std::vector<Sound> cues;
        std::array<std::vector<scene::Key>,4> camera;
        std::string motion()const{return "ally-volty/"+std::to_string(actor);}
    };
    std::map<unsigned,Command> commands;
    std::map<unsigned,Blast> blasts;
    std::array<std::string,4> prompts;
    std::set<unsigned> goblins;
    unsigned page=0,recipient=0,selected=0,prior=0;
    // During a special the normal simulation is suspended. Do not advance
    // any other actor's cooldown, animation, projectile or movement clocks.
    struct Sequence {
        std::unique_ptr<scene::AnimationController> pose;
        size_t caster=0,target=0;
        unsigned age=0;
        size_t hit=0,cue=0;
        explicit operator bool()const{return bool(pose);}
    } sequence;
    static void check(bool ok){if(!ok)throw std::runtime_error("Invalid native order data");}
    void load(const AssetProfiles& assets){
        std::ifstream in(assets.resolve("Config/battle-orders.txt").path);
        unsigned n,count;
        std::string tag;
        check(bool(in>>tag>>count)&&tag=="RADIATA_BATTLE_ORDERS_V1"&&count==30);
        for(auto& s:prompts)check(bool(in>>std::quoted(s))&&!s.empty());
        check(bool(in>>n)&&n<=304);
        while(n--){
            unsigned id;
            check(bool(in>>id)&&id&&id<=304&&goblins.insert(id).second);
        }
        for(unsigned i=1;i<=count;++i){
            auto& c=commands[i];
            check(bool(in>>c.id>>c.cost>>c.group>>c.target>>c.duration>>c.visual>>c.variant>>n
                        >>std::quoted(c.name)>>std::quoted(c.help))&&c.id==i&&c.cost<=100&&c.group<=1&&
                  c.target<=3&&n<=3&&c.duration<=65535&&c.name.size()<128&&c.help.size()<512);
            c.params.resize(n);
            for(auto& p:c.params)for(auto& w:p)check(bool(in>>w));
        }
        check(!(in>>tag));
        std::ifstream script(assets.resolve("Config/ally-volty.txt").path);
        check(bool(script>>tag>>count)&&(tag=="RADIATA_ALLY_VOLTY_V3"||tag=="RADIATA_ALLY_VOLTY_V2")&&count&&count<=304);
        const bool reactionFlags=tag=="RADIATA_ALLY_VOLTY_V3";
        while(count--){
            Blast b;unsigned sounds;
            check(bool(script>>b.actor>>b.model>>b.slot>>b.duration>>b.distance>>std::quoted(b.path)>>n>>sounds)
                  &&b.actor>1&&b.actor<=304&&b.model&&b.duration&&b.duration<=3600&&std::abs(b.distance)<=10000
                  &&n&&n<=128&&sounds<=256&&b.path.starts_with("Combat/Motions/"));
            b.hits.resize(n);
            unsigned prev=0;
            for(auto& h:b.hits){
                check(bool(script>>h.at>>h.index>>h.kind>>h.power>>h.sound)&&h.at>=prev&&h.at<b.duration&&
                      (h.kind==1||h.kind==4||h.kind==5)&&h.power>0&&h.power<=9999);
                if(reactionFlags)check(bool(script>>h.flags)&&h.flags<=255);
                prev=h.at;
            }
            b.cues.resize(sounds);
            for(auto& c:b.cues)check(bool(script>>c.at>>c.selector>>c.id>>c.gain)&&c.at<=b.duration&&c.gain<=127);
            for(unsigned j=0;j<4;++j){
                auto& keys=b.camera[j];
                unsigned style;
                check(bool(script>>style>>n)&&(style==0||style==2)&&n<=128&&(n||j==3));
                keys.resize(n);
                for(auto& k:keys){
                    check(bool(script>>k.time>>k.value[0]));
                    if(j<2)check(bool(script>>k.value[1]>>k.value[2]));
                    if(j==3)check(k.value[0]>0&&k.value[0]<3.141593f);
                }
                if(n)scene::validatePath(keys,false);
                if(j<2)continue;
                for(size_t i=1;i+1<keys.size();++i){
                    const auto a=keys[i].value[0]-keys[i-1].value[0],d=keys[i+1].value[0]-keys[i].value[0];
                    if(!a||!d||std::abs(a+d)<1e-6f)continue;
                    keys[i].incoming[0]=keys[i].outgoing[0]=(a*a+d*d)/(a+d);
                }
            }
            check(blasts.emplace(b.actor,std::move(b)).second);
        }
        check(!(script>>tag));
    }
};
}
