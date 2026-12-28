#pragma once
#include "story_player.h"
#include "scene_services.h"
#include "speaker_artwork.h"
#include "dynamics.h"
#include "environment.h"
#include "equipment.h"
#include "render_size.h"
#include "field_player.h"
#include "world_detail.h"
#include "field_notice.h"
#include "field_dialogue.h"
#include "character_mods.h"
#include "costume.h"
#include <string>
#include <string_view>
namespace radiata::frontend {
class HealingCatalog;
class FieldGear;
// Append the cinematic aperture before type and nameplate sprites. The
// authored projection stays unchanged; only story scenes have these edges.
void appendStoryMatte(std::vector<scene::CanvasSprite>&);
void bindWorldLights(scene::GpuScene&);
// Shared path selection for frontend and offscreen scene tests. Each bundle
// uses the same handlers; selection never falls back to another story event.
class StoryBundle {
public:
    explicit StoryBundle(std::string_view component="opening");
    const std::string& name()const{return component_;}
    std::filesystem::path scene(std::string_view leaf)const;
    std::filesystem::path config(std::string_view suffix)const;
    std::filesystem::path dialogue(std::string_view extension)const;
    std::filesystem::path speakers()const;
private:
    std::string component_,directory_;
};
// Owns one resident event, independently of title and movie playback. The
// frontend supplies time/actions and exclusive audio/presentation ownership.
class StoryScene {
    friend class StoryPreload;
    friend struct FieldProbe;
    friend struct MissionProbe;
    friend class DebugMenu;
public:
    StoryScene(const AssetProfiles&,const std::filesystem::path& shader,std::shared_ptr<gpu::PresentationMailbox>,const GameSettings&,std::string_view component="opening",scene::CombatSetupState* campaign=nullptr);
    void advance(double seconds,bool confirm=false);
    const auto& fieldHandoff()const{return services_.field;}
    void beginField(const AssetProfiles&,FieldHandoff,const StoryScene& source);
    void beginField(const AssetProfiles&,const FieldSave& save,bool restore=true,
                    std::optional<FieldPlayer::EventPlacement> placement={});
    FieldSave snapshot()const;
    bool applyHealing(const HealingCatalog&,unsigned item,unsigned actor);
    bool discard(const struct BagRemoval&);
    bool equip(const FieldGear&,unsigned slot,unsigned item);
    bool setChain(const FieldGear&,const std::vector<unsigned>&);
    void settleBattle(const FieldSave& rewards,bool victory,bool fled=false);
    void settleVictory(const FieldSave& rewards){settleBattle(rewards,true);}
    void continueFromField(FieldSave entry);
    void leaveFlag(bool rest){field_->leaveFlag(rest);}
    void menuSound(uint32_t cue){if(sound_->hasEffect(0,cue))sound_->effect(0,cue,100,64,0x10000000);}
    void move(double seconds,FieldInput);
    void reloadGuests(const AssetProfiles& assets,const GameSettings& settings);
    void applyDialogueSettings(const GameSettings& settings);
    const FieldPlayer& field()const{return *field_;}
    FieldPlayer& field(){return *field_;}
    void finishShopping(){field_->finishShopping();}
    auto notice()const{return services_.notice;}
    void draw();
    void retainForTransition(scene::GpuScene& next){next.retainScene(renderer_);}
    std::shared_ptr<AudioSource> beginRoadTransition(){
        renderer_.retainScene(renderer_);
        return sound_->hasEffect(0,99)?sound_->isolatedEffect(0,99,112):nullptr;
    }
    void drawRoadTransition(float tick,uint32_t seed);
    void viewport(uint32_t width,uint32_t height){if(width&&height){const auto size=worldRenderSize(width,height);renderer_.resize(size.width,size.height);}}
    void qualityTarget(WorldRenderSize size,float aspect=scene::ViewLayout::original){
        renderer_.setRemastered(true);
        renderer_.resize(size.width,size.height,aspect);
        // The event bank's TV-wide flag also crops the vertical lens.
        // Keep scripted cameras at their original scale; ViewLayout adds
        // the extra horizontal field of view without a second zoom.
        services_.widescreen=bool(field_)&&aspect>scene::ViewLayout::original;
    }
    std::shared_ptr<AudioSource> audio()const{return player_.audio();}
    bool finished()const{return skipped_||player_.script().stopped();}
    void skipToContinuation();
    uint32_t nextFile()const{return services_.nextFile;}
    uint32_t nextEvent()const;
    const auto& battleHandoff()const{return services_.battle;}
    const std::string& component()const{return bundle_.name();}
    double tick()const{return ticks_;}
    uint64_t pages()const{return player_.completedPages();}
    uint64_t audioFrames()const{return sound_->renderedFrames();}
    const scene::Statistics& statistics()const{return renderer_.statistics();}
private:
    StoryBundle bundle_;
    std::optional<FieldSave> fieldOrigin_;
    FieldEffects effects_;
    std::vector<RoomFacing> facing_;
    Costume costume_;
    scene::Scene world_;
    scene::WorldDetail detail_{world_};
    scene::ScriptProgram program_;
    std::shared_ptr<SceneAudio> sound_;
    SceneServices services_;
    gpu::TextureAssets textures_,ui_,panels_;
    scene::GpuScene renderer_;
    CharacterMods guests_;
    std::set<std::string> guestSelection_;
    scene::ProjectedShadows shadows_;
    scene::SkeletalDynamics dynamics_;
    scene::Environment environment_;
    BitmapFont font_;
    SpeakerArtwork artwork_;
    StoryPlayer player_;
    scene::EquipmentController equipment_;
    double ticks_=0;uint64_t nextTick_=0,lastPages_=0;
    uint32_t lensEffects_=0;bool skipped_=false;
    struct Notice {uint32_t kind;std::vector<std::string> lines;FieldHelp help;};
    std::map<uint32_t,Notice> notices_;
    FieldNotice awardArt_;
    uint32_t noticeAge_=0;
    uint32_t arrivalLabelTicks_=180;
    std::unique_ptr<FieldPlayer> field_;
    std::shared_ptr<const FieldGear> fieldGear_;
    std::vector<std::pair<unsigned,unsigned>> walkingParty_;
    void syncFieldGear();
    // One unmodified integer pose. A field update and the immediately
    // following draw can share it; no seek or fractional tick is cached.
    std::optional<scene::Frame> fieldPose_;
    std::vector<scene::Frame> catchupPoses_;
    std::unique_ptr<FieldDialogue> fieldDialogue_;
    struct Ambient {uint32_t bank,id,volume,pan;};
    std::multimap<uint32_t,Ambient> ambience_;
    uint32_t soundingMap_=0;
    bool shotLoopPlaying_=false;
    uint32_t movingGateBank_=0;
    bool pendingConfirm_=false,pendingKick_=false,pendingFieldSkip_=false;
    void drawNotice(std::vector<scene::CanvasSprite>&,const Notice&)const;
    void drawAt(double);
    void traceField(const scene::Frame&,uint64_t)const;
    void acquisition(uint32_t cue,uint64_t tick);
};
}
