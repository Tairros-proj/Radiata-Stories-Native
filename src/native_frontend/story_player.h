#pragma once
#include "dialogue_audio.h"
#include "dialogue_timing.h"
#include "dialogue_layout.h"
#include "dialogue_window.h"
#include "faces.h"
#include "speech_markers.h"
#include <set>

namespace radiata::frontend {
void bindActorModels(const AssetProfiles&,const std::filesystem::path&,scene::AnimationController&);
void bindActorMotions(const AssetProfiles&,const std::filesystem::path&,scene::AnimationController&,size_t& residentBytes,
                      const std::set<std::string>& owners={});
// Composes native scene/script, named skeletal clips and resident dialogue
// audio. Movie/music requests continue through the supplied existing owner.
// Dialogue completion comes from the shared source-derived logical timeline.
class StoryPlayer {
public:
    StoryPlayer(const scene::Scene& scene,const scene::ScriptProgram& program,scene::ScriptHost& other,
        const AssetProfiles& assets,const std::filesystem::path& dialogue,const std::filesystem::path& timing,const std::filesystem::path& voices,
        const std::filesystem::path& motions,const std::filesystem::path& layout,const std::filesystem::path& names,
        const std::filesystem::path& speakers,std::shared_ptr<AudioSource> background={},const std::filesystem::path& faces={},
        const std::filesystem::path& speechMarkers={},const std::filesystem::path& motionGraphs={},const std::filesystem::path& waypoints={},const std::filesystem::path& aim={},const std::filesystem::path& models={});
    void update(uint64_t tick,bool confirmDialogue=false);
    void updateField(uint64_t tick){
        script_.animation().advanceMotions(double(tick));
        if(faces_.count())faces_.update(tick);
    }
    scene::Frame frame(double tick)const{auto value=script_.animation().evaluate(tick);if(faces_.count())faces_.apply(value,tick);return value;}
    const scene::DialoguePage* page()const{return dialogue_.page();}
    std::string_view visibleText()const{return dialogue_.visibleText();}
    std::optional<uint64_t> promptAge()const{return dialogue_.promptAge();}
    const scene::DialogueLayout* layout()const{return page()?&layouts_.page(page()->id):nullptr;}
    uint64_t completedPages()const{return dialogue_.completedPages();}
    void setDialogueMode(scene::DialogueMode mode){dialogue_.setMode(mode);mode_=mode;}
    void cancelDialogue(){releaseSpeaker();dialogue_.cancel();windows_.cancel();pendingWindow_=false;}
    const scene::SpeakerWindows& windows()const{return windows_;}
    const scene::SpeakerNames& names()const{return names_;}
    // Portrait/event placement can override the source no-portrait fallback.
    void speakerSide(scene::DialogueActor actor,scene::WindowSide side){sides_[{actor.character,actor.variant}]=side;}
    std::shared_ptr<DialogueAudio> audio()const{return audio_;}
    scene::FaceAnimator& fieldFaces(){return faces_;}
    scene::DialogueMode dialogueMode()const{return mode_;}
    const SpeechMarkers& speechMarkers()const{return speechMarkers_;}
    const scene::SceneScript& script()const{return script_;}
    scene::SceneScript& script(){return script_;}
private:
    scene::DialogueCatalog catalog_;
    scene::DialogueTimings timing_;
    scene::DialogueLayouts layouts_;
    scene::SpeakerNames names_;
    scene::SpeakerWindows windows_;
    std::map<uint32_t,std::string> speakerKeys_;
    std::map<std::pair<uint32_t,uint32_t>,scene::WindowSide> sides_;
    bool pendingWindow_=false;
    scene::DialogueMode mode_=scene::DialogueMode::VoiceAndText;
    std::shared_ptr<DialogueAudio> audio_;
    scene::DialogueTimeline dialogue_;
    scene::FaceAnimator faces_;
    SpeechMarkers speechMarkers_;
    bool hasSpeechMarkers_=false;
    std::string speaking_;
    bool voiced_=false;
    void releaseSpeaker();
    scene::FaceServices faceServices_;
    scene::TimedStoryServices services_;
    scene::SceneScript script_;
};
}
