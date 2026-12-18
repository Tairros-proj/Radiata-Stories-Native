#include "combat_hit.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void half(int32_t value){require(value>=-32768&&value<=32767,"Invalid hit modifier");}
void validate(const CombatHitActor& a){
    const auto& s=a.stats;
    require(s.maxHp>=0&&a.hp>=0&&a.hp<=s.maxHp,"Invalid transaction HP state");
    require(s.attack<=999&&s.defense<=999&&s.flatDamageA8<=255&&s.level<=255&&s.baseD<=999&&s.baseL<=999,"Invalid transaction stats");
    require(s.attackElement<5&&s.defenseElement<5,"Unresolved transaction element");
    require(a.volty.meter>=0&&a.volty.meter<=100&&std::isfinite(a.volty.fraction)&&a.volty.fraction>=0&&a.volty.fraction<1,"Invalid transaction Volty state");
}
CombatDamageStats inputs(const EffectiveCombatStats& s){return {s.attack,s.defense,s.flatDamageA8,s.level,s.baseD,s.baseL};}
}
bool combatNormalAccuracyGate(std::optional<uint32_t> rootOrderFlags,const CombatTechniqueAction& action,
        const CombatTechniqueParameter& parameter){
    require(action.flags<=255&&std::all_of(action.metadata.begin(),action.metadata.end(),[](uint32_t value){return value<=255;})&&
        parameter.flags02<=255&&parameter.damageKind<=255,"Invalid raw native accuracy policy bytes");
    //385d94..98 expands raw action+6 (metadata[2]) into runtime header+0a.
    // Root byte13 bit1 is order word bit25, NOT bit24 or HP-protection bit23.
    return parameter.damageKind==1&&rootOrderFlags.has_value()&&
        !(*rootOrderFlags&0x02000000u)&&action.metadata[2]==0&&!(parameter.flags02&0x80u);
}
CombatHitResult resolveCombatHit(const CombatTechniqueAction& action,uint32_t parameterIndex,
        const CombatHitActor& attacker,const CombatHitActor& target,const CombatHitContext& c,CombatDamageRandom& random){
    validate(attacker);validate(target);
    require(c.eligibility!=CombatHitEligibility::Unresolved,"Contact/eligibility is unresolved");
    CombatHitResult r;r.attacker=attacker;r.target=target;r.hp.hp=target.hp;
    if(c.eligibility==CombatHitEligibility::Rejected)return r;
    require(c.eligibility==CombatHitEligibility::Accepted,"Invalid contact eligibility");
    require(c.interveningEffects==CombatHitNumericEffects::VerifiedNoMutation,"Pending source effect/status pipeline");
    require(!c.hp.specialApplication,"Common damage HP application mode must be0, including Volty");
    require(c.parameter.guardMode<=2,"Unresolved hit guard mode");
    require(c.runtimeActionByte8<=255&&c.targetTeam<=15,"Invalid runtime hit fields");
    if(c.targetStats74)require(*c.targetStats74==(target.hp!=0),"Target Stats74 does not match live HP");
    half(c.specialDamagePercent);half(c.targetElementResistance);half(c.parameter.criticalBonus);
    half(c.attackerVoltyModifier);half(c.targetVoltyModifier);half(c.hp.survivorModifier1c);half(c.reactiveCancellationModifier26);
    require(action.flags<=5,"Unresolved technique attack element");
    const auto found=std::find_if(action.parameters.begin(),action.parameters.end(),[&](const auto& p){return p.index==parameterIndex;});
    require(found!=action.parameters.end(),"Missing selected native hit parameter");
    require(std::count_if(action.parameters.begin(),action.parameters.end(),[&](const auto& p){return p.index==parameterIndex;})==1,"Duplicate selected hit parameter");
    const auto& p=*found;
    require((p.damageKind==1||p.damageKind==4||p.damageKind==5)&&std::isfinite(p.power14),"Unsupported native hit damage parameter");
    // Normal hits can dispatch parameter effects at39c030..39c238. This first
    // transaction deliberately refuses nonempty lists rather than ignoring them.
    if(!c.parameter.special)require(std::all_of(p.effects.begin(),p.effects.end(),[](uint32_t v){return v==0;}),"Unresolved normal-hit parameter effects");
    if(p.damageKind!=4&&c.parameter.guardMode==0)require(attacker.stats.level&&target.stats.level,"Unresolved critical divisor");
    if(c.parameter.accuracyGate&&p.damageKind==1)require(c.parameter.hasRootAttacker,"Accuracy gate without root owner");
    const uint32_t element=action.flags==5?attacker.stats.attackElement:action.flags;
    CombatDamageParameter parameter{p.damageKind,p.power14,element,target.stats.defenseElement,c.specialDamagePercent};
    r.accepted=true;
    r.parameter=combatParameterDamage(inputs(attacker.stats),inputs(target.stats),parameter,c.parameter,random);
    r.missed=r.parameter.missed;
    // Original39bc50 maps negative parameter result to missflag and damage0.
    // Reactive cancellation can still draw on a miss; skip HP/meters only
    // AFTER the post-parameter stage (39beb8 /39d310), not prematurely here.
    require(r.missed||r.parameter.damage>=0,"Negative non-miss damage requires a separate healing/effect handler");
    r.criticalApplied=r.parameter.criticalCandidate&&!c.attackerAction88;
    const int32_t criticalDamage=combatPostParameterDamage(r.missed?0:r.parameter.damage,
        {r.parameter.criticalCandidate,c.attackerAction88,false,0});
    bool cancelled=false;
    if(c.reactiveCancellationRoll){
        const auto roll=random.bounded(100,CombatDamageDraw::ReactiveCancellation);
        require(roll<100,"Reactive combat RNG outside source bounds");
        cancelled=roll<uint32_t(c.reactiveCancellationModifier26);
    }
    r.computedDamage=combatPostParameterDamage(criticalDamage,{false,false,cancelled,c.targetElementResistance});
    require(r.computedDamage>=0,"Negative post-effect damage requires a separate handler");
    if(r.missed)return r;
    // Source common call39c388 passes mode0 unconditionally. HP survival draws
    // occur here, BEFORE meter updates; computed damage remains unchanged.
    r.hp=combatApplyHpDamage(target.hp,target.stats.maxHp,r.computedDamage,c.hp,random);
    r.target.hp=r.hp.hp;
    //39c4d8..620: these event-only branches still consume the shared stream.
    // Getter74 was sampled BEFORE HP application; death takes a separate path.
    if(c.targetStats74&&*c.targetStats74&&!r.hp.died&&!c.parameter.special&&
            c.parameter.guardMode!=1&&!c.rootAttackerIsTarget){
        if(c.parameter.hasRootAttacker&&r.computedDamage<r.parameter.attackBase/8){
            const auto roll=random.bounded(100,CombatDamageDraw::LowRelativeDamageNotification);
            require(roll<100,"Low-relative-damage RNG outside source bounds");
            if(roll<10)r.notifications.push_back(CombatHitNotification::RootLowRelativeDamageD4);
        }
        require(target.stats.maxHp>0,"Unresolved post-hit HP ratio divisor");
        const float ratio=float(r.target.hp)/float(target.stats.maxHp);
        if(ratio>=.5f&&uint32_t(r.computedDamage)<uint32_t(target.stats.maxHp)/20){
            const auto roll=random.bounded(100,CombatDamageDraw::LowHpFractionDamageNotification);
            require(roll<100,"Low-HP-fraction-damage RNG outside source bounds");
            if(roll<10)r.notifications.push_back(CombatHitNotification::TargetLowHpFractionDamageD5);
        }
    }
    //39cd50 branches directly to39d810 for a scripted special. The normal
    // meter block39d318 is not executed; gauge consumption belongs to the
    // special manager's authored event flag, not the damage marker.
    if(!c.parameter.special){
        r.volty=combatDamageVoltyGains(r.computedDamage,{false,r.parameter.attackBase,c.runtimeActionByte8,c.targetTeam,
            target.stats.defense,c.attackerVoltyModifier,c.targetVoltyModifier});
        r.attacker.volty=combatAddVolty(attacker.volty,r.volty.attacker);
        r.target.volty=combatAddVolty(target.volty,r.volty.target);
    }
    return r;
}
}
