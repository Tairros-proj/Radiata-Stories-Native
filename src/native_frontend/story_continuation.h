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
    for(const auto& i:source.code){
        // A new field inherits the terminal event's journal, not schedules
        // local to earlier cinematics. Only replay unconditional grants.
        const bool fieldState=toField&&(i.name=="inventory_adjust"||i.name=="equip_item"||i.name=="npc_schedule"||
            i.name=="world_clock"||i.name=="world_clock_running"||i.name=="party_join"||i.name=="story_flag");
        if(i.op==scene::ScriptOp::Service&&(i.name=="restore_hp"||i.name=="reset_volty"||fieldState)){
            const size_t current=size_t(&i-source.code.data());
            for(size_t pc=0;pc<current;++pc){
                const auto& prior=source.code[pc];
                if(prior.op==scene::ScriptOp::Stop||((prior.op==scene::ScriptOp::Jump||prior.op==scene::ScriptOp::BranchFlags||
                    prior.op==scene::ScriptOp::BranchVariable||prior.op==scene::ScriptOp::BranchButtons)&&prior.target>current))
                    throw std::runtime_error("Conditional campaign state needs explicit skip metadata");
            }
            result.code.push_back(i);
        }
        const bool handoff=i.op==scene::ScriptOp::Service&&(i.name=="next_event"||i.name=="enter_field"||i.name=="combat_initialize"||i.name=="battle_prepare"||i.name=="battle_actor"||i.name=="battle_guest"||i.name=="battle_ready");
        if(handoff){if(stopped)throw std::runtime_error("Unreachable story skip continuation");started=true;result.code.push_back(i);}
        if(started){
            if(i.op==scene::ScriptOp::Jump||i.op==scene::ScriptOp::BranchFlags||i.op==scene::ScriptOp::BranchVariable||i.op==scene::ScriptOp::BranchButtons)
                throw std::runtime_error("Conditional story skip continuation requires explicit metadata");
            if(i.op==scene::ScriptOp::Stop)stopped=true;
        }
    }
    if(!started||!stopped)throw std::runtime_error("Missing terminal story skip continuation");
    result.code.push_back({scene::ScriptOp::Stop});return result;
}
}
