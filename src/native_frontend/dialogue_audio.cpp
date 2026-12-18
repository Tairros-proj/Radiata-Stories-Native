#include "dialogue_audio.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <stdexcept>

namespace radiata::frontend {
namespace {void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}}
void VoiceBank::add(VoiceKey key,std::shared_ptr<const WaveClip> clip){
    require(key.channel<=255&&key.clip<=65535,"Invalid native voice identity");
    require(clip&&!clip->looping&&!clip->pcm.empty()&&clip->pcm.size()%2==0,"Speech must be resident one-shot stereo PCM");
    require(pcm.size()<4096&&keys.emplace(key,pcm.size()).second,"Duplicate/oversized native voice bank");
    pcm.push_back(std::move(clip));
}
VoiceBank::VoiceBank(std::map<VoiceKey,std::shared_ptr<const WaveClip>> clips){
    require(!clips.empty(),"Empty native voice bank");for(auto& [key,clip]:clips)add(key,std::move(clip));
}
VoiceBank::VoiceBank(const AssetProfiles& assets,const std::filesystem::path& definition){
    const auto path=assets.resolve(definition).path;
    require(std::filesystem::file_size(path)<=1024*1024,"Voice catalog too large");
    std::ifstream in(path);std::string magic,name;size_t count=0,total=0;
    require(bool(in>>magic>>count)&&magic=="RADIATA_VOICE_BANK_V1"&&count&&count<=4096,"Invalid native voice catalog");
    for(size_t i=0;i<count;++i){VoiceKey key;
        require(bool(in>>key.channel>>key.clip>>std::quoted(name)),"Truncated native voice catalog");
        const auto file=assets.resolve(name).path;const auto bytes=std::filesystem::file_size(file);
        require(bytes<=128*1024*1024&&total+bytes<=256*1024*1024,"Resident voice bank exceeds budget");total+=size_t(bytes);
        add(key,WaveClip::load(file));
    }
    require(!(in>>name),"Trailing native voice catalog data");
}
size_t VoiceBank::index(VoiceKey key)const{
    const auto it=keys.find(key);require(it!=keys.end(),"Unresolved native dialogue voice");return it->second;
}
DialogueAudio::DialogueAudio(VoiceBank value,ActorLookup lookup,std::shared_ptr<AudioSource> music)
    :bank(std::move(value)),actors(std::move(lookup)),background(std::move(music)){}
void DialogueAudio::validate(const scene::DialoguePage& page){
    require(!voiceBusy(),"Dialogue voice overlaps an active line");
    require(!page.speaker.character||(actors&&actors(page.speaker)),"Unresolved dialogue actor");
    for(const auto& c:page.cues){
        if(c.kind==scene::DialogueCue::Kind::Expression){
            require(bool(validateExpression)&&bool(dispatchExpression),"Dialogue expression handler is not connected");validateExpression(c);
        }else{
            require(c.kind==scene::DialogueCue::Kind::Voice&&c.arguments[2]==0,"Invalid native voice cue");bank.index({c.arguments[0],c.arguments[1]});
        }
    }
    speaker=page.speaker;
}
void DialogueAudio::expressions(std::function<void(const scene::DialogueCue&)> validate,
    std::function<void(const scene::DialogueCue&,double)> dispatch){
    require(bool(validate)==bool(dispatch),"Incomplete dialogue expression handler");
    validateExpression=std::move(validate);dispatchExpression=std::move(dispatch);
}
void DialogueAudio::submit(uint32_t index){
    require(generation<UINT32_MAX,"Dialogue command generation exhausted");
    request.store((uint64_t(++generation)<<32)|index,std::memory_order_release);
}
void DialogueAudio::cue(const scene::DialogueCue& c,double tick){
    if(c.kind==scene::DialogueCue::Kind::Expression){
        require(std::isfinite(tick)&&tick>=0&&bool(validateExpression)&&bool(dispatchExpression),"Invalid native expression request");
        validateExpression(c);dispatchExpression(c,tick);return;
    }
    require(c.kind==scene::DialogueCue::Kind::Voice&&std::isfinite(tick)&&tick>=0&&c.arguments[2]==0&&!voiceBusy(),"Invalid native voice request");
    spoken={c.arguments[0],c.arguments[1]};submit(uint32_t(bank.index(spoken)+1));
}
std::optional<DialogueAudio::Speech> DialogueAudio::speech()const{
    const auto wanted=request.load(std::memory_order_acquire);
    if(!uint32_t(wanted)||accepted.load(std::memory_order_acquire)!=wanted||finished.load(std::memory_order_acquire)==wanted)return {};
    return Speech{spoken,speaker,consumed.load(std::memory_order_acquire)};
}
bool DialogueAudio::voiceBusy()const{
    const auto wanted=request.load(std::memory_order_acquire);
    return uint32_t(wanted)!=0&&finished.load(std::memory_order_acquire)!=wanted;
}
bool DialogueAudio::voicePending()const{
    const auto wanted=request.load(std::memory_order_acquire);
    return uint32_t(wanted)!=0&&accepted.load(std::memory_order_acquire)!=wanted;
}
void DialogueAudio::cancelVoice(){submit(0);}
void DialogueAudio::render(std::span<int16_t> out){
    // Caller contract is interleaved stereo; defensive handling also avoids a
    // malformed diagnostic buffer ever reading one sample beyond its extent.
    if(out.size()%2){std::fill(out.begin(),out.end(),int16_t(0));return;}
    if(background)background->render(out);else std::fill(out.begin(),out.end(),int16_t(0));
    const auto wanted=request.load(std::memory_order_acquire);
    if(current!=wanted){current=wanted;cursor=0;consumed=0;
        const auto index=uint32_t(wanted);active=index?bank.clips()[index-1].get():nullptr;
        accepted.store(current,std::memory_order_release);
        if(!active)finished.store(current,std::memory_order_release);
    }
    if(!active)return;
    const auto count=std::min<uint64_t>(out.size()/2,active->pcm.size()/2-cursor);
    for(size_t i=0;i<count*2;++i)out[i]=int16_t(std::clamp(int32_t(out[i])+active->pcm[size_t(cursor)*2+i],-32768,32767));
    cursor+=count;consumed.store(cursor,std::memory_order_release);
    if(cursor==active->pcm.size()/2){active=nullptr;finished.store(current,std::memory_order_release);}
}
}
