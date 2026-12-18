#pragma once
#include "script.h"
#include "screen_effects.h"
#include <functional>

namespace radiata::frontend {
class ScriptMenu;
struct Playback {
    virtual ~Playback()=default;
    virtual void prepareMusic(uint32_t id,uint32_t volume)=0;
    virtual void startMusic()=0;
    virtual void stopMusic(uint32_t ticks)=0;
    virtual bool musicBusy()const=0;
    virtual void startMovie(uint32_t id)=0;
    virtual bool movieBusy()const=0;
    virtual void soundEffect(std::span<const int32_t> args)=0;
};
class Session final : public scene::ScriptHost {
public:
    Session(const scene::Scene& scene,const scene::ScriptProgram& program,Playback& playback,bool menu=false,uint32_t selection=0);
    void advance(double tick,scene::ScriptInput input,const std::function<void(double)>& capture,ScriptMenu* menu=nullptr);
    void request(const std::string& service,std::span<const int32_t> args,double tick)override;
    bool busy(const std::string& service,uint32_t selector,double tick)override;
    scene::Frame frame(float tick)const{return script.animation().evaluate(tick);}
    scene::ScreenEffects effects;
    scene::SceneScript script;
    uint64_t nextTick=0;bool movieRequested=false;
private:
    Playback& playback;
    uint32_t pendingPressed=0;
};
}
