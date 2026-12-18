#include "release_check.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#ifdef GetObject
#undef GetObject
#endif
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <atomic>
#include <charconv>
#include <chrono>
#include <utility>

namespace radiata::frontend {
namespace {
constexpr std::string_view prefix="preview-";
constexpr size_t maxBody=256*1024;
using Clock=std::chrono::steady_clock;
using Request=std::unique_ptr<void,decltype(&WinHttpCloseHandle)>;

// Published convention: preview-YYYY.MM.DD, optionally .N for another
// checkpoint on the same day. Reject anything that could alter a URL.
std::optional<std::pair<int,int>> version(std::string_view tag){
    if(!tag.starts_with(prefix))return {};
    tag.remove_prefix(prefix.size());
    if(tag.size()<10||tag.size()>16||tag[4]!='.'||tag[7]!='.')return {};
    const auto number=[](std::string_view s){
        unsigned n=0;
        const auto result=std::from_chars(s.data(),s.data()+s.size(),n);
        return result.ec==std::errc{}&&result.ptr==s.data()+s.size()?int(n):-1;
    };
    const auto y=number(tag.substr(0,4)),m=number(tag.substr(5,2)),d=number(tag.substr(8,2));
    if(y<2000||m<1||d<1||!(std::chrono::year{y}/m/d).ok())return {};
    int revision=0;
    if(tag.size()!=10){
        if(tag[10]!='.'||tag.size()==11||tag[11]=='0')return {};
        revision=number(tag.substr(11));
        if(revision<=0)return {};
    }
    return std::pair{10000*y+100*m+d,revision};
}

std::string latest(){
    // Unauthenticated GET to one public endpoint. Never follow a redirect
    // or accept credentials, and leave normal HTTPS validation in force.
    Request session{WinHttpOpen(L"Radiata-Stories-Native-Update-Check",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0),WinHttpCloseHandle};
    if(!session||!WinHttpSetTimeouts(session.get(),2500,3000,3000,4000))return {};
    Request host{WinHttpConnect(session.get(),L"api.github.com",INTERNET_DEFAULT_HTTPS_PORT,0),WinHttpCloseHandle};
    if(!host)return {};
    Request request{WinHttpOpenRequest(host.get(),L"GET",L"/repos/Tairros-proj/Radiata-Stories-Native/releases/latest",
        nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE),WinHttpCloseHandle};
    DWORD disabled=WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_AUTHENTICATION|WINHTTP_DISABLE_COOKIES;
    if(!request||!WinHttpSetOption(request.get(),WINHTTP_OPTION_DISABLE_FEATURE,&disabled,sizeof(disabled)))return {};
    const auto deadline=Clock::now()+std::chrono::seconds(12);
    if(!WinHttpSendRequest(request.get(),L"Accept: application/vnd.github+json\r\n",DWORD(-1),
                           WINHTTP_NO_REQUEST_DATA,0,0,0)||!WinHttpReceiveResponse(request.get(),nullptr))return {};
    DWORD code=0,size=sizeof(code);
    if(!WinHttpQueryHeaders(request.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,&code,&size,WINHTTP_NO_HEADER_INDEX)||code!=200)return {};
    std::string body;
    char buffer[8192];
    while(Clock::now()<deadline){
        DWORD bytes=0;
        if(!WinHttpReadData(request.get(),buffer,sizeof(buffer),&bytes)||body.size()+bytes>maxBody)return {};
        if(!bytes)return body;
        body.append(buffer,bytes);
    }
    return {};
}
}

std::wstring ReleaseCheck::page(std::string_view tag){
    if(!version(tag))return {};
    return L"https://github.com/Tairros-proj/Radiata-Stories-Native/releases/tag/"+std::wstring(tag.begin(),tag.end());
}

std::optional<std::string> ReleaseCheck::evaluate(std::string_view installed,std::string_view json)noexcept{
    if(json.empty()||json.size()>maxBody||json.find('\0')!=std::string_view::npos)return {};
    try{
        using winrt::Windows::Data::Json::JsonObject;
        const auto release=JsonObject::Parse(winrt::to_hstring(json));
        if(release.GetNamedBoolean(L"draft")||release.GetNamedBoolean(L"prerelease")||
           release.GetNamedString(L"published_at").empty())return {};
        const auto tag=winrt::to_string(release.GetNamedString(L"tag_name"));
        const auto local=version(installed),remote=version(tag);
        if(!local||!remote||*remote<=*local)return {};
        // Don't offer a source-only release or an unfinished upload. Neither
        // html_url nor browser_download_url is used for navigation.
        const auto name="Radiata-Stories-Native-Windows-x64-"+tag.substr(prefix.size());
        const auto assets=release.GetNamedArray(L"assets");
        for(uint32_t i=0;i<assets.Size();++i){
            const auto item=assets.GetObjectAt(i);
            const auto file=winrt::to_string(item.GetNamedString(L"name"));
            if((file==name+"-Asset-Free.zip"||file==name+"-CHD.zip")&&
               item.GetNamedString(L"state")==L"uploaded"&&item.GetNamedNumber(L"size")>0)return tag;
        }
    }catch(...){/* Missing or malformed fields are not update notifications. */}
    return {};
}

struct ReleaseCheck::State {
    std::atomic<bool> ready{false};
    std::optional<std::string> result;
};
void ReleaseCheck::start()noexcept{start(current,nullptr);}
void ReleaseCheck::start(std::string_view installed,std::string(*fetch)())noexcept{
    if(state_)return;
    try{
        state_=std::make_shared<State>();
        // A worker owns its own result and never references any window,
        // menu, or other app state. Leaving the game doesn't wait for I/O.
        struct Job {
            std::shared_ptr<State> state;
            std::string installed;
            std::string(*fetch)();
        };
        auto task=std::make_unique<Job>(Job{state_,std::string(installed),fetch?fetch:latest});
        auto run=[](PTP_CALLBACK_INSTANCE,void* context)noexcept{
            std::unique_ptr<Job> job(static_cast<Job*>(context));
            try{
                auto body=job->fetch();
                if(!body.empty()){
                    winrt::init_apartment();
                    job->state->result=evaluate(job->installed,body);
                    winrt::uninit_apartment();
                }
            }catch(...){/* Offline, suspended, or unable to initialize JSON. */}
            job->state->ready.store(true,std::memory_order_release);
        };
        if(TrySubmitThreadpoolCallback(run,task.get(),nullptr))task.release();
    }catch(...){/* Optional feature: startup must not depend on a worker. */}
}
std::optional<std::string> ReleaseCheck::poll()noexcept{
    if(!state_||!state_->ready.load(std::memory_order_acquire))return {};
    return std::exchange(state_->result,std::nullopt);
}
}
