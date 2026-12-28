#pragma once
#include "combat_reaction.h"
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <stdexcept>
#include <string>

namespace radiata::frontend {
// One critical bonus per action, even when a single motion reopens a
// contact window or sweeps several opponents. A detached projectile owns
// its own latch; the next swing cannot refresh a projectile still in flight.
struct RoadCritical {
    bool used=false;
    bool accept(bool candidate){
        if(!candidate||used)return false;
        used=true;
        return true;
    }
};

// A0/8c sets Action+2c0 until the clip's A0/0c exit. Use the actual
// local frame, not time since impact: recoil can change playback rate.
struct RoadRecovery {
    int fallFrame=-1;
    unsigned down=0,rise=0;
    bool protects(unsigned stage,float frame,bool skipConditional=false)const{
        if(stage==14)return rise==2;
        if(skipConditional)return false; // Action+2c2 == 1
        if(stage==17)return down==1;
        return stage==16&&fallFrame>=0&&frame>=fallFrame;
    }
};

struct RoadWake {
    unsigned ticks=0,gap=0;
    bool ready(unsigned elapsed,bool companion,float nearestGap)const{
        return !companion||elapsed>=ticks||nearestGap<=float(gap);
    }
};

// Direction and physical phase intervals belong to the motion bank. Copies
// of one monster share those markers, not the current recoil or direction.
template<class Roster>
unsigned readRoadFalls(std::istream& input,Roster& roster){
    std::string tag;
    unsigned count,playerTicks;
    if(!(input>>tag>>count>>playerTicks)||tag!="RADIATA_ROAD_FALLS_V2"||
       !count||count>2*(roster.size()+1)||!playerTicks||playerTicks>65535)
        throw std::runtime_error("Missing battle fall table");
    while(count--){
        unsigned actor,slot,clip;
        float a,b,c,d;
        RoadRecovery recovery;
        if(!(input>>actor>>slot>>clip>>a>>b>>c>>d>>recovery.fallFrame>>recovery.down>>recovery.rise)||
           !actor||actor>=65536||slot>=1024||recovery.fallFrame< -1||recovery.fallFrame>65535||
           recovery.down>1||recovery.rise!=2||
           (clip!=16&&clip!=66)||!(0<a&&a<b&&b<=65535&&((c==-1&&d==-1)||(b<c&&c<d&&d<=65535))))
            throw std::runtime_error("Invalid battle fall markers");
        for(auto& [key,f]:roster)if(f.actor==actor&&f.slot==slot){
            auto& ends=f.fallEnds[clip==66];
            if(ends[0])throw std::runtime_error("Duplicate battle fall markers");
            ends={a,b,c,d};
            f.recovery[clip==66]=recovery;
        }
    }
    if(!(input>>tag>>count)||tag!="RADIATA_ROAD_WAKE_V1"||count>roster.size())
        throw std::runtime_error("Missing battle wake table");
    while(count--){
        unsigned actor,ticks,gap;
        if(!(input>>actor>>ticks>>gap)||!actor||actor>=65536||!ticks||ticks>65535||!gap||gap>65535)
            throw std::runtime_error("Invalid battle wake limits");
        bool found=false;
        for(auto& [key,f]:roster)if(f.actor==actor){
            if(f.wake.ticks)throw std::runtime_error("Duplicate battle wake limits");
            f.wake={ticks,gap};found=true;
        }
        if(!found)throw std::runtime_error("Missing battle wake actor");
    }
    if(input>>tag||!input.eof())throw std::runtime_error("Trailing battle fall data");
    return playerTicks;
}

// Grounded field contacts without status overrides. Damage and flinch both
// read the target's counters *before* this contact. A miss commits neither.
class RoadCounter {
    float window_=0,protection_=0,carry_=0,arc_=0;
    void read(std::istream& in){
        std::string magic,extra;
        if(!(in>>magic>>window_>>protection_>>carry_>>arc_)||magic!="RADIATA_TRAINING_COUNTER_V1"||
           !(window_>0&&window_<=65535&&protection_>0&&protection_<=65535&&carry_>0&&carry_<=65535&&
             arc_>0&&arc_<std::numbers::pi_v<float>)||(in>>extra))
            throw std::runtime_error("Invalid battle counter rules");
    }
public:
    // The tutorial uses this same battle overlay (iso_training_tasks.counter_rules).
    // Cooldowns here belong to the defender, not to the individual attackers.
    struct State {
        scene::CombatContactTargetGate gate{};
        float carry2a8=0;
        void advance(){
            if(gate.timer2a4>0)--gate.timer2a4;
            if(gate.timer2ac>0)--gate.timer2ac;
            if(carry2a8>0)--carry2a8;
        }
        bool protectedFrom(unsigned attackerHandle,unsigned flags,bool recovering=false)const{
            auto target=gate;
            if(recovering)target.action2c0|=1;
            return scene::combatContactGate(attackerHandle,{},target,(flags&0x40)!=0)!=scene::CombatContactRejection::None;
        }
    };
    explicit RoadCounter(std::istream& in){read(in);}
    explicit RoadCounter(const std::filesystem::path& path){std::ifstream in(path);read(in);}
    scene::CombatDamageContext context(const scene::CombatReactionState& state,
            bool guarding,float targetYaw,float incomingYaw,unsigned flags)const{
        scene::CombatDamageContext c{};
        c.hasRootAttacker=true;
        c.targetActionDc=state.normalCount190;
        c.targetActionE0=state.guardCount198;
        // 39b7f0..810 and 39b978..bb84 compare against the direction of
        // travel (attacker -> target), not a bearing towards the attacker.
        constexpr auto pi=std::numbers::pi_v<float>;
        const float delta=std::abs(std::remainder(targetYaw-incomingYaw,2*pi));
        if(guarding&&!(flags&0x10)&&delta>=pi-arc_)
            c.guardMode=(flags&2)?2:1; // No guard-break resistance in this loadout.
        return c;
    }
    void record(scene::CombatReactionState& state,const scene::CombatDamageContext& c)const{
        // 39d490..d530. Guard break (mode 2) is NOT a successful block.
        auto& count=c.guardMode==1?state.guardCount198:state.normalCount190;
        if(count!=UINT32_MAX)++count;
        if(c.guardMode==1){
            state.timer19c=75;
            state.guardTimer2a0=window_;
        }else state.timer194=75;
    }
    bool available(const scene::CombatReactionState& reaction)const{return reaction.guardTimer2a0>0;}
    // The held guard normally cancels an approach. Allow a fresh command
    // after a parry, and retain that command while its counter is in flight.
    bool allowGuard(bool held,bool pending,const scene::CombatReactionState& reaction,const State& state)const{
        return held&&!available(reaction)&&!(pending&&state.gate.timer2a4>0);
    }
    bool accept(scene::CombatReactionState& reaction,State& state)const{
        // 39a2b0 -> 399c40: once per accepted request, not on each hit.
        if(!available(reaction))return false;
        reaction.guardTimer2a0=0;
        state.gate.timer2a4=protection_;
        state.carry2a8=carry_;
        return true;
    }
};

inline bool roadFlinches(const scene::CombatDamageContext& c,unsigned flags,int damage,int maxHp){
    if(c.guardMode)return c.guardMode==2;
    if(flags&8)return false;
    if(flags&1)return true; // Forced knockdown bypasses the ordinary stagger gates.
    // 39bec0..bf58, 39caa8..cb20. As in prepareNormalCombatReaction,
    // the eighth consecutive ordinary hit no longer restarts the stagger.
    return float(damage)>=.05f*float(maxHp)&&c.targetActionDc<7;
}

inline void setRoadGuard(scene::CombatReactionState& state,bool& guarding,bool requested){
    if(guarding&&!requested){
        // 3971f0..204: control exit leaves the other counters intact.
        state.guardCount198=0;
        state.timer19c=0;
    }
    guarding=requested;
}
}
