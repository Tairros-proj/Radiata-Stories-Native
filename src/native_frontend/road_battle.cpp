#include "road_battle.h"
#include "field_bag.h"
#include "costume.h"
#include "road_contact.h"
#include "world_materials.h"
#include "combat_entry.h"
#include "combat_travel.h"
#include "combat_steering.h"
#include <fstream>
#include <format>
#include <iomanip>
#include <algorithm>
#include <cmath>
#include <iostream>
namespace radiata::frontend {
namespace {
using V=scene::Vec3;
// 29bb08 -> 2b30a0: normal, unblocked ground owner.
constexpr scene::CombatGroundImpulseContext grounded{1,1,0,false};
using namespace PadButton;
void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
float dist(V a,V b){return std::hypot(b[0]-a[0],b[2]-a[2]);}
float angle(V a,V b){return std::atan2(b[0]-a[0],b[2]-a[2]);}
float diff(float x,float y){return std::remainder(y-x,6.283185307f);}
using PartyPacks=std::vector<std::filesystem::path>;
PartyPacks partyPacks(const FieldSave& save,bool challenge,const AssetProfiles& assets,
                      std::map<unsigned,RoadCalls::Call>& summons,const PartyForms& forms){
    PartyPacks result;
    if(!challenge)for(auto id:save.companions){
        // The four story actors are resident in both original arenas.
        if(id==2||id==3||id==68)continue;
        check(id>1&&id<=304&&result.size()<3,"Invalid recruit");
        if(auto form=forms.selected(save,id))result.push_back(form->pack());
        else result.emplace_back(std::format("Combat/Party/{:04}",id));
    }
    if(!challenge&&!save.companions.empty()){
        std::ifstream in(assets.resolve("Config/party-summons.txt").path);
        unsigned count;
        std::string tag;
        check(bool(in>>tag>>count)&&tag=="RADIATA_PARTY_SUMMONS_V1"&&count<=32,"Invalid companion summons");
        while(count--){
            unsigned caller,n;
            RoadCalls::Call c{};
            check(bool(in>>caller>>c.clip>>c.duration>>c.helper>>c.cap>>c.entryClip>>c.entryDuration
                       >>c.firstMarker>>c.pastMarker>>n)&&caller>1&&caller<=304&&c.clip>=25&&c.clip<=34&&
                  c.duration&&c.duration<65536&&c.helper>=1000&&c.helper<2000&&c.cap>2&&c.cap<=4&&
                  c.entryClip==1&&c.entryDuration&&c.entryDuration<65536&&c.firstMarker&&
                  c.pastMarker>c.firstMarker&&c.pastMarker-c.firstMarker<=32&&n&&n<=16,"Invalid companion call");
            while(n--){
                unsigned frame;
                check(bool(in>>frame)&&frame<c.duration&&(c.frames.empty()||frame>c.frames.back()),"Invalid call marker");
                c.frames.push_back(frame);
            }
            if(std::find(save.companions.begin(),save.companions.end(),caller)==save.companions.end())continue;
            check(summons.emplace(caller,c).second,"Duplicate companion caller");
            result.emplace_back(std::format("Combat/Summons/{:04}",c.helper));
        }
        check(!(in>>tag),"Trailing companion call data");
    }
    return result;
}
PartyPacks gearPacks(const FieldGear& gear,const FieldGear::Slots& slots){
    PartyPacks result;
    for(unsigned i=0;i<2;++i)if(slots[i]!=gear.base()[i])
        result.emplace_back(std::format("Combat/Gear/{:04}",slots[i]));
    return result;
}
scene::Scene arena(const AssetProfiles& assets,bool challenge,const PartyPacks& packs,const PartyPacks& outfit){
    scene::Scene world(assets.resolve(challenge?"Scenes/Duel/scene.rscene":"Scenes/RoadBattle/scene.rscene").path);
    for(const auto& path:packs)world.appendActor(scene::Scene(assets.resolve(path/"rig.rscene").path));
    for(const auto& path:outfit){
        scene::Scene gear(assets.resolve(path/"rig.rscene").path);
        if(gear.nodes.at(0).name=="Actor/1:2001")Costume::wear(world,std::move(gear));
        else world.appendActor(std::move(gear));
    }
    scene::enableOpaqueSubmeshDepth(world);return world;
}
gpu::TextureAssets arenaArt(const AssetProfiles& a,bool challenge,const PartyPacks& packs,const PartyPacks& outfit){
    auto resolve=[&a](auto& path){auto f=a.resolve(path);return gpu::TextureAssets::File{f.path,f.original};};
    gpu::TextureAssets atlas(a.resolve(challenge?"Config/duel-scene-textures.txt":"Config/roadbattle-scene-textures.txt").path,resolve);
    for(const auto& path:packs)atlas.append(gpu::TextureAssets(a.resolve(path/"textures.txt").path,resolve));
    for(const auto& path:outfit)atlas.append(gpu::TextureAssets(a.resolve(path/"textures.txt").path,resolve));
    return atlas;
}
}
std::set<std::string> RoadBattle::motionOwners(const RoadEncounter& encounter,const FieldSave& save,
                                                const RoadCalls& calls,uint32_t roll){
    std::set<std::string> owners{"Actor/1:0"};
    // Recruits, equipment and allied summons have independent banks. Select
    // whole owners here, not a subset of attacks: recoil, victory poses and
    // style-specific item animations must stay available to each instance.
    if(!encounter.challenger)for(auto actor:save.companions)
        owners.insert(std::format("Actor/{}:0",actor));
    std::map<unsigned,unsigned> counts;
    for(const auto& e:encounter.enemies){
        check(e.divisor&&e.chance<=100,"Invalid formation probability");
        if((roll/e.divisor)%100>=e.chance)continue;
        ++counts[e.id];
    }
    for(auto [id,n]:counts){
        // A call reuses this enemy's species but needs fresh slots after
        // earlier copies die. Reserve the complete call bank up front.
        if(const auto* rule=calls.find(id))n=std::max(n,rule->cap);
        for(unsigned i=0;i<n;++i)owners.insert(std::format("Actor/{}:{}",id,100+i));
    }
    return owners;
}
RoadBattle::RoadBattle(const AssetProfiles& a,const std::filesystem::path& shader,std::shared_ptr<gpu::PresentationMailbox> mailbox,
    const RoadEncounter& encounter,FieldSave save,const GameSettings& settings,uint32_t seed,StoryScene* outgoing,bool preparing):
    save_(std::move(save)),challenger_(encounter.challenger),medicine_(a),theft_(a),rng_(seed),damageRandom_(seed),sound_(SceneAudio::load(a,"Config/roadbattle-audio.txt")),attacks_(a),
    vocals_(a,settings.get("voices")!=2),voicesEnabled_(settings.get("voices")!=2),
    chain_(a,1),winEvent_(a),lossEvent_(a),gear_(a),bagCatalog_(a),loadout_(gear_.current(save_)),equipmentDelta_(gear_.adjustment(loadout_)),
    partyPacks_(partyPacks(save_,challenge(),a,summons_,gear_.forms)),gearPacks_(gearPacks(gear_,loadout_)),world_(arena(a,challenge(),partyPacks_,gearPacks_)),
    marker_(a,world_),effects_(a,world_,challenge()?"Config/duel-effects.txt":"Config/roadbattle-effects.txt",
                              challenge()?"Config/duel-casts.txt":"Config/roadbattle-casts.txt"),
    geometry_(a,world_,challenge(),partyPacks_,gear_.forms.models(save_)),anim_(world_),equipment_(world_,anim_),faces_(world_),
    shadows_(world_,a.resolve(challenge()?"Config/duel-shadows.txt":"Config/roadbattle-shadows.txt").path),
    dynamics_(world_,a.resolve(challenge()?"Config/duel-dynamics.txt":"Config/roadbattle-dynamics.txt").path),
    environment_(world_,a.resolve(challenge()?"Config/duel-environment.txt":"Config/roadbattle-environment.txt").path),
    artwork_(arenaArt(a,challenge(),partyPacks_,gearPacks_)),renderer_(world_,artwork_,shader,640,448,std::move(mailbox)),calls_(a),
    counter_(a.resolve("Config/training-counter.txt").path),
    transitions_(a.resolve("Config/combat-action-policy.txt").path){
    std::ifstream hostile(a.resolve("Config/roadbattle-decisions.txt").path);
    std::ifstream party(a.resolve("Config/party-decisions.txt").path);
    std::ifstream options(a.resolve("Config/roadbattle-options.txt").path);
    decisions_.load(hostile,party,options);
    std::ifstream mine(a.resolve("Config/boss-decisions.txt").path);
    bosses_.load(mine);
    std::ifstream ailments(a.resolve("Config/battle-conditions.txt").path);
    conditions_=RoadConditions::load(ailments);
    escapable_=encounter.flag&&!challenge();
    const unsigned map=encounter.arena;
    check(map&&map<=9999,"Invalid field battle stage");
    world_.find("Map/"+std::to_string(map));
    walls_=std::make_unique<scene::CombatMapBoundary>(a.resolve(std::format("Combat/Maps/map-{:04}.rboundary",map)).path);
    scenery_.emplace(world_,a.resolve(std::format("Combat/Maps/map-{:04}.rvisibility",map)).path);
    bindActorModels(a,challenge()?"Config/duel-models.txt":"Config/roadbattle-models.txt",anim_);
    // Formation selection is the first field-battle RNG draw. Share that
    // exact roll with spawn; the loader must not consume another draw.
    const auto roll=rng_();
    const auto owners=motionOwners(encounter,save_,calls_,roll);
    size_t bytes=0;
    bindActorMotions(a,challenge()?"Config/duel-cast-motions.txt":"Config/roadbattle-cast-motions.txt",anim_,bytes,owners);
    equipment_.load(a.resolve(challenge()?"Config/duel-equipment.txt":"Config/roadbattle-equipment.txt").path);
    if(loadout_[0]!=gear_.base()[0]){
        bindActorModels(a,gearPacks_.front()/"models.txt",anim_);
        equipment_.load(a.resolve(gearPacks_.front()/"equipment.txt").path);
    }
    anim_.aim().load(a.resolve(challenge()?"Config/duel-aim.txt":"Config/roadbattle-aim.txt").path);
    faces_.resolver([this](const auto& id){return world_.nodes[anim_.poseOwner(world_.find(id))].name;});
    faces_.load(a.resolve(challenge()?"Config/duel-faces.txt":"Config/roadbattle-faces.txt").path);
    for(auto& path:partyPacks_){
        bindActorModels(a,path/"models.txt",anim_);
        bindActorMotions(a,path/"motions.txt",anim_,bytes);
        equipment_.load(a.resolve(path/"equipment.txt").path);
        anim_.aim().load(a.resolve(path/"aim.txt").path);
        faces_.load(a.resolve(path/"faces.txt").path);
        shadows_.addCasters(a.resolve(path/"shadows.txt").path);
        dynamics_.load(a.resolve(path/"dynamics.txt").path);
    }
    anim_.timeline(0,0,0);
    for(size_t i=0;i<world_.nodes.size();++i){
        const auto& n=world_.nodes[i];if(n.parent>=0)continue;
        if(n.name.starts_with("Map/"))anim_.enable(0,i,n.name=="Map/"+std::to_string(map));
        if(n.name.starts_with("Actor/"))anim_.enable(0,i,false);
    }
    camera_=world_.find("StoryCamera");
    unsigned n;std::string magic;
    auto& stats=fighters_;
    std::ifstream fighters(a.resolve("Config/roadbattle-fighters.txt").path);
    check(bool(fighters>>magic>>n)&&magic=="RADIATA_ROAD_FIGHTERS_V3"&&n&&n<=512,"Invalid road party");
    while(n--){
        Fighter f{};
        check(bool(fighters>>f.actor>>f.instance>>f.model>>f.slot>>f.maxHp>>f.first>>f.last>>f.second>>f.finish>>f.alternate
             >>f.level>>f.strength>>f.defense>>f.evade>>f.luck>>f.coins>>f.xp>>f.item>>f.qty>>f.drop>>f.projectile>>f.other),
             "Incomplete fighter record");
        for(unsigned hand=0;hand<2;++hand){
            unsigned count,previous=hand?f.second:f.first;
            check(bool(fighters>>count)&&count<16&&(!(count%2)||(hand?f.other:f.projectile)),"Invalid strike count");
            while(count--){
                unsigned age;
                check(bool(fighters>>age)&&age>previous&&age<65536,"Invalid shot sequence");
                f.repeat[hand].push_back(age);
                previous=age;
            }
        }
        {
            check(bool(fighters>>std::quoted(f.hurtNode)>>f.radius)&&
                  (f.instance||(f.radius>0&&f.radius<=1024&&!f.hurtNode.empty())),"Invalid combat hit anchor");
            for(auto& v:f.hurtCenter)check(bool(fighters>>v)&&std::isfinite(v)&&std::abs(v)<10000,"Invalid target offset");
            for(auto& volume:f.volumes)volume.read(fighters);
        }
        check(bool(fighters>>std::quoted(f.name)),"Missing fighter name");
        if(!challenge()&&!f.instance)if(auto form=gear_.forms.selected(save_,f.actor)){
            check(f.model==form->dayModel&&gear_.base(f.actor)[0]==form->weapon&&
                  gear_.base(f.actor)[1]==form->dayArmor,"Mismatched party form");
            f.name=form->name;f.model=form->model;f.slot=form->slot;
            f.hurtNode=form->hurtNode;f.radius=form->radius;f.hurtCenter=form->center;
            winEvent_.setPose(f.actor,f.slot,form->victory,form->jumps);
        }
        const auto prefix="combat/"+std::to_string(f.key())+"/3/"+std::to_string(f.slot)+"/";
        f.recoil=anim_.motionDuration(prefix+"24").has_value();
        f.reverseRecoil=anim_.motionDuration(prefix+"74").has_value();
        check(f.maxHp&&f.maxHp<=999999&&f.last>=f.first&&f.finish>=f.second&&
             stats.emplace(f.key(),f).second,"Invalid battle fighter");
    }
    RoadPassives::read(fighters,stats);
    playerRecoveryTicks_=readRoadFalls(fighters,stats);
    style_.load(a,gear_.records().at(loadout_[0]).bits,chain_,geometry_,gear_.chain(save_),
        [&](unsigned slot,unsigned clip,const std::string& file){
            const auto path=a.resolve(file).path;
            check(std::filesystem::file_size(path)<=32*1024*1024,"Excessive weapon motion");
            scene::Scene motion(path);
            anim_.bindMotion(std::format("combat/1/3/{}/{}",slot,clip),world_.find("Actor/1:0"),
                motion,motion.find("MoveBox@1"),world_.find("Actor/1:0/Model/3"));
        });
    if(!style_.moves.empty()){
        auto& f=stats.at(1);
        const auto& windows=style_.moves.at(f.alternate).windows;
        f.first=chain_.first.open;f.last=chain_.first.close;
        f.second=windows.front().open;f.finish=windows.back().close;
    }
    std::ifstream strikes(a.resolve("Config/roadbattle-strikes.txt").path);
    loadStrikes(strikes,owners);
    for(const auto& [id,move]:style_.moves){
        // Give learned attacks the same per-motion cursor as resident
        // attacks. The two sources overlap for the starter chain.
        const auto key=std::format("combat/1/3/{}/{}",style_.slot==1?5:style_.slot,id);
        for(const auto& cue:move.cues)if(cue.bank&&sound_->hasEffect(cue.bank,cue.id))
            vocals_.bind(key,cue.age,cue.bank,cue.id,cue.gain);
        auto& strike=strikes_[{1,id}];
        strike.open=move.windows.front().open;strike.close=move.windows.back().close;
        strike.volumes=move.volumes;
        strike.projectile=move.projectile;
    }
    partyMoves_.load(a.resolve("Config/party-actions.txt").path,strikes_);
    {
        std::ifstream homing(a.resolve("Config/party-homing.txt").path);
        loadHoming(homing);
    }
    bodies_.reserve(stats.size()+2*summons_.size()); // Keep attacker/target references stable through a call.
    std::ifstream points(a.resolve("Config/roadbattle-spawns.txt").path);
    check(bool(points>>magic>>n)&&magic=="RADIATA_ROAD_SPAWNS_V1"&&n&&n<=1024,"Invalid battle spawn table");
    auto& spawns=markers_;
    while(n--){
        unsigned area,k;scene::FieldEntry e;
        check(bool(points>>area>>k>>e.position[0]>>e.position[1]>>e.position[2]>>e.yaw),"Invalid formation");
        if(area==map)check(spawns.emplace(k,e).second,"Duplicate fighter position");
    }
    std::ifstream progression(a.resolve("Config/roadbattle-hud.txt").path);
    growth_=std::make_unique<PartyGrowth>(progression);
    auto spawn=[&](unsigned key,unsigned marker,bool ally){
        const auto& f=stats.at(key);auto e=spawns.at(marker);
        Body b{};b.info=f;b.pos=e.position;b.yaw=e.yaw;
        if(!ally&&f.actor<=304)b.theft.personal=theft_.personal(f.actor,medicine_,damageRandom_);
        const auto& initial=conditions_.at(f.actor);
        b.conditions=ally?initial.trained(save_.progress.counters,f.actor):initial;
        const auto conditional=b.conditions.statChange(save_.progress.clock[1]);
        b.info.passives.autoCure+=b.conditions.delta(0x37);
        b.info.passives.displacementResistance+=b.conditions.delta(0x4d);
        b.info.maxHp+=b.conditions.delta(0x6c);
        b.info.strength+=conditional[0];b.info.defense+=conditional[1];
        b.info.evade+=conditional[2];b.info.luck+=conditional[3];
        const auto* form=ally?gear_.forms.selected(save_,f.actor):nullptr;
        auto slots=gear_.base(f.actor);
        if(form)slots[1]=form->armor;
        auto kit=ally&&f.actor==1?equipmentDelta_:gear_.bonus(slots,f.actor);
        if(form){
            // Like Jack, the fighter's base stats already include day gear.
            const auto before=gear_.bonus(gear_.base(f.actor),f.actor);
            for(unsigned i=0;i<4;++i)kit.stats[i]-=before.stats[i];
            kit.hp-=before.hp;kit.regen-=before.regen;
        }
        b.live.stats.attackElement=kit.attack;
        b.live.stats.defenseElement=kit.defense;
        b.magicHaste=kit.value(0x203b);b.miracleHaste=kit.value(0x203c);
        b.moveBonus=std::min(50u,kit.value(0x2039));
        b.cleanses=kit.effects.contains(0x2076);
        if(ally)partyEffects_.add(kit);
        if(ally&&(f.actor==1||form)){
            b.info.strength+=kit.stats[0];b.info.defense+=kit.stats[1];
            b.info.evade+=kit.stats[2];b.info.luck+=kit.stats[3];
            b.info.maxHp+=kit.hp;
            b.info.passives.autoCure+=kit.regen;
            b.conditions.resist=kit.resist;
            b.conditions.weaponEffect=kit.proc;
            b.conditions.weaponPower=kit.power;
            for(unsigned i=1;i<=10;++i)if(kit.resist[i]==100)b.conditions.permanentImmunity|=1u<<i;
        }
        if(ally)b.conditions.apply(save_.progress.ailment(f.actor));
        if(!ally&&challenge()){
            const auto* duel=decisions_.partner(f.actor,1,1,true);
            check(duel,"Unresolved resident combat selector");
            for(auto clip:duel->strikes){
                check(strikes_.contains({f.actionPage(),clip}),"Missing duel strike");
                attacks_.technique(f.actor,clip);
            }
        }else if(!ally&&!decisions_.hostile(f.actor)&&!bosses_.find(f.actor))b.cooldown=15+rng_()%24;
        b.node=world_.find("Actor/"+std::to_string(f.actor)+":"+std::to_string(f.instance));
        if(ally&&!f.hurtNode.empty())
            b.hurt=world_.find(world_.nodes[b.node].name+"/Model/"+std::to_string(f.model)+"/"+f.hurtNode);
        b.live.hp=b.live.stats.maxHp=f.maxHp;
        if(ally){
            auto& s=save_.campaign.actors[f.actor];
            const auto gains=growth_->at(f.actor,save_.progress.counters[PartyGrowth::key(f.actor)]);
            b.info.level=gains.level;
            b.info.strength+=gains.stats[0];b.info.defense+=gains.stats[1];
            b.info.evade+=gains.stats[2];b.info.luck+=gains.stats[3];
            b.info.strength+=save_.progress.boost(f.actor,0);b.info.defense+=save_.progress.boost(f.actor,1);
            b.info.evade+=save_.progress.boost(f.actor,2);b.info.luck+=save_.progress.boost(f.actor,3);
            b.info.maxHp+=save_.progress.boost(f.actor,4);
            const int cap=int(std::min(9999u,b.info.maxHp+gains.hp));
            if(s.maxHp<=0)s={cap,cap,0};
            s.maxHp=cap;s.hp=std::clamp(s.hp,0,cap);
            b.live.stats.maxHp=s.maxHp;b.live.hp=s.hp;b.live.volty.meter=s.volty;
        }
        anim_.selectModel(0,b.node,f.model);anim_.enable(0,b.node,true);
        const unsigned category=equipment_.bound(b.node,4)?4:1;
        if(equipment_.bound(b.node,category))equipment_.show(0,b.node,category);
        play(b,1);bodies_.push_back(std::move(b));
    };
    spawn(1,150,true);
    if(!challenge())for(auto id:save_.companions)spawn(id,unsigned(150+bodies_.size()),true);
    partySize_=bodies_.size();
    reserveSummons(a);
    allies_=bodies_.size();
    std::map<unsigned,unsigned> counts;
    for(const auto& e:encounter.enemies){
        if((roll/e.divisor)%100>=e.chance)continue;
        const auto id=e.id|((100+counts[e.id]++)<<16);
        check(stats.contains(id),"Missing encounter variant");spawn(id,e.marker,false);
        if(e.leader&&!enemyVoltyOwner_)enemyVoltyOwner_=bodies_.size()-1;
    }
    check(bodies_.size()>allies_,"Empty hostile group");
    if(gear_.ambush(encounter.actor,encounter.rearAngle,partyEffects_.avoidAmbush,0)){
        // 3a5b38..3a5bdc excludes the controlled actor. The remaining
        // allies start disoriented; don't change enemy count or HP.
        for(size_t i=1;i<partySize_;++i)bodies_[i].yaw=std::uniform_real_distribution<float>(0,6.283185307f)(rng_);
    }
    for(size_t i=0;i<bodies_.size();++i)bodies_[i].target=target(i);
    orbit_=angle(bodies_[0].pos,bodies_[bodies_[0].target].pos);
    hud_=std::make_unique<CombatHud>(a,bodies_[0].live);
    status_=std::make_unique<RoadStatus>(a);
    if(!challenge())for(auto id:save_.companions)if(auto form=gear_.forms.selected(save_,id))
        status_->setForm(id,form->name,form->portrait(a));
    orders_.load(a);
    links_.load(a);
    for(size_t i=1;i<partySize_;++i){
        const auto& b=bodies_[i];
        const auto it=orders_.blasts.find(b.info.actor);
        if(it==orders_.blasts.end())continue;
        const auto& blast=it->second;
        const auto path=a.resolve(blast.path).path;
        check(std::filesystem::file_size(path)<=32*1024*1024,"Excessive Volty motion");
        scene::Scene motion(path);
        const auto model=world_.find(std::format("Actor/{}:0/Model/{}",b.info.actor,b.info.model));
        anim_.bindMotion(blast.motion(),b.node,motion,motion.find("MoveBox@1"),model);
    }
    std::vector<CombatDialogue::Member> members;
    for(size_t i=0;i<partySize_;++i){
        auto& b=bodies_[i];
        const auto h=uint32_t(i+1);
        members.push_back({h,b.info.actor,b.info.model,b.node,gear_.forms.has(b.info.actor)});
        speakers_.push_back({h,b.live.hp,b.live.stats.maxHp});
    }
    gpu::TextureAssets font(a.resolve("Config/roadbattle-textures.txt").path,[&a](auto& path){
        auto f=a.resolve(path);return gpu::TextureAssets::File{f.path,f.original};
    },gpu::TextureAssets::Storage::Streamed);
    dialogue_=std::make_unique<CombatDialogue>(a,font,world_,anim_,members,settings.get("voices"));
    // Only one map theme can play; keep both possible result stings ready
    // so an outcome never needs the other maps' music or a first-time load.
    if(!challenge())lossEvent_.preload(*sound_);
    sound_->prepare(1,winEvent_.music,winEvent_.volume);
    sound_->prepare(0,encounter.music,25000);
    if(outgoing)takeEntry(*outgoing,0,seed,true);
    else if(!preparing)sound_->start(0);
    pose();
    std::cout<<"road_battle map="<<map<<" encounter="<<encounter.formation<<" team="<<partySize_<<" enemies="<<bodies_.size()-allies_<<'\n';
}
void RoadBattle::takeEntry(StoryScene& story,double elapsed,uint32_t seed,bool playCue){
    story.retainForTransition(renderer_);
    entryTick_=std::clamp(elapsed,0.,double(scene::CombatEntry::build));
    entryAngle_=scene::CombatEntry::sweepAngle(seed);
    if(playCue)sound_->effect(0,99,112,64,0);
}
size_t RoadBattle::target(size_t i,float yaw,bool steer)const{
    size_t best=i;float score=1e9f;
    const auto& status=bodies_[i].conditions;
    // Reconsider one random friend or foe per confusion interval. Repeated
    // range probes in the same tick must return the same intended target.
    if(status.has(RoadConditions::Confuse)){
        auto pick=(status.elapsed/90+unsigned(i)*7u)%unsigned(bodies_.size());
        for(size_t n=0;n<bodies_.size();++n){
            const size_t j=(pick+n)%bodies_.size();
            if(j!=i&&bodies_[j].live.hp&&!bodies_[j].fade)return j;
        }
        return i;
    }
    for(size_t j=0;j<bodies_.size();++j){
        if((i<allies_)==(j<allies_)||!bodies_[j].live.hp||bodies_[j].fade||bodies_[j].orders.hiding)continue;
        if(bodies_[j].orders.order==4&&bodies_[j].orders.on==i)return j;
        const auto a=bodies_[i].pos,b=bodies_[j].pos;
        float cost=dist(a,b)+(steer?180*std::abs(diff(yaw,angle(a,b))):0);
        if(cost<score){best=j;score=cost;}
    }
    return best;
}
void RoadBattle::play(Body& b,unsigned id,bool loop){
    if(loop&&b.clip==id)return;
    const auto slot=b.info.key()==1&&style_.motions.contains(id)?style_.slot:b.info.slot;
    auto key="combat/"+std::to_string(b.info.key())+"/3/"+std::to_string(slot)+"/"+std::to_string(id);
    if(!anim_.motionDuration(key)){
        if(id==4){play(b,3,loop);return;}
        // Stationary enemies may supply only the alternate collapse (19).
        // Never fall back to a live idle when the KO clip is available.
        if(id==16){play(b,19,loop);return;}
        if(id==24){play(b,17,loop);return;}
        if(id!=1){play(b,1);return;}
        throw std::runtime_error("Missing combat idle: "+key);
    }
    if(id==3||id==4)b.stride=anim_.planarStride(key);
    scene::MotionRequest req;req.blend=b.clip?(id==23?15.f:3.f):0;req.repeats=loop?-1:0;
    if(b.fall.stage==16){req.blend=4;req.speed=b.fall.physics.motionSpeed;req.blendTranslation=false;}
    req.rootTranslation=!loop&&(b.swing||id==10)&&anim_.hasMotionTravel(key);
    if(b.swing)req.blendTranslation=false;
    anim_.requestMotion(double(tick_),key,req);b.clip=id;
    b.critical={}; // new action, not a fresh contact window in the same action
}
void RoadBattle::displace(Body& b,Point next){
    next[1]=b.pos[1];
    if(next==b.pos)return;
    for(auto& other:bodies_)if(&b!=&other&&other.live.hp&&dist(next,other.pos)<65){
        auto a=angle(other.pos,next);next[0]=other.pos[0]+65*std::sin(a);next[2]=other.pos[2]+65*std::cos(a);
    }
    // Resolve the combined animation, recoil and body push on the actual
    // anchor. Battle movement caches the first RTA 0x20 volume at setup;
    // the field MoveAtr and the live weapon envelope have different radii.
    const auto safe=walls_->sweep({b.pos[0],b.pos[1],b.pos[2]},{next[0],next[1],next[2]},b.info.radius);
    b.pos={safe.x,safe.y,safe.z};
}
void RoadBattle::move(Body& b,float yaw,float amount){
    amount*=1.f+b.moveBonus*.01f;
    if(b.conditions.has(RoadConditions::Paralyze))amount*=.25f;
    amount*=1+b.orders.speed.at(tick_)*.01f;
    if(links_.active.id&&size_t(&b-bodies_.data())<partySize_)amount*=1+links_.modifier(0x39)*.01f;
    const auto before=b.pos;
    displace(b,{b.pos[0]+std::sin(yaw)*amount,b.pos[1],b.pos[2]+std::cos(yaw)*amount});
    // Collisions and approach range own world travel. Scale the already
    // playing foot cycle, not the attack timer, by its authored root speed.
    if((b.clip==3||b.clip==4)&&b.stride>.01f){
        const float speed=std::clamp(dist(before,b.pos)/b.stride,0.f,2.f);
        if(anim_.motionSpeed(b.node)!=speed)anim_.setMotionSpeed(double(tick_),b.node,speed);
    }
}
// Reuse the type-501 avoidance query for AI travel. Its destination is
// the end of the intended path, not the next footstep; a one-step ray
// never sees another battler before collision resolution stops the actor.
bool RoadBattle::navigate(Body& b,float heading,float distance,float amount){
    scene::CombatSteeringRequest request;
    request.self=scene::CombatTargetId(&b-bodies_.data());
    request.ignoredTarget=scene::CombatTargetId(b.target);
    request.selfPosition={b.pos[0],b.pos[1],b.pos[2]};
    request.selfForward={std::sin(b.yaw),0,std::cos(b.yaw)};
    request.targetPoint={b.pos[0]+distance*std::sin(heading),b.pos[1],b.pos[2]+distance*std::cos(heading)};
    request.geometryRadius=b.info.radius;
    request.flags=3; // actor and landscape avoidance
    std::vector<scene::CombatTargetFighter> roster;
    roster.reserve(bodies_.size());
    for(size_t i=0;i<bodies_.size();++i){
        const auto& other=bodies_[i];
        if(&other!=&b&&i!=b.target&&(!other.live.hp||other.fade||other.orders.hiding))continue;
        auto& entry=roster.emplace_back();
        entry.id=scene::CombatTargetId(i);
        entry.actor=uint16_t(other.info.actor);
        entry.instance=uint16_t(other.info.instance);
        entry.orderFlags=i<allies_?0:1;
        entry.position=scene::CombatTargetPosition{other.pos[0],other.pos[1],other.pos[2]};
        if(other.info.radius>0)entry.geometryRadius=other.info.radius;
    }
    const auto path=scene::combatSteerApproach(request,roster,*walls_);
    const auto dir=path.direction;
    b.yaw=path.contactFlags&&std::hypot(dir.x,dir.z)>.001f?std::atan2(dir.x,dir.z):heading;
    const auto from=b.pos;
    move(b,b.yaw,amount);
    if(amount>.01f&&dist(from,b.pos)<.01f){
        // Exact centre-line alignment can cancel the lateral projection.
        // Try a clear side only after the actual collision solver denied
        // travel. Never inject a displacement, change RNG or ignore a wall.
        const auto first=(request.self&1)?1.f:-1.f;
        for(float side:{first,-first}){
            const auto turn=heading+side*std::numbers::pi_v<float>*.5f;
            const float dx=std::sin(turn),dz=std::cos(turn);
            if(walls_->crossings(request.selfPosition,{from[0]+100*dx,from[1],from[2]+100*dz}).count)continue;
            move(b,turn,amount);
            if(dist(from,b.pos)>.01f){b.yaw=turn;break;}
        }
        return true;
    }
    return path.contactFlags!=0;
}
void RoadBattle::reinforce(const RoadCalls::Call& rule){
    unsigned active=0;
    std::set<unsigned> occupied;
    for(size_t i=allies_;i<bodies_.size();++i){
        const auto& b=bodies_[i];
        if(b.live.hp&&b.info.actor<2000)++active;
        occupied.insert(b.info.key());
    }
    if(active>=rule.cap)return;
    const auto marker=entryMarker(rule);
    if(!marker)return;
    const auto& at=markers_.at(marker);
    // Do not reassign an index while damage numbers, a projectile or a
    // locked player command still refer to the defeated unit.
    for(auto& [key,info]:fighters_){
        if(info.actor!=rule.helper||!info.instance||occupied.contains(key))continue;
        Body b{};b.info=info;b.pos=at.position;b.yaw=at.yaw;
        b.conditions=conditions_.at(info.actor);
        b.live.stats.defenseElement=gear_.bonus(gear_.base(info.actor),info.actor).defense;
        b.live.hp=b.live.stats.maxHp=info.maxHp;
        b.node=world_.find("Actor/"+std::to_string(info.actor)+":"+std::to_string(info.instance));
        b.fade=b.fadeDuration=rule.entryDuration;
        anim_.selectModel(tick_,b.node,info.model);
        anim_.enable(tick_,b.node,true);
        anim_.opacity(tick_,b.node,b.fade?0.f:1.f);
        play(b,rule.entryClip);
        bodies_.push_back(std::move(b));
        bodies_.back().target=target(bodies_.size()-1);
        ++reinforcements_;
        return;
    }
}
#include "road_summons.inl"
#include "road_homing.inl"
void RoadBattle::loadStrikes(std::istream& in,const std::set<std::string>& owners){
    for(const auto& [key,f]:fighters_){
        if(strikes_.contains({f.actionPage(),25}))continue;
        for(unsigned n=0;n<2;++n){
            const auto clip=n?f.alternate:25u;
            if(n&&clip==25)continue;
            auto& s=strikes_[{f.actionPage(),clip}];
            s.open=n?f.second:f.first;s.close=n?f.finish:f.last;
            s.projectile=n?f.other:f.projectile;s.repeats=f.repeat[n];
            if(f.volumes[n].actor)s.volumes.push_back(f.volumes[n]);
        }
    }
    for(const auto& link:{chain_.first,chain_.second})
        strikes_[{1,link.clip}]=Strike{link.open,link.close};
    std::string magic;
    unsigned count;
    check(bool(in>>magic>>count)&&magic=="RADIATA_ROAD_STRIKES_V1"&&count<=4096,"Invalid strike table");
    while(count--){
        Strike s;
        unsigned actor,id,n;
        check(bool(in>>actor>>id>>s.open>>s.close>>s.projectile>>n)&&actor>1&&actor<2000&&id>=25&&id<=255&&
              s.open<=s.close&&s.close<65536&&(!s.projectile||(s.projectile>=4000&&s.projectile<5000))&&
              n<=32&&(s.projectile||!(n%2)),"Invalid additional strike");
        // Like the main action page, extra melee attacks carry pairs of
        // open/close markers. A projectile carries launch times instead.
        unsigned previous=s.projectile?s.open:s.close;
        while(n--){
            unsigned age;
            check(bool(in>>age)&&age>previous&&age<65536,"Invalid strike repeat");
            s.repeats.push_back(previous=age);
        }
        check(bool(in>>n)&&n<=16,"Invalid strike volumes");
        s.volumes.resize(n);
        for(auto& volume:s.volumes){volume.read(in);check(volume.actor!=0,"Empty strike volume");}
        // The supplemental attack selector belongs to hostile decisions.
        const unsigned page=actor|0x10000u;
        check(strikes_.contains({page,25})&&strikes_.emplace(std::pair{page,id},std::move(s)).second,"Invalid supplemental strike");
    }
    check(!(in>>magic),"Trailing strike data");
    for(const auto& [key,f]:fighters_)if(f.instance)if(auto* p=decisions_.hostile(f.actor)){
        const bool active=!challenge()&&owners.contains(std::format("Actor/{}:{}",f.actor,f.instance));
        for(auto id:p->primary){
            check(strikes_.contains({f.actionPage(),id}),"Missing strike schedule");
            attacks_.technique(f.actor,id);
            if(active)check(anim_.motionDuration(std::format("combat/{}/3/{}/{}",key,f.slot,id)).has_value(),
                            "Missing strike motion");
        }
    }
}
const scene::Frame& RoadBattle::collisionFrame(){
    // Contact is sampled before the camera/faces pass. Do not test the
    // previous presentation frame or evaluate the whole arena per pair.
    if(!collision_){
        for(const auto& b:bodies_){
            anim_.position(tick_,b.node,b.anchor());anim_.rotation(tick_,b.node,{0,b.yaw,0});
        }
        collision_=anim_.evaluate(double(tick_));
    }
    return *collision_;
}
std::pair<size_t,size_t> RoadBattle::contactRange(size_t owner,unsigned clip)const{
    const auto& b=bodies_[owner];
    const unsigned mode=b.conditions.contactMode(geometry_.targetMode(b.info.key(),clip));
    if(mode==2||(!mode&&b.conditions.has(RoadConditions::Confuse)))return {0,bodies_.size()};
    if(owner<allies_)return {allies_,bodies_.size()};
    return {0,allies_};
}
void RoadBattle::melee(size_t i,unsigned clip,unsigned parameter){
    auto& a=bodies_[i];
    const auto key=a.info.key();
    const bool sweep=geometry_.targetMode(key,clip)==3;
    const unsigned cooldown=geometry_.cooldown(key,clip);
    const auto [first,last]=contactRange(i,clip);
    for(size_t j=first;j<last;++j){
        if(i==j)continue;
        const auto& b=bodies_[j];
        if((!sweep&&j!=a.target)||!b.live.hp||b.fade)continue;
        const auto it=a.contacted.find(j);
        if(it!=a.contacted.end()&&a.age-it->second<cooldown)continue;
        const auto overlap=geometry_.strike(collisionFrame(),key,b.info.key(),clip);
        if(overlap?!*overlap:(j!=a.target||dist(b.pos,a.pos)>=150||std::abs(diff(a.yaw,angle(a.pos,b.pos)))>=1.16f))continue;
        const auto before=hits_;
        if(contact(i,j,clip,parameter)){
            a.contacted[j]=a.age;a.hit|=j==a.target;
            a.landed|=hits_!=before;
        }
    }
}
bool RoadBattle::inflict(std::optional<size_t> from,size_t j,unsigned effect,float power){
    auto& b=bodies_.at(j);
    const auto* source=from?&bodies_.at(*from):nullptr;
    auto& status=b.conditions;
    effect&=4095;
    if((source&&!source->live.hp)||!b.live.hp||b.fade||status.blocks(effect))return false;
    // 29:387d00..387ed8: equipment, attack potential, passive, guard.
    // 0xac and 0xa4 are secondary attributes, not ATK and DEF.
    if(effect<10){
        if(damageRandom_.modulo(100)<status.resist[effect])return false;
        const int potential=!source||source->conditions.has(RoadConditions::Blind)?0:source->info.luck/8;
        const auto resistance=status.has(RoadConditions::Blind)?0:b.info.evade/10+b.info.luck/20;
        if(power>=0&&int(damageRandom_.modulo(100)*power)+potential-resistance<91)return false;
    }
    if(damageRandom_.modulo(100)<status.skill[effect]||(b.guard&&!damageRandom_.modulo(2)))return false;
    if(effect==10)return damageRandom_.modulo(100)>=status.resist[10];
    if(!status.apply(effect))return false;
    // The field ailment, timed HUD marker and attack impact have different
    // owners. Only a successful new proc starts the visual controller; a
    // carried ailment, blocked hit or reapplication cannot replay its onset.
    if(effect==RoadConditions::Paralyze){
        const auto joint=socket(b,"LOOK");
        effects_.onset(4002+effect,tick_,joint==size_t(-1)?b.node:joint);
    }
    return true;
}
#include "road_theft.inl"
bool RoadBattle::protectedTarget(size_t from,const Body& b,unsigned flags)const{
    const auto& fall=b.fall;
    const auto frame=fall.stage==16?anim_.animationTime(b.node,double(tick_)):0.f;
    const bool recovering=b.info.recovery[fall.variant==50].protects(fall.stage,frame);
    return b.counter.protectedFrom(unsigned(from+1),flags,recovering);
}
bool RoadBattle::contact(size_t i,size_t j,unsigned clip,unsigned parameter,RoadCritical* detached){
    auto& a=bodies_[i];auto& b=bodies_[j];
    if(!b.live.hp||b.fade)return false;
    const bool styled=!i&&style_.moves.contains(clip);
    const auto& action=styled?style_.techniques.action(clip):attacks_.technique(a.info.actor,clip);
    const auto* authored=partyMoves_.find(a.info.actionPage(),a.support&&a.support.clip==clip&&a.castVariant?a.castVariant:clip);
    // A quiet parameter is intentional (grab, silent projectile or
    // secondary spell). Never substitute the audio clip's first strike.
    const auto& param=styled?action.parameters.at(parameter):authored?
        authored->params.at(parameter):action.parameters.front();
    // 39b69c -> 3978a0: reject before committing even a grab or a
    // random draw. The bypass belongs to this parameter, not its move.
    if(protectedTarget(i,b,param.flags02))return false;
    if(!param.damageKind){
        // Effect 53h is an attempt, not damage. Roll only once per
        // contacted target. The release has its own motion and parameter.
        if(!authored||parameter||!authored->effect(0x53))return false;
        if(!b.guard&&j==a.target&&damageRandom_.modulo(100)<authored->effect(0x53)&&
           partyMoves_.find(a.info.actionPage(),clip+1)){
            a.grabNext=clip+1;
            attacks_.hit(*sound_,a.info.actor,clip);
        }
        return true;
    }
    auto context=counter_.context(b.reaction,b.guard,b.yaw,angle(a.pos,b.pos),param.flags02);
    context.criticalBonus=a.conditions.bonus(0x6f);
    // 39bb38..39bbbc: Fierce Defense can turn a break into a normal
    // block; only a successful block can trigger Complete Defense.
    if(context.guardMode==2&&b.conditions.bonus(0x4c)&&b.conditions.rolls(0x4c,damageRandom_.modulo(100)))
        context.guardMode=1;
    context.accuracyGate=scene::combatNormalAccuracyGate(0u,action,param);
    // 39b84c: Guard Link's 4d contributes to the same displacement
    // resistance as equipment. It does not invalidate the hit itself.
    const unsigned brace=j<partySize_?links_.modifier(0x4d):0;
    const bool resisted=damageRandom_.modulo(100)<b.info.passives.displacementResistance+brace;
    const auto element=gear_.element(a.info.actor,clip,a.live.stats.attackElement);
    const auto defense=attackStats(b);
    const auto raw=scene::combatParameterDamage(attackStats(a),defense,
        {param.damageKind,param.power14,element,b.live.stats.defenseElement},context,damageRandom_);
    if(raw.missed){sound_->effect(0,17,220,64,0x10000000);return true;}
    const bool negated=context.guardMode==1&&b.conditions.bonus(0x4e)&&
        b.conditions.rolls(0x4e,damageRandom_.modulo(100));
    const bool critical=(detached?*detached:a.critical).accept(raw.criticalCandidate);
    int damage=scene::combatPostParameterDamage(raw.damage,
        {critical,false,negated,b.conditions.elementResistance.at(raw.element)});
    const int absorbed=context.guardMode?0:a.conditions.absorbed(damage);
    // 39bd40..39bdf4: Bad Carrier repeats the defender's existing
    // ailment on the root attacker before the attack applies any proc.
    // 3af8b0 leaves the source handle empty: no donor luck bonus.
    if(b.conditions.canTransmit(action.metadata[2],context.guardMode)&&
       b.conditions.rolls(0x4a,damageRandom_.modulo(100)))
        inflict(std::nullopt,i,b.conditions.current,3.f);
    const bool forcedFall=!context.guardMode&&!resisted&&(param.flags02&9u)==1;
    b.conditions.recoverOnContact(forcedFall,false,damageRandom_);
    if(damage>0&&!context.guardMode&&a.conditions.weaponEffect>>12==5){
        const unsigned proc=a.conditions.weaponEffect&4095;
        if(proc>=1&&proc<=9)inflict(i,j,proc,a.conditions.weaponPower);
        else if(proc==20&&inflict(i,j,10,0))damage=b.live.hp;
    }
    // 39c030: each active parameter owns its requests, whether it came
    // from the compact hostile contact table or a full action program.
    // Guarded contacts bypass the technique's effect dispatcher.
    if(!context.guardMode)for(unsigned slot=0;slot<8;slot+=2){
        const auto effect=param.effects[slot],code=effect&4095u;
        const float power=std::bit_cast<float>(param.effects[slot+1]);
        if(code>=1&&code<=9&&damage>0)inflict(i,j,code,power);
    }
    if(!context.guardMode)resolveTheft(i,j,clip,parameter);
    else if(theft_.power(a.info.actor,clip,parameter))++theftAudit_.guarded;
    if(b.conditions.bonus(0x49))
        b.live.hp=scene::combatApplyHpDamage(b.live.hp,b.live.stats.maxHp,damage,
            {false,false,b.conditions.bonus(0x49)},damageRandom_).hp;
    else b.live.hp=std::max(0,b.live.hp-std::min(9999,damage));
    if(j>=allies_&&!b.live.hp)lastDefeated_=j;
    if(absorbed)recover(i,i,absorbed);
    if(j<partySize_){
        auto& actor=speakers_[j];actor.hp=b.live.hp;actor.participant=b.live.hp>0;
        dialogue_->damaged(actor);
    }else if(i<partySize_&&j>=allies_&&!b.live.hp){
        if(i==0)++weaponFinishes_;
        winner_=i;dialogue_->knockout(speakers_[i]);
    }
    if(j<partySize_)links_.record(j,tick_,damage,context.guardMode,b.conditions.bonus(0x6d));
    counter_.record(b.reaction,context);
    playerHit_|=i==0&&j==a.target;
    const uint8_t prior=b.fall.stage?b.fall.stage:!j&&itemAction_.id?12:b.swing||b.calling||b.support?4:b.stun?15:b.guard?2:b.clip==10?6:(b.clip==3||b.clip==4)?3:1;
    if(j>=allies_&&i<allies_&&b.live.hp)b.incoming=i;
    const float incoming=angle(a.pos,b.pos);
    scene::CombatGroundImpulsePlan force{};
    if(b.live.hp&&!resisted){
        force=scene::prepareCombatGroundImpulse(param,incoming,a.conditions.impulseBonus(),grounded,b.impulse);
        if(!b.fall.stage)b.impulse=force.after;
    }
    const auto flags=resisted?param.flags02&~1u:param.flags02;
    // 3924c0: a missing normal reaction rejects the interrupt. Falling
    // through to a downed idle here effectively stun-locked flying enemies.
    const bool reverse=std::abs(diff(b.yaw,incoming))<=1.57079633f;
    const auto recoil=b.info.reverseRecoil&&(reverse||!b.info.recoil)?74u:24u;
    // 39ca54 -> 3922f0: kind 2 resolves a directional fall, trying
    // the other side before rejecting. A defeat-only 16 is not a set.
    const bool knock=!context.guardMode&&!resisted&&((flags&1)||
        (b.fall.stage==17&&roadFlinches(context,flags,damage,b.live.stats.maxHp)));
    const auto side=b.info.fallEnds[reverse][0]?reverse:!reverse;
    const bool accepts=knock?b.info.fallEnds[side][0]>0:b.info.recoil||b.info.reverseRecoil||context.guardMode==2;
    const bool flinch=accepts&&roadFlinches(context,flags,damage,b.live.stats.maxHp);
    if(!b.live.hp||(flinch&&transitions_.transition(prior,knock?16:15))){
        setRoadGuard(b.reaction,b.guard,false);
        if(b.swing||b.calling)attacks_.cancel(*sound_,unsigned(j));
        if(b.support)cancelSupport(j);
        if(!j){command_.clear();itemAction_={};}
        const auto timing=scene::combatStaggerTiming(context.targetActionDc);
        b.stun=context.guardMode==2?14:timing.blend+timing.hold;
        b.swing=b.retreat=b.postWait=0;b.calling=b.decided=false;
        b.plan={};b.bossState={};b.returnClip=0;
        b.counter.carry2a8=0;
        const bool airborne=b.fall.physics.geometryState!=0;
        const auto height=airborne?std::min(0.f,b.fall.physics.position[1]):0.f;
        b.fall={};
        if(b.live.hp&&knock){
            b.stun=0;
            b.fall.stage=16;b.fall.variant=side?50:0;
            b.fall.yaw=incoming+(reverse?0.f:std::numbers::pi_v<float>);
            if(airborne){
                ++b.reaction.airborneCount1a0;
                b.reaction.timer1a4=std::numeric_limits<float>::max();
            }
            b.fall.physics=scene::prepareCombatImpactRecoil(force,-4,b.info.fallEnds[side],grounded,
                height,b.reaction.airborneCount1a0);
            if(b.fall.physics.geometryState)b.impulse={};
            play(b,16+b.fall.variant,false);
        }else play(b,b.live.hp?(context.guardMode==2?9:recoil):16,false);
        // Party collapse 16 has its own frame-zero 0x75 voice command.
        // Dead actors no longer advance the normal attack marker cursor.
        if(!b.live.hp&&j<partySize_&&b.clip==16&&voicesEnabled_){
            const auto key=std::format("combat/{}/3/{}/16",b.info.key(),b.info.slot);
            if(vocals_.has(key)){
                sound_->stopEffects(0x53000000u|b.info.actor,0xffffffffu,3);
                vocals_.advance(*sound_,b.node,anim_.motionGeneration(b.node),key,0);
            }else if(sound_->hasEffect(10000+b.info.actor,3)){
                sound_->stopEffects(0x53000000u|b.info.actor,0xffffffffu,3);
                sound_->effect(10000+b.info.actor,3,127,64,0x42000000u|uint32_t(b.node));
            }
        }
    }
    // 385454,385df4: normal attacks have expanded kind 0. The packed
    // halfword at raw +8 becomes +0e, not the kind gate at +8.
    // 3b0350..3b046c: resolve meter *and fraction* via the player or
    // hostile leader; a team with no leader retains private meters.
    const auto gains=scene::combatDamageVoltyGains(damage,{false,raw.attackBase,0,
        j>=allies_&&defense.defense?1u:0u,defense.defense,a.conditions.bonus(0x3e),b.conditions.bonus(0x3e)});
    const auto credit=[&](size_t actor,float amount){
        auto& meter=bodies_[actor<allies_?0:enemyVoltyOwner_.value_or(actor)].live.volty;
        if(amount)meter=scene::combatAddVolty(meter,amount);
    };
    credit(i,gains.attacker);
    credit(j,gains.target);
    scene::CombatBattleEvent e{};e.sequence=++hits_;e.target=uint32_t(j);e.attacker=uint32_t(i);
    e.kind=scene::CombatBattleEventKind::NormalContactTail;
    // Overlay 39d904: only the active player or their root attack can
    // stop the world clock. Concurrent impacts share the longest hold.
    if(!i||!j){
        e.sourceHitStopFrames=float(param.property1a);
        contactHold_=std::max(contactHold_,unsigned(param.property1a));
    }
    e.damage=damage;e.targetHp=b.live.hp;e.critical=critical;hud_->contact(e,j<allies_);
    auto pos=b.pos;pos[1]-=70;
    effects_.impactAt(tick_,hits_,pos,angle(b.pos,a.pos),!context.guardMode&&critical);
    if(context.guardMode)sound_->effect(0,context.guardMode==1?67:69,112,64,0x10000000);
    else if((authored||styled)&&param.property18!=65535&&sound_->hasEffect(0,param.property18))
        sound_->effect(0,param.property18,112,64,0x10000000);
    else if(!styled)attacks_.hit(*sound_,a.info.actor,clip);
    return true;
}
bool RoadBattle::chooseSupport(size_t i,size_t ordered,unsigned order){
    auto& b=bodies_[i];
    if(!i||i>=partySize_||b.swing||b.calling||b.support||b.stun||b.fall.stage||!b.live.hp)return false;
    std::vector<RoadSupport::Health> health;
    health.reserve(partySize_);
    for(size_t j=0;j<partySize_;++j){
        const auto& member=bodies_[j].live;
        health.push_back({member.hp,member.stats.maxHp,!j,
                          PartyActions::orderBlocked(bodies_[j].conditions.current),bodies_.front().live.volty.meter});
    }
    if(!b.issued){
        b.issued=decisions_.support.command(b.captain,b.info.actor,i,health,tick_);
        if(b.issued){
            b.deliverAt=tick_+b.issued.delay;
            auto& vp=bodies_.front().live.volty.meter;
            vp=std::max(0,vp-b.conditions.voltyCharge(b.issued.cost));
        }
    }
    if(b.assignment&&ordered==RoadSupport::none){
        if(!health[b.assignment.target].alive())b.assignment={};
        else{ordered=b.assignment.target;order=b.assignment.kind;}
    }
    b.support=decisions_.support.choose(b.info.actor,i,health,rng_,ordered,order);
    b.castVariant=0;
    if(!b.support&&!decisions_.support.has(b.info.actor)){
        const auto& profile=partyMoves_.profiles.at(b.info.actor);
        const bool directed=ordered!=RoadSupport::none;
        const auto pct=health[i].percent();
        for(const auto& r:profile.rules){
            if(directed?r.lo||r.hi!=order:!r.lo||pct<r.lo||pct>r.hi)continue;
            auto choose=[&](bool cleanse){
                const auto chance=cleanse?r.cure:r.chance;
                if(!chance||(chance<100&&rng_()%100>=chance))return false;
                size_t patient=RoadSupport::none;
                for(auto id:profile.aid){
                    const auto& move=profile.moves.at(id);
                    const auto amount=move.effect(23);
                    for(size_t j=0;j<partySize_;++j){
                        if((directed&&ordered!=j)||(move.self&&i!=j)||!health[j].alive())continue;
                        if(cleanse?!move.cures(bodies_[j].conditions.current):
                           !amount||health[j].percent()>=(j==i?r.self:r.other))continue;
                        if(patient!=RoadSupport::none&&(patient==i||(j!=i&&
                            int64_t(health[patient].hp)*health[j].maximum<=int64_t(health[j].hp)*health[patient].maximum)))continue;
                        patient=j;b.castVariant=id;
                        b.support={j,13,move.kind==5?partyMoves_.charge-std::min(partyMoves_.charge,b.miracleHaste):0u,move.clip,
                                   move.release,move.duration,0,amount,directed?order:0u};
                    }
                }
                return bool(b.support);
            };
            if(!choose(false))choose(true);
            break;
        }
    }
    if(!b.support)return false;
    b.plan={};b.combo=nullptr;b.decided=false;b.cooldown=b.postWait=0;
    setRoadGuard(b.reaction,b.guard,false);
    if(b.support.target!=i)b.yaw=angle(b.pos,bodies_[b.support.target].pos);
    if(b.support.charge)play(b,b.support.prep);
    else play(b,b.support.clip,false);
    return true;
}
void RoadBattle::recover(size_t caster,size_t target,int amount){
    auto& live=bodies_[target].live;
    if(!live.hp||amount<=0)return;
    const bool helped=live.hp<live.stats.maxHp&&target!=caster;
    live.hp=std::min(live.stats.maxHp,live.hp+amount);
    if(target<partySize_){
        speakers_[target].hp=live.hp;
        if(helped)dialogue_->recovered(speakers_[target]);
    }
    hud_->recovery(uint32_t(target),amount);
}
void RoadBattle::applyOrder(size_t i){
    auto& leader=bodies_[i];
    if(leader.song&&tick_>=leader.songRelease){
        for(size_t j=0;j<allies_;++j)
            recover(i,j,leader.song.amount(bodies_[j].live.stats.maxHp));
        leader.song={};
    }
    if(!leader.issued||tick_<leader.deliverAt)return;
    const auto cmd=leader.issued;leader.issued={};
    if(!leader.live.hp||cmd.recipient>=partySize_)return;
    auto& recipient=bodies_[cmd.recipient];
    if(!recipient.live.hp)return;
    if(cmd.kind==7){recipient.assignment={};return;}
    if(cmd.kind==3&&cmd.target<partySize_&&bodies_[cmd.target].live.hp){
        recipient.assignment=cmd;
        if(cmd.recipient)dialogue_->acceptsOrder(speakers_[cmd.recipient]);
    }else if(cmd.kind==21){
        leader.song=cmd;leader.songRelease=tick_+55;
        for(size_t j=0;j<allies_;++j)if(bodies_[j].live.hp)
            effects_.cast(cmd.effect,tick_,bodies_[j].pos,bodies_[j].yaw,false);
    }
}
void RoadBattle::cancelSupport(size_t i){
    auto& b=bodies_[i];
    attacks_.cancel(*sound_,unsigned(i));
    effects_.track(b.chargeVisual,tick_,b.pos,b.yaw,true,false);
    b.chargeVisual=0;b.support={};b.castVariant=0;
}
void RoadBattle::advanceSupport(size_t i){
    auto& b=bodies_[i];auto& cast=b.support;
    const unsigned age=cast.age++;
    if(age<cast.charge){
        if(!age){
            attacks_.motion(*sound_,unsigned(i),b.info.actor,cast.prep,0);
            b.chargeVisual=effects_.cast(4026,tick_,b.pos,b.yaw,true,b.info.actor);
        }else effects_.track(b.chargeVisual,tick_,b.pos,b.yaw);
        vocals_.advance(*sound_,anim_,b.node,double(tick_));
        return;
    }
    if(age==cast.charge&&cast.charge){
        if(const auto* m=partyMoves_.find(b.info.actor,b.castVariant);m&&m->kind<=1){
            cancelSupport(i);
            if(!bodies_[b.target].live.hp){b.decided=false;play(b,1);return;}
            b.swing=1;b.age=0;b.hit=b.landed=false;b.contacted.clear();
            b.yaw=angle(b.pos,bodies_[b.target].pos);
            play(b,m->clip,false);return;
        }
        attacks_.cancel(*sound_,unsigned(i));play(b,cast.clip,false);
    }
    if(age<cast.charge+3)return;
    const unsigned frame=age-cast.charge-3;
    vocals_.advance(*sound_,anim_,b.node,double(tick_));
    attacks_.motion(*sound_,unsigned(i),b.info.actor,cast.clip,frame);
    if(frame==cast.release){
        effects_.track(b.chargeVisual,tick_,b.pos,b.yaw,true,true);b.chargeVisual=0;
        const auto* move=partyMoves_.find(b.info.actor,b.castVariant);
        auto& patient=bodies_[cast.target];
        if(move&&move->kind==4){
            contact(i,cast.target,cast.clip);
        }else if(patient.live.hp){
            recover(i,cast.target,cast.amount(patient.live.stats.maxHp));
            if(move&&move->cures(patient.conditions.current))patient.conditions.apply(19);
            if(move&&move->kind==2)effects_.cast(4043,tick_,patient.pos,patient.yaw,false);
        }
    }
    if(frame>=cast.duration){cancelSupport(i);play(b,1);}
}
// The decision hook runs while waiting or moving. Once it selects a
// strike, keep its target and chain through approach and animation.
bool RoadBattle::partnerTurn(Body& b,const FieldDecisions::Link& policy,float gap,float face,float speed){
    auto& state=b.plan;
    auto wait=[&](unsigned lo,unsigned hi){return lo==hi?lo:lo+rng_()%(hi-lo);};
    auto stand=[&](bool guard){
        setRoadGuard(b.reaction,b.guard,guard);
        b.yaw=face;play(b,guard?8:1);return true;
    };
    auto withdraw=[&]{
        play(b,4);navigate(b,face+3.14159265f,500,b.stride*speed);
        return true;
    };
    if(state.guard){--state.guard;return stand(true);}
    setRoadGuard(b.reaction,b.guard,false);
    if(b.cooldown)return stand(false);
    if(state.withdraw){
        if(gap<=state.separation){--state.withdraw;return withdraw();}
        state.withdraw=0;
    }
    if(state.afterGuard){
        state.guard=state.afterGuard-1;state.afterGuard=0;
        return stand(true);
    }
    if(b.decided)return false;
    // Challenge scripts choose on their own team. Never consult the ally
    // action page, order, healing or captain state for the hostile copy.
    const bool duel=!policy.strikes.empty();
    const auto* moves=duel?nullptr:&partyMoves_.profiles.at(b.info.actor);
    const auto& ordinary=duel?policy.strikes:moves->ordinary;
    const auto& utility=duel?policy.utilities:moves->utility;
    const auto select=[&](const auto& options){return options[damageRandom_.modulo(unsigned(options.size()))];};
    if(!duel&&b.orders.order==1&&!b.conditions.has(RoadConditions::Confuse)){
        using Directive=PartyActions::Policy::Directive;
        const auto pick=moves->ordered(gap,gap<800?rng_()%100:0u);
        if(pick.kind==Directive::Pursue)return false;
        state={};
        if(pick.kind==Directive::Guard){
            const auto ticks=wait(pick.minimum,pick.maximum);
            if(!ticks)return stand(false);
            state.guard=ticks-1;
            return stand(true);
        }
        b.selection=pick.kind==Directive::Utility?select(utility):select(ordinary);
        b.decided=true;b.combo=&policy;
        if(pick.kind==Directive::Attack&&moves->ranged&&gap<400){
            // State 3 breaks off when the gap exceeds 400 or its timer
            // expires, then uses the already selected strike and target.
            state.withdraw=179;state.separation=400;
            return withdraw();
        }
        return false;
    }
    if(!duel&&!state.idle&&!state.move){
        const auto i=size_t(&b-bodies_.data());
        if(chooseSupport(i)){advanceSupport(i);return true;}
        if(!moves->spell.empty()&&gap>=policy.lanes.back().farGap){
            const auto& spell=moves->moves.at(select(moves->spell));
            b.castVariant=spell.id;b.yaw=face;b.combo=nullptr;state={};
            b.support={b.target,13,partyMoves_.charge-std::min(partyMoves_.charge,b.miracleHaste),spell.clip,spell.release,spell.duration};
            if(b.support.charge)play(b,b.support.prep);
            else play(b,b.support.clip,false);
            advanceSupport(i);return true;
        }
    }
    if(gap<policy.lanes.back().farGap){
        using Pick=FieldDecisions::PartnerAction;
        const auto* selected=policy.choose(gap,rng_()%100);
        const auto boundary=bodies_.begin()+allies_;
        if(selected->action==Pick::Retreat&&std::none_of(duel?boundary:bodies_.begin(),duel?bodies_.end():boundary,
            [&](const Body& other){return &other!=&b&&other.live.hp>0;})){
            // A lone survivor uses the same property-11 guard check as
            // the conditional lane in this distance band.
            auto it=std::find_if(policy.lanes.begin(),policy.lanes.end(),[&](const auto& option){
                return option.nearGap==selected->nearGap&&option.action==Pick::ConditionalGuard;});
            if(it==policy.lanes.end())return stand(false);
            selected=&*it;
        }
        const auto& lane=*selected;
        switch(lane.action){
        case Pick::Wait:
            state={};b.cooldown=wait(lane.first,lane.last);return stand(false);
        case Pick::ConditionalGuard: // 3db3b0: normal status, clip 8 present (validated on export).
        case Pick::Guard:{
            state={};
            const auto duration=wait(lane.first,lane.last);
            if(!duration)return stand(false);
            state.guard=duration-1;return stand(true);
        }
        case Pick::Attack:
            // Direct selector lanes address the first or last equipped
            // entry. Selector 108 instead draws from every category 0/1.
            b.selection=(!policy.idleMax&&policy.moveTicks==1)?
                (lane.begin?ordinary.back():ordinary.front()):select(ordinary);
            b.decided=true;b.combo=&policy;state={};
            if(lane.last){
                state.withdraw=lane.last-1;state.separation=lane.first;
                return withdraw();
            }
            return false;
        case Pick::Retreat:
            state={};state.withdraw=lane.last-1;state.separation=lane.first;
            state.afterGuard=policy.retreatGuard;
            return withdraw();
        case Pick::Utility:
            if(utility.empty())return stand(false);
            b.selection=select(utility);
            b.decided=true;b.combo=&policy;state={};return false;
        }
    }
    if(!state.idle&&!state.move){
        state.idle=wait(policy.idleMin,policy.idleMax);state.move=policy.moveTicks;
    }
    if(state.idle){--state.idle;return stand(false);}
    --state.move;
    if(policy.moveAwayGap)return gap<=policy.moveAwayGap?withdraw():stand(false);
    return false;
}
void RoadBattle::update(size_t i,const BattleInputFrame& input){
    auto& b=bodies_[i];
    const bool backstep=!i&&backstep_.advance(input);
    if(i>=partySize_&&i<allies_&&(!b.joined||tick_==b.joined))return;
    if(const auto points=b.info.passives.recoveryPulse(damageRandom_))recover(i,i,points);
    if(!b.live.hp){
        if(++b.down==60&&i>=partySize_)anim_.enable(tick_,b.node,false);
        return;
    }
    if(b.info.passives.advance(b.live.hp,b.live.stats.maxHp)&&i<partySize_)speakers_[i].hp=b.live.hp;
    auto& state=b.conditions;
    if(state.current||state.immunity){
        const bool immobile=state.has(RoadConditions::Petrify)||state.has(RoadConditions::Bind)||state.has(RoadConditions::Freeze);
        if(!i&&(state.has(RoadConditions::Bind)||state.has(RoadConditions::Freeze))){
            const auto axis=input.movement;
            if(std::hypot(axis.x,axis.y)>.5f){
                const float dir=std::atan2(axis.x,axis.y);
                if(std::abs(diff(state.lastHeading,dir))>1.f){state.lastHeading=dir;++state.struggle;}
            }
            if(state.struggle>=(state.has(RoadConditions::Bind)?60u:90u))state.apply(19);
        }
        state.advance();
        if(const int damage=state.periodicDamage(b.info.level,b.live.stats.maxHp,damageRandom_)){
            b.live.hp=std::max(0,b.live.hp-damage);
            if(i<partySize_){speakers_[i].hp=b.live.hp;speakers_[i].participant=b.live.hp>0;}
            if(!b.live.hp){
                if(i>=allies_)lastDefeated_=i;
                if(b.support)cancelSupport(i);
                attacks_.cancel(*sound_,unsigned(i));
                b.swing=0;b.calling=false;b.fall={};play(b,16,false);return;
            }
        }
        if(!b.fall.stage&&((immobile&&state.current)||(state.has(RoadConditions::Curse)&&(i||!itemAction_.id)))){
            if(!i)itemAction_={};
            if(b.swing||b.calling)attacks_.cancel(*sound_,unsigned(i));
            if(b.support)cancelSupport(i);
            b.decided=b.calling=false;b.swing=0;b.combo=nullptr;b.plan={};
            setRoadGuard(b.reaction,b.guard,false);
            if(!i)command_.clear();
            if(state.has(RoadConditions::Curse)){
                if(!i&&std::hypot(input.movement.x,input.movement.y)>.2f){
                    b.yaw=orbit_+std::atan2(input.movement.x,-input.movement.y);
                    play(b,4);move(b,b.yaw,b.stride);return;
                }
                if(i){b.yaw+=.02f;play(b,3);move(b,b.yaw,b.stride);return;}
            }
            play(b,1);return;
        }
    }
    if(b.fade){
        anim_.opacity(tick_,b.node,1.f-float(--b.fade)/b.fadeDuration);
        if(b.fade)return;
    }
    if(b.cooldown)--b.cooldown;
    if(b.fall.stage){
        auto& fall=b.fall;
        // 399020..84: rotation is limited during the fall and downed loop.
        if(fall.stage!=14)b.yaw+=std::clamp(diff(b.yaw,fall.yaw),-.157079637f,.157079637f);
        if(fall.physics.geometryState||(fall.stage!=17&&!anim_.motionComplete(b.node,double(tick_))))return;
        // 392438 queues 17; 39ae98 -> 392200 requests the same side's
        // get-up 18 (action 14). No attack/movement during recovery.
        if(fall.stage==16){fall.stage=17;play(b,17+fall.variant);return;}
        if(fall.stage==17){
            // BCB +28 runs on the first committed downed tick, not at
            // loop end. 2008 is normally first; a conditional hook can
            // wait while a companion remains and opponents stay away.
            if(b.info.wake.ticks){
                bool companion=false;
                float nearest=std::numeric_limits<float>::max(),gap=nearest;
                for(size_t j=0;j<bodies_.size();++j){
                    const auto& other=bodies_[j];
                    if(i==j||!other.live.hp||other.fade||other.fall.stage==17||other.orders.hiding||
                       other.conditions.has(RoadConditions::Petrify))continue;
                    if((i<allies_)==(j<allies_)){companion=true;continue;}
                    const auto center=dist(b.pos,other.pos);
                    const auto separation=std::hypot(center,b.anchor()[1]-other.anchor()[1]);
                    if(separation<nearest){nearest=separation;gap=center-b.info.radius-other.info.radius;}
                }
                if(!b.info.wake.ready(fall.elapsed++,companion,gap))return;
            }
            fall.stage=14;play(b,18+fall.variant,false);return;
        }
        // 3970a0: only the controlled actor leaving 14 for idle gets
        // the additional grace interval, not its allies or opponents.
        if(!i)b.counter.gate.timer2ac=float(playerRecoveryTicks_);
        fall={};play(b,1);
    }
    if(b.clip==10){
        if(!anim_.motionComplete(b.node,double(tick_)))return;
        play(b,1);
    }
    if(b.stun){
        // Only retain an edge during the final transition out of recoil.
        // No movement, impact or change of target during hit stun.
        if(!i&&b.stun<=3){
            if(input.held&Cross)command_.clear();
            else command_.submit(input,false,false,b.live.volty.meter);
        }
        --b.stun;return;
    }
    if(!i&&itemAction_.id){advanceItem();return;}
    if(b.support){advanceSupport(i);return;}
    const auto stick=input.movement;
    const float amount=std::min(1.f,std::hypot(stick.x,stick.y));
    const float yaw=orbit_+std::atan2(stick.x,-stick.y);
    if(!i){
        // Select once on the press tick. A held direction cannot steer an
        // accepted approach to a different enemy, nor does a lost target
        // make Jack chase a second opponent without another press.
        // target() returns the player as a sentinel while reinforcements
        // fade in. Never keep a lock on that sentinel or a retired actor.
        const bool stale=!b.target||!bodies_[b.target].live.hp||bodies_[b.target].fade||
                         (b.target<allies_&&!state.has(RoadConditions::Confuse));
        if(stale){command_.clear();locked_=false;}
        if(!b.swing&&(stale||(!locked_&&!command_.pending())))
            b.target=target(i,yaw,amount>.2f);
        if(backstep&&!b.swing&&b.target&&transitions_.transition(b.guard?2:(b.clip==3||b.clip==4?3:1),6)){
            command_.clear();setRoadGuard(b.reaction,b.guard,false);
            b.yaw=angle(b.pos,bodies_[b.target].pos);
            play(b,10,false);
            return;
        }
        if(counter_.allowGuard(input.held&Cross,command_.pending(),b.reaction,b.counter))command_.clear();
        else if(b.target&&bodies_[b.target].live.hp){
            const auto age=b.age>=3?b.age-3:0;
            // A second edge is a request, not permission to cut a swing
            // short. Carry a press through recovery of the last link too.
            const auto branch=style_.branchAfter(playerStep_);
            const bool link=b.swing==1&&age<branch;
            const bool recover=(b.swing==3&&age>=strike(b,b.clip).close)||(b.swing==2&&age>=b.info.finish);
            command_.submit(input,b.swing!=0,link||recover,b.live.volty.meter);
            if(!b.swing&&command_.pending())counter_.accept(b.reaction,b.counter);
        }
    }
    const auto call=i>=allies_?calls_.find(b.info.actor):nullptr;
    const auto* profile=i>=partySize_?decisions_.hostile(b.info.actor):nullptr;
    const auto* boss=i>=allies_?bosses_.find(b.info.actor):nullptr;
    // 3d5d44: selector 108 draws even for a single entry.
    auto drawStrike=[&]{return profile->strike(damageRandom_.next());};
    const bool duel=challenge()&&i>=allies_;
    const auto* partner=(i&&i<partySize_)||duel?
        decisions_.partner(b.info.actor,b.live.hp,b.live.stats.maxHp,duel):nullptr;
    if(profile&&profile->cluster&&!b.alert){
        unsigned close=0;
        for(size_t j=i<allies_?allies_:0;j<(i<allies_?bodies_.size():allies_);++j)
            if(bodies_[j].live.hp&&!bodies_[j].fade&&dist(b.pos,bodies_[j].pos)<=profile->radius)++close;
        b.alert=close>=profile->cluster;
    }
    if(!b.swing&&!b.calling){
        if(!b.decided)b.detourTicks=0;
        if(profile&&b.reply){
            const auto source=*b.reply;
            b.reply.reset();
            if(bodies_[source].live.hp){
                // Incoming-damage hook: target the actual attacker and run
                // selector 108 without the normal post-attack wait. Never
                // skip a live stun, interrupt a swing or reply to a corpse.
                b.target=source;b.decided=true;
                b.selection=drawStrike();
                b.cooldown=b.postWait=b.retreat=b.detourTicks=0;
            }
        }
        if(partner&&links_.active.id&&!state.has(RoadConditions::Confuse)&&linkTurn(i,*partner))return;
        if(i&&((!b.decided&&!b.plan.guard&&!b.plan.withdraw&&(!boss||boss->scanning(b.bossState)))||!bodies_[b.target].live.hp)){
            if(!bodies_[b.target].live.hp){b.plan={};b.bossState={};b.returnClip=0;b.observedSwing=0;}
            b.decided=false;b.target=target(i);
        }
        if(i>=allies_&&bodies_[b.target].orders.hiding)b.target=target(i);
        if(i&&i<partySize_&&b.orders.order&&!state.has(RoadConditions::Confuse)){
            auto& order=b.orders;
            if(order.order==6){
                setRoadGuard(b.reaction,b.guard,false);
                if(!order.hiding||(b.clip!=16&&b.clip!=19))play(b,16,false);
                order.hiding=true;return;
            }
            if(order.order==5&&b.target!=i){
                setRoadGuard(b.reaction,b.guard,false);
                play(b,4);navigate(b,angle(bodies_[b.target].pos,b.pos),500,b.stride);return;
            }
            if(order.order==1||order.order==4){
                if(!bodies_[order.on].live.hp){
                    order.clear();b.plan={};b.combo=nullptr;b.decided=false;
                }
                else{
                    b.target=order.on;
                }
            }else if(order.order==2||order.order==3){
                const auto& ally=bodies_[order.on];
                if(!ally.live.hp){order.clear();b.assignment={};}
                else if(order.order==3&&ally.target>=allies_&&bodies_[ally.target].live.hp)
                    b.target=ally.target;
            }
        }
        const bool canDefend=profile&&profile->guardClip;
        if(boss&&b.guard&&!b.bossState.guard)setRoadGuard(b.reaction,b.guard,false);
        if((!partner&&!canDefend&&!boss)||b.target==i)setRoadGuard(b.reaction,b.guard,b.target!=i&&!i&&(input.held&Cross)&&!command_.pending());
        if(b.target==i){play(b,1);return;}
        auto& enemy=bodies_[b.target];
        const auto face=angle(b.pos,enemy.pos),gap=dist(b.pos,enemy.pos);
        if(!partner&&!canDefend&&!boss&&b.guard){b.yaw=face;play(b,8);return;}
        scene::CombatTravelContext travel{};
        travel.playerIdentityMatches=!i;
        auto pace=[&](float magnitude){
            return b.stride>.01f?b.stride*scene::combatTravelSpeed(magnitude,travel):0.f;
        };
        const auto separation=std::max(0.f,gap-b.info.radius-enemy.info.radius);
        if(partner&&b.orders.order==4&&!state.has(RoadConditions::Confuse)){
            bait(b,separation,face);return;
        }
        if(boss&&!b.decided){
            unsigned live=0;
            float arc=diff(b.yaw,face),nearby=separation;
            for(size_t j=0;j<allies_;++j){
                const auto& other=bodies_[j];if(!other.live.hp||other.fade)continue;
                ++live;
                if(!boss->scanning(b.bossState))continue;
                const auto distance=std::max(0.f,dist(b.pos,other.pos)-b.info.radius-other.info.radius);
                const auto delta=diff(b.yaw,angle(b.pos,other.pos));
                if(boss->rear(distance,delta)&&(!boss->rear(nearby,arc)||distance<nearby)){
                    nearby=distance;arc=delta;
                }
            }
            const auto pick=boss->step(b.bossState,nearby,arc,b.live.hp,b.live.stats.maxHp,live,
                enemy.swing?anim_.motionGeneration(enemy.node):0,rng_,damageRandom_);
            using Act=BossDecisions::Action;
            setRoadGuard(b.reaction,b.guard,pick.action==Act::Guard);
            switch(pick.action){
            case Act::Guard:b.yaw=face;play(b,pick.clip);return;
            case Act::Idle:play(b,1);return;
            case Act::Pursue:play(b,4);navigate(b,face,gap,pace(1));return;
            case Act::Attack:b.decided=true;b.selection=pick.clip;b.postWait=0;break;
            }
        }
        if(partner&&partnerTurn(b,*partner,separation,face,scene::combatTravelSpeed(1,travel)))return;
        auto wait=[&](unsigned limit){return limit?rng_()%limit:0u;};
        auto chooseStrike=[&](unsigned post){
            b.selection=drawStrike();
            b.decided=true;b.postWait=wait(post);
        };
        auto backAway=[&]{
            --b.plan.withdraw;
            play(b,4);navigate(b,face+3.14159265f,float(b.plan.separation),pace(1));
        };
        auto defend=[&]{
            --b.plan.guard;b.yaw=face;
            setRoadGuard(b.reaction,b.guard,true);play(b,profile->guardClip);
        };
        if(canDefend){
            if(b.plan.withdraw&&separation<=b.plan.separation){backAway();return;}
            b.plan.withdraw=0;
            if(b.plan.afterGuard){b.plan.guard=b.plan.afterGuard;b.plan.afterGuard=0;}
            if(b.plan.guard){
                const auto generation=anim_.motionGeneration(enemy.node);
                if(enemy.swing&&separation<profile->nearLimit&&generation!=b.observedSwing){
                    b.observedSwing=generation;
                    const bool critical=profile->critical(b.live.hp,b.live.stats.maxHp);
                    const auto roll=rng_()%100;
                    if(!critical&&roll<profile->withdrawEnd){
                        setRoadGuard(b.reaction,b.guard,false);
                        b.plan={};b.plan.withdraw=profile->reactTicks;b.plan.separation=profile->reactDistance;
                        b.plan.afterGuard=profile->reactGuard;backAway();return;
                    }
                    if(roll<(critical?profile->criticalAttackEnd:profile->attackEnd)){
                        b.plan.guard=0;chooseStrike(0);
                    }
                }
                if(b.plan.guard){defend();return;}
            }
            setRoadGuard(b.reaction,b.guard,false);
        }
        if(profile&&!b.decided){
            if(b.retreat){
                if(separation<=profile->retreat&&--b.retreat){
                    play(b,4);navigate(b,face+3.14159265f,float(profile->retreat),pace(1));return;
                }
                b.retreat=0;b.cooldown=profile->retreatGuard;
            }
            if(b.cooldown){b.yaw=face;play(b,1);return;}
            if(separation<profile->farLimit){
                const bool team=(profile->mode==1||canDefend)&&std::any_of(
                    i<allies_?bodies_.begin():bodies_.begin()+allies_,
                    i<allies_?bodies_.begin()+allies_:bodies_.end(),
                    [&](const Body& other){return &other!=&b&&other.live.hp>0;});
                const auto choice=profile->select(separation,b.live.hp,b.live.stats.maxHp,b.alert,rng_()%100,team);
                using Action=FieldDecisions::Action;
                switch(choice.action){
                case Action::Wait:b.cooldown=wait(choice.duration);b.yaw=face;play(b,1);return;
                case Action::Retreat:
                    if(canDefend){
                        b.plan.withdraw=profile->retreatTicks;b.plan.separation=unsigned(profile->retreat);
                        b.plan.afterGuard=profile->retreatGuard;backAway();return;
                    }
                    b.retreat=profile->retreatTicks;return;
                case Action::Guard:
                    b.plan.guard=wait(choice.duration);
                    if(b.plan.guard)defend();else play(b,1);
                    return;
                case Action::Attack:
                    chooseStrike(choice.duration);
                    if(canDefend){
                        if(profile->critical(b.live.hp,b.live.stats.maxHp))b.returnClip=profile->returnClip;
                        else if(separation<profile->nearLimit){
                            b.plan.separation=profile->earlyDistance;b.plan.withdraw=profile->earlyTicks;
                            backAway();return;
                        }
                    }
                    break;
                case Action::Call:
                    if(!call||!profile->calls(call->clip))return;
                    b.calling=true;b.age=0;b.yaw=face;
                    play(b,call->clip,false);break;
                case Action::Control:
                    if(canDefend){b.plan.guard=profile->retreatGuard+wait(profile->retreatGuard);defend();}
                    return;
                case Action::Approach:break;
                }
            }
        }
        const bool attack=i?((profile||partner||boss)?b.decided:!b.cooldown):command_.pending();
        // Keep the same action through pursuit, even in a crowd. Allies
        // and the player also approach using the move they will execute.
        if(i&&!profile&&!partner&&!boss&&attack&&!b.decided){
            b.selection=rng_()%3==0?b.info.alternate:25u;b.decided=true;
        }
        const unsigned wanted=!i?(command_.kind()==2?b.info.alternate:chain_.first.clip):
            b.decided&&b.selection?b.selection:partner?partner->opener:25u;
        const bool rear=boss&&boss->rearClip==wanted;
        // A free pursuit step belongs to the decision graph, not to
        // the first equipped attack. Clive can shoot farther than his
        // decision range and would otherwise wait forever outside it.
        const auto* chosen=partner?partyMoves_.find(b.info.actionPage(),wanted):nullptr;
        // Type 501 attack travel uses the same receiver projection as
        // the reach test. A second actor behind that contact point but
        // in front of the target's origin must not trigger a detour.
        auto receiver=enemy.pos;
        const auto range=!attack?std::optional<bool>(false):(rear||(chosen&&chosen->kind==3))?std::optional<bool>(true):
            geometry_.inRange(posed_,b.info.key(),enemy.info.key(),wanted,&receiver);
        const float reach=i&&strike(b,wanted).projectile?680.f:107.f;
        if(b.calling){
            // This action has neither a melee strike nor a projectile.
        }else if((i||attack)&&!range.value_or(gap<=reach)){
            // Finish slightly inside range; rounding the last world-space
            // step to zero just outside reach must not stall the attack.
            play(b,4);
            const float step=std::min(range?gap:gap-reach+1.f,pace(1));
            if(i){
                const auto surface=attack&&range.has_value()?dist(b.pos,receiver):0.f;
                const bool detour=surface>.01f?
                    navigate(b,angle(b.pos,receiver),surface,std::min(step,surface)):
                    navigate(b,face,gap,step);
                b.detourTicks=attack&&detour?b.detourTicks+1:0;
                // Non-player attack approaches cancel on sustained detour.
                // Resume the decision graph, never launch through a crowd.
                if(b.detourTicks>=180){
                    b.decided=false;b.combo=nullptr;b.plan={};b.postWait=b.returnClip=b.detourTicks=0;
                    play(b,1);return;
                }
                if(detour)return;
            }else{
                b.yaw=face;
                move(b,face,step);
            }
            const float after=dist(b.pos,enemy.pos);
            // Another combatant may occupy the ideal approach position.
            // Use the actual contact envelope when no closer step is possible.
            if(!attack||after>=150.f||after<gap-.01f)return;
        }
        if(!b.calling&&attack){
            if(!rear)b.yaw=angle(b.pos,enemy.pos);
            if(!partner)b.combo=nullptr;
            if(b.combo){
                b.swing=1;b.postWait=wait(b.combo->post);
                b.magicTier=1;
                if(chosen&&chosen->id==14&&chosen->kind<=1){
                    // 39a750: cap the random tier using the caster's attack
                    // stat, then retain that tier throughout the release.
                    unsigned cap=1;
                    while(cap<3&&b.info.strength>=int(partyMoves_.thresholds[cap]))++cap;
                    const unsigned tier=1+damageRandom_.modulo(cap);
                    b.magicTier=1u<<(tier-1);
                    const auto charge=partyMoves_.delay[tier];
                    if(charge>b.magicHaste){
                        b.swing=0;b.castVariant=chosen->id;
                        b.support={b.target,13,charge-b.magicHaste,chosen->clip};
                        play(b,13);advanceSupport(i);return;
                    }
                }
            }else b.swing=i?wanted-24:command_.kind();
            b.hit=b.landed=false;b.age=0;
            if(!i){
                playerStep_=0;
                if(b.swing==1&&style_.sequence.size()==1)b.swing=3;
                if(b.swing==2)b.live.volty.meter=std::max(0,b.live.volty.meter-b.conditions.voltyCharge(10));
                command_.clear();
            }
            b.contacted.clear();play(b,wanted,false);
        }else if(!i&&amount>.2f){
            b.yaw=locked_?face:b.yaw+std::clamp(diff(b.yaw,yaw),-.4f,.4f);
            play(b,amount<.6f?3:4);move(b,yaw,pace(amount));
        }else if(!b.calling){if(i||locked_)b.yaw=face;play(b,1);}
    }
    if(b.calling){
        if(++b.age<3)return;
        const unsigned age=b.age-3;
        attacks_.motion(*sound_,unsigned(i),b.info.actor,call->clip,age);
        effects_.layer(b.info.actor,call->clip,age,tick_,b.pos,b.yaw);
        if(call->due(age))reinforce(*call);
        if(age>=call->duration){
            attacks_.cancel(*sound_,unsigned(i));
            b.calling=b.decided=false;b.postWait=b.cooldown=0;play(b,1);
        }
        return;
    }
    if(!b.swing)return;
    const auto clip=b.clip;
    const auto* program=partyMoves_.find(b.info.actionPage(),clip);
    const auto& moveData=strike(b,clip);
    const auto start=moveData.open,end=moveData.close;
    auto& enemy=bodies_[b.target];++b.age;
    const auto* styled=!i&&style_.moves.contains(clip)?&style_.moves.at(clip):nullptr;
    vocals_.advance(*sound_,anim_,b.node,double(tick_));
    if(b.age>=3){
        if(styled){
            for(const auto& cue:styled->cues)if(!cue.bank&&cue.age==b.age-3&&sound_->hasEffect(0,cue.id))
                sound_->effect(0,cue.id,uint8_t(cue.gain),64,0x10000000u);
        }else attacks_.motion(*sound_,unsigned(i),b.info.actor,clip,b.age-3);
        effects_.layer(b.info.actor,clip,b.age-3,tick_,b.pos,b.yaw);
        if(i<partySize_&&program&&program->kind==3){
            auto gift=homing_.find(b.info.actor);
            if(gift!=homing_.end()&&gift->second.clip==clip&&gift->second.launch==b.age-3)
                launchGift(i,gift->second,*program);
            const auto it=summons_.find(b.info.actor);
            if(it!=summons_.end()&&it->second.clip==clip&&it->second.due(b.age-3))summon(i,it->second);
        }
    }
    const bool ranged=moveData.projectile!=0;
    for(const auto& volume:moveData.volumes)if(b.age==volume.launch+3&&enemy.live.hp){
        const auto origin=volume.targeted?enemy.pos:b.pos;
        const auto visual=moveData.volumes.size()>1?volume.anchor(origin,b.yaw):origin;
        casts_.push_back({i,tick_,origin,b.yaw,clip,&volume,
            // Equipped radial effects already have individually scaled
            // animation layers. Do not spawn the unrelated NPC cast again.
            volume.radial()&&(styled||moveData.volumes.size()==1)?0:
                effects_.cast(volume.actor,tick_,visual,b.yaw,!volume.targeted&&!volume.radial(),b.info.actor),
            anim_.motionGeneration(b.node),0,program?program->payload.at(&volume-moveData.volumes.data()):
                styled?styled->payload.at(&volume-moveData.volumes.data()):0});
    }
    auto launch=[&](const PartyActions::Launch* cue=nullptr){
        auto root=b.pos;
        float heading=b.yaw+(cue?cue->yaw:0.f);
        if(cue&&cue->mount!="-"){
            if(cue->local!=Point{}){
                const float c=std::cos(b.yaw),s=std::sin(b.yaw);
                root[0]+=c*cue->local[0]+s*cue->local[2];
                root[1]+=cue->local[1];
                root[2]+=c*cue->local[2]-s*cue->local[0];
                heading=angle(root,enemy.pos);
            }
            const auto prefix=world_.nodes[b.node].name+"/";
            const auto suffix="/"+cue->mount+"@";
            for(size_t n=0;n<world_.nodes.size();++n){
                const auto& name=world_.nodes[n].name;
                if(!name.starts_with(prefix)||name.find(suffix)==std::string::npos)continue;
                const auto& pose=collisionFrame().nodes.at(n).world;
                root={pose[12],pose[13],pose[14]};break;
            }
        }
        auto flight=geometry_.launch(b.info.key(),clip,root,heading,enemy.pos,b.age-3);
        check(flight.active,"Missing attack flight");
        if(cue){
            if(flight.rule.kind==1||flight.rule.kind==5)flight.elevation=cue->pitch;
            else if(flight.rule.kind==2)flight.floor+=b.pos[1]-root[1];
        }
        const auto visual=effects_.cast(moveData.projectile,tick_,flight.position,heading,true,b.info.actor,flight.roll);
        const auto parameter=cue?program->payloadAtLaunch(*cue,b.magicTier,flight.burstActor!=0):
            styled?styled->parameter:0u;
        shots_.push_back({i,b.target,flight.position,clip,visual,heading,flight,{},parameter});
    };
    if(styled){
        if(ranged&&b.age==styled->launch+3)launch();
        for(const auto& window:styled->windows){
            if(b.age<window.open+3||b.age>=window.close+3)continue;
            if(b.age==window.open+3){
                b.contacted.clear();
                geometry_.playerMove(style_.techniques.action(clip),window.parameter,style_.offset);
            }
            melee(i,clip,window.parameter);
        }
    }else if(program){
        for(const auto& cue:program->shots)if(b.age==cue.age+3&&(cue.tiers&b.magicTier))launch(&cue);
        for(const auto& window:program->windows){
            if(!(window.tiers&b.magicTier)||b.age<window.open+3||b.age>=window.close+3)continue;
            if(b.age==window.open+3)b.contacted.clear();
            melee(i,clip,window.parameter);
        }
    }else{
        // Repeat only at explicit spawn + invocation pairs in the cast motion.
        const auto& repeat=moveData.repeats;
        if(ranged&&b.age>=3&&std::binary_search(repeat.begin(),repeat.end(),b.age-3))
            launch();
        if(!ranged&&b.age>=end+3)for(size_t j=0;j+1<repeat.size();j+=2){
            const auto open=repeat[j]+3,close=repeat[j+1]+3;
            if(b.age==open)b.contacted.clear();
            if(b.age>=open&&b.age<close)melee(i,clip);
            if(b.age<close)return;
        }
        if(end>start&&b.age>=start+3&&b.age<end+3){
            if(ranged){
                if(!b.hit){launch();b.hit=true;}
            }else melee(i,clip);
        }
    }
    const bool residentChain=duel&&b.combo&&b.combo->next&&clip==b.combo->opener;
    const unsigned continuation=residentChain?b.combo->next:program?program->next:0u;
    const unsigned at=residentChain?b.combo->branch:program?program->branch:0u;
    const bool link=b.combo&&continuation&&b.age==at+3&&enemy.live.hp&&
        b.combo->follow(b.landed,rng_()%100);
    if(link||b.grabNext){
        attacks_.cancel(*sound_,unsigned(i));
        ++b.swing;b.age=0;b.hit=b.landed=false;b.yaw=angle(b.pos,enemy.pos);
        b.contacted.clear();play(b,b.grabNext?b.grabNext:continuation,false);b.grabNext=0;
        return;
    }
    const auto branch=!i?style_.branchAfter(playerStep_):0u;
    if(!i&&b.swing==1&&branch&&b.age==branch+3&&command_.kind()==1&&enemy.live.hp){
        attacks_.cancel(*sound_,0);command_.clear();
        ++playerStep_;
        b.swing=playerStep_+1==style_.sequence.size()?3:1;
        b.age=0;b.hit=b.landed=false;b.yaw=angle(b.pos,enemy.pos);
        b.contacted.clear();play(b,style_.sequence.at(playerStep_),false);
        return;
    }
    // A projectile only has a one-tick spawn window. Its owner may still
    // be casting long after launch, with authored sound/pose markers.
    // Wait for the motion, not the projectile: its travel is independent.
    // Source field decisions wait for action completion before starting the
    // selected timer. Do not add a second generic recovery to the motion.
    const bool authored=profile||boss||b.combo||(!ranged&&!moveData.repeats.empty());
    if((!i||ranged||authored)&&!anim_.motionComplete(b.node,double(tick_)))return;
    if(b.age>=((!i||authored)?end+3:end+12)&&(i||b.swing!=1||b.age>=branch+3)){
        attacks_.cancel(*sound_,unsigned(i));
        b.swing=0;b.decided=false;b.cooldown=authored?b.postWait:(i?20+rng_()%48:0);
        const auto recovery=b.combo?b.combo->afterAction:b.returnClip;
        b.returnClip=0;
        if(recovery&&transitions_.transition(1,6)){
            if(enemy.live.hp)b.yaw=angle(b.pos,enemy.pos);
            play(b,recovery,false);
        }else play(b,1);
    }
}
bool RoadBattle::advanceShot(Shot& shot){
    auto& f=shot.flight;
    geometry_.advance(f);
    shot.position=f.position;shot.yaw=f.yaw;
    if(shot.item){
        // Unlike a homing spell this travels along the launch heading.
        // Resistance can reject an effect but does not let the bag continue.
        bool hit=false;
        for(size_t j=allies_;!f.expired&&j<bodies_.size();++j){
            const auto& b=bodies_[j];
            if(!b.live.hp||b.fade||protectedTarget(shot.from,b,0)||
               !geometry_.overlap(collisionFrame(),f,b.info.key()))continue;
            inflict(shot.from,j,medicine_.effect(shot.item),medicine_.power(shot.item));
            hit=true;break;
        }
        for(unsigned k=0;k<3;++k)shot.position[k]+=shot.visualOffset[k];
        effects_.track(shot.visual,tick_,shot.position,f.yaw,hit||f.expired,true);
        return hit||f.expired;
    }
    const auto [first,last]=contactRange(shot.from,shot.clip);
    const auto selectedOnly=geometry_.targetMode(bodies_[shot.from].info.key(),shot.clip)==0;
    const auto overlaps=[&](size_t j){
        const auto& b=bodies_[j];
        return j!=shot.from&&b.live.hp&&!b.fade&&!shot.touched.contains(j)&&
            geometry_.overlap(collisionFrame(),f,b.info.key());
    };
    if(!f.burst){
        bool hit=false;
        for(size_t j=first;j<last&&!hit;++j){
            if((selectedOnly&&j!=shot.to)||!overlaps(j))continue;
            hit=f.burstActor||contact(shot.from,j,shot.clip,shot.parameter,&shot.critical);
        }
        const float release=!hit&&f.expired&&!shot.from&&style_.moves.contains(shot.clip)?
                            style_.moves.at(shot.clip).releaseLimit:0.f;
        effects_.track(shot.visual,tick_,f.position,f.yaw,hit||f.expired,(hit&&!f.burstActor)||release>0,
                       f.speed,release);
        if(!hit&&!f.expired)return false;
        if(!geometry_.detonate(f))return true;
        shot.visual=0;
        effects_.cast(f.burstActor,tick_,f.burstOrigin,f.yaw,false);
    }
    if(f.expired)return true;
    for(size_t j=first;j<last;++j)
        if(overlaps(j)&&contact(shot.from,j,shot.clip,shot.parameter,&shot.critical))shot.touched.insert(j);
    return false;
}
void RoadBattle::finish(bool win){
    if(links_.active.id)setLink(0);
    end_=tick_;victory_=win;
    advanceGifts(true);
    retireSummons();
    for(size_t i=0;i<partySize_;++i)
        save_.progress.setAilment(bodies_[i].info.actor,bodies_[i].live.hp&&!bodies_[i].cleanses?bodies_[i].conditions.current:0);
    for(size_t i=1;i<partySize_;++i)if(bodies_[i].support)cancelSupport(i);
    // Damage stops on the lethal contact. The attack animation still owns
    // its markers through the pre-victory lead (including post-hit flashes).
    // Retire travelling spell bodies now; no projectile simulation follows.
    if(win&&winEvent_.lead){
        for(const auto& s:shots_)effects_.track(s.visual,tick_,s.position,s.yaw,true,false);
        for(const auto& c:casts_)effects_.track(c.visual,tick_,c.origin,c.yaw,true,false);
    }else effects_.finish();
    attacks_.clear(*sound_);
    if(!win&&challenge()){
        // Task 805/1 resumes the resident conversation. Keep item use,
        // reserve party and meter; no victory loot, despawn or Game Over.
        const auto& p=bodies_.front();
        save_.campaign.actors[p.info.actor]={1,p.live.stats.maxHp,p.live.volty.meter};
        sound_->stop(0,winEvent_.fade);
    }else if(!win){
        lossEye_=eye_;lossAim_=aim_;lossEvent_.begin(*sound_);
    }
    if(win){
        sound_->stop(0,winEvent_.fade);
        if(!bodies_[winner_].live.hp)winner_=0;
        winEvent_.choose(rng_()%100);
        sound_->prepare(1,winEvent_.music,winEvent_.volume);sound_->start(1);
        resultsAt_=end_+winEvent_.lead+winEvent_.hold+winEvent_.blur;
        auto grant=[&](unsigned id,unsigned quantity){
            auto& count=save_.progress.inventory[id];
            const unsigned added=std::min(quantity,bagCatalog_.space(save_,loadout_,id));
            drops_.insert(drops_.end(),added,id);
            count+=added;
        };
        for(size_t i=allies_;i<bodies_.size();++i){
            const auto& enemy=bodies_[i].info;xp_+=enemy.xp;coins_+=enemy.coins;
            if(enemy.actor<=304){
                theft_.awardGrowth(enemy.actor,medicine_,save_.progress,grant);
            }else if(enemy.item&&!bodies_[i].theft.depleted&&rng_()%100<partyEffects_.dropChance(enemy.drop)){
                grant(enemy.item,enemy.qty);
            }
        }
        if(lastDefeated_){
            const auto& target=bodies_.at(*lastDefeated_);
            if(target.theft.personal&&!target.theft.depleted){
                unsigned luck=0;
                for(size_t i=0;i<partySize_;++i)luck+=medicine_.personalLuck(save_,bodies_[i].info.actor);
                const auto roll=damageRandom_.modulo(100);
                const auto resistance=damageRandom_.modulo(250);
                if(RoadTheft::normalDrop(luck/unsigned(partySize_),unsigned(std::max(0,target.info.luck))/8,
                                         partyEffects_.items,roll,resistance))
                    grant(target.theft.personal,1);
            }
        }
        coins_=partyEffects_.dagols(coins_);
        xp_=partyEffects_.xp(xp_);
        gear_.train(save_,loadout_,weaponFinishes_);
        save_.progress.inventory[0]=unsigned(std::min<uint64_t>(99999999,uint64_t(save_.progress.inventory[0])+coins_));
        auto opening=partyRows();
        opening.front().adjustment=gear_.accessoryAdjustment(loadout_);
        for(auto& row:opening){
            const auto conditional=conditions_.at(row.actor).trained(save_.progress.counters,row.actor)
                .statChange(save_.progress.clock[1]);
            for(unsigned n=0;n<4;++n)
                row.adjustment[n]+=int(save_.progress.boost(row.actor,n))+conditional[n];
        }
        for(size_t i=0;i<partySize_;++i){
            auto& b=bodies_[i];
            auto& earned=save_.progress.counters[PartyGrowth::key(b.info.actor)];
            earned=opening[i].afterAward(xp_,i==0);
            const auto& source=conditions_.at(b.info.actor);
            const auto skill=source.reflect(save_.progress.counters,b.info.actor,b.live.hp>0,i==0,b.usedLink);
            // Skill HP is independent of the level curve; a rank-up alone
            // changes the cap without restoring lost HP.
            b.info.maxHp+=skill.delta(0x6c)-b.conditions.delta(0x6c);
            const auto gains=growth_->at(b.info.actor,earned);
            b.live.stats.maxHp=int(std::min(9999u,b.info.maxHp+gains.hp));
            if(gains.level>b.info.level&&b.live.hp){
                b.live.hp=b.live.stats.maxHp;
                b.conditions.apply(19);
                save_.progress.setAilment(b.info.actor,0);
            }
            save_.campaign.actors[b.info.actor]={std::max(1,b.live.hp),b.live.stats.maxHp,b.live.volty.meter};
        }
        status_->begin(opening,coins_,xp_);
    }
    dialogue_->clear();
    std::cout<<"road_outcome win="<<win<<" hits="<<hits_<<" coins="<<coins_<<" xp="<<xp_<<'\n';
}
void RoadBattle::pose(){
    const auto now=double(tick_);
    for(auto& b:bodies_){
        anim_.position(now,b.node,b.anchor());anim_.rotation(now,b.node,{0,b.yaw,0});
    }
    auto& p=bodies_.front();
    Point look{p.pos[0]+235*std::sin(orbit_),p.pos[1]-80,p.pos[2]+235*std::cos(orbit_)};
    Point eye{look[0]-1100*std::sin(orbit_),look[1]-520,look[2]-1100*std::cos(orbit_)};
    for(int i=0;i<3;++i){
        eye_[i]=std::lerp(eye_[i],eye[i],tick_?.15f:1.f);aim_[i]=std::lerp(aim_[i],look[i],tick_?.15f:1.f);
    }
    if(victory_&&tick_>=end_+winEvent_.lead)
        winEvent_.camera(bodies_[winner_].pos,bodies_[winner_].yaw,float(tick_-end_-winEvent_.lead),eye_,aim_);
    if(end_&&!victory_&&!challenge())lossEvent_.camera(tick_-end_,p.pos,lossEye_,lossAim_,eye_,aim_);
    anim_.position(now,camera_,eye_);anim_.position(now,world_.nodes.at(camera_).cameraTarget,aim_);
    faces_.update(tick_);posed_=anim_.evaluate(now);dynamics_.update(posed_,tick_);hud_->update(hudClock_,p.live,false);
    scenery_->step(posed_,scene::sourceCameraWorld(eye_,aim_));
    posed_.geometryOpacity=scenery_->opacities();
}
// The encounter owns HP until settlement. Both the full Triangle menu and
// the short L1 picker must validate a fresh live snapshot, never the HP
// saved on the way into the fight. Keep nonparticipants in the journal.
FieldSave RoadBattle::snapshot()const{
    FieldSave s=save_;
    s.companions.clear();
    for(size_t i=0;i<partySize_;++i){
        const auto& b=bodies_[i];
        if(i)s.companions.push_back(b.info.actor);
        s.campaign.actors.at(b.info.actor)={b.live.hp,b.live.stats.maxHp,b.live.volty.meter};
        s.progress.setAilment(b.info.actor,b.conditions.current);
    }
    return s;
}
FieldSave RoadBattle::beginMenu(){
    command_.clear();backstep_={};input_.reset();mouse_={};
    return snapshot();
}
void RoadBattle::menuSound(unsigned cue){
    if(sound_->hasEffect(0,cue))sound_->effect(0,cue,112,64,0);
}
bool RoadBattle::selectOpponent(unsigned id){
    if(!medicine_.quantity(save_,id,true))return false;
    BattleBag next;
    next.direct=!itemsOpen();
    if(next.direct)next.stacks.push_back({id,medicine_.stock(save_,id),true});
    else{next.stacks=bag_.stacks;next.item=bag_.item;}
    next.hostile=true;
    next.heading="Select enemy";
    for(size_t j=allies_;j<bodies_.size();++j){
        const auto& b=bodies_[j];
        if(!b.live.hp||b.fade)continue;
        if(j==bodies_[0].target)next.target=unsigned(next.targets.size());
        next.targets.push_back({unsigned(j),1,true,
            std::format("{}  {}/{}",b.info.name,b.live.hp,b.live.stats.maxHp)});
    }
    if(next.targets.empty())return false;
    if(next.target>=next.visible)next.first=next.target+1-next.visible;
    bag_=std::move(next);command_.clear();input_.reset();menuSound(1);
    return true;
}
void RoadBattle::inspect(size_t index){
    const auto& b=bodies_.at(index);
    const auto& f=b.info;
    // Delivery can arrive after the hostile picker has been destroyed.
    // The report rows are labels, never actor IDs for the ally selector.
    bag_.hostile=true;bag_.report=true;bag_.heading=f.name;bag_.targets.clear();bag_.first=bag_.target=bag_.age=0;
    auto line=[&](std::string label){bag_.targets.push_back({0,0,true,std::move(label)});};
    line(std::format("Level  {}",f.level));
    line(std::format("HP  {} / {}",b.live.hp,b.live.stats.maxHp));
    line(std::format("Strength  {}",f.strength));
    line(std::format("Defense  {}",f.defense));
    line(std::format("Evasion  {}",f.evade));
    line(std::format("Luck  {}",f.luck));
    line(std::format("EXP  {}",f.xp));
    line(std::format("Dagol  {}",f.coins));
}
bool RoadBattle::heal(unsigned id,unsigned actor){
    if(!canUseItem())return false;
    if(medicine_.opponent(id))return selectOpponent(id);
    return startItem(id,actor);
}
bool RoadBattle::discard(const BagRemoval& request){
    return menuAvailable()&&request.apply(save_);
}
bool RoadBattle::canUseItem()const{
    if(entering()||ended()||done_||contactHold_||orders_.sequence||itemAction_.id||command_.pending())return false;
    const auto& p=bodies_.front();
    if(!p.live.hp||p.swing||p.guard||p.fall.stage||p.stun||p.calling||p.support)return false;
    switch(p.conditions.current){
        case RoadConditions::Confuse:case RoadConditions::Freeze:case RoadConditions::Petrify:
        case RoadConditions::Bind:case 10:return false;
    }
    return (p.clip==1||p.clip==3||p.clip==4)&&transitions_.transition(p.clip==1?1:3,12);
}
bool RoadBattle::startItem(unsigned id,unsigned target){
    if(!canUseItem()||!medicine_.quantity(save_,id,true))return false;
    const bool hostile=medicine_.opponent(id);
    if(hostile){
        if(target<allies_||target>=bodies_.size()||!bodies_[target].live.hp||bodies_[target].fade)return false;
    }else if(medicine_.escape(id)){
        if(!escapable_||target!=1)return false;
    }else if(!medicine_.eligible(snapshot(),id,target,true))return false;
    const bool thrown=hostile&&!medicine_.analysis(id);
    itemAction_={id,target,thrown?65u:15u,thrown};
    input_.reset();backstep_={};command_.clear();
    return true;
}
void RoadBattle::advanceItem(){
    auto& use=itemAction_;
    auto& p=bodies_.front();
    if(use.turning){
        p.yaw=angle(p.pos,bodies_.at(use.target).pos);
        use.turning=false;return;
    }
    if(!use.started){
        play(p,use.clip,false);
        if(p.clip!=use.clip){use={};return;}
        use.started=true;use.motion=anim_.motionGeneration(p.node);return;
    }
    if(use.motion!=anim_.motionGeneration(p.node)||p.clip!=use.clip){use={};return;}
    // Resident task 8/9 owns the debit. The marker follows the animation,
    // so holds and discarded pre-release actions cannot spend inventory.
    if(!use.released&&anim_.animationTime(p.node,double(tick_))>=(use.clip==65?28.f:1.f)){
        use.released=true;
        if(use.clip==65){
            if(medicine_.debitBattle(save_,use.id)){
                auto flight=geometry_.launch(p.info.key(),use.clip,p.pos,p.yaw);
                // The shared 4020 renderer already includes its default
                // placement. Shift the visual by the item's authored delta.
                const auto& o=flight.rule.offset;
                const float s=std::sin(p.yaw),c=std::cos(p.yaw);
                const Point delta={o[0]*c+o[2]*s,o[1]+100.f,o[2]*c-o[0]*s};
                auto visual=p.pos;
                for(unsigned k=0;k<3;++k)visual[k]+=delta[k];
                const auto handle=effects_.cast(flight.rule.projectile,tick_,visual,p.yaw,true);
                shots_.push_back({0,use.target,p.pos,use.clip,handle,p.yaw,flight,{},0,{},use.id,delta});
            }
        }else if(medicine_.analysis(use.id)||medicine_.homing(use.id)){
            if(!launchMedicine(use.id,use.target))menuSound(2);
        }else if(!applyMedicine(use.id,use.target))menuSound(2);
    }
    if(anim_.motionComplete(p.node,double(tick_))){use={};play(p,1);}
}
bool RoadBattle::applyMedicine(unsigned id,unsigned actor,bool delivered){
    if(medicine_.escape(id)){
        if(!escapable_||actor!=1||!medicine_.debitBattle(save_,id))return false;
        unsigned highest=0;
        for(size_t j=allies_;j<bodies_.size();++j)
            if(bodies_[j].live.hp)highest=std::max(highest,bodies_[j].info.level);
        // Overlay 29:387978: guaranteed with a six-level lead, otherwise 90%.
        if(damageRandom_.modulo(100)>=(bodies_[0].info.level>=highest+6?100u:90u)){
            menuSound(2);return true;
        }
        if(links_.active.id)setLink(0);
        auto current=snapshot();
        current.companions=save_.companions;save_=std::move(current);
        retireSummons();
        fled_=done_=true;effects_.finish();attacks_.clear(*sound_);sound_->stop(0,winEvent_.fade);
        return true;
    }
    auto s=snapshot();
    if(delivered?!medicine_.receiveMedicine(s,id,actor):!medicine_.use(s,id,actor,true))return false;
    // Solo formations temporarily bench the field companions. The active
    // target list must never dismiss them from the persistent party.
    s.companions=save_.companions;
    save_=std::move(s);
    for(size_t i=0;i<partySize_;++i){
        auto& b=bodies_[i];
        const auto& saved=save_.campaign.actors.at(b.info.actor);
        const auto oldHp=b.live.hp;
        b.live.hp=saved.hp;
        b.live.volty.meter=saved.volty;
        if(medicine_.remedy(id)&&!save_.progress.ailment(b.info.actor))b.conditions.apply(19);
        if(b.info.actor==actor&&medicine_.protection(id))b.conditions.apply(61,medicine_.protection(id));
        if(!oldHp&&b.live.hp)b.conditions.apply(19);
        if(b.info.actor==actor&&medicine_.recoveryTicks(id))
            b.info.passives.startRecovery(medicine_.recoveryTicks(id));
        speakers_[i].hp=b.live.hp;speakers_[i].participant=b.live.hp>0;
        if(!oldHp&&b.live.hp){
            // A KO stops the AI and its hit timers at the instant of the
            // collapse. Never resume that interrupted attack after revival.
            b.down=b.stun=b.cooldown=b.retreat=b.postWait=b.swing=0;
            b.guard=b.calling=b.decided=false;
            b.combo=nullptr;b.plan={};b.reaction={};b.impulse={};b.counter={};b.fall={};
            b.incoming.reset();b.reply.reset();b.assignment={};b.issued={};b.orders={};
            b.target=target(i);
            play(b,1);
        }
        if(b.live.hp>oldHp)hud_->recovery(uint32_t(i),b.live.hp-oldHp);
    }
    hud_->update(hudClock_,bodies_.front().live,false);
    menuSound(94);
    return true;
}
void RoadBattle::quickStep(uint32_t pressed){
    if(!itemsOpen()){
        const auto state=snapshot();
        for(unsigned id:status_->itemIds()){
            const auto count=medicine_.stock(state,id);
            if(!count)continue;
            bool usable=medicine_.escape(id)?escapable_:medicine_.opponent(id)&&
                std::any_of(bodies_.begin()+allies_,bodies_.end(),[](const auto& b){return b.live.hp&&!b.fade;});
            for(size_t i=0;i<partySize_&&!usable;++i)usable=medicine_.eligible(state,id,bodies_[i].info.actor,true);
            if(id==lastItem_)bag_.item=unsigned(bag_.stacks.size());
            bag_.stacks.push_back({id,count,usable});
        }
        if(!itemsOpen()){menuSound(2);return;}
        if(bag_.item>=bag_.visible)bag_.first=bag_.item+1-bag_.visible;
        command_.clear();menuSound(1);
        return;
    }
    ++bag_.age;
    const auto close=[&]{bag_={};input_.reset();};
    if(bag_.report){
        if((pressed&(L1|Circle|Cross|Triangle))||mouse_.back||mouse_.activate){close();menuSound(3);}
        return;
    }
    if((pressed&(L1|Circle))||mouse_.back){
        menuSound(3);
        if(bag_.choosing()&&!bag_.direct&&!(pressed&L1)){
            bag_.targets.clear();bag_.age=0;bag_.hostile=false;
            bag_.first=bag_.item>=bag_.visible?bag_.item+1-bag_.visible:0;
        }
        else close();
        return;
    }
    auto& cursor=bag_.choosing()?bag_.target:bag_.item;
    const auto prev=cursor;
    const int count=int(bag_.rows().size());
    auto pick=mouse_.activate?mouse_.activate:mouse_.focus;
    if(pick&&*pick<unsigned(count))cursor=*pick;
    else{
        const int shift=(pressed&Down?1:0)-(pressed&Up?1:0)+mouse_.steps%count;
        cursor=unsigned((int(cursor)+shift+2*count)%count);
    }
    if(!bag_.compact()){
        if(cursor<bag_.first)bag_.first=cursor;
        if(cursor>=bag_.first+bag_.visible)bag_.first=cursor+1-bag_.visible;
    }
    if(cursor!=prev)menuSound(0);
    if(!(pressed&Cross)&&(!mouse_.activate||cursor!=*mouse_.activate))return;
    const auto choice=bag_.rows()[cursor];
    if(!choice.enabled){menuSound(2);return;}
    const auto id=bag_.stacks[bag_.item].id;
    if(medicine_.opponent(id)){
        if(!bag_.choosing()){if(!selectOpponent(id))menuSound(2);return;}
        if(!startItem(id,choice.id)){menuSound(2);return;}
        lastItem_=id;
        close();return;
    }
    if(bag_.choosing()){
        if(!heal(id,choice.id)){menuSound(2);return;}
        lastItem_=id;close();return;
    }
    const auto state=snapshot();
    bag_.age=0;bag_.target=0;bag_.all=medicine_.party(id);
    for(size_t i=0;i<(bag_.all?1:partySize_);++i){
        auto actor=bodies_[i].info.actor;
        bag_.targets.push_back({actor,1,medicine_.escape(id)?escapable_:medicine_.eligible(state,id,actor,true)});
    }
    while(!bag_.targets[bag_.target].enabled&&bag_.target+1<bag_.targets.size())++bag_.target;
    menuSound(1);
}
#include "road_orders.inl"
#include "road_links.inl"
void RoadBattle::step(const BattleInputFrame& input){
    if(orders_.sequence){advanceVolty();return;}
    if(links_.page||(links_.available&&menuAvailable()&&(input.pressed&R2))){
        linkStep(input.pressed);mouse_={};return;
    }
    if(orders_.page||(menuAvailable()&&(input.pressed&L2))){
        orderStep(input.pressed);mouse_={};return;
    }
    if(itemsOpen()||(menuAvailable()&&canUseItem()&&(input.pressed&L1))){
        quickStep(input.pressed);mouse_={};return;
    }
    ++hudClock_;++tick_;anim_.advanceMotions(tick_);
    playerHit_=false;
    for(auto& b:bodies_){
        b.reaction.advance(1,b.fall.physics.geometryState);
        b.counter.advance();
    }
    if(end_){
        const bool pressed=(input.pressed&(Cross|Circle|Start))!=0;
        if(victory_&&tick_==end_+winEvent_.lead){
            effects_.finish();
            dialogue_->victory(speakers_[winner_],end_,*sound_);
            for(size_t i=0;i<partySize_;++i)if(speakers_[i].hp>0)
                winEvent_.play(anim_,double(tick_),bodies_[i].info.actor,bodies_[i].info.key());
        }
        if(victory_&&tick_>resultsAt_)done_=status_->advance(pressed,*sound_);
        if(!victory_)done_=challenge()?lossEvent_.withdrawn(tick_-end_):lossEvent_.advance(tick_-end_,pressed,*sound_);
        for(size_t i=allies_;i<bodies_.size();++i)if(!bodies_[i].live.hp)update(i,{});
    }else{
        if(input.pressed&(R1|R3))locked_=!locked_;
        orbit_+=input.camera.x*.036f;
        const auto participants=bodies_.size();
        // Apply motion-owned travel and grounded recoil together, before
        // decisions. A contact later in this tick cannot push just the
        // actors that happen to come after the attacker in roster order.
        for(auto& actor:bodies_){
            if(!actor.live.hp||actor.fade)continue;
            // 201a reads the latest history record once. Sample it before
            // any AI runs so two contacts in a tick cannot queue two attacks.
            if(actor.incoming){
                const auto* rule=decisions_.hostile(actor.info.actor);
                if(rule&&rule->responseChance&&rng_()%100<rule->responseChance)
                    actor.reply=actor.incoming;
                actor.incoming.reset();
            }
            auto next=actor.pos;
            if(actor.swing||actor.clip==10)next=anim_.localPosition(actor.node,double(tick_));
            auto& flight=actor.fall.physics;
            if(flight.geometryState){
                const auto before=flight.position;
                const auto rate=flight.motionSpeed;
                scene::advanceCombatScriptedRecoil(flight,grounded,1);
                next[0]+=flight.position[0]-before[0];next[2]+=flight.position[2]-before[2];
                if(rate!=flight.motionSpeed)anim_.setMotionSpeed(tick_,actor.node,flight.motionSpeed);
            }else if(actor.impulse.velocity!=Point{}){
                const auto delta=scene::advanceCombatGroundImpulse(actor.impulse,grounded,1);
                next[0]+=delta[0];next[2]+=delta[2];
            }
            displace(actor,next);
        }
        collision_.reset();
        for(size_t i=1;i<partySize_;++i)applyOrder(i);
        for(size_t i=0;i<participants&&!done_;++i)update(i,input);
        if(done_)return;
        auto& p=bodies_[0];
        if((locked_||command_.pending())&&p.target)
            orbit_+=std::clamp(diff(orbit_,angle(p.pos,bodies_[p.target].pos)),-.057f,.057f);
        std::erase_if(shots_,[&](Shot& shot){return advanceShot(shot);});
        advanceGifts();
        std::erase_if(casts_,[&](Cast& cast){
            const auto& source=bodies_[cast.from];
            const auto& volume=*cast.volume;
            const auto age=unsigned(tick_-cast.time);
            // Attached casts are released by their owner's motion-end event.
            // 1012/3/2/25: frame 1 attaches 4078/1; the exit stream switches
            // it to 4078/2 even when recoil replaces the action early.
            // Ground-targeted volumes and free projectiles have their own clocks.
            const bool attached=!volume.targeted&&!volume.radial();
            const bool expired=age>=volume.close||(!volume.targeted&&!source.live.hp)||
                (attached&&(!source.swing||anim_.motionGeneration(source.node)!=cast.ownerMotion));
            if(attached){
                const auto anchor=strike(source,cast.clip).volumes.size()>1?volume.anchor(source.pos,cast.yaw):source.pos;
                effects_.track(cast.visual,tick_,anchor,cast.yaw,expired);
            }
            if(expired)return true;
            if(age<volume.open)return false;
            const auto [first,last]=contactRange(cast.from,cast.clip);
            for(size_t j=first;j<last;++j){
                const auto& target=bodies_[j];
                if(j==cast.from||!target.live.hp||(cast.touched&(1u<<j)))continue;
                const auto& pose=collisionFrame();
                const auto test=[&](Point center,float radius){
                    return volume.overlaps(age,volume.targeted?cast.origin:source.pos,cast.yaw,center,radius);
                };
                const auto match=geometry_.receives(pose,target.info.key(),test);
                if(match){if(!*match)continue;}
                else{
                    const auto& anchor=pose.hierarchy.at(target.hurt);
                    auto center=target.info.hurtCenter;
                    for(size_t k=0;k<3;++k)center[k]=anchor[12+k]+target.info.hurtCenter[0]*anchor[k]+
                        target.info.hurtCenter[1]*anchor[4+k]+target.info.hurtCenter[2]*anchor[8+k];
                    if(!test(center,target.info.radius))continue;
                }
                if(contact(cast.from,j,cast.clip,cast.parameter,&cast.critical))cast.touched|=1u<<j;
            }
            return false;
        });
        effects_.sound(*sound_,tick_);
        if(links_.active.id)settleLink();
        if(!p.live.hp)finish(false);
        else if(std::none_of(bodies_.begin()+allies_,bodies_.end(),[](const auto& b){return b.live.hp>0;}))
            finish(true); // Pending entries count toward victory even while untargetable.
    }
    if(tick_%300==0)anim_.discardHistoryBefore(tick_-200);
    pose();
    if(!end_||(victory_&&tick_-end_<winEvent_.lead))effects_.advanceAttacks(anim_,tick_);
    if(!end_||(victory_&&tick_<=resultsAt_)){
        bool blocked=false;
        if(!end_){
            auto p=CombatHud::project(world_,posed_,camera_,bodies_[0].node,renderer_.layout());
            blocked=p&&scene::CombatSpeech::obstructed(p->x,p->y,p->x,p->y);
        }
        dialogue_->stepParty(speakers_,*sound_,tick_,blocked);
    }
    const auto selected=bodies_.front().target;
    hud_->chain(selected?bodies_[selected].reaction.normalCount190:0,playerHit_);
}
void RoadBattle::advance(double seconds,const GamepadFrame& pad,uint32_t held,uint32_t pressed,bool enabled,const MenuActions& mouse){
    double elapsed=std::clamp(seconds,0.,.25)*60;
    if(itemsOpen()&&pad.connected&&pad.ready)pressed|=pad.menuPressed&Directions;
    if(!itemsOpen()||mouse.cancelled||!enabled)mouse_={};
    if(itemsOpen()&&enabled){
        // layout() can cancel the previous page and receive a new click
        // in the same render frame. Only discard the previous page's input.
        if(mouse.focus)mouse_.focus=mouse.focus;
        if(mouse.activate)mouse_.activate=mouse.activate;
        mouse_.steps+=mouse.steps;mouse_.back|=mouse.back;
    }
    input_.sample(pad,held,pressed,enabled);
    if(!enabled){command_.clear();backstep_={};}
    if(entering()){
        entryTick_+=elapsed;
        if(entryTick_<scene::CombatEntry::nominalClose){
            input_.consume();
            return;
        }
        elapsed=entryTick_-scene::CombatEntry::nominalClose;
        entryTick_=-1;
        sound_->effect(0,100,127,64,0);sound_->start(0);
    }
    clock_+=elapsed;
    while(clock_>=1&&!done_){
        --clock_;
        if(contactHold_){
            // Like the duel: keep edges latched until the first playable
            // frame. Only the independent damage popup clock advances.
            --contactHold_;
            hud_->update(++hudClock_,bodies_.front().live,false);
        }else step(input_.consume());
    }
}
void RoadBattle::draw(){
    if(orders_.sequence){
        const auto& q=orders_.sequence;
        auto frame=q.pose->evaluate(double(tick_+q.age));
        environment_.apply(frame,save_.progress.clock);
        // The live arena's particles stay suspended on the field clock.
        frame.ticks=float(tick_);
        renderer_.render(frame,camera_,[this](float t){return anim_.evaluate(t);},nullptr,nullptr,0,true);
        std::vector<gpu::CanvasSprite> special;
        hud_->append(special,[&](uint32_t id){
            return CombatHud::project(world_,frame,camera_,bodies_.at(id).node,renderer_.layout());
        },renderer_.layout());
        renderer_.renderCanvas(special,false);
        return;
    }
    auto frame=posed_;dynamics_.apply(frame);faces_.apply(frame,double(tick_));
    environment_.apply(frame,save_.progress.clock);auto shadow=shadows_.evaluate(frame);
    effects_.apply(frame,world_,camera_);
    const auto target=bag_.hostile&&!bag_.report?bag_.targets.at(bag_.target).id:bodies_.front().target;
    if(!entering()&&!end_&&target)marker_.place(frame,camera_,bodies_.at(target).pos,locked_);
    auto inset=dialogue_->inset(frame);
    if(end_&&!victory_)inset.reset();
    if(inset)renderer_.layout().place(inset->bounds,scene::ViewLayout::Left);
    renderer_.render(frame,camera_,[this](float at){
        auto p=anim_.evaluate(at);effects_.apply(p,world_,camera_);return p;
    },nullptr,&shadow,0,true,inset?&*inset:nullptr);
    effects_.presented(frame.ticks);
    if(entering()||!tick_){
        using Entry=scene::CombatEntry;
        renderer_.radialTransition(entering()?float(entryTick_):Entry::nominalClose,
                                   Entry::build,Entry::release,Entry::dissolve,entryAngle_,Entry::nominalClose);
        if(entering()){renderer_.renderCanvas({},false);return;}
    }
    std::vector<gpu::CanvasSprite> sprites;
    if(end_&&!victory_){
        if(challenge())lossEvent_.withdraw(sprites,tick_-end_);
        else lossEvent_.append(sprites,renderer_.layout(),tick_-end_);
        renderer_.renderCanvas(sprites,false);return;
    }
    const bool results=victory_&&tick_>resultsAt_;
    const bool cinematic=victory_&&tick_>=end_+winEvent_.lead;
    if(cinematic&&tick_>resultsAt_-winEvent_.blur)
        renderer_.softenBackdrop(float(tick_+winEvent_.blur-resultsAt_)/winEvent_.blur);
    if(!cinematic)hud_->append(sprites,[&](uint32_t id){
        return CombatHud::project(world_,frame,camera_,bodies_.at(id).node,renderer_.layout());
    },renderer_.layout());
    if(!cinematic||results)status_->append(sprites,partyRows(),renderer_.layout(),results,coins_,xp_,drops_);
    if(!results){
        auto first=sprites.size();
        dialogue_->append(sprites);
        renderer_.layout().place(std::span(sprites).subspan(first),cinematic?scene::ViewLayout::Center:scene::ViewLayout::Left);
    }
    if(itemsOpen())status_->appendItems(sprites,bag_,renderer_.layout());
    renderer_.renderCanvas(sprites,false);
}
std::vector<RoadResultRow> RoadBattle::partyRows()const{
    std::vector<RoadResultRow> party;
    for(size_t i=0;i<partySize_;++i){
        const auto& b=bodies_[i];auto actor=b.info.actor;
        party.push_back({actor,b.live.hp,b.live.stats.maxHp,save_.progress.counters.at(PartyGrowth::key(actor))});
        party.back().ailment=b.live.hp&&!(end_&&b.cleanses)?b.conditions.current:0;
        party.back().ailmentAge=b.conditions.elapsed;
    }
    return party;
}
}
