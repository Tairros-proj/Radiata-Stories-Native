#pragma once
#include "gamepad.h"
#include <cmath>
#include <stdexcept>

namespace radiata::frontend {
// Render/device polling and fixed battle updates have different cadences.
// Preserve fresh edges until exactly one simulation update consumes them.
// Commands stay physical/logical here: the source action selector, not this
// transport, decides attack IDs, eligibility, movement rates and combos.
struct BattleInputFrame {
    uint32_t held=0,pressed=0,released=0;
    GamepadStick movement{},camera{};
    float leftTrigger=0,rightTrigger=0;
};
// Keep the retail double-tap separate from held guard and from attack
// buffering. Count active simulation frames, never render or polling frames.
struct BackstepInput {
    static constexpr unsigned window=18;
    unsigned left=0;
    bool advance(const BattleInputFrame& input){
        if(input.pressed&PadButton::Cross){
            if(left){left=0;return true;}
            left=window;
        }
        if(left)--left;
        return false;
    }
};
// As in the action controller, one press admits one approach or requests
// one continuation of an existing strike. Holding is never a new command.
enum class NormalAttackRequest { None, Approach, Continue };
inline NormalAttackRequest normalAttackRequest(const BattleInputFrame& input,bool striking){
    if(!(input.pressed&PadButton::Circle))return NormalAttackRequest::None;
    return striking?NormalAttackRequest::Continue:NormalAttackRequest::Approach;
}
// The full encounter stores admitted attacks in its motion channels. For
// the party/lesson controllers, keep the same ownership until the swing
// starts, even if the target is more than a few frames of travel away.
class AttackCommand {
    unsigned kind_=0;
public:
    void submit(const BattleInputFrame& input,bool striking,bool canContinue,int meter){
        if(kind_||(striking&&!canContinue))return;
        if((input.pressed&PadButton::Square)&&meter>=10)kind_=2;
        else if(normalAttackRequest(input,striking)!=NormalAttackRequest::None)kind_=1;
    }
    bool pending()const{return kind_!=0;}
    unsigned kind()const{return kind_;}
    void clear(){kind_=0;}
};
class BattleInput {
public:
    void sample(const GamepadFrame& pad,uint32_t keyboardHeld,uint32_t keyboardPressed,bool enabled){
        if((keyboardHeld|keyboardPressed)&~PadButton::All)throw std::runtime_error("Invalid battle keyboard mapping");
        if(!enabled){reset();return;}
        const bool controller=pad.connected&&pad.ready;
        const auto held=keyboardHeld|(controller?pad.buttons:0);
        if(!armed_){if(held==0&&(!controller||(pad.left.x==0&&pad.left.y==0&&pad.right.x==0&&pad.right.y==0&&pad.leftTrigger<=.1f&&pad.rightTrigger<=.1f)))armed_=true;return;}
        const auto pressed=keyboardPressed|(controller?pad.pressed:0);
        pending_.pressed|=pressed;
        pending_.released|=previous_&~held;
        pending_.held=held;previous_=held;
        pending_.movement=controller?pad.left:GamepadStick{};
        pending_.camera=controller?pad.right:GamepadStick{};
        pending_.leftTrigger=controller?pad.leftTrigger:0;
        pending_.rightTrigger=controller?pad.rightTrigger:0;
        // Digital movement is an explicit fallback, not the menu's synthetic
        // stick directions (which would discard analog magnitude).
        const auto directions=held&PadButton::Directions;
        if(directions){float x=float(bool(directions&PadButton::Right))-float(bool(directions&PadButton::Left));
            float y=float(bool(directions&PadButton::Down))-float(bool(directions&PadButton::Up));
            const float length=std::sqrt(x*x+y*y);if(length>1){x/=length;y/=length;}pending_.movement={x,y};}
    }
    BattleInputFrame consume(){auto result=pending_;pending_.pressed=pending_.released=0;return result;}
    void reset(){pending_={};previous_=0;armed_=false;}
private:
    BattleInputFrame pending_;uint32_t previous_=0;bool armed_=false;
};
}
