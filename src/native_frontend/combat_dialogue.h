#pragma once
#include "combat_encounter.h"
#include "faces.h"
#include "gpu_scene.h"
#include "native_menu.h"
#include "scene_audio.h"

namespace radiata::frontend {
// Native consumer of committed battle events. Not a story timeline: a given
// encounter can produce zero, one or several messages from the same actor.
class CombatDialogue {
public:
    CombatDialogue(const AssetProfiles&,const gpu::TextureAssets&,const CombatEncounter&,const CombatVisuals&,int voices);
    struct Member {uint32_t handle,id,model;size_t node;bool conditionalVoice=false;};
    CombatDialogue(const AssetProfiles&,const gpu::TextureAssets&,const scene::Scene&,const scene::AnimationController&,
                   std::span<const Member>,int voices);
    void knockout(const scene::CombatSpeechActor& actor){manager_.submit(actor,208);}
    void damaged(const scene::CombatSpeechActor& actor){manager_.damaged(actor);}
    void acceptsOrder(const scene::CombatSpeechActor& actor){manager_.submit(actor,204);}
    void recovered(const scene::CombatSpeechActor& actor){manager_.submit(actor,206);}
    unsigned pendingItems(uint32_t handle)const{return manager_.pendingItems(handle);}
    void theft(const scene::CombatSpeechActor&,bool lost,unsigned id,const std::string& name);
    void victory(const scene::CombatSpeechActor&,uint64_t,SceneAudio&);
    void stepParty(std::span<const scene::CombatSpeechActor>,SceneAudio&,uint64_t,bool obstructed);
    void contacts(const CombatEncounter&,std::span<const scene::CombatBattleEvent>);
    void update(const CombatEncounter&,const CombatVisuals&,uint32_t player,bool cinematic,SceneAudio*,scene::ViewLayout layout={});
    void clear();
    void advanceEntryFaces(double elapsed);
    // Same morph weights for the live mesh and the inset. Sampling a
    // presentation frame never advances a blink or executes a marker.
    void applyFaces(scene::Frame&)const;
    std::optional<scene::ActorInset> inset(const scene::Frame&)const;
    void append(std::vector<scene::CanvasSprite>&)const;
    std::optional<scene::CombatSpeechCue> current()const{return manager_.current();}
    uint64_t sounds()const{return sounds_;}
private:
    friend struct RecruitProbe;
    void readLines(const std::filesystem::path& path,std::span<const Member> members,bool conditional);
    struct FaceMarker {
        int32_t frame=0;
        uint32_t preset=255,blink=255,mouth=255;
        float rate=0;
        uint32_t minimum=255,spread=255;
    };
    struct FaceTrack {
        std::string model;
        size_t root=0;
        std::map<std::string,std::vector<FaceMarker>> motions;
        uint64_t generation=0;
        std::string active;
        size_t next=0;
        float cursor=0;
    };
    std::optional<scene::FaceAnimator> faces_;
    std::vector<FaceTrack> faceTracks_;
    uint64_t faceTick_=0;
    void loadFaces(const AssetProfiles&,const CombatVisuals&);
    void advanceFaces(double at);
    struct Binding {
        size_t root=0,anchor=0,body=0;
        float height=0,x=0,y=0,z=0;
        std::vector<uint8_t> meshes;
    };
    struct Row {
        float x=0,y=0;
        std::vector<scene::DialogueGlyph> glyphs;
        std::string pattern;
        uint32_t w=0,h=0;
    };
    struct Line {
        uint32_t actor=0,event=0,page=0,bank=0,sound=0,volume=0;
        scene::Vec4 color{};
        std::vector<Row> rows;
    };
    scene::CombatSpeech manager_;
    scene::CombatPortrait portrait_;
    BitmapFont font_;
    gpu::TextureHandle frame_,outline_;
    std::map<std::pair<uint32_t,uint32_t>,Line> lines_;
    std::map<uint32_t,Binding> bindings_;
    std::vector<scene::CombatSpeechActor> roster_;
    uint64_t sequence_=0,sounds_=0;
    const scene::AnimationController& animation_;
    std::map<uint32_t,uint32_t> identities_;
    int voices_;
    const Line* line_=nullptr;
    Line itemLine_;
    std::map<unsigned,std::string> itemNames_;
    void typeset(Row&,const std::string&,const std::string& item={})const;
    void load(const AssetProfiles&,std::string stem,const scene::Scene&,std::span<const Member>,const CombatVisuals*);
    void present(SceneAudio*,uint64_t);
    bool obstructed(const CombatEncounter&,const CombatVisuals&,uint32_t player,scene::ViewLayout)const;
};
}
