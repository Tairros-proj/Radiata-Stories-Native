#include "combat_targeting.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace radiata::scene {
namespace {
void require(bool ok,const char* why){if(!ok)throw std::invalid_argument(why);}
void finite(float value,const char* why){require(std::isfinite(value),why);}
uint32_t identity(const CombatTargetFighter& f){return uint32_t(f.actor)|(uint32_t(f.instance)<<16);}
uint8_t team(const CombatTargetFighter& f){return uint8_t(f.orderFlags&15);}
using Roster=std::span<const CombatTargetFighter>;
const CombatTargetFighter& find(Roster roster,CombatTargetId id){
    for(const auto& f:roster)if(f.id==id)return f;
    throw std::invalid_argument("Target handle is not registered");
}
void validate(Roster roster){
    require(roster.size()<=196,"Source battle roster has 196 slots");
    std::unordered_set<CombatTargetId> ids;std::unordered_set<uint32_t> identities;
    for(const auto& f:roster){
        require(f.id>=0&&ids.insert(f.id).second,"Invalid or duplicate target handle");
        require(identities.insert(identity(f)).second,"Duplicate source actor/instance");
        if(f.position){finite(f.position->x,"Nonfinite target X");finite(f.position->y,"Nonfinite target Y");finite(f.position->z,"Nonfinite target Z");}
        if(f.geometryRadius){finite(*f.geometryRadius,"Nonfinite geometry radius");require(*f.geometryRadius>=0,"Negative geometry radius");}
        if(f.priority28_54)finite(*f.priority28_54,"Nonfinite target priority");
    }
    for(const auto& f:roster)if(f.currentTarget!=-1)(void)find(roster,f.currentTarget);
}
CombatTargetPosition position(const CombatTargetFighter& f){return f.position.value_or(CombatTargetPosition{});}
float distance(const CombatTargetFighter& a,const CombatTargetFighter& b){
    const auto p=position(a),q=position(b);const float x=p.x-q.x,y=p.y-q.y,z=p.z-q.z;
    const float xy=x*x+y*y;const float xyz=xy+z*z;const float result=std::sqrt(xyz);
    finite(result,"Target sort distance overflows float");return result;
}
template<class Predicate>void filter(std::vector<CombatTargetId>& ids,Predicate predicate){
    ids.erase(std::remove_if(ids.begin(),ids.end(),[&](auto id){return !predicate(id);}),ids.end());
}
// Original3baaf0: specialized2/3 compare-swaps and first-pivot partition.
// Inverting is not std::reverse: equal keys are swapped in descending mode.
template<class Before>void sourceSort(std::vector<CombatTargetId>& ids,int first,int last,Before before){
    const int count=last-first+1;if(count<=1)return;
    auto swapIf=[&](int a,int b){if(before(ids[b],ids[a]))std::swap(ids[a],ids[b]);};
    if(count==2){swapIf(first,last);return;}
    if(count==3){swapIf(first,first+1);swapIf(first,last);swapIf(first+1,last);return;}
    const auto pivot=ids[first];int split=first;
    for(int at=first+1;at<=last;++at)if(before(ids[at],pivot))std::swap(ids[++split],ids[at]);
    std::swap(ids[first],ids[split]);sourceSort(ids,first,split-1,before);sourceSort(ids,split+1,last,before);
}
std::vector<CombatTargetId> basePool(Roster roster,bool restrictActions){
    std::vector<CombatTargetId> out;for(const auto& f:roster)if(combatTargetInBasePool(f,restrictActions))out.push_back(f.id);return out;
}
void differentTeam(std::vector<CombatTargetId>& ids,Roster roster,const CombatTargetFighter& origin,bool invert){
    // Source team15 means identity-exclusion, and forcibly ignores inversion.
    if(team(origin)==15)filter(ids,[&](auto id){return id!=origin.id;});
    else filter(ids,[&](auto id){return (team(find(roster,id))!=team(origin))!=invert;});
}
uint32_t draw(CombatRandom* random,uint32_t maximum){require(random!=nullptr,"Target selection requires the session random stream");return random->modulo(maximum);}
std::array<uint8_t,6> profileCounts(const CombatActionProfile& profile){
    require(profile.entries.size()<=255,"Action profile exceeds source u8 record count");std::array<uint8_t,6> counts{};
    for(const auto& entry:profile.entries){require(entry.category<6,"Unresolved action-profile category");++counts[entry.category];}
    return counts;
}
}

bool combatTargetInBasePool(const CombatTargetFighter& f,bool restrictActions){
    // 3d58e0/3afb70: not a guessed HP>0 or alive predicate.
    const bool statusMask200=f.status5c!=0&&((f.status5c-1)&31)==9;
    return f.lifecycle==4&&f.statsCa!=1&&!f.effect5d&&!statusMask200&&
        (!restrictActions||(!f.actionF8&&f.actionState!=10));
}
bool combatTargetAssignmentEligible(const CombatTargetFighter& f){
    // 3d5834 masks status to8bits then compares0x200: unreachable as authored.
    // Do not replace this with the query pool's status10 exclusion.
    return f.lifecycle>=4&&f.statsCa!=1&&!f.effect5d&&!f.actionF8&&f.actionState!=10;
}
bool hasCombatPriorityTarget(Roster roster,CombatTargetId self){
    validate(roster);const auto& actor=find(roster,self);auto candidates=basePool(roster,false);
    differentTeam(candidates,roster,actor,false);
    // Source filter visits every candidate before testing count, not an early
    // return at the first positive value. Reject any unresolved getter input.
    bool any=false;for(auto id:candidates){const auto& f=find(roster,id);
        require(f.priority28_54.has_value(),"Priority condition needs component28 getter54");any|=*f.priority28_54>=0;}
    return any;
}
CombatTargetQueryResult queryCombatTargets(Roster roster,CombatTargetId self,const CombatTargetQuery& prior,
    uint32_t selector,std::optional<CombatTargetId> sharedOrigin,CombatRandom* random,uint32_t statusMask){
    validate(roster);const auto& actor=find(roster,self);
    require((selector&~0xfffffu)==0,"Unknown source target-query flags");
    const auto mode=selector&65535u;const bool invert=(selector&0x20000)!=0;
    require(mode==0||mode==2||mode==3||mode==6||mode==8||mode==9||mode==11||mode==12||mode==13||mode==14||mode==15||mode==16||mode==21,"Unresolved target-query mode");
    CombatTargetQuery next;
    if(selector&0x10000){require(prior.initialized,"Retained query has no initialized source list");next=prior;}
    else {next.initialized=true;next.candidates=basePool(roster,(selector&0x80000)==0);}
    std::unordered_set<CombatTargetId> unique;
    for(auto id:next.candidates){(void)find(roster,id);require(unique.insert(id).second,"Repeated candidate in retained query");}
    const auto& origin=((selector&0x40000)&&sharedOrigin&&*sharedOrigin!=-1)?find(roster,*sharedOrigin):actor;
    auto& ids=next.candidates;
    switch(mode){
    case 2:{
        filter(ids,[&](auto id){const auto status=find(roster,id).status5c;
            const bool selected=status&&(statusMask&(1u<<((status-1)&31)));return selected!=invert;});
        constexpr std::array<uint8_t,16> rank{0,3,8,9,6,10,5,4,2,7,1,0,0,0,0,0}; //3f3618
        for(auto id:ids)require(find(roster,id).status5c<rank.size(),"Unresolved source status sorting rank");
        sourceSort(ids,0,int(ids.size())-1,[&](auto a,auto b){return (rank[find(roster,a).status5c]>rank[find(roster,b).status5c])!=invert;});break;
    }
    case 0:case 6:{
        std::unordered_map<CombatTargetId,float> lengths;for(auto id:ids)lengths.emplace(id,distance(origin,find(roster,id)));
        sourceSort(ids,0,int(ids.size())-1,[&](auto a,auto b){return (lengths.at(a)<lengths.at(b))!=invert;});break;}
    case 3:for(size_t i=1;i<ids.size();++i)std::swap(ids[i],ids[draw(random,uint32_t(i+1))]);break;
    case 8:case 9:case 12:break;
    case 11:filter(ids,[&](auto id){return (find(roster,id).currentTarget==origin.id)!=invert;});break;
    case 13:case 14:
        if(team(origin)==15){if(invert)filter(ids,[&](auto id){return id!=origin.id;});else ids={origin.id};}
        else filter(ids,[&](auto id){return ((team(find(roster,id))==team(origin))&&(mode==14||id!=origin.id))!=invert;});
        break;
    case 15:differentTeam(ids,roster,origin,invert);break;
    case 21:filter(ids,[&](auto id){const auto player=find(roster,id).activePlayer;
        require(player.has_value(),"Player target query requires live player identity");return *player!=invert;});break;
    case 16:{
        // Counts use ALL registered actor identities<2000, not the eligible
        // query pool. Source byte counters wrap; inversion is ignored here.
        std::unordered_map<CombatTargetId,uint8_t> counts;
        for(const auto& f:roster)if(f.actor<2000&&f.currentTarget!=-1)++counts[f.currentTarget];
        uint8_t minimum=255;for(auto id:ids)minimum=std::min(minimum,counts[id]);
        filter(ids,[&](auto id){return counts[id]==minimum;});break;}
    }
    require(ids.size()<=16,"Target query exceeds the source result-bank capacity");
    CombatTargetQueryResult out;out.query=std::move(next);out.targets.fill(-1);out.sourceIdentities.fill(UINT32_MAX);
    for(size_t i=0;i<out.query.candidates.size();++i){const auto id=out.query.candidates[i];out.targets[i]=id;out.sourceIdentities[i]=identity(find(roster,id));}
    return out;
}
CombatTargetAssignment assignCombatTarget(Roster roster,CombatTargetId self,CombatTargetId requested,
    uint8_t behaviorFlagsA5,CombatRandom* random){
    validate(roster);const auto& actor=find(roster,self);if(requested!=-1)(void)find(roster,requested);
    auto selected=requested;
    if(behaviorFlagsA5&4){
        auto candidates=basePool(roster,true);differentTeam(candidates,roster,actor,false);
        for(auto id:candidates)require(find(roster,id).priority28_54.has_value(),"BCB target override needs component28 getter54");
        filter(candidates,[&](auto id){return *find(roster,id).priority28_54>=0;});
        // 3b9950 withdirection1: larger nonnegative priority comes first.
        sourceSort(candidates,0,int(candidates.size())-1,[&](auto a,auto b){return *find(roster,a).priority28_54>*find(roster,b).priority28_54;});
        if(!candidates.empty())selected=candidates.front();
    }
    if(actor.status60==2&&selected!=-1){
        auto candidates=basePool(roster,true);filter(candidates,[&](auto id){return id!=self;});
        selected=candidates.empty()?-1:candidates[draw(random,uint32_t(candidates.size()))];
    }
    CombatTargetAssignment out;out.target=actor.currentTarget;
    if(selected!=-1&&!combatTargetAssignmentEligible(find(roster,selected)))return out;
    out.accepted=true;out.target=selected;out.changed=selected!=actor.currentTarget;
    out.partyTargetChanged=out.changed&&selected!=-1&&team(find(roster,selected))==0;
    return out;
}
float combatTargetSurfaceGap(const CombatTargetFighter& self,const CombatTargetFighter& target){
    require(self.id>=0&&target.id>=0,"Distance query has no target");require(self.id!=target.id,"Distance query targets self");
    require(self.geometryRadius&&target.geometryRadius,"Distance requires resolved source geometry radii");
    const auto p=position(self),q=position(target);const float x=q.x-p.x,z=q.z-p.z;
    for(const auto& f:{self,target}){
        const auto v=position(f);finite(v.x,"Nonfinite distance X");finite(v.z,"Nonfinite distance Z");
        finite(*f.geometryRadius,"Nonfinite geometry radius");require(*f.geometryRadius>=0,"Negative geometry radius");
    }
    const float squared=x*x+z*z;const float center=std::sqrt(squared);
    const float first=center-*self.geometryRadius;const float result=first-*target.geometryRadius;
    finite(result,"Target surface gap overflows float");return result;
}
int32_t combatTargetProperty6(const std::optional<CombatActionProfile>& p){
    if(!p)return 0;const auto counts=profileCounts(*p);const bool a=counts[0]>0,b=counts[1]>0||counts[4]>0;
    return a?(b?2:0):(b?1:3); // Constructor386cc8..386d94, not a seventh category count.
}
std::array<uint32_t,3> combatTechniqueSelectionKey(uint8_t model,std::optional<uint16_t> weapon){
    require(model!=0,"Technique selection requires successfully loaded model");
    return {0,uint32_t((model&1)?model:model-1),weapon?uint32_t((*weapon>>7)&15):0u};
}
CombatActionProfile buildCombatActionProfile(const CombatTechniqueCatalog::Selection& selected){
    require(selected.defaults.has_value(),"Action profile requires resolved source command defaults");
    require(selected.actions.size()<=255,"Source available-action count exceeds byte range");
    for(auto command:*selected.defaults)require(command<=255,"Invalid source equipped command");
    constexpr std::array<int8_t,11> categories{0,1,-1,2,3,3,4,5,-1,-1,3};
    std::vector<const CombatTechniqueAction*> available;for(const auto& [id,action]:selected.actions){
        require(id==action.id&&id<=255,"Invalid source available action ID");available.push_back(&action);}
    CombatActionProfile profile;
    for(size_t i=0;i<available.size();++i){const auto& action=*available[i];const uint32_t id=action.id;
        const auto type=action.metadata[2];require(type<=255,"Invalid source action type");
        if(type==2||type==8||type==9)continue; //386968..386980.
        if(id!=14&&(id<25||id>=35))continue;
        require(!action.parameters.empty()&&action.parameters.front().index==0,"Action profile needs resolved parameter0 or explicit source fallback");
        if(id!=14){
            const auto& effects=action.parameters.front().effects;bool skipNext=false;
            for(size_t effect=0;effect<effects.size();effect+=2)skipNext|=(effects[effect]&0xfff)==0x53;
            if(skipNext)++i; //3869a4..386a00 alters the source outer enumeration.
            // 386a84..386ad0: start at slot ONE and branch past insertion
            // on a match. Continuations are not independent opener choices.
            const uint32_t command=((id%50)-25)+10*(id/50);bool continuation=false;
            for(size_t slot=1;slot<selected.defaults->size();++slot){const auto value=(*selected.defaults)[slot];
                if(value==255)break;if(value==command){continuation=true;break;}}
            if(continuation)continue;
        }
        if(type>=categories.size()||categories[type]<0)continue; //3863f0 returns-1.
        const int16_t resolved=type==6||type==7?-3:(id==14?-2:int16_t((id%50)-25));
        CombatActionProfileEntry entry{resolved,uint8_t(categories[type]),uint8_t(id),action.metadata[3]==1,0};
        //3863f8..4dc: only source categories2/5 accumulate support effects.
        if(entry.category==2||entry.category==5){const auto& effects=action.parameters.front().effects;
            for(size_t n=0;n<effects.size();n+=2){const auto code=uint8_t(effects[n]&0xfff);
                if(code==0x16||code==0x17)entry.supportMask|=1;
                else if(code==0x13)entry.supportMask|=0x3fe;
                else if(code>=10&&code<19)entry.supportMask|=uint16_t(1u<<(code-9));
            }
        }
        profile.entries.push_back(entry);
    }
    (void)profileCounts(profile);return profile;
}
int32_t combatTargetProperty7(const std::optional<CombatActionProfile>& p){return p&&profileCounts(*p)[3]>0?1:0;}
int32_t combatTargetSupportProperty(const std::optional<CombatActionProfile>& profile,uint32_t property,uint8_t slot,bool player){
    require(property>=12&&property<=15&&slot<2,"Unsupported profile support property/index");
    if(!profile)return 0;
    if(player&&property==14)return 1;
    if(player&&property==15)return 0x1ff;
    uint16_t mask=0;
    for(const auto& entry:profile->entries){
        if(slot==1&&entry.action==-3)continue;
        if(property>=14&&entry.restrictedTarget)continue;
        mask|=entry.supportMask;
    }
    return (property==12||property==14)?int32_t(mask&1):int32_t((mask>>1)&0x3ff);
}
int32_t combatTargetProperty17(bool hasProfile,float value,CombatIntegerRounding rounding){
    if(!hasProfile)return 0;finite(value,"Nonfinite action field2b4");double rounded=0;
    switch(rounding){
    case CombatIntegerRounding::TowardZero:rounded=std::trunc(double(value));break;
    case CombatIntegerRounding::TowardPositive:rounded=std::ceil(double(value));break;
    case CombatIntegerRounding::TowardNegative:rounded=std::floor(double(value));break;
    case CombatIntegerRounding::NearestEven:{const double lo=std::floor(double(value)),fraction=double(value)-lo;
        rounded=fraction<.5?lo:(fraction>.5?lo+1:(std::fmod(lo,2)==0?lo:lo+1));break;}
    default:throw std::invalid_argument("Unknown source integer rounding mode");}
    require(rounded>=INT32_MIN&&rounded<=INT32_MAX,"Action property17 conversion overflows");return int32_t(rounded);
}
CombatResolvedAction resolveCombatProfileAction(const std::optional<CombatActionProfile>& profile,
    int32_t selector,bool resolve,bool action44,CombatRandom* random){
    require(selector==103||selector==108,"Unresolved action-profile selector");
    if(!profile)return {};const auto counts=profileCounts(*profile);
    if(!resolve)return {selector,0};if(selector==108&&action44)return {-1,0};
    const auto count=selector==103?uint32_t(counts[3]):uint32_t(counts[0])+counts[1];
    if(!count)return {};auto ordinal=draw(random,count);
    for(const auto& entry:profile->entries)if(selector==103?entry.category==3:entry.category<=1){if(!ordinal)return {entry.action,entry.variant};--ordinal;}
    throw std::logic_error("Action profile count inconsistent");
}
CombatMovementRequest makeCombatMovementRequest(int32_t mode,float scalar,float degrees,
    CombatTargetId target,uint32_t flags,bool action94,bool hasPrior){
    require(mode>=0&&mode<5,"Movement source mode outside0..4");finite(scalar,"Nonfinite movement scalar");
    require(scalar>=0,"Negative movement scalar");finite(degrees,"Nonfinite movement angle");
    require(target>=0,"Movement target unresolved");
    const float radians=std::bit_cast<float>(uint32_t(0x3c8efa35))*degrees;finite(radians,"Movement angle overflow");
    return {target,mode==0?-1:mode,flags|(action94?8u:0u),scalar,radians,hasPrior,true};
}
}
