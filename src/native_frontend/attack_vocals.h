#pragma once
#include "scene_audio.h"
#include "animation.h"
#include <fstream>

namespace radiata::frontend {
// One cursor per animated actor. A new instance of the same strike re-arms
// it; hit stop, extra presentation frames and missed hits do not.
class AttackVocals {
    struct Cue {unsigned frame,bank,id,gain;};
    struct Track {uint64_t generation=0;std::string key;size_t next=0;};
    std::map<std::string,std::vector<Cue>> cues_;
    std::map<size_t,Track> tracks_;
    uint64_t calls_=0;
    bool enabled_=false;
public:
    AttackVocals()=default;
    AttackVocals(const AssetProfiles& assets,bool enabled){
        if(!enabled)return;
        enabled_=true;
        std::ifstream in(assets.resolve("Config/attack-vocals.txt").path);
        auto check=[](bool ok){if(!ok)throw std::runtime_error("Invalid attack voice table");};
        unsigned n;std::string key;
        check(bool(in>>key>>n)&&key=="RADIATA_ATTACK_VOCALS_V1"&&n&&n<=4096);
        while(n--){
            Cue c{};
            check(bool(in>>key>>c.frame>>c.bank>>c.id>>c.gain)&&key.starts_with("combat/")&&
                  c.frame<=36000&&c.bank>10000&&c.id<65536&&c.gain<=127);
            auto& row=cues_[key];
            check(row.empty()||row.back().frame<=c.frame);
            // A cast can address both a summon and the speaker on one tick.
            // Collapse only calls that resolve to the very same sample.
            auto prior=row.rbegin();
            while(prior!=row.rend()&&prior->frame==c.frame&&
                  (prior->bank!=c.bank||prior->id!=c.id))++prior;
            if(prior!=row.rend()&&prior->frame==c.frame){
                if(c.gain>prior->gain)prior->gain=c.gain;
                continue;
            }
            row.push_back(c);
        }
        check(!(in>>key));
    }
    void bind(const std::string& key,unsigned frame,unsigned bank,unsigned id,unsigned gain){
        if(!enabled_)return;
        auto& cues=cues_[key];
        for(auto& cue:cues)if(cue.frame==frame&&cue.bank==bank&&cue.id==id){
            cue.gain=std::max(cue.gain,gain);
            return;
        }
        if(!cues.empty()&&frame<cues.back().frame)throw std::runtime_error("Unordered weapon voice");
        cues.push_back({frame,bank,id,gain});
    }
    void advance(SceneAudio& out,size_t node,uint64_t generation,const std::string& key,float frame){
        if(cues_.empty())return;
        auto& cursor=tracks_[node];
        if(cursor.generation!=generation||cursor.key!=key)cursor={generation,key,0};
        const auto found=cues_.find(key);
        if(found==cues_.end())return;
        const auto& cues=found->second;
        while(cursor.next<cues.size()&&frame>=cues[cursor.next].frame){
            const auto& cue=cues[cursor.next++];
            out.effect(cue.bank,cue.id,uint8_t(cue.gain),64,0x42000000u|uint32_t(node));
            ++calls_;
        }
    }
    void advance(SceneAudio& out,const scene::AnimationController& animation,size_t node,double tick){
        if(!cues_.empty())advance(out,node,animation.motionGeneration(node),animation.activeMotion(node,tick),
                                   animation.animationTime(node,tick));
    }
    bool has(const std::string& key)const{return cues_.contains(key);}
    uint64_t calls()const{return calls_;}
};
}
