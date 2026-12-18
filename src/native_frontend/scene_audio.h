#pragma once
#include "audio.h"
#include "asset_profiles.h"
#include <map>
namespace radiata::frontend {
// A resident scene mixer, separate from the finished pregame/movie owners.
// Source events are compiled to named PCM cues. The callback has no archives,
// synthesis, filesystem work, allocation, or game-specific scene logic.
class SceneAudio final:public AudioSource {
public:
    struct Cue {uint32_t bank=0,id=0;std::shared_ptr<const WaveClip> clip;};
    SceneAudio(std::vector<Cue> music,std::vector<Cue> effects);
    static std::shared_ptr<SceneAudio> load(const AssetProfiles&,const std::filesystem::path&);
    void prepare(uint32_t channel,uint32_t id,uint32_t volume);
    void start(uint32_t channel);
    void stop(uint32_t channel,uint32_t ticks);
    void volume(uint32_t channel,uint32_t value,uint32_t ticks);
    void effect(uint32_t bank,uint32_t id,uint8_t volume,uint8_t pan,uint32_t tag);
    bool hasEffect(uint32_t bank,uint32_t id)const{return effectKeys_.contains({bank,id});}
    void stopEffects(uint32_t tag,uint32_t mask,uint32_t ticks=0);
    void render(std::span<int16_t>)override;
    bool busy()const{return activeMusic_.load()!=0||pendingMusic_.load()!=0;}
    uint64_t triggered()const{return triggered_.load();}
    uint64_t renderedFrames()const{return frames_.load();}
private:
    enum class Op {Start,Stop,Volume,Effect,StopEffects};
    struct Request {Op op;uint32_t channel=0,index=0,volume=0,pan=64,tag=0,mask=0,ticks=0;};
    struct Prepared {uint32_t index=UINT32_MAX,volume=25000;bool valid=false;};
    struct Voice {const WaveClip* clip=nullptr;uint64_t cursor=0,fade=0,remaining=0;float left=0,right=0,targetLeft=0,targetRight=0,stepLeft=0,stepRight=0;uint32_t tag=0;bool stopping=false;};
    std::vector<Cue> music_,effects_;
    std::map<std::pair<uint32_t,uint32_t>,uint32_t> musicKeys_,effectKeys_;
    std::array<Prepared,3> prepared_{};
    std::array<Voice,3> musicVoices_{};
    std::array<Prepared,3> pending_{};
    std::array<Voice,32> effectVoices_{};
    std::array<Request,64> requests_{};
    std::atomic<uint32_t> write_=0,read_=0,activeMusic_=0,pendingMusic_=0;
    std::atomic<uint64_t> frames_=0,triggered_=0;
    void push(Request);
    void activate(size_t,const Prepared&);
    static void fade(Voice&,float,float,uint64_t,bool);
    static std::array<float,2> sample(Voice&);
};
}
