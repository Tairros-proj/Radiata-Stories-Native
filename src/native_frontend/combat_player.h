#pragma once
#include "combat_encounter.h"
#include "combat_hud.h"
#include "combat_dialogue.h"
#include "combat_entry.h"
#include "attack_vocals.h"
#include "combat_flash.h"
#include "environment.h"
#include "dynamics.h"
#include "gpu_scene.h"
#include "combat_special_playback.h"
#include "combat_charge_aura_playback.h"
#include "native_menu.h"
#include "scene_audio.h"
#include "render_size.h"

namespace radiata::frontend {
class StoryScene;
// The interactive battle owner. Device polling, simulation and presentation
// have separate clocks. No test commands, actor names or canned battle result
// live here; the lifecycle supplies actual participants and geometry.
class CombatPlayer {
public:
    CombatPlayer(const AssetProfiles&,PreparedCombatResources&,const scene::CombatStatsCatalog&,
        std::vector<CombatEncounterActivation>,const CombatGroundClearance&,uint32_t randomSeed,
        uint32_t playerHandle,uint32_t targetHandle,const std::filesystem::path& shader,
        std::shared_ptr<gpu::PresentationMailbox>);
    void sample(const GamepadFrame&,uint32_t keyboardHeld,uint32_t keyboardPressed,bool enabled);
    void advance(double seconds);
    void draw();
    void viewport(uint32_t width,uint32_t height){if(width&&height){const auto size=worldRenderSize(width,height);renderer_.resize(size.width,size.height);}}
    void qualityTarget(WorldRenderSize size,float aspect=scene::ViewLayout::original){
        renderer_.setRemastered(true);
        renderer_.resize(size.width,size.height,aspect);
    }
    void enableLivePresentation(const AssetProfiles&,std::shared_ptr<SceneAudio> audio={},int voices=1);
    void beginEntry(const AssetProfiles&,StoryScene* outgoing,uint32_t scriptWord);
    bool entering()const{return entry_.has_value();}
    double entryTime()const{return entryTick_;}
    void beginReturn();
    bool returning()const{return returnTick_>=0;}
    bool returnReady()const{return returnTick_>=51;}
    double returnTime()const{return returnTick_;}
    uint64_t speechSounds()const{return dialogue_?dialogue_->sounds():0;}
    uint64_t attackCalls()const{return vocals_.calls();}
    bool hasSpeechCatalog()const{return bool(dialogue_);}
    std::optional<scene::CombatSpeechCue> speech()const{return dialogue_?dialogue_->current():std::nullopt;}
    void paused(bool value){paused_=value;if(value){input_.reset();encounter_.flushPlayerInput(player_);}}
    bool paused()const{return paused_;}
    void cameraHoming(bool value){cameraHoming_=value;}
    bool cinematic()const{return special_&&special_->busy();}
    const std::optional<scene::CombatBattleOutcome>& outcome()const;
    uint64_t specialHits()const{return specialPlayback_?specialPlayback_->hitCount():0;}
    uint32_t playerHandle()const{return player_;}
    uint32_t targetHandle()const{return target_;}
    void bindSpecial(scene::CombatSpecial& special){encounter_.bindSpecial(special);}
    gpu::Image capture(){return renderer_.capture();} // Explicit diagnostic readback only.
    const CombatEncounter& encounter()const{return encounter_;}
    const scene::Statistics& statistics()const{return renderer_.statistics();}
    double pendingTicks()const{return pendingTicks_;}
    uint32_t contactHold()const{return contactHold_;}
private:
    PreparedCombatResources& resources_;
    const CombatGroundClearance& clearance_;
    CombatEncounter encounter_;
    uint32_t player_,target_;
    BattleInput input_;
    double pendingTicks_=0;
    uint32_t contactHold_=0;
    uint64_t hudClock_=0;
    std::shared_ptr<SceneAudio> battleAudio_;
    AttackVocals vocals_;
    gpu::TextureAssets textures_;
    scene::GpuScene renderer_;
    std::unique_ptr<scene::ProjectedShadows> shadows_;
    std::optional<scene::SkeletalDynamics> dynamics_;
    uint64_t dynamicsTick_=0;
    float dynamicsPoseTime_=-1;
    std::unique_ptr<CombatChargeAuraPlayback> chargeAuras_;
    std::unique_ptr<CombatSpecialPlayback> specialPlayback_;
    std::unique_ptr<scene::CombatSpecial> special_;
    std::unique_ptr<scene::CombatCompletionFlow> completion_;
    std::unique_ptr<gpu::TextureAssets> uiTextures_;
    std::unique_ptr<BitmapFont> font_;
    gpu::TextureHandle solid_;
    bool paused_=false;
    bool cameraHoming_=true;
    std::unique_ptr<CombatHud> hud_;
    std::unique_ptr<CombatDialogue> dialogue_;
    std::optional<scene::CombatEntry> entry_;
    double entryTick_=0;
    double returnTick_=-1;
    scene::CombatFlash flash_;
    std::optional<scene::Environment> environment_;
    scene::ScreenEffects entryBlend_;
    void drawEntry();
};
}
