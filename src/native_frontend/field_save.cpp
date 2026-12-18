#include "field_save.h"
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <windows.h>

namespace radiata::frontend {
namespace {
constexpr size_t maxSize=1024*1024;
uint32_t checksum(const std::string& s){
    uint32_t crc=~0u;
    for(unsigned char b:s){
        crc^=b;
        for(int i=0;i<8;++i)crc=(crc>>1)^((crc&1)?0xedb88320u:0);
    }
    return ~crc;
}
template<typename S,typename T> void fields(S& io,T& v){
    if constexpr(std::is_base_of_v<std::ostream,S>)io<<v<<' ';
    else if(!(io>>v))throw std::runtime_error("Missing save field");
}
template<typename S,typename A,typename B> void fields(S& io,std::pair<A,B>& v){
    fields(io,v.first);fields(io,v.second);
}
template<typename S> void fields(S& io,scene::CombatActorStats& v){
    fields(io,v.hp);fields(io,v.maxHp);fields(io,v.volty);
    if(v.hp<0||v.hp>v.maxHp||v.maxHp<0)throw std::runtime_error("Invalid saved HP");
}
template<typename S,typename T> void table(S& io,T& values){
    size_t count=values.size();fields(io,count);
    if(count>16384)throw std::runtime_error("Oversized save table");
    if constexpr(std::is_base_of_v<std::ostream,S>){
        for(auto v:values){
            if constexpr(std::is_same_v<T,std::set<uint32_t>>)fields(io,v);
            else {auto key=v.first;fields(io,key);fields(io,v.second);}
        }
        io<<'\n';
    }else{
        for(size_t i=0;i<count;++i){
            if constexpr(std::is_same_v<T,std::set<uint32_t>>){
                uint32_t key{};fields(io,key);
                if(!values.insert(key).second)throw std::runtime_error("Duplicate reward");
            }else{
                typename T::key_type key{};typename T::mapped_type v{};
                fields(io,key);fields(io,v);
                if(!values.emplace(key,v).second)throw std::runtime_error("Duplicate save key");
            }
        }
    }
}
template<typename S> void record(S& io,FieldSave& s){
    fields(io,s.map);fields(io,s.point);
    for(float& v:s.pose.position)fields(io,v);
    fields(io,s.pose.yaw);
    for(float v:{s.pose.position[0],s.pose.position[1],s.pose.position[2],s.pose.yaw})
        if(!std::isfinite(v)||std::abs(v)>1e6)throw std::runtime_error("Invalid save position");
    if(!s.map||s.map>65535||s.point>65535)throw std::runtime_error("Invalid save map");
    auto& p=s.progress;
    fields(io,p.playTicks);
    constexpr int mod[]={365,24,60,60,60};
    for(unsigned i=0;i<p.clock.size();++i){
        fields(io,p.clock[i]);
        if(p.clock[i]<0||p.clock[i]>=mod[i])throw std::runtime_error("Invalid clock");
    }
    table(io,s.campaign.actors);table(io,s.campaign.eventVariables);
    table(io,s.itemChanges);table(io,s.equippedItems);table(io,s.schedules);
    table(io,p.counters);table(io,p.inventory);table(io,p.claimed);
    // Pre-escort saves end after claimed rewards.
    if constexpr(std::is_base_of_v<std::istream,S>){
        if((io>>std::ws).eof())return;
    }
    size_t count=s.companions.size();fields(io,count);
    if(count>3)throw std::runtime_error("Invalid saved party size");
    s.companions.resize(count);
    std::set<uint32_t> seen;
    for(auto& id:s.companions){
        fields(io,id);
        if(id<=1||id>65535||!seen.insert(id).second)throw std::runtime_error("Invalid saved companion");
    }
}
struct File {
    HANDLE handle=INVALID_HANDLE_VALUE;
    void close(){if(handle!=INVALID_HANDLE_VALUE)CloseHandle(handle);handle=INVALID_HANDLE_VALUE;}
    ~File(){close();}
};
}
std::filesystem::path FieldStorage::path(unsigned index)const{
    if(index>=count)throw std::out_of_range("Invalid save slot");
    return directory_ / ("slot-"+std::to_string(index+1)+".rsave");
}
SaveSlot FieldStorage::read(unsigned index)const{
    SaveSlot result;
    try{
        const auto file=path(index);
        if(!std::filesystem::exists(file))return {};
        const auto size=std::filesystem::file_size(file);
        if(size<=20||size>maxSize)throw std::runtime_error("Invalid save size");
        std::ifstream in(file,std::ios::binary);
        std::string text(size,'\0');
        if(!in.read(text.data(),size)||in.peek()!=EOF)throw std::runtime_error("Incomplete save");
        std::istringstream stream(text);
        stream.imbue(std::locale::classic());
        std::string magic;
        if(!(stream>>magic>>result.checksum)||magic!="RADIATA_NATIVE_SAVE_1"||stream.get()!='\n'||
            checksum(text.substr(size_t(stream.tellg())))!=result.checksum)throw std::runtime_error("Invalid save checksum");
        record(stream,result.data);
        if(stream>>magic)throw std::runtime_error("Trailing save data");
        result.status=SaveSlot::Valid;
    }catch(const std::exception&){result.status=SaveSlot::Unreadable;}
    return result;
}
bool FieldStorage::write(unsigned index,const FieldSave& data,const SaveSlot& expected)const{
    try{
        if(index>=count||expected.status==SaveSlot::Unreadable)return false;
        std::ostringstream stream;
        stream.imbue(std::locale::classic());stream<<std::setprecision(9);
        auto copy=data;record(stream,copy);
        auto text=stream.str();
        text="RADIATA_NATIVE_SAVE_1 "+std::to_string(checksum(text))+"\n"+text;
        if(text.size()>maxSize)return false;
        std::filesystem::create_directories(directory_);
        const auto file=path(index);
        const auto pending=file.wstring()+L".pending";
        // CREATE_NEW serializes writers to this slot across running games.
        // No in-place truncation, even when disk space is exhausted.
        File writer{CreateFileW(pending.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr)};
        if(writer.handle==INVALID_HANDLE_VALUE)return false;
        struct Cleanup{const wchar_t* file;~Cleanup(){DeleteFileW(file);}} cleanup{pending.c_str()};
        DWORD n=0;
        const bool flushed=WriteFile(writer.handle,text.data(),DWORD(text.size()),&n,nullptr)&&n==text.size()&&FlushFileBuffers(writer.handle);
        writer.close();
        if(!flushed)return false;
        const auto current=read(index);
        if(current.status!=expected.status||current.checksum!=expected.checksum)return false;
        if(current.status==SaveSlot::Valid){
            const auto backup=file.wstring()+L".bak";
            return ReplaceFileW(file.c_str(),pending.c_str(),backup.c_str(),0,nullptr,nullptr)!=FALSE;
        }
        return MoveFileExW(pending.c_str(),file.c_str(),MOVEFILE_WRITE_THROUGH)!=FALSE;
    }catch(const std::exception&){return false;}
}
}
