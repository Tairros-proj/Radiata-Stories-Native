#include "speech_markers.h"
#include <algorithm>
#include <fstream>
#include <stdexcept>
namespace radiata::frontend {
namespace {void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}}
SpeechMarkers::SpeechMarkers(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=8*1024*1024,"Speech markers exceed budget");
    std::ifstream in(path);std::string magic;size_t count=0,total=0;
    require(bool(in>>magic>>count)&&magic=="RADIATA_SPEECH_MARKERS_V1"&&count>0&&count<=4096,"Invalid speech marker catalog");
    for(size_t i=0;i<count;++i){VoiceKey key;size_t size=0;
        require(bool(in>>key.channel>>key.clip>>size)&&size>0&&size<=65535&&total+size<=262144,"Invalid speech marker count");total+=size;
        std::vector<Interval> values(size);for(auto& v:values)require(bool(in>>v.end>>v.value),"Truncated speech markers");define(key,std::move(values));}
    require(!(in>>magic),"Trailing speech markers");
}
void SpeechMarkers::define(VoiceKey key,std::vector<Interval> values){
    require(key.channel<=255&&key.clip<=65535&&!clips_.contains(key)&&clips_.size()<4096&&!values.empty()&&values.size()<=65535,"Invalid speech markers");
    uint32_t previous=0;for(auto v:values){require(v.end>=previous&&v.end<=65535&&v.value<=255,"Invalid speech marker interval");previous=v.end;}
    clips_.emplace(key,std::move(values));
}
uint32_t SpeechMarkers::sample(VoiceKey key,uint64_t frames)const{
    const auto found=clips_.find(key);require(found!=clips_.end(),"Unresolved speech markers");
    // Source anticipation is six scene ticks plus the sound service's three.
    // Round the 48k/60 clock to nearest-even without the caller's FP rounding
    // mode or loss of precision over a long-running native audio device.
    const uint64_t ticks=frames/800,remainder=frames%800;
    if(ticks>65535)return 0;
    const uint64_t at=ticks+9+(remainder>400||(remainder==400&&((ticks+9)&1)));
    const auto& values=found->second;
    const auto it=std::lower_bound(values.begin(),values.end(),at,[](auto v,uint64_t t){return v.end<t;});
    return it==values.end()?0:it->value;
}
}
