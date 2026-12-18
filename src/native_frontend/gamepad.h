#pragma once
#include <cstdint>
#include <string>

namespace radiata::frontend {
namespace PadButton {
constexpr uint32_t Select=1,L3=2,R3=4,Start=8,Up=16,Right=32,Down=64,Left=128;
constexpr uint32_t L2=0x100,R2=0x200,L1=0x400,R1=0x800;
constexpr uint32_t Triangle=0x1000,Circle=0x2000,Cross=0x4000,Square=0x8000;
constexpr uint32_t Directions=Up|Right|Down|Left,All=0xffff;
}
enum class GamepadType {Other,PlayStation4,PlayStation5,Xbox,Switch};
const char* gamepadTypeName(GamepadType);
struct GamepadStick {float x=0,y=0;}; // right/down positive, normalized radial length<=1
struct GamepadRaw {
    uint32_t id=0;bool connected=false;
    std::string name;GamepadType type=GamepadType::Other;
    uint32_t buttons=0; // PS2 positions; trigger bits are synthesized from axes
    int16_t leftX=0,leftY=0,rightX=0,rightY=0,leftTrigger=0,rightTrigger=0;
    bool guide=false,touchpad=false; // retained, never mapped to desktop/menu actions
};
struct GamepadConfig {
    float leftDeadzone=.18f,rightDeadzone=.18f;
    float menuPress=.55f,menuRelease=.35f;
    float triggerPress=.55f,triggerRelease=.45f,neutralTrigger=.1f;
};
struct GamepadFrame {
    uint32_t id=0;std::string name;GamepadType type=GamepadType::Other;
    bool connected=false,ready=false;
    // Physical PS2-position buttons (including thresholded triggers). Future
    // combat consumes these and the axes, not synthetic menu directions.
    uint32_t buttons=0,pressed=0,released=0;
    // Legacy/menu view adds left-stick directions to the same PS2 mask. Its
    // edges are computed AFTER merging, so D-pad + stick do not double-fire.
    uint32_t menuButtons=0,menuPressed=0,menuReleased=0;
    GamepadStick left,right;float leftTrigger=0,rightTrigger=0;
    bool guide=false,touchpad=false;
    // Calibrated separately from the menu/combat deadzone. Only present
    // after the normal neutral/focus gate has armed the physical pad.
    GamepadStick fieldLeft{};
    bool hasFieldStick=false;
};
// Pure input state owner. It never pumps Windows messages or injects keys.
// A connection, device change or focus regain requires neutral controls first.
// Held buttons cannot confirm/skip merely because a device/window appears.
class GamepadFilter {
public:
    explicit GamepadFilter(GamepadConfig={});
    GamepadFrame sample(const GamepadRaw&,bool focused);
    void disarm(); // next sample emits releases, then requires neutral again
private:
    GamepadConfig config_;uint32_t id_=0,buttons_=0,menu_=0,analogDirections_=0,triggers_=0;
    bool focused_=false,armed_=false;
};
}
