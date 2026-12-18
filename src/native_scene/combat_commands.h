#pragma once
#include "combat_actions.h"

namespace radiata::scene {
enum class CombatCommandProducer {Player,Behavior};
// Both producers use the SAME coordinator and permission/approach owner.
// A concrete selection must already be resolved by source player bindings or
// the behavior selector. This boundary does not invent button/action mappings.
class CombatCommands {
public:
    CombatCommands(CombatActions& actions,CombatCommandProducer owner):actions_(actions),owner_(owner){}
    bool normal(CombatCommandProducer producer,const CombatActionPolicy& policy,
        const CombatActionContext& context,int32_t selection,const CombatTechniqueAction& action,CombatActionOutput& output){
        if(producer!=owner_)return false;
        return actions_.requestNormalAction(policy,context,selection,action,output);
    }
private:
    CombatActions& actions_;CombatCommandProducer owner_;
};
}
