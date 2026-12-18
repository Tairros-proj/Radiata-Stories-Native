#include "session.h"
#include "script_menu.h"
#include <cmath>
#include <stdexcept>

namespace radiata::frontend {
Session::Session(const scene::Scene& scene,const scene::ScriptProgram& program,Playback& player,bool menu,uint32_t selection)
    :script(scene,program,*this),playback(player){if(menu)script.setFlags(930,2,1);script.setFlags(928,2,selection);}
void Session::advance(double tick,scene::ScriptInput input,const std::function<void(double)>& capture,ScriptMenu* menu){
    if(!std::isfinite(tick)||tick<0||tick>1e9)throw std::runtime_error("Invalid native session clock");
    const auto end=uint64_t(std::floor(tick));
    if(nextTick>end+1||end+1-nextTick>36000)throw std::runtime_error("Unbounded native script catch-up");
    // A host frame can fall between authored ticks. Keep its press until the
    // next update instead of dropping it (or replaying it on every catch-up tick).
    pendingPressed|=input.pressed;
    for(;nextTick<=end;){const bool wasMovie=movieRequested;
        const auto pressed=nextTick==end?pendingPressed:0;
        auto buttons=scene::ScriptInput{pressed,input.held|pressed};if(menu)buttons=menu->sample(script,double(nextTick),buttons);
        script.update(nextTick,buttons);if(menu)menu->observed(script);
        if(nextTick==end)pendingPressed=0;
        if(effects.needsCapture()){capture(double(nextTick));if(effects.needsCapture())throw std::runtime_error("Missing native GPU transition capture");}
        ++nextTick;
        if(script.stopped()||(!wasMovie&&movieRequested))break;
    }
}
void Session::request(const std::string& name,std::span<const int32_t> args,double tick){
    if(name=="screen_fade"){
        if(args.size()!=4||args[0]<0||args[1]<0||args[1]>1||args[2]<0||args[2]>1||args[3]<0||args[3]>0xffffff)throw std::runtime_error("Invalid native fade");
        const auto rgb=uint32_t(args[3]);effects.fade(tick,args[0],args[1]!=0,args[2]!=0,{float(rgb&255)/255,float((rgb>>8)&255)/255,float((rgb>>16)&255)/255});
    }else if(name=="screen_transition"){
        if(args.size()!=2)throw std::runtime_error("Invalid native transition");effects.transition(tick,args[0],args[1]);
    }else if(name=="music_prepare"){
        if(args.size()!=2)throw std::runtime_error("Invalid native music request");const auto packed=uint32_t(args[0]);playback.prepareMusic(packed&65535,(packed>>16)&32767);
    }else if(name=="music_start")playback.startMusic();
    else if(name=="music_stop"){
        if(args.size()!=1||args[0]<0)throw std::runtime_error("Invalid native music fade");playback.stopMusic(uint32_t(args[0]));
    }else if(name=="movie_start"){
        if(args.size()!=3||args[0]<0||args[1]!=0||args[2]!=9)throw std::runtime_error("Unsupported native movie flags");
        playback.startMovie(uint32_t(args[0]));movieRequested=true;
    }else if(name=="sound_effect")playback.soundEffect(args);
    else if(name!="camera_reset")throw std::runtime_error("Unsupported native frontend service: "+name);
}
bool Session::busy(const std::string& name,uint32_t selector,double tick){
    if(name=="screen_fade")return effects.busy(tick,(selector&1)!=0);
    if(name=="movie")return playback.movieBusy();
    if(name=="engine_idle"){
        // 0x40: resident preparation. 0x8000: audible fade must drain before movie.
        if(selector==64)return false;
        if(selector==32768)return playback.musicBusy();
        throw std::runtime_error("Unsupported native engine wait mask");
    }
    throw std::runtime_error("Unsupported native service wait: "+name);
}
}
