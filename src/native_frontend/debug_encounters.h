#pragma once
#include "earth_story.h"
#include "party_growth.h"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <map>
#include <optional>
#include <set>
#include <source_location>
#include <sstream>
#include <string>
#include <vector>

namespace radiata::frontend {
// Training against a real formation uses RoadBattle on a copy. There is
// deliberately no API here for settling rewards or running story tasks.
class DebugEncounters {
public:
    struct Entry {std::string label;RoadEncounter encounter;};
    const auto& entries()const{return entries_;}
    const auto& party()const{return party_;} // Jack is always the leader

    void load(const AssetProfiles& assets){
        DebugEncounters next;
        next.read(assets);
        *this=std::move(next);
    }
    bool ensureMember(FieldSave& s,uint32_t actor)const{
        auto base=hp_.find(actor);
        if(base==hp_.end())return false;
        auto& member=s.campaign.actors[actor];
        if(member.maxHp<=0){
            const auto earned=s.progress.counters.find(PartyGrowth::key(actor));
            const auto gains=growth_->at(actor,earned==s.progress.counters.end()?0:earned->second);
            const int cap=int(std::min(9999u,base->second+gains.hp+s.progress.boost(actor,4)));
            member={cap,cap,0};
        }
        return member.hp>=0&&member.hp<=member.maxHp&&member.volty>=0&&member.volty<=100;
    }
    std::optional<FieldSave> prepare(size_t index,FieldSave copy)const{
        if(index>=entries_.size()||copy.companions.size()>3||
           !ensureMember(copy,1)||!copy.campaign.actors.at(1).hp)return {};
        std::set<uint32_t> seen{1};
        for(uint32_t id:copy.companions)
            if(!seen.insert(id).second||!ensureMember(copy,id))return {};
        return copy;
    }
private:
    std::optional<PartyGrowth> growth_;
    std::map<uint32_t,uint32_t> hp_;
    std::map<uint32_t,std::string> party_;
    std::vector<Entry> entries_;
    static void check(bool ok,unsigned line=std::source_location::current().line()){
        if(!ok)throw std::runtime_error("Inconsistent practice battle catalog at line "+std::to_string(line));
    }
    void read(const AssetProfiles& a){
        std::ifstream hud(a.resolve("Config/roadbattle-hud.txt").path);
        growth_.emplace(hud);
        std::ifstream fighters(a.resolve("Config/roadbattle-fighters.txt").path);
        unsigned n;
        std::string tag,line;
        check(bool(fighters>>tag>>n)&&tag=="RADIATA_ROAD_FIGHTERS_V3"&&n&&n<=512);
        std::getline(fighters,line);
        // Only index the fixed identity / HP prefix and quoted label. The
        // combat reader owns variable-length attacks and damage volumes.
        using Key=std::pair<unsigned,unsigned>;
        std::map<Key,std::string> names;
        while(n--){
            check(bool(std::getline(fighters,line)));
            std::istringstream row(line);
            unsigned actor,instance,model,slot,hp;
            check(bool(row>>actor>>instance>>model>>slot>>hp)&&actor&&actor<=65535&&hp&&hp<=999999);
            const auto end=line.find_last_not_of(" \t\r");
            check(end!=std::string::npos&&end&&line[end]=='"');
            const auto pos=line.rfind(" \"",end-2);
            check(pos!=std::string::npos);
            std::istringstream suffix(line.substr(pos+1));
            std::string name;
            check(bool(suffix>>std::quoted(name)));
            name.erase(name.find_last_not_of(' ')+1);
            check(!name.empty()&&names.emplace(Key{actor,instance},name).second);
            if(!instance&&growth_->members.contains(actor)){
                hp_.emplace(actor,hp);
                if(actor!=1)party_.emplace(actor,growth_->members.at(actor).name);
            }
        }
        check(hp_.contains(1));
        std::ifstream spawn(a.resolve("Config/roadbattle-spawns.txt").path);
        check(bool(spawn>>tag>>n)&&tag=="RADIATA_ROAD_SPAWNS_V1"&&n<=1024);
        std::set<Key> markers;
        while(n--){
            unsigned area,id;
            float x,y,z,yaw;
            check(bool(spawn>>area>>id>>x>>y>>z>>yaw)&&markers.emplace(area,id).second);
        }
        // A formation ID can select multiple distinct rosters on one
        // arena. Preserve every marker and RNG condition, but collapse
        // repeated field placements which would play identically.
        std::set<std::vector<unsigned>> seen;
        auto add=[&](RoadEncounter& e){
            if(!e.formation||!e.music||!e.arena||e.challenger||e.enemies.empty())return;
            for(unsigned marker=150;marker<=153;++marker)
                if(!markers.contains({e.arena,marker}))return;
            std::vector<unsigned> key{e.formation,e.music,e.arena};
            std::map<unsigned,unsigned> slots;
            unsigned required=0;
            for(const auto& r:e.enemies){
                // Validate even optional spawns: a later draw must not
                // discover a missing actor or marker mid-transition.
                if(!r.divisor||!r.chance||!markers.contains({e.arena,r.marker})||
                   !names.contains({r.id,100+slots[r.id]++}))return;
                if(r.chance==100)++required;
                key.insert(key.end(),{r.id,r.marker,r.level,r.model,r.leader,r.divisor,r.chance});
            }
            if(!required||!seen.insert(std::move(key)).second)return;
            auto label=names.at({e.enemies.front().id,100})+" "+std::to_string(required);
            if(required!=e.enemies.size())label+="-"+std::to_string(e.enemies.size());
            label+=" / "+std::to_string(e.formation)+":"+std::to_string(e.arena);
            entries_.push_back({std::move(label),std::move(e)});
        };
        for(auto& e:RoadPopulation::formations(a.resolve("Config/escort-encounters.txt").path))add(e);
        EarthStory story;
        story.load(a);
        for(auto& e:story.formations())add(e);
        std::sort(entries_.begin(),entries_.end(),[](const auto& l,const auto& r){return l.label<r.label;});
        check(!entries_.empty());
    }
};
}
