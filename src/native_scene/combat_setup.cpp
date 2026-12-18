#include "combat_setup.h"
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace radiata::scene {
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
uint32_t identity(std::istream& input){uint64_t value=0;require(bool(input>>value)&&value<=std::numeric_limits<uint32_t>::max(),"Invalid combat setup identity");return uint32_t(value);}
CombatSetupAddress address(std::istream& input,bool writable){
    std::string domain;require(bool(input>>domain),"Missing combat setup address");CombatSetupAddress result;
    if(domain=="literal"){
        int64_t value=0;require(!writable&&bool(input>>value)&&value>=std::numeric_limits<int32_t>::min()&&value<=std::numeric_limits<int32_t>::max(),
                             "Invalid combat setup literal");result.literal=int32_t(value);
    }else if(domain=="event"){result.domain=CombatSetupDomain::Event;result.id=identity(input);}
    else if(domain=="actor"){
        result.domain=CombatSetupDomain::Actor;result.id=identity(input);std::string property;require(bool(input>>property),"Missing combat actor property");
        if(property=="hp")result.property=CombatStat::Health;
        else if(property=="max_hp")result.property=CombatStat::MaximumHealth;
        else if(property=="volty")result.property=CombatStat::Volty;
        else throw std::runtime_error("Unknown native combat actor property");
    }else throw std::runtime_error("Unknown native combat setup domain");
    return result;
}
int32_t& stat(CombatSetupState& state,const CombatSetupAddress& address){
    auto found=state.actors.find(address.id);require(found!=state.actors.end(),"Combat setup requires missing actor statistics");
    switch(address.property){case CombatStat::Health:return found->second.hp;case CombatStat::MaximumHealth:return found->second.maxHp;case CombatStat::Volty:return found->second.volty;}
    throw std::runtime_error("Invalid native combat stat");
}
int32_t read(CombatSetupState& state,const CombatSetupAddress& address){
    if(address.domain==CombatSetupDomain::Literal)return address.literal;
    if(address.domain==CombatSetupDomain::Actor)return stat(state,address);
    auto found=state.eventVariables.find(address.id);require(found!=state.eventVariables.end(),"Uninitialized combat setup event variable");return found->second;
}
void validateState(const CombatSetupState& state){
    require(state.actors.size()<=256&&state.eventVariables.size()<=4096,"Combat setup state exceeds budget");
    for(const auto& [id,actor]:state.actors){
        require(actor.maxHp>0&&actor.hp>=0&&actor.hp<=actor.maxHp&&actor.volty>=0&&actor.volty<=100,"Invalid caller-provided combat actor statistics");
        // Source field setter286cec..286d20 and battle setter3adfa0 clamp
        // Volty to0..100. This strict initialization transaction rejects an
        // out-of-range catalog/caller value rather than hiding invalid data.
        // Charging/consumption policy remains a separate gameplay handler.
    }
}
}
CombatSetup::CombatSetup(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=1024*1024,"Combat setup catalog exceeds budget");
    std::ifstream input(path);std::string magic;uint64_t count;
    require(bool(input>>magic>>count)&&magic=="RADIATA_COMBAT_SETUP_V1"&&count<=4096,"Invalid native combat setup catalog");
    for(uint64_t i=0;i<count;++i){std::string opcode;require(bool(input>>opcode),"Truncated native combat setup");CombatSetupOperation operation;
        if(opcode=="set")operation.operation=CombatSetupOperator::Set;
        else if(opcode=="multiply")operation.operation=CombatSetupOperator::Multiply;
        else if(opcode=="divide")operation.operation=CombatSetupOperator::Divide;
        else throw std::runtime_error("Unsupported native combat setup operation");
        operation.target=address(input,true);operation.value=address(input,false);operations_.push_back(operation);
    }
    require(!(input>>magic),"Trailing native combat setup data");validate();
}
CombatSetup::CombatSetup(std::vector<CombatSetupOperation> operations):operations_(std::move(operations)){validate();}
void CombatSetup::validate()const{
    require(operations_.size()<=4096,"Combat setup instruction budget exceeded");
    for(const auto& operation:operations_){
        require(operation.operation==CombatSetupOperator::Set||operation.operation==CombatSetupOperator::Multiply||operation.operation==CombatSetupOperator::Divide,
                "Unsupported native combat setup operation");
        require(operation.target.domain==CombatSetupDomain::Actor||operation.target.domain==CombatSetupDomain::Event,"Invalid combat setup destination");
        for(const auto* a:{&operation.target,&operation.value}){
            require(a->domain==CombatSetupDomain::Actor||a->domain==CombatSetupDomain::Event||a->domain==CombatSetupDomain::Literal,"Invalid combat setup domain");
            require(a->domain!=CombatSetupDomain::Actor||a->property==CombatStat::Health||a->property==CombatStat::MaximumHealth||a->property==CombatStat::Volty,
                    "Unsupported native combat property");
        }
    }
}
void CombatSetup::apply(CombatSetupState& destination)const{
    validateState(destination);auto state=destination;
    for(const auto& operation:operations_){
        const int64_t rhs=read(state,operation.value);int64_t value=rhs;
        if(operation.operation!=CombatSetupOperator::Set){const int64_t lhs=read(state,operation.target);
            if(operation.operation==CombatSetupOperator::Multiply)value=lhs*rhs;
            else {require(rhs!=0,"Division by zero in combat setup");value=lhs/rhs;}
        }
        require(value>=std::numeric_limits<int32_t>::min()&&value<=std::numeric_limits<int32_t>::max(),"Combat setup arithmetic overflow");
        if(operation.target.domain==CombatSetupDomain::Actor)stat(state,operation.target)=int32_t(value);
        else {
            require(state.eventVariables.contains(operation.target.id)||state.eventVariables.size()<4096,"Combat setup variable budget exceeded");
            state.eventVariables[operation.target.id]=int32_t(value);
        }
    }
    validateState(state);destination=std::move(state);
}
}
