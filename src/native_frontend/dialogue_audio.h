#pragma once
#include "audio.h"
#include "dialogue.h"
#include "asset_profiles.h"
#include <functional>
#include <map>

namespace radiata::frontend {
struct VoiceKey {
    uint32_t channel=0,clip=0;
    auto operator<=>(const VoiceKey&)const=default;
};
class VoiceBank {
public:
    explicit VoiceBank(const AssetProfiles& assets,const std::filesystem::path& definition);
    explicit VoiceBank(std::map<VoiceKey,std::shared_ptr<const WaveClip>> clips);
    size_t index(VoiceKey key)const;
    const std::vector<std::shared_ptr<const WaveClip>>& clips()const{return pcm;}
private:
    std::map<VoiceKey,size_t> keys;
    std::vector<std::shared_ptr<const WaveClip>> pcm;
    void add(VoiceKey key,std::shared_ptr<const WaveClip> clip);
};
// A scene-owned, resident voice bus. One main-thread producer and one callback
// consumer. Cancellation affects speech only, never music or a movie owner.
// Commands carry a generation so cancel/restart cannot be mistaken for the
// completion of an earlier use of the same clip. No callback allocation or I/O.
class DialogueAudio final : public AudioSource,public scene::DialogueHost {
public:
    using ActorLookup=std::function<bool(scene::DialogueActor)>;
    DialogueAudio(VoiceBank bank,ActorLookup actors,std::shared_ptr<AudioSource> background={});
    void validate(const scene::DialoguePage& page)override;
    void cue(const scene::DialogueCue& cue,double tick)override;
    bool voiceBusy()const override;
    bool voicePending()const override;
    void cancelVoice()override;
    void render(std::span<int16_t> stereo)override;
    uint64_t frames()const{return consumed.load();}
    struct Speech {VoiceKey key;scene::DialogueActor actor;uint64_t frames;};
    std::optional<Speech> speech()const;
    // Expressions run on the scene thread only. The PCM callback remains
    // allocation-free and never reaches scene state or external handlers.
    void expressions(std::function<void(const scene::DialogueCue&)> validate,
        std::function<void(const scene::DialogueCue&,double)> dispatch);
private:
    VoiceBank bank;ActorLookup actors;std::shared_ptr<AudioSource> background;
    std::atomic<uint64_t> request=0,accepted=0,finished=0,consumed=0;
    uint32_t generation=0; // main thread only
    uint64_t current=0,cursor=0; // audio callback only
    const WaveClip* active=nullptr;
    std::function<void(const scene::DialogueCue&)> validateExpression;
    std::function<void(const scene::DialogueCue&,double)> dispatchExpression;
    scene::DialogueActor speaker{};VoiceKey spoken{};
    void submit(uint32_t oneBasedIndex);
};
}
