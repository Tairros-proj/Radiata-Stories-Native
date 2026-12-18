#include "audio.h"
#include "raylib.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace radiata::frontend {
void downmixMono(std::span<int16_t> out){for(size_t i=0;i+1<out.size();i+=2){const auto value=int16_t((int32_t(out[i])+out[i+1])/2);out[i]=out[i+1]=value;}}
namespace {
std::atomic<std::shared_ptr<AudioSource>> callbackSource;
std::atomic<bool> monoOutput=false;
void callback(void* output,unsigned frames){
    const auto source=callbackSource.load();auto out=std::span(static_cast<int16_t*>(output),size_t(frames)*2);
    if(source)source->render(out);else std::fill(out.begin(),out.end(),int16_t(0));
    if(monoOutput.load(std::memory_order_relaxed))downmixMono(out);
}
uint32_t u32(const uint8_t* p){return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);}
}
std::shared_ptr<WaveClip> WaveClip::load(const std::filesystem::path& path){
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    if(!in||in.tellg()<44||in.tellg()>128*1024*1024)throw std::runtime_error("Invalid native WAV size");
    std::vector<uint8_t> bytes(size_t(in.tellg()));in.seekg(0);in.read(reinterpret_cast<char*>(bytes.data()),bytes.size());
    if(!in||std::memcmp(bytes.data(),"RIFF",4)||std::memcmp(bytes.data()+8,"WAVE",4)||uint64_t(u32(bytes.data()+4))+8!=bytes.size())throw std::runtime_error("Invalid native WAV header");
    auto result=std::make_shared<WaveClip>();bool format=false,loop=false,data=false;uint64_t loopEnd=0;
    for(size_t at=12;at+8<=bytes.size();){const auto size=u32(bytes.data()+at+4);const auto p=bytes.data()+at+8;
        if(uint64_t(at)+8+size>bytes.size())throw std::runtime_error("Truncated native WAV chunk");
        if(!std::memcmp(bytes.data()+at,"fmt ",4)){
            if(size!=16||u32(p)!=0x20001||u32(p+4)!=48000||u32(p+8)!=192000||u32(p+12)!=0x100004)throw std::runtime_error("Native WAV must be 48 kHz stereo PCM16");format=true;
        }else if(!std::memcmp(bytes.data()+at,"data",4)){
            if(data||!size||size%4)throw std::runtime_error("Invalid native WAV data");data=true;result->pcm.resize(size/2);std::memcpy(result->pcm.data(),p,size);
        }else if(!std::memcmp(bytes.data()+at,"smpl",4)){
            if(size!=60||u32(p+28)!=1||u32(p+40)!=0)throw std::runtime_error("Unsupported native WAV loop");
            result->loopStart=u32(p+44);loopEnd=uint64_t(u32(p+48))+1;loop=true;
        }
        at+=8+size+(size&1);
    }
    if(!format||!data||(loop&&(loopEnd!=result->pcm.size()/2||result->loopStart>=loopEnd)))throw std::runtime_error("Missing or invalid native WAV loop/data");
    result->looping=loop;
    return result;
}
ClipVoice::ClipVoice(std::shared_ptr<const WaveClip> value):clip(std::move(value)){
    if(!clip||clip->pcm.empty()||clip->pcm.size()%2||clip->loopStart>=clip->pcm.size()/2)throw std::invalid_argument("Invalid native audio clip");
}
void ClipVoice::stop(uint64_t frames){stopRequest.store(frames);}
void ClipVoice::render(std::span<int16_t> out){
    const auto request=stopRequest.exchange(UINT64_MAX);if(request!=UINT64_MAX){fadeLength=request;fadePosition=0;if(!request)active=false;}
    uint64_t count=0;
    for(size_t i=0;i<out.size();i+=2){
        if(!active.load(std::memory_order_relaxed)){std::fill(out.begin()+i,out.end(),int16_t(0));break;}
        if(cursor>=clip->pcm.size()/2){if(!clip->looping){active=false;std::fill(out.begin()+i,out.end(),int16_t(0));break;}cursor=clip->loopStart;++loopCount;}
        for(size_t c=0;c<2;++c){const int32_t sample=clip->pcm[size_t(cursor)*2+c];
            out[i+c]=fadeLength?int16_t(int64_t(sample)*int64_t(fadeLength-fadePosition)/int64_t(fadeLength)):int16_t(sample);}
        ++cursor;++count;if(fadeLength&&++fadePosition>=fadeLength)active=false;
    }
    played.fetch_add(count);
}
AudioMixer::AudioMixer(std::shared_ptr<AudioSource> background,std::vector<std::shared_ptr<const WaveClip>> assets)
    :music(std::move(background)),bank(std::move(assets)){
    for(const auto& clip:bank)if(!clip||clip->pcm.empty()||clip->pcm.size()%2||clip->looping)throw std::invalid_argument("Effect bank must contain one-shot PCM");
}
bool AudioMixer::play(size_t effect,uint8_t volume,uint8_t pan){
    if(effect>=bank.size()||volume>127||pan>127)throw std::invalid_argument("Invalid native sound-effect request");
    const auto w=write.load(std::memory_order_relaxed),r=read.load(std::memory_order_acquire);
    if(w-r>=requests.size()){++dropped;return false;}
    requests[w%requests.size()]={effect,volume,pan};++outstanding;write.store(w+1,std::memory_order_release);return true;
}
void AudioMixer::render(std::span<int16_t> out){
    if(music)music->render(out);else std::fill(out.begin(),out.end(),int16_t(0));
    auto r=read.load(std::memory_order_relaxed);const auto w=write.load(std::memory_order_acquire);
    for(;r!=w;++r){const auto request=requests[r%requests.size()];
        auto voice=std::find_if(voices.begin(),voices.end(),[](const Voice& v){return v.clip==nullptr;});
        if(voice==voices.end()){++dropped;--outstanding;continue;}
        // The extracted cue retains authored stereo balance. Center is exact;
        // runtime panning attenuates the opposite channel without boosting it.
        const int32_t gain=int32_t(request.volume)*32768/127;
        *voice={bank[request.effect].get(),0,request.pan>64?gain*(127-request.pan)/63:gain,
            request.pan<64?gain*request.pan/64:gain};++started;
    }
    read.store(r,std::memory_order_release);
    for(size_t frame=0;frame<out.size()/2;++frame){int32_t left=out[2*frame],right=out[2*frame+1];
        for(auto& voice:voices){if(!voice.clip)continue;
            left+=int32_t(int64_t(voice.clip->pcm[voice.at*2])*voice.left/32768);
            right+=int32_t(int64_t(voice.clip->pcm[voice.at*2+1])*voice.right/32768);
            if(++voice.at>=voice.clip->pcm.size()/2){voice.clip=nullptr;--outstanding;}
        }
        out[2*frame]=int16_t(std::clamp(left,-32768,32767));out[2*frame+1]=int16_t(std::clamp(right,-32768,32767));
    }
}
struct AudioDevice::Impl {AudioStream stream{};bool paused=false,resume=false;};
AudioDevice::AudioDevice(bool mute):impl(std::make_unique<Impl>()){
    monoOutput=false;
    SetTraceLogLevel(LOG_WARNING);InitAudioDevice();
    if(!IsAudioDeviceReady())throw std::runtime_error("No native audio device available");
    SetAudioStreamBufferSizeDefault(512);impl->stream=LoadAudioStream(48000,16,2);
    if(!IsAudioStreamValid(impl->stream)){CloseAudioDevice();throw std::runtime_error("Cannot create native audio stream");}
    SetAudioStreamCallback(impl->stream,callback);SetAudioStreamVolume(impl->stream,mute?0.0f:1.0f);
}
AudioDevice::~AudioDevice(){clear();UnloadAudioStream(impl->stream);CloseAudioDevice();}
void AudioDevice::source(std::shared_ptr<AudioSource> value,bool play){clear();callbackSource.store(std::move(value));if(play)start();}
void AudioDevice::start(){PlayAudioStream(impl->stream);}
void AudioDevice::pause(bool paused){
    if(paused==impl->paused)return;
    if(paused){impl->resume=IsAudioStreamPlaying(impl->stream);if(impl->resume)PauseAudioStream(impl->stream);}
    else if(impl->resume)ResumeAudioStream(impl->stream);
    impl->paused=paused;
}
void AudioDevice::clear(){StopAudioStream(impl->stream);callbackSource.store(nullptr);impl->paused=impl->resume=false;}
void AudioDevice::mono(bool enabled){monoOutput.store(enabled,std::memory_order_relaxed);}
}
