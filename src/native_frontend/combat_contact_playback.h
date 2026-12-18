#pragma once
#include "combat_battle_state.h"
#include <map>

namespace radiata::frontend {
// Transaction bridge, shared by any native encounter. It reserves the actual
// actor's reaction coordinator/output before a battle contact can change HP.
// Feedback events remain in CombatBattleState for their explicit consumers.
class CombatContactPlayback final:public scene::CombatBattleContactHost {
public:
    void bind(uint32_t handle,scene::CombatReactions&,const scene::CombatActionPolicy&,
        const scene::CombatActionContext&,scene::CombatReactionOutput&);
    // Bindings retain the live policy/context; a temporary would dangle before
    // the first contact. All bound owners must outlive this bridge.
    void bind(uint32_t,scene::CombatReactions&,const scene::CombatActionPolicy&,
        const scene::CombatActionContext&&,scene::CombatReactionOutput&)=delete;
    void bind(uint32_t,scene::CombatReactions&,const scene::CombatActionPolicy&&,
        const scene::CombatActionContext&,scene::CombatReactionOutput&)=delete;
    std::optional<scene::CombatBattleReactionReservation> prepareReaction(uint32_t,
        const scene::CombatNormalReactionPlan&)override;
    bool canCommitReaction(uint32_t,const scene::CombatBattleReactionReservation&)const override;
    void commitReaction(uint32_t,const scene::CombatBattleReactionReservation&)noexcept override;
private:
    struct Binding {
        scene::CombatReactions* owner;
        const scene::CombatActionPolicy* policy;
        const scene::CombatActionContext* context;
        scene::CombatReactionOutput* output;
        uint64_t token=0;
        std::optional<scene::CombatReactionSubmission> pending;
        std::optional<scene::CombatActionContext> contextBefore;
        std::optional<scene::CombatNormalReactionPlan> plan;
    };
    std::map<uint32_t,Binding> bindings_;
    uint64_t serial_=0;
};
}
