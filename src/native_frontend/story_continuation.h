#pragma once
#include "script.h"
#include <stdexcept>
#include <algorithm>
namespace radiata::frontend {
// Project the authored terminal handoff, not the presentation timeline. A
// branched/ambiguous tail needs explicit skip metadata, never a guessed route.
inline scene::ScriptProgram storyContinuation(const scene::ScriptProgram& source){
    scene::ScriptProgram result;bool started=false,stopped=false;
    const bool toField=std::any_of(source.code.begin(),source.code.end(),[](const auto& i){
        return i.op==scene::ScriptOp::Service&&(i.name=="enter_field"||(i.name=="next_event"&&i.integers.size()==2));
    });
    // A packed flag written on every path can disprove a branch, e.g.
    // 502 sets the two-bit transfer state to 1 then tests it against 0.
    // Never assume a save's initial bits. A conditional write or a write
    // within a backward loop invalidates the proof, even for partial spans.
    using Op=scene::ScriptOp;
    const auto branch=[](Op op){return op==Op::Jump||op==Op::BranchFlags||op==Op::BranchVariable||op==Op::BranchButtons;};
    std::array<int8_t,8192> bits;bits.fill(-1);
    std::vector<size_t> loops(source.code.size());
    for(size_t pc=0;pc<source.code.size();++pc){
        const auto& i=source.code[pc];
        if(branch(i.op)&&i.target<pc)loops[i.target]=std::max(loops[i.target],pc+1);
    }
    size_t conditionalEnd=0,loopEnd=0;
    for(size_t pc=0;pc<source.code.size();++pc){
        const auto& i=source.code[pc];
        loopEnd=std::max(loopEnd,loops[pc]);
        const auto& data=i.integers;
        if(i.op==Op::SetFlags){
            if(data.size()!=3||data[0]<0||data[1]<1||data[1]>16||data[0]>8192-data[1])
                throw std::runtime_error("Invalid skip flag write");
            for(int b=0;b<data[1];++b)bits[data[0]+b]=(pc<conditionalEnd||pc<loopEnd)?-1:int8_t((uint32_t(data[2])>>b)&1u);
        }
        if(i.op==Op::Stop)conditionalEnd=source.code.size();
        if(branch(i.op)&&i.target>pc){
            bool untaken=false;
            if(i.op==Op::BranchFlags&&data.size()==4&&data[0]>=0&&data[1]>0&&data[1]<=16&&data[0]<=8192-data[1]){
                int32_t value=0;bool known=true;
                for(int b=0;b<data[1];++b){
                    const auto bit=bits[data[0]+b];
                    if(bit<0){known=false;break;}
                    value|=int32_t(bit)<<b;
                }
                untaken=known&&((data[3]==0&&value!=data[2])||(data[3]==3&&value==data[2]));
            }
            if(!untaken)conditionalEnd=std::max(conditionalEnd,size_t(i.target));
        }
        // A new field inherits the terminal event's journal, not schedules
        // local to earlier cinematics. Only replay unconditional grants.
        const bool fieldState=toField&&(i.name=="inventory_adjust"||i.name=="inventory_ensure"||
            i.name=="inventory_take_if_present"||i.name=="equip_item"||i.name=="npc_schedule"||
            i.name=="clock_capture"||i.name=="local_add"||i.name=="clock_commit_schedules"||
            i.name=="world_clock"||i.name=="world_clock_running"||i.name=="party_join"||i.name=="story_flag"||
            i.name=="location_banner");
        if(i.op==scene::ScriptOp::Service&&(i.name=="restore_hp"||i.name=="reset_volty"||fieldState)){
            if(pc<conditionalEnd)throw std::runtime_error("Conditional campaign state needs explicit skip metadata");
            result.code.push_back(i);
        }
        const bool handoff=i.op==scene::ScriptOp::Service&&(i.name=="next_event"||i.name=="enter_field"||i.name=="combat_initialize"||i.name=="battle_prepare"||i.name=="battle_actor"||i.name=="battle_guest"||i.name=="battle_ready");
        if(handoff){if(stopped)throw std::runtime_error("Unreachable story skip continuation");started=true;result.code.push_back(i);}
        if(started){
            if(branch(i.op))
                throw std::runtime_error("Conditional story skip continuation requires explicit metadata");
            if(i.op==scene::ScriptOp::Stop)stopped=true;
        }
    }
    if(!started||!stopped)throw std::runtime_error("Missing terminal story skip continuation");
    result.code.push_back({scene::ScriptOp::Stop});return result;
}
}
