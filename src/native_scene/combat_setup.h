#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <vector>

namespace radiata::scene {
enum class CombatStat {Health,MaximumHealth,Volty};
enum class CombatSetupDomain {Actor,Event,Literal};
enum class CombatSetupOperator {Set,Multiply,Divide};
struct CombatSetupAddress {
    CombatSetupDomain domain=CombatSetupDomain::Literal;
    uint32_t id=0;
    CombatStat property=CombatStat::Health;
    int32_t literal=0;
};
struct CombatSetupOperation {
    CombatSetupOperator operation=CombatSetupOperator::Set;
    CombatSetupAddress target,value;
};
struct CombatActorStats {int32_t hp=0,maxHp=0,volty=0;};
struct CombatSetupState {
    std::map<uint32_t,CombatActorStats> actors;
    std::map<uint32_t,int32_t> eventVariables;
};
// Already-decoded native domain operations, not original event opcodes or
// packed console addresses. The caller supplies real actor statistics.
// Unknown base stats are an error, never guessed to make a fight run.
class CombatSetup {
public:
    explicit CombatSetup(const std::filesystem::path&);
    explicit CombatSetup(std::vector<CombatSetupOperation>);
    void apply(CombatSetupState&)const;
    const std::vector<CombatSetupOperation>& operations()const{return operations_;}
private:
    std::vector<CombatSetupOperation> operations_;
    void validate()const;
};
}
