#pragma once
#include "road_encounter.h"
#include <algorithm>
#include <array>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>

namespace radiata::frontend {
// Field tasks 5/300 and 805/1 -> task 299 form one transaction. Only
// the property bytes belong in a save; the call awaiting a page close
// and the opponent list are owned by this live field.
class ResidentChallenges {
    enum Reply {Warning, Challenge, Retry, Refused, Win, Loss, Replies};
    struct Program {
        uint32_t actor=0,slot=0,music=0,formation=0;
        std::array<uint32_t,Replies> pages{};
        std::vector<RoadEncounter::Enemy> enemies;
    };
    struct Duty {
        uint32_t program=0,role=0,arena=0;
        bool blocked=false;
    };
    std::vector<Program> programs_;
    std::map<std::pair<uint32_t,uint32_t>,Duty> duties_;
    RoadEncounter battle_;
    uint32_t current_=0;
    static constexpr uint32_t key(uint32_t actor){return 0x57000000u|actor;}
    // Low byte = property 16, then property 17 and the separate
    // property-29 refusal bit. Duty changes don't clear the latter.
    static constexpr uint32_t refusal=1u<<16;
    static uint32_t synchronized(const FieldProgress& p,uint32_t old,uint32_t role){
        const auto day=uint32_t(p.clock[0])<<17;
        if((old>>17)!=uint32_t(p.clock[0]))return day|(role<<8);
        if(((old>>8)&255)!=role)return day|(old&refusal)|(role<<8)|uint32_t((old&255)!=0);
        return old;
    }
public:
    void load(const std::filesystem::path& path){
        std::ifstream in(path);
        auto valid=[](bool ok){if(!ok)throw std::runtime_error("Invalid resident challenge catalog");};
        std::string magic;
        unsigned count=0;
        valid(bool(in>>magic>>count)&&magic=="RADIATA_RESIDENT_CHALLENGES_V1"&&count&&count<=1024);
        programs_.resize(count);
        for(unsigned i=0;i<count;++i){
            auto& p=programs_[i];
            unsigned enemies=0,duties=0;
            valid(bool(in>>p.actor>>p.slot>>p.music>>p.formation>>enemies>>duties)&&
                  p.actor&&p.actor<10000&&p.slot&&p.slot<=255&&p.music&&p.music<=134&&
                  enemies&&enemies<=8&&duties&&duties<=256);
            for(auto& page:p.pages)valid(bool(in>>page)&&page);
            for(unsigned j=0;j<enemies;++j){
                uint32_t actor,marker,flags;
                valid(bool(in>>actor>>marker>>flags)&&actor&&actor<10000&&marker&&marker<=65535&&(flags&1));
                p.enemies.push_back({actor,marker,20,1,(flags>>4)&1u,1,100});
            }
            for(unsigned j=0;j<duties;++j){
                uint32_t area,cue,role,arena,stop;
                valid(bool(in>>area>>cue>>role>>arena>>stop)&&area&&cue&&role<=255&&arena&&arena<=9999&&
                      stop<=1&&(role||stop)&&duties_.emplace(std::pair{area,cue},Duty{i,role,arena,stop!=0}).second);
            }
        }
        valid(!(in>>magic));
    }
    bool blocked(uint32_t area,uint32_t cue)const{
        auto it=duties_.find({area,cue});
        return it!=duties_.end()&&it->second.blocked;
    }
    // An all-day assignment replacing the ordinary one on the same node
    // must not inherit that actor's default kick script.
    bool acceptsOverride(uint32_t area,uint32_t cue)const{
        auto it=duties_.find({area,cue});
        return it!=duties_.end()&&programs_[it->second.program].slot!=1;
    }
    void assigned(uint32_t area,uint32_t cue,FieldProgress& p)const{
        const auto it=duties_.find({area,cue});
        if(it==duties_.end())return;
        const auto& duty=it->second;
        auto saved=p.counters.find(key(programs_[duty.program].actor));
        if(saved!=p.counters.end())saved->second=synchronized(p,saved->second,duty.role);
    }
    void reset(){battle_={};}
    std::optional<uint32_t> kick(uint32_t area,uint32_t cue,scene::FieldEntry pose,FieldProgress& state){
        auto it=duties_.find({area,cue});
        if(it==duties_.end())return std::nullopt; // independent prop/reaction scripts
        auto& duty=it->second;
        if(duty.blocked)return 0u; // contact, but no speech, increment or challenge
        auto& p=programs_[duty.program];
        // Task 5 sets the same property 29 introduction bit as talk task 4.
        // This is permanent, unlike the per-shift warning/retry state.
        // Never rewind an existing conversation to its first repeat.
        state.counters.try_emplace(0x50020000u|p.actor,1u);
        auto& saved=state.counters[key(p.actor)];
        saved=synchronized(state,saved,duty.role);
        if(saved&refusal)return p.pages[Refused];
        // The first nonzero write to an empty byte stores one extra.
        const auto count=std::min(255u,(saved&255)+1u+unsigned(!(saved&255)));
        saved=(saved&~255u)|count;
        if(count<3)return p.pages[Warning];
        current_=duty.program;
        battle_.map=area;
        battle_.actor=battle_.challenger=p.actor;
        battle_.music=p.music;
        battle_.formation=p.formation;
        battle_.pose=pose;
        battle_.arena=duty.arena;
        battle_.enemies=p.enemies;
        return p.pages[count==3?Challenge:Retry];
    }
    const RoadEncounter* pending()const{return battle_.challenger?&battle_:nullptr;}
    uint32_t finish(FieldProgress& progress,bool victory){
        if(!pending())throw std::logic_error("No resident challenge to finish");
        const auto& p=programs_.at(current_);
        if(victory)progress.counters[key(p.actor)]|=refusal;
        reset();
        return p.pages[victory?Win:Loss];
    }
};
}
