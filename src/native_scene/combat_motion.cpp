#include "combat_motion.h"
#include <cmath>
#include <stdexcept>
namespace radiata::scene {
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
bool matches(const CombatMotionBinding& binding,const CombatEvent& event){
    const auto recipient=event.kind==CombatEventKind::Hit||event.kind==CombatEventKind::Defeated?event.target:event.fighter;
    return binding.fighter==recipient&&binding.event==event.kind&&(!binding.phase||*binding.phase==event.phase)&&
           (!binding.action||*binding.action==event.action);
}
}
CombatMotionRouter::CombatMotionRouter(AnimationController& animation,std::vector<CombatMotionBinding> bindings,double scale)
    :animation_(animation),bindings_(std::move(bindings)),clockScale_(scale){
    require(std::isfinite(scale)&&scale>0&&scale<=1000&&bindings_.size()<=4096,"Invalid combat motion catalog/clock");
    for(size_t i=0;i<bindings_.size();++i){const auto& a=bindings_[i];
        require(!a.motion.empty()&&a.motion.size()<=1024&&(!a.action||a.action->size()<=1024),"Invalid combat motion binding");
        for(size_t j=0;j<i;++j){const auto& b=bindings_[j];
            const bool overlap=a.fighter==b.fighter&&a.event==b.event&&(!a.phase||!b.phase||a.phase==b.phase)&&
                               (!a.action||!b.action||a.action==b.action);
            require(!overlap,"Ambiguous combat motion binding");
        }
    }
}
void CombatMotionRouter::consume(uint64_t tick,std::span<const CombatEvent> events){
    require((!lastTick_||tick>*lastTick_)&&tick<=9007199254740991ULL,"Duplicate/backward combat animation tick");
    require(events.size()<=262144,"Combat animation event budget exceeded");
    std::vector<const CombatMotionBinding*> selected;selected.reserve(events.size());
    for(const auto& event:events){
        require(event.tick==tick,"Combat animation event clock mismatch");
        const CombatMotionBinding* binding=nullptr;
        for(const auto& candidate:bindings_)if(matches(candidate,event)){binding=&candidate;break;}
        require(binding||event.kind!=CombatEventKind::AttackStarted,"Combat action has no native motion binding");
        if(binding)selected.push_back(binding);
    }
    const double at=double(tick)*clockScale_;require(std::isfinite(at),"Combat animation clock overflow");
    animation_.advanceMotions(at);
    for(const auto* binding:selected){animation_.requestMotion(at,binding->motion,binding->request);++applied_;}
    lastTick_=tick;
}
}
