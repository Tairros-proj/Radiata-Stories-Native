#pragma once
#include <Windows.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace radiata::frontend {
// This is an availability signal, not a second resolver. The installer
// verifies and publishes normal Original files before announcing a bundle.
// No status reads on the frame loop and no disc access in the game process.
class ProgressiveInstall {
    using Clock=std::chrono::steady_clock;
    struct Handle {
        HANDLE value;
        ~Handle(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
    };
    std::filesystem::path session_;
    bool complete_=false;
    FILETIME lastWrite_{};
    Clock::time_point lastBeat_{};
    unsigned percent_=0;
    static constexpr std::array<std::string_view,9> groups_{
        "boot","opening_movie","idle_movie","opening","precombat","combat","saves","castle","field"
    };

    static bool allowed(std::string_view group){
        return std::find(groups_.begin(),groups_.end(),group)!=groups_.end();
    }
    void safeSession()const{
        for(const auto& dir:{session_.parent_path(),session_}){
            const auto attr=GetFileAttributesW(dir.c_str());
            if(attr==INVALID_FILE_ATTRIBUTES||!(attr&FILE_ATTRIBUTE_DIRECTORY)||(attr&FILE_ATTRIBUTE_REPARSE_POINT))
                throw std::runtime_error("Missing or unsafe setup session. Please relaunch Radiata Stories to resume.");
        }
    }
    static BY_HANDLE_FILE_INFORMATION regular(HANDLE handle){
        BY_HANDLE_FILE_INFORMATION info{};
        if(GetFileType(handle)!=FILE_TYPE_DISK||!GetFileInformationByHandle(handle,&info)||
           (info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))||info.nNumberOfLinks!=1)
            throw std::runtime_error("Invalid setup session file. Please relaunch Radiata Stories.");
        return info;
    }
    void request(std::string_view group)const{
        if(!allowed(group))throw std::invalid_argument("Unknown install request");
        safeSession();
        Handle file{CreateFileW((session_/L"request.txt").c_str(),FILE_APPEND_DATA|FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
        // A priority hint is optional. A busy installer may still hold it.
        if(file.value==INVALID_HANDLE_VALUE)return;
        regular(file.value);
        auto line=std::string(group)+"\n";
        DWORD count=0;
        if(!WriteFile(file.value,line.data(),DWORD(line.size()),&count,nullptr)||count!=line.size())
            throw std::runtime_error("Cannot communicate with the installer. Check free disk space and relaunch.");
    }
    bool poll(std::string_view group,bool needed){
        if(!active())return true;
        safeSession();
        Handle file{CreateFileW((session_/L"status.txt").c_str(),GENERIC_READ,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
        if(file.value==INVALID_HANDLE_VALUE)return false; // transient sharing / atomic replacement
        const auto info=regular(file.value);
        char data[512];DWORD count=0;
        if(!ReadFile(file.value,data,sizeof(data),&count,nullptr)||!count)return false;
        if(count==sizeof(data))throw std::runtime_error("Invalid setup status size.");
        std::istringstream input{std::string(data,count)};
        std::string state,name;
        int done=0,total=0;
        if(!(input>>state>>done>>total)||done<0||done>total||total<=0||
           (state!="running"&&state!="complete"&&state!="failed")||(state=="complete"&&done!=total))
            throw std::runtime_error("Invalid setup status. Please relaunch Radiata Stories to resume.");
        if(state=="failed"){
            if(!needed)return false;
            throw std::runtime_error("Installation stopped. Check Extraction Logs, then relaunch Radiata Stories to resume.");
        }
        if(CompareFileTime(&lastWrite_,&info.ftLastWriteTime)!=0){
            lastWrite_=info.ftLastWriteTime;
            lastBeat_=Clock::now();
        }
        percent_=unsigned(100LL*done/total);
        complete_=state=="complete";
        while(input>>name)if(name==group)return true;
        return complete_;
    }

public:
    ProgressiveInstall(const std::filesystem::path& root,const std::wstring& token){
        if(token.empty())return;
        if(token.size()!=32||token.find_first_not_of(L"0123456789abcdef")!=std::wstring::npos)
            throw std::invalid_argument("Invalid setup session identifier.");
        session_=root/L".radiata-play"/token;
    }
    bool active()const{return !session_.empty()&&!complete_;}
    static std::string_view sceneGroup(std::string_view component){
        if(component=="opening"||component=="precombat")return component;
        if(component=="postcombat"||component=="trainee")return "castle";
        return "field";
    }
    // A speculative load must neither steal priority from a chosen route
    // nor launch a scene constructor on a partially installed asset tree.
    bool available(std::string_view group){return poll(group,false);}

    template<class Pump>
    bool wait(std::string_view group,Pump pump){
        if(poll(group,true))return false;
        request(group);
        lastBeat_=Clock::now();
        do{
            if(Clock::now()-lastBeat_>std::chrono::minutes(2))
                throw std::runtime_error("The installer stopped responding. Check Extraction Logs and relaunch to resume.");
            pump(percent_);
            MsgWaitForMultipleObjectsEx(0,nullptr,80,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        }while(!poll(group,true));
        return true;
    }
};
}
