#include "scene_audio.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <stdexcept>
#include <set>
namespace radiata::frontend {
namespace {void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}}
SceneAudio::SceneAudio(std::vector<Cue> music,std::vector<Cue> effects):music_(std::move(music)),effects_(std::move(effects)){
    size_t total=0;
    std::set<const WaveClip*> counted;
    auto bind=[&](const auto& bank,auto& keys){require(bank.size()<=4096,"Scene audio cue budget exceeded");
        for(uint32_t i=0;i<bank.size();++i){const auto& c=bank[i];require(c.clip&&!c.clip->pcm.empty()&&c.clip->pcm.size()%2==0&&
            (!c.clip->looping||c.clip->loopStart<c.clip->pcm.size()/2),"Invalid resident scene audio");
            require(keys.emplace(std::pair{c.bank,c.id},i).second,"Duplicate scene audio identity");
            if(counted.insert(c.clip.get()).second)total+=c.clip->pcm.size()*sizeof(int16_t);
            require(total<=256*1024*1024,"Resident scene audio budget exceeded");}};
    bind(music_,musicKeys_);bind(effects_,effectKeys_);
}
std::shared_ptr<SceneAudio> SceneAudio::load(const AssetProfiles& assets,const std::filesystem::path& logical){
    const auto path=assets.resolve(logical).path;require(std::filesystem::file_size(path)<=1024*1024,"Scene audio catalog exceeds budget");
    std::ifstream in(path);std::string magic,file;size_t music=0,effects=0;
    require(bool(in>>magic>>music>>effects)&&magic=="RADIATA_SCENE_AUDIO_V1"&&music<=256&&effects<=4096,"Invalid scene audio catalog");
    std::map<std::string,std::shared_ptr<const WaveClip>> samples;
    std::vector<Cue> m,e;for(size_t i=0;i<music+effects;++i){uint32_t bank,id;
        require(bool(in>>bank>>id>>std::quoted(file)),"Truncated scene audio catalog");
        auto& clip=samples[file];
        if(!clip)clip=WaveClip::load(assets.resolve(file).path);
        (i<music?m:e).push_back({bank,id,clip});}
    require(!(in>>magic),"Trailing scene audio catalog");return std::make_shared<SceneAudio>(std::move(m),std::move(e));
}
void SceneAudio::push(Request q){const auto w=write_.load(std::memory_order_relaxed),r=read_.load(std::memory_order_acquire);
    require(w-r<requests_.size(),"Scene audio request queue exceeded");requests_[w%requests_.size()]=q;write_.store(w+1,std::memory_order_release);}
void SceneAudio::prepare(uint32_t channel,uint32_t id,uint32_t volume){require(channel<3&&volume<=32767,"Invalid music preparation");
    const auto found=musicKeys_.find({0,id});require(id==0||found!=musicKeys_.end(),"Unbound scene music cue");
    prepared_[channel]={id==0?UINT32_MAX:found->second,volume,true};}
void SceneAudio::start(uint32_t channel){require(channel<3&&prepared_[channel].valid,"Music start without preparation");
    const auto p=prepared_[channel];++pendingMusic_;try{push({Op::Start,channel,p.index,p.volume});}catch(...){--pendingMusic_;throw;}}
void SceneAudio::stop(uint32_t channel,uint32_t ticks){require(channel<3&&ticks<=65535,"Invalid music stop");push({Op::Stop,channel,0,0,64,0,0,ticks});}
void SceneAudio::volume(uint32_t channel,uint32_t value,uint32_t ticks){require(channel<3&&value<=32767&&ticks<=65535,"Invalid music volume");
    push({Op::Volume,channel,0,value,64,0,0,ticks});}
void SceneAudio::effect(uint32_t bank,uint32_t id,uint8_t volume,uint8_t pan,uint32_t tag){
    const auto found=effectKeys_.find({bank,id});require(found!=effectKeys_.end()&&pan<=127,"Unbound/invalid scene effect");
    push({Op::Effect,0,found->second,volume,pan,tag});}
void SceneAudio::stopEffects(uint32_t tag,uint32_t mask,uint32_t ticks){require(ticks<=65535,"Invalid effect stop");push({Op::StopEffects,0,0,0,0,tag,mask,ticks});}
void SceneAudio::fade(Voice& v,float l,float r,uint64_t frames,bool stopping){
    v.targetLeft=l;v.targetRight=r;v.fade=v.remaining=frames;v.stopping=stopping;
    if(!frames){v.left=l;v.right=r;if(stopping)v.clip=nullptr;return;}
    v.stepLeft=(l-v.left)/float(frames);v.stepRight=(r-v.right)/float(frames);
}
void SceneAudio::activate(size_t channel,const Prepared& p){auto& v=musicVoices_[channel];v={};
    if(p.index!=UINT32_MAX){v.clip=music_[p.index].clip.get();v.left=v.right=float(p.volume)/25000.f;}}
std::array<float,2> SceneAudio::sample(Voice& v){
    if(!v.clip)return {};
    if(v.cursor>=v.clip->pcm.size()/2){if(v.clip->looping)v.cursor=v.clip->loopStart;else{v.clip=nullptr;return {};}}
    const std::array<float,2> value{v.clip->pcm[2*v.cursor]*v.left,v.clip->pcm[2*v.cursor+1]*v.right};++v.cursor;
    if(v.remaining){v.left+=v.stepLeft;v.right+=v.stepRight;if(!--v.remaining){v.left=v.targetLeft;v.right=v.targetRight;if(v.stopping)v.clip=nullptr;}}
    return value;
}
void SceneAudio::render(std::span<int16_t> out){
    require(out.size()%2==0,"Scene audio output is not stereo");auto r=read_.load(std::memory_order_relaxed);const auto w=write_.load(std::memory_order_acquire);
    for(;r!=w;++r){const auto q=requests_[r%requests_.size()];
        if(q.op==Op::Start){const Prepared p{q.index,q.volume,true};auto& v=musicVoices_[q.channel];
            if(v.clip&&v.stopping&&v.remaining)pending_[q.channel]=p;else{activate(q.channel,p);pending_[q.channel]={};}
            activeMusic_.store(1);--pendingMusic_;}
        else if(q.op==Op::Stop){pending_[q.channel]={};fade(musicVoices_[q.channel],0,0,uint64_t(q.ticks)*800,true);}
        else if(q.op==Op::Volume){fade(musicVoices_[q.channel],q.volume/25000.f,q.volume/25000.f,uint64_t(q.ticks)*800,false);}
        else if(q.op==Op::Effect){auto v=std::find_if(effectVoices_.begin(),effectVoices_.end(),[](const auto& v){return !v.clip;});
            // Bounded polyphony: reuse slot zero only at capacity.
            if(v==effectVoices_.end())v=effectVoices_.begin();*v={};v->clip=effects_[q.index].clip.get();v->tag=q.tag;
            const auto gain=float(q.volume)/127;v->left=gain*(q.pan>64?float(127-q.pan)/63:1);v->right=gain*(q.pan<64?float(q.pan)/64:1);++triggered_;}
        else if(q.op==Op::StopEffects)for(auto& v:effectVoices_)if(v.clip&&(v.tag&q.mask)==(q.tag&q.mask))fade(v,0,0,uint64_t(q.ticks)*800,true);
    }
    read_.store(r,std::memory_order_release);
    for(size_t i=0;i<out.size();i+=2){float left=0,right=0;
        for(size_t channel=0;channel<3;++channel){if(!musicVoices_[channel].clip&&pending_[channel].valid){activate(channel,pending_[channel]);pending_[channel]={};}
            const auto value=sample(musicVoices_[channel]);left+=value[0];right+=value[1];}
        for(auto& v:effectVoices_){const auto value=sample(v);left+=value[0];right+=value[1];}
        out[i]=int16_t(std::clamp(std::lround(left),-32768l,32767l));out[i+1]=int16_t(std::clamp(std::lround(right),-32768l,32767l));
    }
    // A fade can end on this callback's final sample. The next cue is then
    // resident but not activated until the next callback; it must still hold
    // the script's music-completion fence across that boundary.
    uint32_t active=0;
    for(size_t channel=0;channel<musicVoices_.size();++channel)
        active+=musicVoices_[channel].clip!=nullptr||(pending_[channel].valid&&pending_[channel].index!=UINT32_MAX);
    activeMusic_.store(active);
    frames_.fetch_add(out.size()/2,std::memory_order_relaxed);
}
}
