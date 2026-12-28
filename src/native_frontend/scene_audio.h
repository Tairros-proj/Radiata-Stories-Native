#pragma once
#include "audio.h"
#include "asset_profiles.h"
#include <map>
#include <future>
namespace radiata::frontend {
// A resident scene mixer, separate from the finished pregame/movie owners.
// Source events are compiled to named PCM cues. The callback has no archives,
// synthesis, filesystem work, allocation, or game-specific scene logic.
class SceneAudio final:public AudioSource {
public:
    struct Cue {uint32_t bank=0,id=0;std::shared_ptr<const WaveClip> clip;std::filesystem::path deferred;};
    SceneAudio(std::vector<Cue> music,std::vector<Cue> effects);
    static std::shared_ptr<SceneAudio> load(const AssetProfiles&,const std::filesystem::path&);
    void prepare(uint32_t channel,uint32_t id,uint32_t volume);
    void anticipate(uint32_t id);
    void start(uint32_t channel);
    void stop(uint32_t channel,uint32_t ticks);
    void volume(uint32_t channel,uint32_t value,uint32_t ticks);
    void effect(uint32_t bank,uint32_t id,uint8_t volume,uint8_t pan,uint32_t tag);
    std::shared_ptr<SceneAudio> isolatedEffect(uint32_t bank,uint32_t id,uint8_t gain)const{
        // Share just this immutable resident sample. The field mixer stays
        // suspended, and loading the battle cannot cut the sound in half.
        const auto& cue=effects_.at(effectKeys_.at({bank,id}));
        auto out=std::make_shared<SceneAudio>(std::vector<Cue>{},std::vector<Cue>{cue});
        out->effect(bank,id,gain,64,0);
        return out;
    }
    // Scene ticks may greatly outnumber audio callbacks. Publish just the
    // most recent gains, never enqueue a request for each position update.
    uint32_t spatialEffect(uint32_t bank,uint32_t id,uint8_t volume,uint32_t tag);
    void spatialGain(uint32_t ticket,float left,float right);
    bool spatialActive(uint32_t ticket)const;
    bool hasEffect(uint32_t bank,uint32_t id)const{return effectKeys_.contains({bank,id});}
    bool loopingEffect(uint32_t bank,uint32_t id)const{return effects_.at(effectKeys_.at({bank,id})).clip->looping;}
    void stopEffects(uint32_t tag,uint32_t mask,uint32_t ticks=0);
    void render(std::span<int16_t>)override;
    bool busy()const{return activeMusic_.load()!=0||pendingMusic_.load()!=0;}
    uint64_t triggered()const{return triggered_.load();}
    uint64_t renderedFrames()const{return frames_.load();}
private:
    enum class Op {Start,Stop,Volume,Effect,StopEffects};
    struct Request {Op op;uint32_t channel=0,index=0,volume=0,pan=64,tag=0,mask=0,ticks=0;};
    struct Prepared {uint32_t index=UINT32_MAX,volume=25000;bool valid=false;};
    struct Voice {const WaveClip* clip=nullptr;uint64_t cursor=0,fade=0,remaining=0;float left=0,right=0,targetLeft=0,targetRight=0,stepLeft=0,stepRight=0;uint32_t tag=0;bool stopping=false;
        uint32_t spatial=0;float gain=0;};
    std::vector<Cue> music_,effects_;
    // Once queued, a track is pinned until the consumer has finished the
    // last sample or discarded a pending fade. Only the producer frees PCM.
    std::array<std::atomic<uint32_t>,256> pins_{};
    std::array<uint32_t,3> playing_{UINT32_MAX,UINT32_MAX,UINT32_MAX};
    size_t residentBytes_=0;
    std::future<std::shared_ptr<WaveClip>> upcoming_;
    uint32_t upcomingIndex_=UINT32_MAX;
    void loadMusic(uint32_t);
    void unpin(uint32_t i){if(i!=UINT32_MAX)--pins_[i];}
    std::map<std::pair<uint32_t,uint32_t>,uint32_t> musicKeys_,effectKeys_;
    std::array<Prepared,3> prepared_{};
    std::array<Voice,3> musicVoices_{};
    std::array<Prepared,3> pending_{};
    std::array<Voice,32> effectVoices_{};
    uint32_t nextTicket_=0;
    std::array<std::atomic<uint64_t>,32> spatial_{};
    void releaseSpatial(uint32_t ticket);
    std::array<Request,64> requests_{};
    std::atomic<uint32_t> write_=0,read_=0,activeMusic_=0,pendingMusic_=0;
    std::atomic<uint64_t> frames_=0,triggered_=0;
    void push(Request);
    void activate(size_t,const Prepared&);
    static void fade(Voice&,float,float,uint64_t,bool);
    static std::array<float,2> sample(Voice&);
};
}
