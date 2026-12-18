#include "combat_completion.h"
#include <algorithm>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool v,const char* message){if(!v)throw std::runtime_error(message);}
}
CombatCompletion::CombatCompletion(std::vector<CombatFinishRule> rules):rules_(std::move(rules)){
    require(!rules_.empty()&&rules_.size()<=3,"Invalid battle finish rule count");
    std::sort(rules_.begin(),rules_.end(),[](const auto& a,const auto& b){return a.slot<b.slot;});
    for(size_t i=0;i<rules_.size();++i){const auto& r=rules_[i];
        require(r.slot<3&&(i==0||rules_[i-1].slot!=r.slot),"Duplicate/invalid battle finish slot");
        require((r.preset==9||r.preset==37)&&r.parameter==0,"Unconnected battle finish preset");
    }
}
std::optional<uint32_t> CombatCompletion::evaluate(std::span<const CombatFinishActor> actors)const{
    const CombatFinishActor* player=nullptr;
    for(size_t i=0;i<actors.size();++i){const auto& a=actors[i];
        require(a.identity>0&&a.identity<0x1000000,"Invalid finish actor identity");
        for(size_t j=0;j<i;++j)require(actors[j].identity!=a.identity,"Duplicate finish actor identity");
        if(a.activePlayer){require(!player,"Multiple active finish players");player=&a;}
    }
    for(const auto& r:rules_){
        //3b6a50 excludes identity>=2000; FE then excludes team0. FF
        // selects the actual player identity/instance (3b8440), not team0.
        bool all=true;
        for(const auto& a:actors){
            const bool selected=(a.identity&65535)<2000&&(r.preset==9?(a.orderFlags&15)!=0:a.activePlayer);
            if(selected&&a.deathPhase!=4)all=false;
        }
        // All(empty) is true in3bf590..6c8. Do not replace it with an
        // invented "at least one enemy" requirement.
        if(all)return r.slot;
        if(r.preset==37&&player){
            // Type3/case7 is an OR node (node.byte8=0,3bf750..780).
            // A real live status owner is required; absence is NOT zero.
            require(player->specialStatus.has_value(),"Missing player special-status owner for finish query");
            if(*player->specialStatus&0x20)return r.slot;
        }
    }
    return std::nullopt;
}
CombatCompletionFlow::CombatCompletionFlow(std::vector<CombatFinishRule> rules,uint32_t file,uint32_t script)
    :conditions_(std::move(rules)),file_(file),script_(script){
    require(file<=65535&&script>0&&script<=32767,"Invalid source battle continuation route");
}
std::optional<CombatBattleOutcome> CombatCompletionFlow::advance(std::span<const CombatFinishActor> actors,bool active){
    if(active||outcome_)return {};
    const auto finish=conditions_.evaluate(actors);if(!finish)return {};
    outcome_=CombatBattleOutcome{*finish,file_,script_};return outcome_;
}
}
