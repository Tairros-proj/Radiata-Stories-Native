#include "combat_resources.h"
#include "player_chain.h"
#include "combat_actor_properties.h"
#include <fstream>
#include <iomanip>
#include <set>
#include <stdexcept>

namespace radiata::frontend {
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
std::filesystem::path path(std::istream& in,bool optional=false){std::string value;
    require(bool(in>>std::quoted(value))&&!value.empty()&&value.size()<=256,"Invalid combat resource path");
    if(optional&&value=="-")return {};
    const std::filesystem::path result=value;require(!result.has_root_path(),"Absolute combat resource path");
    for(const auto& part:result){const auto s=part.generic_string();require(s!="."&&s!=".."&&!s.empty()&&s.find(':')==s.npos&&s.back()!='.'&&s.back()!=' ',"Unsafe combat resource path");}
    return result;
}
struct Loadout {uint32_t model=0,progressMode=0;std::optional<uint16_t> weapon;std::optional<std::array<uint32_t,5>> defaults;};
std::map<uint32_t,Loadout> loadouts(const AssetProfiles& assets){
    const std::string name="Config/combat-loadouts.txt";std::filesystem::path file;
    try{file=assets.resolve(name).path;}
    catch(const std::runtime_error& e){if(std::string(e.what())=="Missing asset: "+name)return {};throw;}
    require(std::filesystem::file_size(file)<=1024*1024,"Combat loadouts exceed budget");
    std::ifstream in(file);std::string magic;uint32_t count=0;
    require(bool(in>>magic>>count)&&magic=="RADIATA_COMBAT_LOADOUTS_V1"&&count>0&&count<=256,"Invalid combat loadouts");
    std::map<uint32_t,Loadout> result;
    for(uint32_t i=0;i<count;++i){uint32_t id=0;int32_t weapon=0;Loadout value;
        require(bool(in>>id>>value.model>>weapon>>value.progressMode)&&id>0&&id<0x1000000&&value.model>0&&value.model<256&&
                weapon>=-1&&weapon<=65535&&value.progressMode<=2,"Invalid native combat loadout");
        if(weapon>=0)value.weapon=uint16_t(weapon);
        if(value.progressMode==2){value.defaults.emplace();for(auto& command:*value.defaults)
            require(bool(in>>command)&&command<=255,"Invalid combat progress command");}
        require(result.emplace(id,value).second,"Duplicate combat loadout");
    }
    require(!(in>>magic),"Trailing combat loadout data");return result;
}
}
PlayerChain::PlayerChain(const AssetProfiles& assets,unsigned actor){
    const auto slots=loadouts(assets).at(actor).defaults.value();
    scene::CombatStrikeCatalog strikes(assets.resolve("Config/combat-strikes.txt").path);
    auto link=[&](unsigned command,unsigned next){
        require(command<10,"Unsupported normal attack slot");
        Link row;row.clip=25+command;
        // The escort's group 3 costume bank and the original weapon bank
        // share these strike controls (verified against both disc members).
        const auto key="combat/"+std::to_string(actor)+"/3/1/"+std::to_string(row.clip);
        for(const auto& event:strikes.schedule(key).events){
            using Kind=scene::CombatStrikeKind;
            if(event.kind==Kind::SetParameter)row.open=event.frame;
            if(event.kind==Kind::ClearGeometry)row.close=event.frame;
            if(event.kind==Kind::Control3&&next!=255&&event.parameter==next)branch=event.frame;
        }
        require(row.open&&row.close>row.open,"Invalid normal attack strike window");
        return row;
    };
    first=link(slots[0],slots[1]);second=link(slots[1],255);
    require(branch>first.close,"Missing normal attack continuation");
}
CombatResources::CombatResources(const std::filesystem::path& catalog){
    require(std::filesystem::file_size(catalog)<=1024*1024,"Combat resource catalog exceeds budget");
    std::ifstream in(catalog);std::string magic;uint64_t maps,actors;
    require(bool(in>>magic>>maps>>actors)&&(magic=="RADIATA_COMBAT_RESOURCES_V1"||magic=="RADIATA_COMBAT_RESOURCES_V2"||magic=="RADIATA_COMBAT_RESOURCES_V3")&&maps>0&&maps<=1000&&actors>0&&actors<=1024,"Invalid combat resource catalog");
    const bool visuals=magic!="RADIATA_COMBAT_RESOURCES_V1",boundary=magic=="RADIATA_COMBAT_RESOURCES_V3";
    stats_=path(in);
    for(uint64_t i=0;i<maps;++i){uint32_t id;require(bool(in>>magic>>id)&&magic=="map"&&id<1000,"Invalid combat map identity");
        Map map{path(in),path(in),{}, {}};if(visuals)map.visuals=path(in,true);if(boundary)map.boundary=path(in,true);
        require(maps_.emplace(id,std::move(map)).second,"Duplicate combat map");}
    for(uint64_t i=0;i<actors;++i){uint32_t id;require(bool(in>>magic>>id)&&magic=="actor"&&id>0&&id<0x1000000,"Invalid combat actor identity");
        Fighter fighter{path(in),path(in,true)};require(fighters_.emplace(id,std::move(fighter)).second,"Duplicate combat actor");}
    require(!(in>>magic),"Trailing combat resource catalog data");
}
std::optional<CombatResources> CombatResources::optional(const AssetProfiles& assets){
    std::filesystem::path file;
    try{file=assets.resolve("Config/combat-resources.txt").path;}
    catch(const std::runtime_error& e){if(std::string(e.what())=="Missing asset: Config/combat-resources.txt")return std::nullopt;throw;}
    return CombatResources(file);
}
bool CombatResources::coversRoster(const BattleHandoff& handoff)const{
    if(!maps_.contains(handoff.map)||handoff.participants.empty())return false;
    for(const auto& p:handoff.participants)if(!fighters_.contains(p.actor))return false;
    return true;
}
PreparedCombatResources CombatResources::prepare(const AssetProfiles& assets,const BattleHandoff& handoff)const{
    const auto map=maps_.find(handoff.map);require(map!=maps_.end(),"No native resources for battle map");
    require(!handoff.participants.empty()&&handoff.participants.size()<=256,"Invalid prepared combat roster");
    PreparedCombatResources result;result.handoff=handoff;
    try{result.speechConditions.emplace(assets.resolve("Config/combat-speech-conditions.txt").path);}
    catch(const std::runtime_error& e){if(std::string_view(e.what())!="Missing asset: Config/combat-speech-conditions.txt")throw;}
    result.map=std::make_unique<scene::Scene>(assets.resolve(map->second.scene).path);
    result.textureCatalog=assets.resolve(map->second.textures).path;
    if(!map->second.boundary.empty())result.boundary=std::make_unique<scene::CombatMapBoundary>(assets.resolve(map->second.boundary).path);
    std::filesystem::path policyPath;
    try{policyPath=assets.resolve("Config/combat-action-policy.txt").path;}
    catch(const std::runtime_error& e){if(std::string(e.what())!="Missing asset: Config/combat-action-policy.txt")throw;}
    if(!policyPath.empty())result.actionPolicy=std::make_unique<scene::CombatActionPolicy>(policyPath);
    std::filesystem::path strikePath;
    try{strikePath=assets.resolve("Config/combat-strikes.txt").path;}
    catch(const std::runtime_error& e){if(std::string(e.what())!="Missing asset: Config/combat-strikes.txt")throw;}
    if(!strikePath.empty())result.strikes=std::make_unique<scene::CombatStrikeCatalog>(strikePath);
    if(!handoff.conditions.empty()){
        std::vector<scene::CombatFinishRule> rules;
        for(const auto& c:handoff.conditions)rules.push_back({c.slot,c.preset,c.parameter});
        result.completion=std::make_unique<scene::CombatCompletion>(std::move(rules));
    }
    result.statsCatalog=assets.resolve(stats_).path;
    const scene::CombatStatsCatalog stats(result.statsCatalog);
    const auto actionLoadouts=loadouts(assets);
    std::optional<CombatActorProperties> actorProperties;
    std::filesystem::path propertyPath;
    try{propertyPath=assets.resolve("Config/combat-actor-properties.txt").path;}
    catch(const std::runtime_error& e){if(std::string(e.what())!="Missing asset: Config/combat-actor-properties.txt")throw;}
    if(!propertyPath.empty())actorProperties.emplace(propertyPath);
    require(!actorProperties||!actionLoadouts.empty(),"Combat actor properties require explicit model loadouts");
    std::optional<scene::CombatGeometryCatalog> geometry;
    std::filesystem::path geometryPath;
    try{geometryPath=assets.resolve("Config/combat-geometry.txt").path;}
    catch(const std::runtime_error& e){if(std::string(e.what())!="Missing asset: Config/combat-geometry.txt")throw;}
    if(!geometryPath.empty())geometry.emplace(geometryPath);
    require(!geometry||!actionLoadouts.empty(),"Combat geometry requires explicit model loadouts");
    std::optional<scene::CombatTravelSettings> travel;
    std::filesystem::path travelPath;
    try{travelPath=assets.resolve("Config/combat-travel-settings.txt").path;}
    catch(const std::runtime_error& e){if(std::string(e.what())!="Missing asset: Config/combat-travel-settings.txt")throw;}
    if(!travelPath.empty())travel.emplace(travelPath);
    require(!travel||!actionLoadouts.empty(),"Combat travel requires explicit model loadouts");
    for(const auto& actor:handoff.participants){
        require(!result.fighters.contains(actor.actor)&&actor.team<=15,"Duplicate/invalid prepared fighter");
        const auto entry=fighters_.find(actor.actor);require(entry!=fighters_.end(),"No native resources for battle fighter");
        PreparedCombatFighter fighter;fighter.effective=stats.effective(actor.actor);
        require(actor.order[5]>=0,"Negative combat order flags");
        fighter.initialOrderFlags=scene::combatBuildOrderFlags(actor.team,actor.leader,uint32_t(actor.order[5]));
        fighter.preventsHpDamage=scene::combatOrderPreventsHpDamage(fighter.initialOrderFlags);
        fighter.techniques=std::make_unique<scene::CombatTechniqueCatalog>(assets.resolve(entry->second.techniques).path);
        if(!actionLoadouts.empty()){
            const auto found=actionLoadouts.find(actor.actor);require(found!=actionLoadouts.end(),"Missing fighter action loadout");
            const auto& selected=found->second;
            if(actorProperties)fighter.scriptReactionClass=actorProperties->reactionClass(actor.actor,selected.model);
            fighter.selectedTechniques=fighter.techniques->select(scene::combatTechniqueSelectionKey(uint8_t(selected.model),selected.weapon),selected.defaults);
            require(fighter.selectedTechniques->defaults.has_value()==(selected.progressMode!=1),"Unresolved/mismatched combat progress-default policy");
            if(fighter.selectedTechniques->defaults)fighter.actionProfile=scene::buildCombatActionProfile(*fighter.selectedTechniques);
            if(geometry)fighter.geometry=geometry->geometry(actor.actor,selected.model);
            if(travel){fighter.travel=travel->profile(actor.actor,selected.model);
                fighter.facingTranslationTolerance=travel->facingTolerance(actor.actor,selected.model);}
        }
        if(!entry->second.behavior.empty())fighter.behavior=std::make_unique<scene::CombatBehavior>(assets.resolve(entry->second.behavior).path);
        const auto& s=fighter.effective;require(s.volty<=100,"Invalid equipped Volty value");
        result.state.actors.emplace(actor.actor,scene::CombatActorStats{s.currentHp,s.maxHp,int32_t(s.volty)});
        result.fighters.emplace(actor.actor,std::move(fighter));}
    // An encounter with no overrides still needs roster invariants checked.
    scene::CombatSetup(handoff.initialization).apply(result.state);
    if(!map->second.visuals.empty()){
        result.visuals=std::make_unique<CombatVisuals>(assets,map->second.visuals);
        for(const auto& actor:handoff.participants){const auto model=result.visuals->spawnedModel(actor.actor);
            require(model.has_value(),"Combat participant has no visual spawn");
            if(!actionLoadouts.empty())require(*model==actionLoadouts.at(actor.actor).model,"Combat action and spawned visual models disagree");}
    }
    return result;
}
}
