#pragma once
#include "field_player.h"
#include "dialogue_audio.h"
#include "dialogue_timing.h"
#include "speaker_artwork.h"
#include "story_player.h"
#include "scene_audio.h"
namespace radiata::frontend {
// Interactions own their pages and rewards. The shared story timeline owns
// each page's type, wait policy and expression commands. Actors 0 and 9900
// refer to the approached resident and current player, not model IDs.
class FieldDialogue final:private scene::DialogueHost {
public:
    FieldDialogue(const AssetProfiles&,FieldPlayer&,StoryPlayer&,SceneAudio&,const BitmapFont&,const gpu::TextureAssets&);
    void setMode(scene::DialogueMode);
    bool advance(uint64_t tick,bool confirm);
    void cancel();
    void sync(uint64_t tick);
    void draw(std::vector<scene::CanvasSprite>&,bool right,float portraitInset)const;
    bool ready()const{return timeline_.promptAge().has_value();}
private:
    FieldPlayer& field_;
    DialogueAudio& audio_;
    SceneAudio& sound_;
    static constexpr uint32_t callTag=0x20000000;
    scene::FaceAnimator& faces_;
    const SpeechMarkers& markers_;
    scene::DialogueMode mode_;
    bool voiced_=false;
    const BitmapFont& font_;
    gpu::TextureHandle outline_;
    SpeakerArtwork art_;
    scene::SpeakerNames names_;
    scene::SpeakerWindows windows_;
    scene::DialogueCatalog catalog_;
    scene::DialogueTimings timing_;
    scene::DialogueLayouts layout_;
    scene::DialogueTimeline timeline_;
    enum class Presentation:uint8_t { Portrait, World, Offscreen };
    struct Request {
        std::vector<uint32_t> pages;
        std::vector<Presentation> presentation;
        std::string name;
        bool paired=false;
    };
    std::map<uint32_t,Request> requests_;
    std::string resident_,speaking_;
    std::map<std::pair<uint32_t,uint32_t>,uint32_t> changed_;
    scene::DialogueCue resolve(scene::DialogueCue cue)const;
    void validate(const scene::DialoguePage&)override;
    void cue(const scene::DialogueCue&,double)override;
    bool voiceBusy()const override{return audio_.voiceBusy();}
    bool voicePending()const override{return audio_.voicePending();}
    void cancelVoice()override{audio_.cancelVoice();}
};
}
