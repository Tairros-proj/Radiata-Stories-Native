#pragma once
#include "scene_audio.h"
#include "combat_hit.h"
#include <bit>
#include <cmath>
#include <fstream>

namespace radiata::frontend {
// Contact cues follow an attack (including a projectile in flight), while
// motion cues belong only to the actor instance currently playing the clip.
class AttackAudio {
    struct Cue {unsigned frame,id,gain,stop;};
    struct Action {unsigned hit;std::vector<Cue> cues;scene::CombatTechniqueAction technique;};
    std::map<std::pair<unsigned,unsigned>, Action> actions_;
    static constexpr unsigned voice(unsigned i){return 0x41000000u+i;}
public:
    explicit AttackAudio(const AssetProfiles& assets){
        std::ifstream in(assets.resolve("Config/attack-audio.txt").path);
        auto require=[](bool ok){if(!ok)throw std::runtime_error("Invalid attack audio table");};
        unsigned n;std::string magic;
        require(bool(in>>magic>>n)&&n&&n<=4096);
        const bool effects=magic=="RADIATA_ATTACK_AUDIO_V4";
        require(effects||magic=="RADIATA_ATTACK_AUDIO_V3");
        while(n--){
            Action a{};unsigned actor,clip,k;
            require(bool(in>>actor>>clip>>a.hit>>k)&&a.hit<=65535&&k<64);
            auto& p=a.technique.parameters.emplace_back();
            a.technique.id=clip;
            require(bool(in>>p.damageKind>>p.power14>>p.flags02>>a.technique.metadata[2]>>a.technique.metadata[4]
                           >>p.property1a>>p.angle06>>p.extent10)
                    &&(p.damageKind==1||p.damageKind==3||p.damageKind==5||
                       (p.damageKind==0&&p.power14==0&&((a.hit==65535&&!p.property1a)||
                            (!a.technique.metadata[2]&&a.hit!=65535)))) // motion-only or touch-triggered grab
                    &&p.power14>=0&&p.power14<=100&&p.flags02<=255&&p.property1a<=65535
                    &&p.angle06<=65535&&p.extent10>=0&&p.extent10<=1e6f
                    &&a.technique.metadata[2]<=255&&a.technique.metadata[4]<=255);
            if(effects){
                for(auto& word:p.effects)require(bool(in>>word));
                for(size_t i=0;i<p.effects.size();i+=2){
                    const auto id=p.effects[i]&4095u;
                    if(id>=1&&id<=9){
                        const auto power=std::bit_cast<float>(p.effects[i+1]);
                        require(std::isfinite(power)&&std::abs(power)<=1000.f);
                    }
                }
            }
            a.cues.resize(k);
            for(auto& c:a.cues)
                require(bool(in>>c.frame>>c.id>>c.gain>>c.stop)&&c.gain<=255&&(!c.stop||c.stop>c.frame));
            require(actions_.emplace(std::pair{actor,clip},std::move(a)).second);
        }
        require(!(in>>magic));
    }
    void addContact(unsigned actor,scene::CombatTechniqueAction technique){
        const auto cue=technique.parameters.at(0).property18;
        const auto key=std::pair{actor,unsigned(technique.id)};
        if(!actions_.emplace(key,Action{cue,{},std::move(technique)}).second)
            throw std::runtime_error("Duplicate supplemental contact");
    }
    const auto& technique(unsigned actor,unsigned clip)const{return actions_.at({actor,clip}).technique;}
    void hit(SceneAudio& out,unsigned actor,unsigned clip)const{
        auto cue=actions_.at({actor,clip}).hit;
        if(cue!=65535)out.effect(0,cue,112,64,0x10000000);
    }
    void motion(SceneAudio& out,unsigned i,unsigned actor,unsigned clip,unsigned frame)const{
        for(auto& c:actions_.at({actor,clip}).cues){
            if(c.stop&&frame==c.stop)out.stopEffects(voice(i),~0u,2);
            if(frame==c.frame)out.effect(0,c.id,uint8_t(c.gain),64,c.stop?voice(i):0x10000000);
        }
    }
    void cancel(SceneAudio& out,unsigned i)const{out.stopEffects(voice(i),~0u,2);}
    void clear(SceneAudio& out)const{out.stopEffects(voice(0),0xff000000u,2);}
};
}
