#pragma once
#include <atomic>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace radiata::frontend {
void downmixMono(std::span<int16_t> stereo);
struct AudioSource {
    virtual ~AudioSource()=default;
    virtual void render(std::span<int16_t> stereo)=0;
};
struct WaveClip {
    std::vector<int16_t> pcm;
    uint64_t loopStart=0;
    bool looping=true;
    static std::shared_ptr<WaveClip> load(const std::filesystem::path& path);
};
// Resident, source-decoded PCM: no file I/O, allocation, synthesis or waiting
// in the sound callback. Fades and loops are measured in samples, not frames.
class ClipVoice final : public AudioSource {
public:
    explicit ClipVoice(std::shared_ptr<const WaveClip> clip);
    void render(std::span<int16_t> stereo)override;
    void stop(uint64_t fadeFrames);
    bool playing()const{return active.load();}
    uint64_t consumed()const{return played.load();}
    uint64_t loops()const{return loopCount.load();}
private:
    std::shared_ptr<const WaveClip> clip;
    uint64_t cursor=0,fadeLength=0,fadePosition=0;
    std::atomic<uint64_t> played=0,loopCount=0,stopRequest=UINT64_MAX;
    std::atomic<bool> active=true;
};
// One main-thread producer, one audio-callback consumer. Bank ownership and
// voice storage are fixed before playback; callbacks do no I/O or allocation.
class AudioMixer final : public AudioSource {
public:
    AudioMixer(std::shared_ptr<AudioSource> music,std::vector<std::shared_ptr<const WaveClip>> bank);
    bool play(size_t effect,uint8_t volume=127,uint8_t pan=64);
    void render(std::span<int16_t> stereo)override;
    uint64_t triggered()const{return started.load();}
    uint64_t rejected()const{return dropped.load();}
    bool busy()const{return outstanding.load()!=0;}
private:
    struct Request {size_t effect=0;uint8_t volume=0,pan=0;};
    struct Voice {const WaveClip* clip=nullptr;uint64_t at=0;int32_t left=0,right=0;};
    std::shared_ptr<AudioSource> music;
    std::vector<std::shared_ptr<const WaveClip>> bank;
    std::array<Request,64> requests{};
    std::array<Voice,32> voices{};
    std::atomic<uint32_t> write=0,read=0;
    std::atomic<uint64_t> started=0,dropped=0;
    std::atomic<uint32_t> outstanding=0;
};
class AudioDevice {
public:
    explicit AudioDevice(bool mute);
    ~AudioDevice();
    void source(std::shared_ptr<AudioSource> value,bool start=true);
    void start();
    void pause(bool paused);
    void clear();
    void mono(bool enabled);
private:
    struct Impl;std::unique_ptr<Impl> impl;
};
}
