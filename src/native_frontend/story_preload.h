#pragma once
#include "story_scene.h"
#include "story_continuation.h"
#include "story_routes.h"
#include "native_menu.h"
#include "asset_profiles.h"
#include <chrono>
#include <future>

namespace radiata::frontend {
// One unused, unstarted scene per session. This owns a different D3D device
// and an independent profile resolver. Nothing is published to the mailbox
// and no script, save or campaign is touched until the foreground handoff.
class StoryPreload {
    using Fresh=std::unique_ptr<StoryScene>;
    AssetProfiles assets_;
    std::filesystem::path shader_;
    std::shared_ptr<gpu::PresentationMailbox> mailbox_;
    std::future<Fresh> pending_;
    std::string name_;
    GameSettings settings_;
    bool software_;
    bool matches(std::string_view name,const GameSettings& s)const{
        return pending_.valid()&&name==name_&&settings_.values==s.values&&settings_.enabledMods==s.enabledMods;
    }
public:
    StoryPreload(const AssetProfiles& assets,std::filesystem::path shader,
                 std::shared_ptr<gpu::PresentationMailbox> mailbox,bool software=false)
        :assets_(assets),shader_(std::move(shader)),mailbox_(std::move(mailbox)),software_(software){}
    bool ready()const{
        return pending_.valid()&&pending_.wait_for(std::chrono::seconds(0))==std::future_status::ready;
    }
    bool isReadyFor(std::string_view name,const GameSettings& s)const{
        return matches(name,s)&&ready();
    }
    void discardIfReady(){if(ready())pending_={};}
    static std::string fieldComponent(const std::string& component){
        return component=="arrival"||component=="gate"||component=="summons"||component=="helencia"||component=="elfborder"?"escort":component;
    }
    static std::string destination(const StoryScene& scene,const StoryRoutes& routes){
        try{
            const auto tail=storyContinuation(scene.program_);
            for(const auto& op:tail.code){
                if(op.name=="enter_field")return fieldComponent(scene.component());
                if(op.name=="next_event"&&(op.integers.size()==1||op.integers.size()==2))
                    return routes.component(op.integers.size()==2?op.integers.front():500,op.integers.back()).value_or("");
            }
        }catch(const std::runtime_error&){/* Conditional ending: wait for the live event. */}
        return {};
    }
    void prepare(std::string_view name,const GameSettings& s){
        if(name.empty()||matches(name,s))return;
        // Don't join a moving cursor's previous request on the UI thread.
        if(pending_.valid()&&!ready())return;
        discardIfReady();
        name_=name;settings_=s;
        try{
            pending_=std::async(std::launch::async,[assets=assets_,shader=shader_,mailbox=mailbox_,
                              name=name_,settings=settings_,software=software_](){
                if(software)scene::GpuScene::useSoftwareForProbes();
                return std::make_unique<StoryScene>(assets,shader,mailbox,settings,name);
            });
        }catch(const std::system_error&){/* No worker available; use the ordinary foreground path. */}
    }
    template<class Pump>
    Fresh take(std::string_view name,const GameSettings& s,scene::CombatSetupState& campaign,Pump pump){
        // An immediately confirmed change of slot must not bypass message
        // processing or construct two large D3D scenes at the same time.
        if(pending_.valid()&&!matches(name,s)){
            while(pending_.wait_for(std::chrono::milliseconds(12))!=std::future_status::ready)pump();
            discardIfReady();
        }
        prepare(name,s);
        // A different selection must never restore the previous slot's scene.
        if(!matches(name,s))
            return std::make_unique<StoryScene>(assets_,shader_,mailbox_,s,name,&campaign);
        while(pending_.wait_for(std::chrono::milliseconds(12))!=std::future_status::ready)pump();
        auto next=pending_.get();
        next->services_.campaign=&campaign;
        return next;
    }
};
}
