#include "dialogue.h"
#include <fstream>
#include <cmath>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool ok,const char *message){if(!ok)throw std::runtime_error(message);}
bool utf8(const std::string &s){
    for(size_t i=0;i<s.size();){
        const auto lead=uint8_t(s[i++]);if(lead<0x80)continue;
        const unsigned extra=lead>=0xc2&&lead<=0xdf?1:lead>=0xe0&&lead<=0xef?2:lead>=0xf0&&lead<=0xf4?3:0;
        if(!extra||extra>s.size()-i)return false;
        uint32_t point=lead&((1u<<(6-extra))-1);
        for(unsigned j=0;j<extra;++j){const auto byte=uint8_t(s[i++]);if((byte&0xc0)!=0x80)return false;point=(point<<6)|(byte&63);}
        if(point<(extra==1?0x80u:extra==2?0x800u:0x10000u)||point>0x10ffff||(point>=0xd800&&point<=0xdfff))return false;
    }
    return true;
}
}
DialogueCatalog::DialogueCatalog(const std::filesystem::path &path){
    require(std::filesystem::file_size(path)<=16*1024*1024,"Native dialogue file too large");
    std::ifstream in(path,std::ios::binary);
    auto word=[&]{uint32_t n;require(bool(in.read(reinterpret_cast<char*>(&n),4)),"Truncated native dialogue");return n;};
    auto string=[&](size_t size){require(size<=65536,"Native dialogue text too large");std::string s(size,'\0');
        require(bool(in.read(s.data(),size))&&s.find('\0')==s.npos&&utf8(s),"Invalid native dialogue text");return s;};
    require(string(8)=="RNDIALG1","Invalid native dialogue signature");
    const auto count=word();require(count>0&&count<=65536,"Invalid native dialogue count");
    for(uint32_t i=0;i<count;++i){DialoguePage p;p.id=word();p.speaker={word(),word()};
        require(p.id<=65535&&p.speaker.character<=65535&&p.speaker.variant<=255,"Invalid dialogue speaker/page");
        const auto bytes=word(),cues=word();require(cues<=32,"Too many dialogue cues");p.text=string(bytes);
        bool voice=false;
        for(uint32_t j=0;j<cues;++j){const auto kind=word();require(kind<=1,"Unknown native dialogue cue");
            DialogueCue c{DialogueCue::Kind(kind),{word(),word(),word()}};
            if(kind==0){require(!voice&&c.arguments[0]<=255&&c.arguments[1]<=65535&&c.arguments[2]==0,"Invalid/overlapping voice cue");voice=true;}
            else require(c.arguments[0]<=65535&&c.arguments[1]<=255&&c.arguments[2]<=65535,"Invalid expression cue");
            p.cues.push_back(c);}
        require(pages.emplace(p.id,std::move(p)).second,"Duplicate native dialogue ID");
    }
    require(in.peek()==std::char_traits<char>::eof(),"Trailing native dialogue data");
}
void DialogueService::begin(uint32_t id,double tick){
    require(!current_&&std::isfinite(tick)&&tick>=0,"Invalid/overlapping dialogue request");
    const auto it=catalog_.pages.find(id);require(it!=catalog_.pages.end(),"Missing native dialogue page");
    host_.validate(it->second); // Resolve every actor/asset before issuing a cue.
    try{for(const auto &cue:it->second.cues)host_.cue(cue,tick);current_=&it->second;}
    catch(...){host_.cancelVoice();throw;}
}
bool DialogueService::complete(){if(!current_)return true;if(host_.voiceBusy())return false;current_=nullptr;return true;}
void DialogueService::cancel(){if(current_){host_.cancelVoice();current_=nullptr;}}
void StoryServices::request(const std::string &name,std::span<const int32_t> args,double tick){
    if(name=="dialogue_start"){require(args.size()==1&&args[0]>=0,"Invalid dialogue request operands");dialogue_.begin(uint32_t(args[0]),tick);}
    else if(name=="dialogue_cancel"){require(args.empty(),"Invalid dialogue cancel operands");dialogue_.cancel();}
    else other_.request(name,args,tick);
}
bool StoryServices::busy(const std::string &name,uint32_t selector,double tick){
    if(name=="dialogue"){require(selector==0,"Unsupported dialogue wait selector");return dialogue_.busy();}
    return other_.busy(name,selector,tick);
}
}
