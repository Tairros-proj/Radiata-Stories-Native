#include "combat.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace radiata::scene {
namespace {
void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
bool finite(CombatPoint p){return std::isfinite(p.x)&&std::isfinite(p.z);}
bool unit(float v){return std::isfinite(v)&&v>=0&&v<=1;}
bool cosine(float v){return std::isfinite(v)&&v>=-1&&v<=1;}
bool facing(CombatPoint from,float heading,CombatPoint to,float threshold){
    const double x=double(to.x)-from.x,z=double(to.z)-from.z,length=std::hypot(x,z);
    return length<1e-8||(x*std::sin(heading)+z*std::cos(heading))/length>=threshold;
}
}
CombatWorld::CombatWorld(CombatBounds bounds,std::vector<CombatFighter> fighters,std::vector<CombatAttack> attacks,uint32_t rate)
    :bounds_(bounds),ticksPerSecond_(rate){
    require(rate>0&&rate<=1000,"Invalid combat tick rate");
    require(finite(bounds.minimum)&&finite(bounds.maximum)&&bounds.minimum.x<bounds.maximum.x&&bounds.minimum.z<bounds.maximum.z,
            "Invalid combat bounds");
    require(!fighters.empty()&&fighters.size()<=256&&attacks.size()<=4096,"Combat catalog exceeds budget");
    for(auto& attack:attacks){
        require(attack.activeTicks>0&&uint64_t(attack.windupTicks)+attack.activeTicks+attack.recoveryTicks<=1000000,
                "Invalid combat attack duration");
        require(attack.damage>=0&&attack.damage<=1000000000&&std::isfinite(attack.reach)&&attack.reach>=0&&
                attack.reach<=1000000&&cosine(attack.arcCosine)&&unit(attack.movementMultiplier)&&attack.action.size()<=1024,
                "Invalid combat attack definition");
        require(attacks_.emplace(attack.id,std::move(attack)).second,"Duplicate combat attack");
    }
    for(auto& definition:fighters){
        require(definition.maximumHealth>0&&definition.maximumHealth<=1000000000&&definition.minimumHealth>=0&&
                definition.minimumHealth<=definition.maximumHealth&&definition.defense>=0&&definition.defense<=1000000000,
                "Invalid combat health/defense");
        require(!definition.startingHealth||(*definition.startingHealth>=definition.minimumHealth&&*definition.startingHealth<=definition.maximumHealth),
                "Invalid combat starting health");
        require(finite(definition.position)&&std::isfinite(definition.heading)&&std::isfinite(definition.radius)&&definition.radius>=0&&
                double(definition.radius)*2<=double(bounds.maximum.x)-bounds.minimum.x&&
                double(definition.radius)*2<=double(bounds.maximum.z)-bounds.minimum.z&&
                std::isfinite(definition.movementSpeed)&&definition.movementSpeed>=0&&definition.movementSpeed<=1000000&&
                cosine(definition.guardArcCosine)&&unit(definition.guardMovementMultiplier)&&definition.guardDamagePercent<=100,
                "Invalid combat movement/guard definition");
        std::sort(definition.attacks.begin(),definition.attacks.end());
        require(definition.attacks.size()<=4096&&std::adjacent_find(definition.attacks.begin(),definition.attacks.end())==definition.attacks.end(),
                "Duplicate fighter attack binding");
        for(auto id:definition.attacks)require(attacks_.contains(id),"Unbound fighter attack");
        Fighter fighter;fighter.state.position=bounded(definition.position,definition.radius);
        fighter.state.heading=definition.heading;fighter.state.health=definition.startingHealth.value_or(definition.maximumHealth);
        if(fighter.state.health==0)fighter.state.phase=CombatPhase::Defeated;
        fighter.definition=std::move(definition);
        const auto id=fighter.definition.id;
        require(fighters_.emplace(id,std::move(fighter)).second,"Duplicate combat fighter");
    }
}
CombatPoint CombatWorld::bounded(CombatPoint p,float radius)const{
    return {std::clamp(p.x,bounds_.minimum.x+radius,bounds_.maximum.x-radius),
            std::clamp(p.z,bounds_.minimum.z+radius,bounds_.maximum.z-radius)};
}
const CombatState& CombatWorld::state(uint32_t fighter)const{
    auto found=fighters_.find(fighter);require(found!=fighters_.end(),"Unknown combat fighter");return found->second.state;
}
void CombatWorld::requestDefeat(CombatDefeatRequest request){
    require(fighters_.contains(request.target)&&fighters_.contains(request.instigator)&&!request.action.empty()&&request.action.size()<=1024,
            "Invalid scripted combat defeat");
    require(defeats_.emplace(request.target,std::move(request)).second,"Duplicate pending scripted defeat");
}
void CombatWorld::phase(uint32_t id,Fighter& fighter,CombatPhase value){
    auto& state=fighter.state;if(state.phase==value)return;state.phase=value;
    events_.push_back({CombatEventKind::PhaseChanged,tick_,state.actionSequence,id,id,state.attack,value,0,false,false,
                      state.attack?attacks_.at(*state.attack).action:std::string{}});
}
void CombatWorld::step(std::span<const CombatCommand> commands){
    require(tick_<std::numeric_limits<uint64_t>::max(),"Combat clock exhausted");
    require(commands.size()<=fighters_.size(),"Too many combat commands");
    std::map<uint32_t,const CombatCommand*> input;
    for(const auto& command:commands){
        auto found=fighters_.find(command.fighter);
        require(found!=fighters_.end()&&finite(command.movement),"Invalid combat command");
        require(input.emplace(command.fighter,&command).second,"Duplicate combat command");
        if(command.attack){const auto& allowed=found->second.definition.attacks;
            require(std::binary_search(allowed.begin(),allowed.end(),*command.attack),"Unbound requested attack");}
        if(command.target)require(fighters_.contains(*command.target)&&*command.target!=command.fighter,"Invalid combat target");
    }
    events_.clear();
    for(const auto& [id,request]:defeats_){auto& fighter=fighters_.at(id);auto& state=fighter.state;
        if(state.phase==CombatPhase::Defeated)continue;
        const auto health=state.health;state.health=0;state.guarding=false;state.attack.reset();fighter.hit.clear();
        phase(id,fighter,CombatPhase::Defeated);
        events_.push_back({CombatEventKind::Defeated,tick_,state.actionSequence,request.instigator,id,{},CombatPhase::Defeated,health,false,true,request.action});
    }
    defeats_.clear();
    for(auto& [id,fighter]:fighters_){auto& state=fighter.state;const auto& definition=fighter.definition;
        if(state.phase==CombatPhase::Defeated)continue;
        if(state.attack){const auto& attack=attacks_.at(*state.attack);state.actionTick=tick_-fighter.started;
            const uint64_t activeEnd=uint64_t(attack.windupTicks)+attack.activeTicks,total=activeEnd+attack.recoveryTicks;
            if(state.actionTick>=total){
                events_.push_back({CombatEventKind::AttackFinished,tick_,state.actionSequence,id,id,state.attack,CombatPhase::Ready,0,false,false,attack.action});
                state.attack.reset();fighter.hit.clear();state.actionTick=0;phase(id,fighter,CombatPhase::Ready);
            }else phase(id,fighter,state.actionTick<attack.windupTicks?CombatPhase::Windup:state.actionTick<activeEnd?CombatPhase::Active:CombatPhase::Recovery);
        }
        const auto found=input.find(id);const CombatCommand empty{id};const auto& command=found==input.end()?empty:*found->second;
        state.guarding=state.phase==CombatPhase::Ready&&command.guard;
        const double magnitude=std::hypot(double(command.movement.x),double(command.movement.z));
        const auto divisor=std::max(1.0,magnitude);
        const CombatPoint direction{float(command.movement.x/divisor),float(command.movement.z/divisor)};
        if(state.phase==CombatPhase::Ready&&magnitude>1e-8)state.heading=std::atan2(direction.x,direction.z);
        if(state.phase==CombatPhase::Ready&&command.attack){
            const auto& attack=attacks_.at(*command.attack);state.attack=command.attack;state.actionTick=0;++state.actionSequence;
            state.guarding=false;fighter.started=tick_;fighter.target=command.target;fighter.hit.clear();
            events_.push_back({CombatEventKind::AttackStarted,tick_,state.actionSequence,id,command.target.value_or(id),state.attack,
                              attack.windupTicks?CombatPhase::Windup:CombatPhase::Active,0,false,false,attack.action});
            phase(id,fighter,attack.windupTicks?CombatPhase::Windup:CombatPhase::Active);
        }
        float multiplier=state.attack?attacks_.at(*state.attack).movementMultiplier:state.guarding?definition.guardMovementMultiplier:1;
        const auto distance=definition.movementSpeed*multiplier/float(ticksPerSecond_);
        state.position=bounded({state.position.x+direction.x*distance,state.position.z+direction.z*distance},definition.radius);
    }
    struct Hit {uint32_t attacker,target,attack;uint64_t sequence;bool guarded;};std::vector<Hit> hits;
    for(auto& [id,fighter]:fighters_){const auto& state=fighter.state;if(state.phase!=CombatPhase::Active)continue;
        const auto& attack=attacks_.at(*state.attack);
        for(const auto& [target,other]:fighters_){
            if(id==target||fighter.definition.team==other.definition.team||other.state.phase==CombatPhase::Defeated||
               (fighter.target&&*fighter.target!=target)||std::find(fighter.hit.begin(),fighter.hit.end(),target)!=fighter.hit.end())continue;
            const auto distance=std::hypot(double(other.state.position.x)-state.position.x,double(other.state.position.z)-state.position.z);
            if(distance>double(attack.reach)+other.definition.radius||!facing(state.position,state.heading,other.state.position,attack.arcCosine))continue;
            fighter.hit.push_back(target);
            const bool guard=attack.guardable&&other.state.guarding&&facing(other.state.position,other.state.heading,state.position,other.definition.guardArcCosine);
            hits.push_back({id,target,attack.id,state.actionSequence,guard});
        }
    }
    for(const auto& hit:hits){auto& target=fighters_.at(hit.target);auto& state=target.state;const auto& attack=attacks_.at(hit.attack);
        const auto& definition=target.definition;const auto before=state.health;
        int64_t damage=definition.damageable?std::max<int64_t>(0,int64_t(attack.damage)-definition.defense):0;
        if(hit.guarded)damage=damage*definition.guardDamagePercent/100;
        // A simultaneous hit may already have defeated this target. Never
        // resurrect it to its minimum-health floor or emit duplicate defeats.
        if(state.phase!=CombatPhase::Defeated)state.health=int32_t(std::max<int64_t>(definition.minimumHealth,int64_t(before)-damage));
        events_.push_back({CombatEventKind::Hit,tick_,hit.sequence,hit.attacker,hit.target,hit.attack,state.phase,before-state.health,hit.guarded,false,attack.action});
        if(state.health==0&&state.phase!=CombatPhase::Defeated){state.guarding=false;state.attack.reset();target.hit.clear();phase(hit.target,target,CombatPhase::Defeated);
            events_.push_back({CombatEventKind::Defeated,tick_,hit.sequence,hit.attacker,hit.target,hit.attack,CombatPhase::Defeated,before,false,false,attack.action});}
    }
    ++tick_;
}
}
