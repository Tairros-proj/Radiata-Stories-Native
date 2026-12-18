#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace radiata::scene {
class CombatRandom;
struct SpeechRequest {uint32_t handle=0,event=0;};
struct SpeechConditions {
    uint32_t longEvent=0,longAt=0,idleEvent=0,period=0,bound=0,chance=0;
    uint32_t hurtEvent=0,protect=0,exempt0=0,exempt1=0,abort0=0,abort1=0,block0=0,block1=0;
    explicit SpeechConditions(const std::filesystem::path&);
};
// The shared random stream belongs to the encounter, not the renderer or
// voice settings. Advance only on ordinary battle ticks, never during holds.
class CombatAmbientSpeech {
public:
    explicit CombatAmbientSpeech(SpeechConditions rules):rules_(rules){}
    std::span<const SpeechRequest> advance(std::span<const uint32_t> party,CombatRandom&);
private:
    SpeechConditions rules_;
    uint64_t normalTicks_=0,interval_=0;
    std::array<SpeechRequest,2> requests_{};
};
// Snapshots belong to the battle, not the presentation. Action is the output
// category, policy the independent speech byte, and handle the combat slot.
struct CombatSpeechActor {
    uint32_t handle=0;
    int32_t hp=0,maxHp=0;
    uint8_t team=0,status=0,action=0,policy=0;
    bool participant=true;
    bool suppressActionReply=false; // action+0x2c2, independent of contact reactions
};

struct CombatSpeechCue {
    uint32_t handle=0,event=0;
    uint64_t sequence=0;
    float elapsed=0;
    bool portrait=false;
    uint32_t item=0;
};

// 3bd850 releases the clone over five ticks. 3be050 preempts without
// destroying it: a new script for the same speaker can reuse the inset.
struct CombatPortrait {
    uint32_t handle=0;
    unsigned fade=0;
    bool replacing=false;
    void step(const std::optional<CombatSpeechCue>& cue){
        replacing=cue&&handle&&cue->handle==handle&&!cue->portrait;
        if(cue&&cue->portrait){handle=cue->handle;fade=0;}
        else if(handle&&++fade>5){handle=0;fade=0;replacing=false;}
    }
    float opacity()const{return handle?1.f-float(fade?fade-1:0)/5:0.f;}
};

// One manager per encounter. The caller resolves the actor-specific event
// script, text, portrait and voice. This owner only arbitrates live requests;
// there are no playback timestamps, text substitutions or random draws here.
class CombatSpeech {
public:
    CombatSpeech(const std::filesystem::path& rules,const SpeechConditions&);
    bool submit(const CombatSpeechActor&,uint32_t event,uint32_t item=0);
    unsigned pendingItems(uint32_t handle)const;
    // Call after HP application, before contact notifications. The HP routine's
    // mode is independent of whether the skill was a cinematic special.
    bool damaged(const CombatSpeechActor& after,bool specialApplication=false);
    bool reacted(const CombatSpeechActor&,uint8_t reaction);
    bool victory(const CombatSpeechActor&,uint64_t ticks);
    // Advance once per battle tick. An active script may finish early. A
    // blocked start and an interruption of a running script are distinct.
    void step(float ticks,std::span<const CombatSpeechActor> actors,
              bool portraitObstructed=false,bool disabled=false,
              bool interrupt=false,bool scriptFinished=false);
    std::optional<CombatSpeechCue> current()const{return active_;}
    size_t pending()const{return queue_.size();}
    void clear();
    // Project feet and body midpoint into the original 640 x 480 HUD plane.
    static bool obstructed(float x0,float y0,float x1,float y1);
private:
    struct Rule {uint32_t priority=0,flags=0,duration=0;};
    struct Entry {uint32_t handle,event,item;};
    std::map<uint32_t,Rule> rules_;
    SpeechConditions conditions_;
    std::array<bool,16> statusAllowed_{};
    std::deque<Entry> queue_;
    std::optional<CombatSpeechCue> active_;
    uint64_t serial_=0;
    float delay_=0,threshold_=0,protection_=0,retry_=0;
    uint32_t warning_=0;
    bool low(const CombatSpeechActor&)const;
    void finish();
};
}
