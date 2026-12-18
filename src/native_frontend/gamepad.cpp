#include "gamepad.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace radiata::frontend {
namespace {
void require(bool value,const char* why){if(!value)throw std::runtime_error(why);}
float axis(int16_t v){return float(v)/(v<0?32768.f:32767.f);}
GamepadStick stick(int16_t x,int16_t y,float deadzone){
    const float a=axis(x),b=axis(y),magnitude=std::sqrt(a*a+b*b);
    if(magnitude<=deadzone)return {};
    const float scale=(std::min(magnitude,1.f)-deadzone)/((1.f-deadzone)*magnitude);
    return {a*scale,b*scale};
}
GamepadStick fieldStick(int16_t x,int16_t y){
    // 12d398 / 12cb10 / 2b4a20: 32 units of slack; 2be190 caps
    // field travel at 90. Adapt the source cardinal calibration to the
    // circular SDL rim. Removing slack on *both* axes independently was
    // snapping shallow turns to straight lines and slowing diagonal runs.
    const float a=x/256.f,b=y/256.f,length=std::hypot(a,b);
    if(length<=32.f)return {};
    const float scale=std::min(90.f,length-32.f)/(90.f*length);
    return {a*scale,b*scale};
}
uint32_t hysteresis(uint32_t previous,uint32_t bit,float value,float press,float release){
    return value>=(previous&bit?release:press)?bit:0;
}
}
const char* gamepadTypeName(GamepadType type){switch(type){
case GamepadType::PlayStation4:return "PlayStation 4";
case GamepadType::PlayStation5:return "PlayStation 5";
case GamepadType::Xbox:return "Xbox";
case GamepadType::Switch:return "Nintendo Switch";
default:return "Gamepad";}}
GamepadFilter::GamepadFilter(GamepadConfig config):config_(config){
    for(float v:{config.leftDeadzone,config.rightDeadzone,config.menuPress,config.menuRelease,
                 config.triggerPress,config.triggerRelease,config.neutralTrigger})
        require(std::isfinite(v)&&v>=0&&v<1,"Invalid gamepad filter threshold");
    require(config.menuRelease>0&&config.menuPress>config.menuRelease&&
        config.triggerRelease>config.neutralTrigger&&config.triggerPress>config.triggerRelease,
        "Invalid gamepad hysteresis ordering");
}
void GamepadFilter::disarm(){armed_=false;focused_=false;analogDirections_=triggers_=0;}
GamepadFrame GamepadFilter::sample(const GamepadRaw& raw,bool focused){
    require(raw.connected==(raw.id!=0)&&!(raw.buttons&~PadButton::All)&&
        !(raw.buttons&(PadButton::L2|PadButton::R2))&&raw.leftTrigger>=0&&raw.rightTrigger>=0,
        "Invalid normalized gamepad snapshot");
    GamepadFrame out;out.id=raw.id;out.connected=raw.connected;out.name=raw.name;out.type=raw.type;
    const auto left=stick(raw.leftX,raw.leftY,config_.leftDeadzone),right=stick(raw.rightX,raw.rightY,config_.rightDeadzone);
    const float lt=float(raw.leftTrigger)/32767.f,rt=float(raw.rightTrigger)/32767.f;
    if(raw.id!=id_||!focused||!focused_||!raw.connected){armed_=false;analogDirections_=triggers_=0;}
    const bool neutral=raw.buttons==0&&!raw.guide&&!raw.touchpad&&left.x==0&&left.y==0&&right.x==0&&right.y==0&&
        lt<=config_.neutralTrigger&&rt<=config_.neutralTrigger;
    if(focused&&raw.connected&&neutral)armed_=true;
    out.ready=focused&&raw.connected&&armed_;
    if(out.ready){out.left=left;out.right=right;out.leftTrigger=lt;out.rightTrigger=rt;out.guide=raw.guide;out.touchpad=raw.touchpad;
        out.fieldLeft=fieldStick(raw.leftX,raw.leftY);out.hasFieldStick=true;
        triggers_=hysteresis(triggers_,PadButton::L2,lt,config_.triggerPress,config_.triggerRelease)|
            hysteresis(triggers_,PadButton::R2,rt,config_.triggerPress,config_.triggerRelease);
        analogDirections_=hysteresis(analogDirections_,PadButton::Up,-left.y,config_.menuPress,config_.menuRelease)|
            hysteresis(analogDirections_,PadButton::Down,left.y,config_.menuPress,config_.menuRelease)|
            hysteresis(analogDirections_,PadButton::Left,-left.x,config_.menuPress,config_.menuRelease)|
            hysteresis(analogDirections_,PadButton::Right,left.x,config_.menuPress,config_.menuRelease);
        out.buttons=raw.buttons|triggers_;out.menuButtons=out.buttons|analogDirections_;
    }
    out.pressed=out.buttons&~buttons_;out.released=buttons_&~out.buttons;
    out.menuPressed=out.menuButtons&~menu_;out.menuReleased=menu_&~out.menuButtons;
    buttons_=out.buttons;menu_=out.menuButtons;id_=raw.id;focused_=focused;return out;
}
}
