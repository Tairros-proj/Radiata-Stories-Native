#include "gamepad_sdl.h"
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <algorithm>
#include <array>
#include <thread>
#include <stdexcept>

namespace radiata::frontend {
namespace {
GamepadType type(SDL_GamepadType value){switch(value){
case SDL_GAMEPAD_TYPE_PS4:return GamepadType::PlayStation4;
case SDL_GAMEPAD_TYPE_PS5:return GamepadType::PlayStation5;
case SDL_GAMEPAD_TYPE_XBOX360:case SDL_GAMEPAD_TYPE_XBOXONE:return GamepadType::Xbox;
case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:return GamepadType::Switch;
default:return GamepadType::Other;}}
std::string name(const char* value){return value?value:"Unnamed gamepad";}
}
struct GamepadService::Impl {
    GamepadFilter filter;std::thread::id thread=std::this_thread::get_id();bool initialized=false;
    SDL_Gamepad* pad=nullptr;uint32_t selected=0;std::vector<GamepadDevice> devices;std::string error;
    explicit Impl(GamepadConfig c):filter(c){
        SDL_SetMainReady();
        // Read standard controls without enabling Bluetooth enhanced reports,
        // which can otherwise persist until the controller is power-cycled.
        SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ENHANCED_REPORTS,"0",SDL_HINT_OVERRIDE);
        SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI_PS5_PLAYER_LED,"0",SDL_HINT_OVERRIDE);
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS4,"1");SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5,"1");
        // This app owns a Win32 window, not an SDL video window. Native focus
        // is gated in GamepadFilter; no input is forwarded in the background.
        SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1",SDL_HINT_OVERRIDE);
        initialized=SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        if(!initialized){error=SDL_GetError();return;}
        SDL_SetGamepadEventsEnabled(false);SDL_SetJoystickEventsEnabled(false);
    }
    ~Impl(){if(pad)SDL_CloseGamepad(pad);if(initialized)SDL_QuitSubSystem(SDL_INIT_GAMEPAD);}
    void sameThread()const{if(std::this_thread::get_id()!=thread)throw std::runtime_error("Gamepad service requires its creating main thread");}
    bool open(uint32_t id){
        if(pad&&selected==id)return true;
        SDL_Gamepad* next=SDL_OpenGamepad(id);if(!next){error=SDL_GetError();return false;}
        if(pad)SDL_CloseGamepad(pad);pad=next;selected=id;filter.disarm();error.clear();return true;
    }
    GamepadRaw update(){
        sameThread();if(!initialized)return {};
        SDL_UpdateGamepads();
        // Device add/remove events may still be generated with state events
        // disabled. We poll IDs instead, and discard only SDL controller events.
        SDL_FlushEvents(SDL_EVENT_JOYSTICK_AXIS_MOTION,SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED);
        int count=0;std::unique_ptr<SDL_JoystickID,decltype(&SDL_free)> ids(SDL_GetGamepads(&count),SDL_free);
        if(!ids){error=SDL_GetError();filter.disarm();return {};}
        devices.clear();
        for(int i=0;i<count;++i){const auto id=ids.get()[i];devices.push_back({id,name(SDL_GetGamepadNameForID(id)),type(SDL_GetGamepadTypeForID(id))});}
        std::sort(devices.begin(),devices.end(),[](const auto& a,const auto& b){return a.id<b.id;});
        if(pad&&!SDL_GamepadConnected(pad)){SDL_CloseGamepad(pad);pad=nullptr;selected=0;filter.disarm();}
        if(!pad)for(const auto& device:devices)if(open(device.id))break;
        if(!pad)return {};
        GamepadRaw raw;raw.id=selected;raw.connected=true;raw.name=name(SDL_GetGamepadName(pad));raw.type=type(SDL_GetGamepadType(pad));
        constexpr std::array mapping{
            std::pair{SDL_GAMEPAD_BUTTON_SOUTH,PadButton::Cross},std::pair{SDL_GAMEPAD_BUTTON_EAST,PadButton::Circle},
            std::pair{SDL_GAMEPAD_BUTTON_WEST,PadButton::Square},std::pair{SDL_GAMEPAD_BUTTON_NORTH,PadButton::Triangle},
            std::pair{SDL_GAMEPAD_BUTTON_BACK,PadButton::Select},std::pair{SDL_GAMEPAD_BUTTON_START,PadButton::Start},
            std::pair{SDL_GAMEPAD_BUTTON_LEFT_STICK,PadButton::L3},std::pair{SDL_GAMEPAD_BUTTON_RIGHT_STICK,PadButton::R3},
            std::pair{SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,PadButton::L1},std::pair{SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,PadButton::R1},
            std::pair{SDL_GAMEPAD_BUTTON_DPAD_UP,PadButton::Up},std::pair{SDL_GAMEPAD_BUTTON_DPAD_RIGHT,PadButton::Right},
            std::pair{SDL_GAMEPAD_BUTTON_DPAD_DOWN,PadButton::Down},std::pair{SDL_GAMEPAD_BUTTON_DPAD_LEFT,PadButton::Left}};
        for(auto [button,bit]:mapping)if(SDL_GetGamepadButton(pad,button))raw.buttons|=bit;
        raw.leftX=SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFTX);raw.leftY=SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFTY);
        raw.rightX=SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_RIGHTX);raw.rightY=SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_RIGHTY);
        raw.leftTrigger=SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFT_TRIGGER);raw.rightTrigger=SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
        raw.guide=SDL_GetGamepadButton(pad,SDL_GAMEPAD_BUTTON_GUIDE);raw.touchpad=SDL_GetGamepadButton(pad,SDL_GAMEPAD_BUTTON_TOUCHPAD);
        if(!SDL_GamepadConnected(pad)){SDL_CloseGamepad(pad);pad=nullptr;selected=0;filter.disarm();return {};}
        return raw;
    }
};
GamepadService::GamepadService(GamepadConfig c):impl_(std::make_unique<Impl>(c)){}
GamepadService::~GamepadService()=default;
GamepadFrame GamepadService::sample(bool focused){return impl_->filter.sample(impl_->update(),focused);}
bool GamepadService::available()const{return impl_->initialized;}
const std::string& GamepadService::error()const{return impl_->error;}
const std::vector<GamepadDevice>& GamepadService::devices()const{return impl_->devices;}
bool GamepadService::select(uint32_t id){impl_->sameThread();
    if(!impl_->initialized||std::none_of(impl_->devices.begin(),impl_->devices.end(),[&](const auto& d){return d.id==id;}))return false;
    return impl_->open(id);
}
}
