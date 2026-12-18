#include "combat_damage.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
float constant(uint32_t bits){return std::bit_cast<float>(bits);}
// Each original ADD/MUL/DIV is a separate binary32 operation. Volatile storage
// prevents contraction into FMA across these boundaries on optimizing hosts.
float finite(float value){require(std::isfinite(value),"Nonfinite combat arithmetic");return value;}
float add(float a,float b){volatile float v=a+b;return finite(v);}
float sub(float a,float b){volatile float v=a-b;return finite(v);}
float mul(float a,float b){volatile float v=a*b;return finite(v);}
float div(float a,float b){require(b!=0,"Unresolved combat zero divisor");volatile float v=a/b;return finite(v);}
int32_t cvt(float value){finite(value);require(value>=-2147483648.f&&value<2147483648.f,"Combat CVT.W.S saturation outside certified subset");return int32_t(value);}
void half(int32_t value){require(value>=-32768&&value<=32767,"Combat modifier outside signed halfword");}
float percent(float value,int32_t modifier){half(modifier);return mul(value,div(float(100+modifier),100.f));}
void validate(const CombatDamageStats& s){
    require(s.attack<=999&&s.defense<=999&&s.flatDamage<=255&&s.level<=255&&s.dexterity<=999&&s.luck<=999,"Invalid resolved combat getter values");
}
uint32_t draw(CombatDamageRandom& random,uint32_t maximum,CombatDamageDraw use){
    const auto value=random.bounded(maximum,use);require(value<maximum,"Combat RNG provider returned out-of-range value");return value;
}
}
float combatElementMultiplier(uint32_t attack,uint32_t target){
    require(attack<5&&target<5,"Unresolved combat element");
    const float strong=constant(0x3fb33333);
    const float table[5][5]{{1,1,1,1,1},{1,.5f,1,1,strong},{1,1,.5f,strong,1},{1,1,strong,.5f,1},{1,strong,1,1,.5f}};
    return table[attack][target]; // Original387a90 / table3f32b0.
}
int32_t combatAccuracyThreshold(int32_t score){
    return score>0?100:score>=-20?95:score>=-50?90:score>=-100?85:75;
}
CombatParameterDamage combatParameterDamage(const CombatDamageStats& attacker,const CombatDamageStats& target,
        const CombatDamageParameter& p,const CombatDamageContext& c,CombatDamageRandom& random){
    validate(attacker);validate(target);finite(p.multiplier);half(p.specialDamagePercent);half(c.criticalBonus);
    require(p.kind==1||p.kind==3||p.kind==4||p.kind==5,"Unimplemented source damage kind");
    require(p.attackElement<5,"Unresolved combat element");
    // Source388090 ->388a20: fixed amount, attackBase=-1, critical=false.
    // This branch bypasses variance, minimum, elemental scaling, special
    // multiplier, guard and critical rolls. Common postprocessing still runs.
    if(p.kind==4)return {cvt(p.multiplier),-1,p.attackElement,false,false};
    // 3889e0: type 3 checks the low byte, except when blocked. No
    // strength, defense, minimum damage roll or critical can affect it.
    if(p.kind==3){
        const bool chip=c.guardMode!=1&&draw(random,256,CombatDamageDraw::ChipDamage)<0x99;
        return {int32_t(chip),-1,p.attackElement,false,false};
    }
    require(c.guardMode<=2,"Unresolved combat guard mode");
    const float element=combatElementMultiplier(p.attackElement,p.targetElement);
    CombatParameterDamage result;result.element=p.attackElement;result.attackBase=int32_t(attacker.attack);
    // Accuracy gate itself must be resolved from source ownership/action flags.
    if(p.kind==1&&c.accuracyGate){
        require(c.hasRootAttacker,"Accuracy gate requires root attacker");
        const int32_t score=int32_t(attacker.luck+attacker.level)-int32_t(target.dexterity+target.level);
        if(draw(random,100,CombatDamageDraw::Accuracy)>uint32_t(combatAccuracyThreshold(score))){
            result.damage=result.attackBase=-1;result.missed=true;return result;
        }
    }
    const float variance=finite(random.variance());
    require(variance>=0&&variance<=constant(0x3f800001),"Combat variance outside source interval");
    float base=p.kind==1?mul(std::max(sub(float(2*attacker.attack),float(target.defense)),0.f),.25f):float(attacker.attack);
    base=mul(base,add(constant(0x3f7ae148),mul(constant(0x3d23d70a),variance)));
    base=add(base,float(attacker.flatDamage));
    base=mul(base,add(1.f,mul(constant(0x3c23d70a),float(std::min(c.targetActionDc,99u)))));
    base=mul(base,p.multiplier);base=mul(base,element);
    if(base<=2)base=float(draw(random,2,CombatDamageDraw::MinimumDamage)+1);
    if(c.special&&c.hasRootAttacker&&p.specialDamagePercent)base=percent(base,p.specialDamagePercent);
    result.damage=cvt(base);
    if(c.guardMode==0){
        require(attacker.level>0&&target.level>0,"Unresolved critical stat88 zero divisor");
        int32_t score=int32_t(attacker.luck/attacker.level)-int32_t(target.luck/target.level);
        if(c.hasRootAttacker)score+=c.criticalBonus;
        result.criticalCandidate=score+int32_t(draw(random,100,CombatDamageDraw::Critical))>=95;
    }else if(c.guardMode==1){
        if(c.targetActionE0<=1){
            const float factor=constant(c.targetActionE0==0?0x3dcccccd:0x3d4ccccd);
            result.damage=cvt(add(constant(0x3f7d70a4),mul(factor,float(result.damage))));
        }else result.damage=0;
    }else result.damage=cvt(add(constant(0x3f7d70a4),mul(constant(0x3ecccccd),float(result.damage))));
    return result;
}
int32_t combatPostParameterDamage(int32_t damage,const CombatPostDamageContext& c){
    require(damage>=0,"Negative/miss parameter damage must be resolved before postprocessing");half(c.targetElementResistance);
    if(c.criticalCandidate&&!c.attackerAction88)damage=cvt(mul(float(damage),constant(0x3fb33333)));
    if(c.targetCancelledDamage)damage=0;
    if(c.targetElementResistance)damage=cvt(mul(float(damage),div(float(100-c.targetElementResistance),100.f)));
    return damage;
}
CombatVoltyState combatAddVolty(CombatVoltyState state,float delta){
    require(state.meter>=0&&state.meter<=100&&std::isfinite(state.fraction)&&state.fraction>=0&&state.fraction<1,"Invalid Volty state");
    finite(delta);int32_t whole;
    if(delta>0){const float total=add(delta,state.fraction);whole=cvt(total);state.fraction=sub(total,float(whole));}
    else whole=cvt(delta); // Source preserves fractional remainder for nonpositive changes.
    state.meter=int32_t(std::clamp<int64_t>(int64_t(state.meter)+whole,0,100));return state;
}
CombatVoltyState combatSetVolty(int32_t value){return {std::clamp(value,0,100),0};}
CombatVoltyGains combatDamageVoltyGains(int32_t damage,const CombatVoltyGainContext& c){
    require(damage<=0x3fffffff,"Combat damage doubling outside certified subset");
    require(c.actionMetadataByte8<=255&&c.targetTeam<=15,"Invalid source Volty gain input");half(c.attackerModifier);half(c.targetModifier);
    CombatVoltyGains gains;if(c.missed||damage<=0)return gains;
    if(c.attackBase>0&&c.actionMetadataByte8==0){
        require(c.attackBase<=999,"Invalid Volty attack base");
        const float value=float(cvt(add(constant(0x3f7d70a4),div(float(2*damage),float(c.attackBase)))));
        gains.attacker=c.attackerModifier?percent(value,c.attackerModifier):value;
    }
    if(c.targetTeam){
        require(c.targetDefense>0&&c.targetDefense<=999,"Unresolved zero/invalid target defense for Volty gain");
        const float value=float(cvt(add(constant(0x3ffeb852),div(float(2*damage),float(c.targetDefense)))));
        gains.target=c.targetModifier?percent(value,c.targetModifier):value;
    }
    return gains;
}
uint32_t combatBuildOrderFlags(uint32_t team,uint32_t leader,uint32_t high){
    require(team<=15&&leader<=15&&high<=0x00ffffff,"Invalid split battle order flags");
    return (high<<8)|(leader<<4)|team;
}
bool combatOrderPreventsHpDamage(uint32_t flags){return (flags&0x00800000u)!=0;}
CombatHpDamageResult combatApplyHpDamage(int32_t hp,int32_t maximum,int32_t damage,
        const CombatHpDamageContext& c,CombatDamageRandom& random){
    require(hp>=0&&maximum>=hp&&damage>=0,"Invalid HP damage input");half(c.survivorModifier1c);
    CombatHpDamageResult r;r.hp=hp;r.suppliedDamage=damage;r.cappedDamage=c.specialApplication?damage:std::min(damage,9999);
    if(!hp)return r; // Original returns false for an already-dead actor.
    if(c.characterFlag12Bit7)r.cappedDamage=0;
    r.hp=std::clamp(hp-r.cappedDamage,0,maximum);
    if(!r.hp&&c.status60){r.hp=std::min(maximum,c.specialApplication?hp:1);r.survivedStatus60=r.hp>0;}
    if(!r.hp&&!c.specialApplication){
        // Source SLTU: negative signed-half modifier becomes unsigned, too.
        if(draw(random,100,CombatDamageDraw::Survival)<uint32_t(c.survivorModifier1c)){
            r.hp=std::min(maximum,1);r.survivedModifier1c=r.hp>0;
        }
    }
    r.hpLost=hp-r.hp;r.died=r.hp==0;return r;
}
}
