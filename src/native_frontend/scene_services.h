#pragma once
#include "scene_audio.h"
#include "script.h"
#include "screen_effects.h"
#include "combat_setup.h"
#include <functional>
#include <iosfwd>
#include <set>
namespace radiata::frontend {
struct FieldHandoff {
    uint32_t map,point;
    std::optional<std::array<float,4>> placement;
    uint32_t bannerTicks=0;
    // Point zero resumes a walk-on event, rather than entering a new map.
    uint32_t resolvePoint(uint32_t originMap,uint32_t originPoint)const;
};
struct BattleHandoff {
    uint32_t map=0,bgm=0,eventFile=0,eventScript=0,script=0,options=0;
    struct Condition {uint32_t slot,preset,parameter;};
    struct Participant {uint32_t actor,team,leader;int32_t order[6];};
    std::vector<Condition> conditions;
    std::vector<Participant> participants;
    std::vector<scene::CombatSetupOperation> initialization;
};
// World/audio services for a resident native story event. Models, curves,
// maps and voices have already been validated/preloaded by the story owner.
// Visual-effect callbacks are mandatory: absent handlers fail explicitly.
class SceneServices:public scene::ScriptHost {
public:
    SceneServices(const scene::Scene&,std::shared_ptr<SceneAudio>);
    void loadWorld(const std::filesystem::path&);
    void loadPersonalGear(const std::filesystem::path&);
    void loadPersonalGear(std::istream&);
    void updateSpatial(const scene::Frame&,size_t camera);
    void spatialEffect(size_t node,uint32_t bank,uint32_t cue,uint8_t volume,uint32_t tag){
        sources_.push_back({node,audio_->spatialEffect(bank,cue,volume,tag)});
    }
    scene::Vec3 environmentColour(double tick)const;
    void request(const std::string&,std::span<const int32_t>,double)override;
    bool busy(const std::string&,uint32_t,double)override;
    int32_t query(const std::string&,uint32_t,double)override;
    void declareAbsentTask(uint32_t map,uint32_t task){absentTasks_.emplace(map,task);}
    std::function<void(uint32_t,float,double)> dynamics;
    std::function<void(size_t,scene::Vec3)> moveDynamics;
    void placedRoot(size_t actor,scene::Vec3 delta)override{if(moveDynamics)moveDynamics(actor,delta);}
    std::function<void(uint32_t,double)> cameraEffects;
    std::function<void(uint32_t,uint32_t,double)> equipmentShow;
    std::function<void(uint32_t,uint32_t,double)> equipmentHide;
    std::function<void(uint32_t,uint32_t,double)> fieldEffect;
    std::function<void(uint32_t,uint32_t,uint32_t)> palette;
    struct Overlay {
        uint32_t layer=0,color=0;
        double start=0,duration=0,from=0,to=0;
        double opacity(double tick)const{
            if(!duration||tick>=start+duration)return to;
            return tick<=start?from:from+(to-from)*(tick-start)/duration;
        }
    } overlay;
    scene::CombatSetupState* campaign=nullptr; // Owned by the running session, survives renderer teardown.
    scene::ScreenEffects screen;
    uint32_t nextFile=500;
    std::optional<uint32_t> nextEvent;
    std::vector<uint32_t> companions;
    std::map<uint32_t,uint32_t> storyFlags;
    std::optional<FieldHandoff> field;
    std::optional<uint32_t> notice;
    // Event-local journal; replacing it on skip prevents duplicate grants
    // if the player skips between two item notifications.
    std::map<std::pair<uint32_t,uint32_t>,int32_t> itemChanges;
    std::map<uint32_t,std::array<uint32_t,4>> personalGear;
    std::map<uint32_t,uint32_t> equippedItems;
    // Prepared battle ownership, NOT a running fight. Unknown base stats/AI
    // are never fabricated to execute this handoff.
    std::optional<BattleHandoff> battle;
    bool widescreen=false,listenerIsCamera=true;
    std::array<int32_t,5> clock{};
    std::optional<bool> clockRunning; // absent: preserve the incoming field setting
    std::map<uint32_t,uint32_t> collision;
    std::map<uint32_t,std::pair<uint32_t,uint32_t>> schedules;
    std::set<uint32_t> ambientActors;
    std::map<uint32_t,bool> collisionEnabled;
    bool ambientAutospawn=true;
    uint32_t entryPoint=0,voiceBase=0;
    uint64_t requests=0;
private:
    const scene::Scene& world_;
    std::shared_ptr<SceneAudio> audio_;
    std::optional<std::pair<uint32_t,uint32_t>> locationBanner_;
    std::map<uint32_t,int32_t> skipLocals_;
    int32_t clockTicks()const;
    void commitClock(int32_t ticks);
    uint32_t effectBank_=0;
    struct SpatialSource {size_t node;uint32_t ticket;};
    std::vector<SpatialSource> sources_;
    struct ColourRamp {scene::Vec3 from{},to{};double start=0,duration=0;};
    std::optional<ColourRamp> colour_;
    std::optional<BattleHandoff> preparingBattle_;
    std::vector<scene::CombatSetupOperation> combatInitialization_;
    std::set<std::pair<uint32_t,uint32_t>> absentTasks_;
};
}
