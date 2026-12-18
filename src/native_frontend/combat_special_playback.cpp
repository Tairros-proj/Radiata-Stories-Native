#include "combat_special_playback.h"
#include "faces.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <set>
#include <stdexcept>

namespace radiata::frontend {
namespace {
void require(bool ok,const char* reason){if(!ok)throw std::runtime_error(reason);}
std::string text(std::istream& in){std::string value;require(bool(in>>std::quoted(value))&&value.size()<4096,"Invalid special catalog string");return value;}
uint32_t number(std::istream& in,uint32_t limit=UINT32_MAX){uint64_t value=0;in>>std::ws;require(in.peek()!='-'&&bool(in>>value)&&value<=limit,"Invalid special catalog integer");return uint32_t(value);}
float scalar(std::istream& in){float value;require(bool(in>>value)&&std::isfinite(value)&&std::abs(value)<1e8f,"Invalid special catalog scalar");return value;}
scene::Vec3 vector(std::istream& in){return {scalar(in),scalar(in),scalar(in)};}
std::vector<scene::Key> path(std::istream& in){std::vector<scene::Key> result;const auto n=number(in,256);require(n>=2,"Special camera path needs two keys");
    for(uint32_t i=0;i<n;++i){const auto at=scalar(in);require(at>=0&&(i==0||at>result.back().time),"Nonchronological special camera path");result.push_back({at,vector(in),{}, {}});}return result;}
}
struct CombatSpecialPlayback::Impl {
    struct Event {
        struct Effect {
            uint32_t actor=0,model=0;float at=0;std::string motion,mount;scene::Vec3 position{},rotation{};
            // Phase0 is preparation start,1 title admission,2 body start.
            // Legacy transient effects are title-relative. Looping effects
            // own a separate authored exit clip and retire on its completion.
            uint8_t phase=1,exitPhase=2;float exitAt=0;std::string loop,exit;
        };
        struct Sound {uint32_t at=0,bank=0,cue=0,tag=0;uint8_t volume=127,pan=64;};
        struct Face {uint32_t at=0,expression=255,blink=255,mouth=255;float rate=0;std::string actor;};
        struct Flight {scene::Vec3 velocity{};std::array<float,4> phaseEnds{};};
        struct Reaction {scene::MotionRequest motion;std::optional<scene::Vec3> groundVelocity;std::optional<Flight> flight;};
        uint32_t actor=0,model=0,script=0,action=0,parameter=0;
        std::string caster,idle,alive,dead;
        scene::Vec3 casterPosition{},casterRotation{},targetPosition{},targetRotation{};
        float hit=0,fov=0;
        std::vector<scene::Key> eye,aim;
        std::map<scene::LensProperty,std::vector<scene::Key>> lens;
        std::map<bool,Reaction> reactions; // false=nonzero source class3a, true=zero class.
        bool sourceReactionClass=false;
        uint32_t preparation=0;
        uint32_t preparationLead=0;
        uint32_t beforeFade=0;
        float preparationFov=0;
        std::string preparationCamera;
        std::string preparationMotion;
        scene::Vec3 capture{};
        float heading=0,angularVelocity=0,radius=0,height=0,distance=0,distanceTicks=0;
        std::vector<Effect> effects;
        std::vector<Sound> sounds;
        std::vector<std::filesystem::path> faceCatalogs;
        std::vector<Face> faces;
    };
    CombatVisuals& visuals;CombatSpecialPlaybackCallbacks callbacks;
    std::vector<Event> events;const Event* selected=nullptr;
    scene::CombatSpecialRequest request;
    uint64_t now=0,fadeAt=0,startAt=0,completedAt=0,hits=0;
    uint32_t fadeOut=0,fadeIn=0;
    bool prepared=false,started=false,bodyStarted=false,ended=false,damageSent=false,gauge=false;
    size_t caster=0,target=0;
    scene::Frame before;
    std::vector<bool> sceneNodes;
    std::vector<bool> effectStarted,effectExited,effectEnded;
    size_t nextSound=0;
    size_t nextFace=0;std::unique_ptr<scene::FaceAnimator> faces;
    std::optional<scene::CombatGroundImpulseState> targetImpulse;
    std::optional<scene::CombatScriptedRecoil> targetFlight;
    scene::CombatGroundImpulseContext targetPhysics;
    scene::Vec3 impulsePosition{};uint64_t impulseTick=0;
    Impl(CombatVisuals& v,CombatSpecialPlaybackCallbacks c):visuals(v),callbacks(std::move(c)){}
    void place(double at,size_t node,scene::Vec3 next){
        auto& animation=visuals.animation();
        if(callbacks.placedRoot){
            const auto old=animation.localPosition(node,at);
            callbacks.placedRoot(node,{next[0]-old[0],next[1]-old[1],next[2]-old[2]});
        }
        animation.position(at,node,next);
    }
    void startBody(double at){
        const auto& e=*selected;auto& animation=visuals.animation();
        animation.stopMotion(at,caster);animation.stopMotion(at,target);
        place(at,caster,e.casterPosition);animation.rotation(at,caster,e.casterRotation);
        place(at,target,e.targetPosition);animation.rotation(at,target,e.targetRotation);
        animation.enable(at,caster,true);animation.enable(at,target,true);
        scene::MotionRequest motion;motion.rootTranslation=motion.rootRotation=true;
        animation.requestMotion(at,e.caster,motion);motion.repeats=-1;animation.requestMotion(at,e.idle,motion);
        const auto camera=visuals.camera();animation.resetCameraMovement(at,camera);
        animation.positionKeys(at,camera,e.eye,false,scene::PathTangents::WeightedChord);
        animation.positionKeys(at,visuals.world().nodes.at(camera).cameraTarget,e.aim,false,scene::PathTangents::WeightedChord);
        animation.cameraFov(at,camera,e.fov);bodyStarted=true;
        for(const auto& [property,keys]:e.lens)animation.cameraParameterKeys(at,camera,property,keys);
        if(!e.faceCatalogs.empty()){faces=std::make_unique<scene::FaceAnimator>(visuals.world());for(const auto& catalog:e.faceCatalogs)faces->load(catalog);
            for(const auto& cue:e.faces)faces->validate(cue.actor,cue.expression,cue.blink,cue.mouth);
            nextFace=0;advanceFaces(0);}
    }
    void advanceFaces(uint64_t relative){
        if(!faces)return;
        while(nextFace<selected->faces.size()&&selected->faces[nextFace].at<=relative){const auto at=selected->faces[nextFace].at;
            if(at>0)faces->update(at-1);
            do{const auto& cue=selected->faces[nextFace];
                faces->request(cue.actor,cue.expression,cue.blink,cue.mouth,cue.rate);++nextFace;
            }while(nextFace<selected->faces.size()&&selected->faces[nextFace].at==at);
        }
        faces->update(relative);
    }
    void prepareCamera(double at){
        const auto& e=*selected;auto& animation=visuals.animation();
        const float elapsed=float(at-double(startAt));
        const float length=std::hypot(e.radius,e.height),u=std::clamp(elapsed/e.distanceTicks,0.f,1.f);
        const float scale=1+(e.distance/length-1)*u,angle=e.heading+e.angularVelocity*elapsed;
        const scene::Vec3 aim{e.casterPosition[0]+e.capture[0],e.casterPosition[1]+e.capture[1],e.casterPosition[2]+e.capture[2]};
        animation.position(at,visuals.camera(),{aim[0]+std::sin(angle)*e.radius*scale,aim[1]+e.height*scale,aim[2]+std::cos(angle)*e.radius*scale});
        animation.position(at,visuals.world().nodes.at(visuals.camera()).cameraTarget,aim);
    }
    void advanceEffects(double at){
        for(size_t i=0;i<selected->effects.size();++i){const auto& e=selected->effects[i];
            auto& animation=visuals.animation();const auto node=visuals.actor(e.actor);const double begin=double(startAt)+e.at;
            if(!effectStarted[i]&&at>=begin){
                animation.advanceMotions(begin);animation.selectModel(begin,node,e.model);
                animation.attach(begin,node,e.mount.empty()?std::optional<size_t>{}:visuals.world().find(e.mount),false);
                animation.position(begin,node,e.position);animation.rotation(begin,node,e.rotation);animation.enable(begin,node,true);
                animation.requestMotion(begin,e.motion,{});
                if(!e.loop.empty()){scene::MotionRequest queued;queued.replace=false;queued.repeats=-1;animation.requestMotion(begin,e.loop,queued);}
                effectStarted[i]=true;
            }
            // These source event-bank clips are one-shot transient actors.
            // Their lifetime is the extracted clip duration, never the render
            // poll count. Retire their resident instances without unloading art.
            const double exit=double(startAt)+e.exitAt;
            if(!e.exit.empty()&&effectStarted[i]&&!effectExited[i]&&at>=exit){
                animation.requestMotion(exit,e.exit,{});effectExited[i]=true;
            }
            const double end=e.exit.empty()?begin+*animation.motionDuration(e.motion):exit+*animation.motionDuration(e.exit);
            if(effectStarted[i]&&!effectEnded[i]&&at>=end){animation.enable(end,node,false);effectEnded[i]=true;}
        }
    }
    void advanceSounds(uint64_t tick){
        while(nextSound<selected->sounds.size()&&tick>=startAt+selected->sounds[nextSound].at){
            const auto& sound=selected->sounds[nextSound];
            callbacks.audio(sound.bank,sound.cue,sound.volume,sound.pan,sound.tag);++nextSound;
        }
    }
    void advanceImpulse(uint64_t tick){
        if(targetFlight){
            auto& animation=visuals.animation();
            while(impulseTick<tick){++impulseTick;animation.advanceMotions(double(impulseTick));
                const auto speed=targetFlight->motionSpeed;
                scene::advanceCombatScriptedRecoil(*targetFlight,targetPhysics,1);
                animation.position(double(impulseTick),target,targetFlight->position);
                if(speed!=targetFlight->motionSpeed)animation.setMotionSpeed(double(impulseTick),target,targetFlight->motionSpeed);
            }
            callbacks.scriptedPhysicalState(request.target,targetFlight->impulse,targetFlight->geometryState);
            return;
        }
        if(!targetImpulse)return;
        auto& animation=visuals.animation();
        // One source physical step per simulation tick. Sparse presentation
        // polls must preserve both the nonlinear drag and historical poses.
        while(impulseTick<tick){++impulseTick;
            const auto delta=scene::advanceCombatGroundImpulse(*targetImpulse,targetPhysics,1);
            animation.advanceMotions(double(impulseTick));
            for(size_t axis=0;axis<3;++axis)impulsePosition[axis]+=delta[axis];
            animation.position(double(impulseTick),target,impulsePosition);
        }
        callbacks.physicalState(request.target,*targetImpulse);
    }
};
CombatSpecialPlayback::CombatSpecialPlayback(const AssetProfiles& assets,CombatVisuals& visuals,
    const std::filesystem::path& logical,CombatSpecialPlaybackCallbacks callbacks):impl_(std::make_unique<Impl>(visuals,std::move(callbacks))){
    auto& s=*impl_;require(s.callbacks.eligibility&&s.callbacks.identity&&s.callbacks.begin&&s.callbacks.damage&&s.callbacks.consumeGauge,
        "Special playback is missing a live battle callback");
    const auto file=assets.resolve(logical).path;require(std::filesystem::file_size(file)<=256*1024,"Special catalog exceeds budget");
    std::ifstream in(file);const auto version=text(in);require(version=="RADIATA_COMBAT_SPECIALS_V1"||version=="RADIATA_COMBAT_SPECIALS_V2","Invalid native special catalog");
    for(uint32_t n=number(in,256);n;--n){Impl::Event e;e.actor=number(in);e.model=number(in,255);e.script=number(in,255);
        e.caster=text(in);e.idle=text(in);e.alive=text(in);e.dead=text(in);
        e.casterPosition=vector(in);e.casterRotation=vector(in);e.targetPosition=vector(in);e.targetRotation=vector(in);
        e.action=number(in,255);e.parameter=number(in,255);e.hit=scalar(in);e.fov=scalar(in);e.eye=path(in);e.aim=path(in);
        if(version=="RADIATA_COMBAT_SPECIALS_V2"){
            e.preparation=number(in,3600);e.preparationMotion=text(in);e.capture=vector(in);
            e.heading=scalar(in);e.angularVelocity=scalar(in);e.radius=scalar(in);e.height=scalar(in);e.distance=scalar(in);e.distanceTicks=scalar(in);
            require(e.preparation&& !e.preparationMotion.empty()&&e.radius>0&&e.distance>0&&e.distanceTicks>0,"Invalid special preparation");
            std::set<uint32_t> actors;
            for(uint32_t count=number(in,128);count;--count){Impl::Event::Effect effect;
                effect.actor=number(in);effect.model=number(in,255);effect.at=scalar(in);effect.motion=text(in);effect.mount=text(in);
                effect.position=vector(in);effect.rotation=vector(in);
                require(effect.actor&&effect.model&&(effect.at==0||effect.at==e.preparation)&&actors.insert(effect.actor).second,"Invalid/duplicate special phase effect");
                e.effects.push_back(std::move(effect));}
        }
        require(e.actor&&e.model&&e.hit>0&&e.fov>0&&e.fov<3.14f,"Invalid native special event");
        require(std::none_of(s.events.begin(),s.events.end(),[&](const auto& p){return p.actor==e.actor&&p.model==e.model&&p.script==e.script;}),"Duplicate native special event");
        s.events.push_back(std::move(e));}
    std::string extra;
    std::set<std::string> extensions;
    while(in>>extra){
        require(s.events.size()==1&&extensions.insert(extra).second,"Duplicate/ambiguous special extension");
        if(extra=="preparation_hold"){
            s.events.front().beforeFade=number(in,3600);continue;
        }
        if(extra=="preparation_sequence"){
            auto& e=s.events.front();e.preparationLead=number(in,3600);e.preparationFov=scalar(in);e.preparationCamera=text(in);
            require(e.preparation&&e.preparationLead&&e.preparation+e.preparationLead<=3600&&e.preparationFov>0&&e.preparationFov<3.14f,
                "Invalid special preparation sequence");continue;
        }
        if(extra=="effect_lifetimes"){
            auto& event=s.events.front();
            for(uint32_t count=number(in,128);count;--count){Impl::Event::Effect effect;
                effect.actor=number(in);effect.model=number(in,255);effect.phase=uint8_t(number(in,2));effect.at=scalar(in);
                effect.exitPhase=uint8_t(number(in,2));effect.exitAt=scalar(in);
                effect.motion=text(in);effect.loop=text(in);effect.exit=text(in);effect.mount=text(in);
                effect.position=vector(in);effect.rotation=vector(in);
                require(effect.actor&&effect.model&&effect.at>=0&&effect.exitAt>=0&&!effect.motion.empty()&&!effect.loop.empty()&&!effect.exit.empty()&&
                    std::none_of(event.effects.begin(),event.effects.end(),[&](const auto& e){return e.actor==effect.actor;}),"Invalid/duplicate special effect lifetime");
                event.effects.push_back(std::move(effect));
            }
            continue;
        }
        if(extra=="lens_keys"){
            auto& lens=s.events.front().lens;
            for(uint32_t count=number(in,6);count;--count){
                const auto property=scene::LensProperty(number(in,5));std::vector<scene::Key> keys;
                for(uint32_t n=number(in,256);n;--n){scene::Key key{};key.time=scalar(in);key.value[0]=scalar(in);key.incoming[0]=scalar(in);key.outgoing[0]=scalar(in);
                    require(key.time>=0&&(keys.empty()||key.time>keys.back().time),"Invalid special lens key time");keys.push_back(key);}
                require(keys.size()>=2&&keys.front().time==0&&lens.emplace(property,std::move(keys)).second,"Invalid/duplicate special lens property");
            }
            continue;
        }
        if(extra=="reaction_motions"){
            auto& reactions=s.events.front().reactions;
            for(uint32_t count=number(in,2);count;--count){const bool dead=number(in,1)!=0;Impl::Event::Reaction reaction;auto& r=reaction.motion;
                r.first=scalar(in);r.last=scalar(in);r.speed=scalar(in);r.blend=scalar(in);r.repeats=int32_t(number(in,65535));
                r.rootTranslation=number(in,1)!=0;r.rootRotation=number(in,1)!=0;r.blendTranslation=number(in,1)!=0;
                require(r.first>=0&&r.last>=0&&r.speed>=0&&r.speed<=1000&&r.blend>=0&&r.blend<=65535&&!(r.first>0&&r.blend>0),"Invalid special reaction motion");
                const bool ground=number(in,1)!=0;if(ground){reaction.groundVelocity=vector(in);require((*reaction.groundVelocity)[1]==0&&!r.rootTranslation,"Special grounded impulse cannot discard vertical/root travel");}
                require(reactions.emplace(dead,reaction).second,"Duplicate special reaction branch");
            }
            require(reactions.size()==2,"Special reaction branches must be explicit");continue;
        }
        if(extra=="reaction_selector"){
            require(number(in,255)==0x3a,"Untranslated special reaction selector");s.events.front().sourceReactionClass=true;continue;
        }
        if(extra=="scripted_recoil"){
            auto& e=s.events.front();const bool zeroClass=number(in,1)!=0;Impl::Event::Flight flight;flight.velocity=vector(in);
            for(float& value:flight.phaseEnds)value=scalar(in);
            require(e.reactions.contains(zeroClass)&&!e.reactions.at(zeroClass).groundVelocity&&!e.reactions.at(zeroClass).flight,"Missing/duplicate special recoil branch");
            e.reactions.at(zeroClass).flight=flight;continue;
        }
        if(extra=="faces"||extra=="face_tracks"){
            auto& e=s.events.front();
            for(uint32_t count=extra=="faces"?1:number(in,16);count;--count){
                e.faceCatalogs.push_back(assets.resolve(text(in)).path);const auto actor=text(in);std::optional<uint32_t> previous;
                for(uint32_t n=number(in,4096);n;--n){Impl::Event::Face cue;cue.actor=actor;cue.at=number(in,100000);cue.expression=number(in,255);cue.blink=number(in,255);cue.mouth=number(in,255);cue.rate=scalar(in);
                    require(cue.rate>=0&&(!previous||cue.at>*previous),"Invalid special face timeline");previous=cue.at;e.faces.push_back(cue);}
            }
            continue;
        }
        require(extra=="audio"&&s.callbacks.audio,"Unbound special audio extension");
        auto& sounds=s.events.front().sounds;
        for(uint32_t n=number(in,4096);n;--n){Impl::Event::Sound sound;
            sound.at=number(in,100000);sound.bank=number(in);sound.cue=number(in);sound.volume=uint8_t(number(in,255));sound.pan=uint8_t(number(in,127));sound.tag=number(in);
            require(sounds.empty()||sound.at>=sounds.back().at,"Nonchronological special audio markers");sounds.push_back(sound);}
    }
    for(auto& event:s.events){
        //The source camera/caster starts before the scene RGB fade. Title,
        //voice and body offsets are relative to the completion of that gate.
        //Normalize once after extensions, so their order is immaterial.
        // Resident resources can complete a readiness wait immediately.
        // An optional presentation hold preserves the recorded lead-in while
        // the camera, cast motion and preparation effects continue to run.
        const auto titleAt=event.beforeFade+event.preparationLead;
        require(!event.beforeFade||(event.preparationLead&&titleAt+event.preparation<=3600),"Invalid special pre-fade hold");
        if(titleAt){event.preparation+=titleAt;
            for(auto& sound:event.sounds){require(sound.at<=100000-titleAt,"Special audio shift exceeds timeline");sound.at+=titleAt;}}
        const auto offset=[&](uint8_t phase){return phase==0?0:phase==1?titleAt:event.preparation;};
        for(auto& effect:event.effects){effect.at+=offset(effect.phase);
            require(std::floor(effect.at)==effect.at,"Special effect requires an integer source activation tick");
            if(!effect.exit.empty()){effect.exitAt+=offset(effect.exitPhase);require(effect.exitAt>effect.at&&std::floor(effect.exitAt)==effect.exitAt,"Special effect exits before activation or between source ticks");}}
        std::stable_sort(event.faces.begin(),event.faces.end(),[](const auto& a,const auto& b){return a.at<b.at;});
        std::set<std::pair<uint32_t,std::string>> seen;for(const auto& cue:event.faces)require(seen.emplace(cue.at,cue.actor).second,"Duplicate special facial owner/time");}
}
CombatSpecialPlayback::~CombatSpecialPlayback()=default;
scene::CombatSpecialEligibility CombatSpecialPlayback::eligibility(uint32_t actor){return impl_->callbacks.eligibility(actor);}
void CombatSpecialPlayback::prepare(const scene::CombatSpecialRequest& request){
    auto& s=*impl_;require(!s.prepared,"Native special already owns playback");
    const auto identity=s.callbacks.identity(request.actor),targetIdentity=s.callbacks.identity(request.target);
    const auto model=s.visuals.spawnedModel(identity);require(model.has_value(),"Unspawned special caster");
    const auto event=std::find_if(s.events.begin(),s.events.end(),[&](const auto& e){return e.actor==identity&&e.model==*model&&e.script==request.script;});
    require(event!=s.events.end(),"No compiled native event for this special request");
    const auto& owners=s.visuals.motionOwners();
    for(const auto* key:{&event->caster,&event->idle,&event->alive,&event->dead}){
        const auto found=owners.find(*key);require(found!=owners.end()&&found->second==(key==&event->caster?identity:targetIdentity),"Special motion is not resident on the actual participant");}
    if(event->preparation)require(owners.contains(event->preparationMotion)&&owners.at(event->preparationMotion)==identity,"Special preparation motion is not resident");
    if(event->preparationLead)require(event->preparationCamera==s.visuals.world().nodes.at(s.visuals.camera()).name,
        "Selected preparation camera does not match the resident source camera");
    for(const auto& effect:event->effects){
        require(effect.actor!=identity&&effect.actor!=targetIdentity&&s.visuals.hasModel(effect.actor,effect.model)&&!s.visuals.spawnedModel(effect.actor),"Special effect cannot replace a live fighter");
        for(const auto* key:{&effect.motion,&effect.loop,&effect.exit})if(!key->empty()){
            require(owners.contains(*key)&&owners.at(*key)==effect.actor,"Special effect motion is not resident");
            require(s.visuals.animation().motionDuration(*key).value_or(0)>0,"Special effect clip is empty");}
        if(!effect.mount.empty())(void)s.visuals.world().find(effect.mount);
    }
    const auto duration=s.visuals.animation().motionDuration(event->caster);
    require(duration&&*duration>event->hit&&event->eye.back().time<=*duration&&event->aim.back().time<=*duration,"Special marker/camera exceeds authored animation");
    require(event->preparation+std::ceil(*duration)<=36000,"Special source-tick lifetime exceeds native catch-up budget");
    for(const auto& effect:event->effects)if(!effect.exit.empty())require(effect.exitAt+*s.visuals.animation().motionDuration(effect.exit)<=event->preparation+*duration,
        "Special effect lifetime exceeds authored event");
    require(event->sounds.empty()||event->sounds.back().at<=event->preparation+*duration,"Special audio marker exceeds authored event");
    require(event->faces.empty()||event->faces.back().at<=*duration,"Special face marker exceeds authored body");
    for(const auto& [property,keys]:event->lens)require(keys.back().time<=*duration,"Special lens key exceeds authored body");
    if(event->sourceReactionClass)require(s.callbacks.reactionClass&&s.callbacks.reactionClass(request.target)<=15,"Special needs the live source reaction class");
    for(const auto& [dead,reaction]:event->reactions){
        const auto end=s.visuals.animation().motionDuration(dead?event->dead:event->alive);
        const auto last=reaction.motion.last==0?end.value_or(0):reaction.motion.last;
        require(end&&last<=*end&&reaction.motion.first<=last&&(reaction.motion.first<last||reaction.motion.repeats==0),"Special reaction range exceeds resident motion");
        if(reaction.groundVelocity){require(s.callbacks.physicalContext&&s.callbacks.physicalState,"Special impulse is missing live physics callbacks");
            s.targetPhysics=s.callbacks.physicalContext(request.target);
            (void)scene::prepareCombatScriptGroundVelocity(*reaction.groundVelocity,event->targetRotation[1],s.targetPhysics);}
        if(reaction.flight){require(event->sourceReactionClass&&s.callbacks.physicalContext&&s.callbacks.physicalResourceFlags&&s.callbacks.scriptedPhysicalState,
                "Special launch is missing source physical/class ownership");
            s.targetPhysics=s.callbacks.physicalContext(request.target);
            (void)scene::prepareCombatScriptedRecoil(reaction.flight->velocity,event->targetRotation[1],event->targetPosition,
                reaction.motion.first-reaction.motion.blend,reaction.flight->phaseEnds,s.targetPhysics,s.callbacks.physicalResourceFlags(request.target),last);}
    }
    s.selected=&*event;s.request=request;s.caster=s.visuals.actor(identity);s.target=s.visuals.actor(targetIdentity);
    s.before=s.visuals.sample(double(s.now));
    // op47/1 suppresses background, not the caster, target or attached weapons.
    // Dynamic attachment ancestry is queried at admission; static scene roots
    // alone would incorrectly hide the two independently owned weapon actors.
    const auto& world=s.visuals.world();s.sceneNodes.assign(world.nodes.size(),true);
    for(size_t i=0;i<world.nodes.size();++i){int32_t parent=int32_t(i);size_t visited=0;
        while(parent>=0&&visited++<=world.nodes.size()){
            if(size_t(parent)==s.caster||size_t(parent)==s.target||std::any_of(event->effects.begin(),event->effects.end(),[&](const auto& e){return size_t(parent)==s.visuals.actor(e.actor);})){s.sceneNodes[i]=false;break;}
            parent=s.visuals.animation().attachmentParent(size_t(parent),double(s.now));}
        require(visited<=world.nodes.size()+1,"Cyclic special attachment ancestry");}
    s.effectStarted.assign(event->effects.size(),false);s.effectExited.assign(event->effects.size(),false);s.effectEnded.assign(event->effects.size(),false);
    s.nextSound=0;s.nextFace=0;s.faces.reset();s.targetImpulse.reset();s.targetFlight.reset();
    s.completedAt=0;s.prepared=true;s.started=s.bodyStarted=s.ended=s.damageSent=s.gauge=false;
}
void CombatSpecialPlayback::beginFade(uint32_t out,uint32_t in){auto& s=*impl_;require(s.prepared&&out&&in&&out<=600&&in<=600,"Invalid native special fade");s.fadeAt=s.now;s.fadeOut=out;s.fadeIn=in;}
bool CombatSpecialPlayback::fadeReady()const{const auto& s=*impl_;return s.prepared&&s.now>=s.fadeAt+s.fadeOut;}
bool CombatSpecialPlayback::start(const scene::CombatSpecialRequest& request){
    auto& s=*impl_;require(s.prepared&&!s.started&&request.actor==s.request.actor&&request.target==s.request.target&&request.script==s.request.script,"Unprepared special start");
    const auto& e=*s.selected;auto& animation=s.visuals.animation();s.startAt=s.now;
    animation.stopMotion(double(s.now),s.caster);animation.stopMotion(double(s.now),s.target);
    s.place(double(s.now),s.caster,e.casterPosition);animation.rotation(double(s.now),s.caster,e.casterRotation);
    animation.resetCameraMovement(double(s.now),camera());
    animation.cameraParameter(double(s.now),camera(),scene::LensProperty::Roll,0,0);
    if(e.preparation){
        animation.enable(double(s.now),s.caster,true);animation.enable(double(s.now),s.target,false);
        scene::MotionRequest motion;motion.rootTranslation=motion.rootRotation=true;animation.requestMotion(double(s.now),e.preparationMotion,motion);
        if(e.preparationLead)animation.cameraFov(double(s.now),camera(),e.preparationFov);
        s.prepareCamera(double(s.now));
    }else s.startBody(double(s.now));
    s.advanceEffects(double(s.now));
    s.advanceSounds(s.now);
    s.callbacks.begin(request);s.started=true;return true;
}
void CombatSpecialPlayback::advance(uint64_t tick){
    auto& s=*impl_;require(tick>=s.now&&tick<=1000000000,"Special timeline cannot rewind");
    if(tick==s.now)return;
    if(s.started&&!s.ended&&tick>s.now+1){
        // Effect lifetimes, preparation/body admission and physical launch all
        // share one animation clock. Catch up in original source ticks, rather
        // than backdating each catalog's commands after a later owner advanced
        // that clock. Normal one-tick gameplay uses the unchanged path below.
        // Preflight caps the complete event at36000ticks; after completion no
        // simulation loop is needed even if the caller jumps far into future.
        const uint64_t deadline=s.startAt+uint64_t(s.selected->preparation)+
            uint64_t(std::ceil(*s.visuals.animation().motionDuration(s.selected->caster)));
        while(s.now<tick&&!s.ended){require(s.now<deadline,"Special exceeded its authored source-tick lifetime");advance(s.now+1);}
        s.now=tick;return;
    }
    s.now=tick;
    if(!s.started||s.ended)return;
    const auto& e=*s.selected;auto& animation=s.visuals.animation();
    const double bodyAt=double(s.startAt)+e.preparation;
    if(!s.bodyStarted&&double(tick)>=bodyAt){animation.advanceMotions(bodyAt);s.startBody(bodyAt);}
    if(!s.bodyStarted)s.prepareCamera(double(tick));
    s.advanceEffects(double(tick));
    s.advanceSounds(tick);
    if(s.bodyStarted)s.advanceFaces(uint64_t(double(tick)-bodyAt));
    // Hit markers are authored on the selected clip, not wall-clock guesses.
    // Catch-up preserves the exact event timestamp even if render polls skip it.
    if(s.bodyStarted&&!s.damageSent&&double(tick)>=bodyAt+e.hit){
        const double at=bodyAt+e.hit;animation.advanceMotions(at);
        // The carrier asks RCAD field3a, NOT HP. Resolve/preflight the actual
        // actor class and physical owner before the damage callback mutates HP.
        std::optional<bool> zeroClass;
        if(e.sourceReactionClass){const auto value=s.callbacks.reactionClass(s.request.target);require(value<=15,"Invalid live reaction class");zeroClass=value==0;}
        if(zeroClass&&e.reactions.at(*zeroClass).flight){const auto& r=e.reactions.at(*zeroClass);const auto& flight=*r.flight;
            require(std::floor(at)==at,"Fractional cinematic impulse marker needs a physical sub-tick owner");
            s.targetPhysics=s.callbacks.physicalContext(s.request.target);
            const auto last=r.motion.last>0?r.motion.last:animation.motionDuration(*zeroClass?e.dead:e.alive).value_or(0);
            s.targetFlight=scene::prepareCombatScriptedRecoil(flight.velocity,e.targetRotation[1],e.targetPosition,r.motion.first-r.motion.blend,
                flight.phaseEnds,s.targetPhysics,s.callbacks.physicalResourceFlags(s.request.target),last);
            s.impulseTick=uint64_t(at);
        }
        const auto hp=s.callbacks.damage(s.request,e.action,e.parameter,at);s.damageSent=true;++s.hits;
        if(!zeroClass)zeroClass=hp==0; // Legacy catalogs predate selector extraction.
        scene::MotionRequest reaction;reaction.rootTranslation=reaction.rootRotation=!*zeroClass;
        reaction.repeats=*zeroClass?10:0;
        if(const auto found=e.reactions.find(*zeroClass);found!=e.reactions.end()){
            reaction=found->second.motion;
            if(found->second.groundVelocity){
                require(std::floor(at)==at,"Fractional cinematic impulse marker needs a physical sub-tick owner");
                s.targetPhysics=s.callbacks.physicalContext(s.request.target);
                s.targetImpulse=scene::prepareCombatScriptGroundVelocity(*found->second.groundVelocity,e.targetRotation[1],s.targetPhysics);
                s.impulsePosition=e.targetPosition;s.impulseTick=uint64_t(at);
                s.callbacks.physicalState(s.request.target,*s.targetImpulse);
            }
        }
        // Source2981d0 replaces root displacement with physical delta in air.
        // Keep the authored rotation; adding its translation would double travel.
        if(s.targetFlight)reaction.rootTranslation=false;
        animation.requestMotion(at,*zeroClass?e.dead:e.alive,reaction);
        if(s.targetFlight){animation.setMotionSpeed(at,s.target,s.targetFlight->motionSpeed);
            s.callbacks.scriptedPhysicalState(s.request.target,s.targetFlight->impulse,s.targetFlight->geometryState);}
    }
    s.advanceImpulse(tick);
    animation.advanceMotions(double(tick));
    if(s.bodyStarted&&animation.motionComplete(s.caster,double(tick))){
        require(s.damageSent,"Special completed without its authored hit marker");
        // Main event waits for caster motion then writes source flag0x1299.
        s.gauge=true;s.ended=true;s.completedAt=tick;
    }
}
scene::Frame CombatSpecialPlayback::frame()const{
    const auto& s=*impl_;require(s.prepared,"Special frame requested without ownership");
    if(!s.started)return s.before;
    // Completion freezes this owner's presentation, including its facial
    // simulation. The caller's absolute clock can move arbitrarily far ahead
    // before release; sampling that later time would extrapolate skeletons
    // against stale facial state and needlessly simulate a finished event.
    const uint64_t at=s.ended?s.completedAt:s.now;
    auto result=s.visuals.animation().evaluate(double(at));
    if(s.faces)s.faces->apply(result,double(at-s.startAt-s.selected->preparation));
    const auto lead=s.selected->preparationLead;
    const auto elapsed=at-s.startAt;
    const float background=elapsed<s.selected->beforeFade?1.f:
        lead?std::clamp(1.f-float(elapsed-s.selected->beforeFade)/float(lead),0.f,1.f):0.f;
    for(size_t i=0;i<s.sceneNodes.size();++i)if(s.sceneNodes[i]){
        if(background<=0)result.nodes[i].visible=false;
        else for(size_t channel=0;channel<3;++channel)result.nodes[i].color[channel]*=background;
    }
    result.geometryOpacity.clear();return result;
}
size_t CombatSpecialPlayback::camera()const{return impl_->visuals.camera();}
bool CombatSpecialPlayback::active()const{return impl_->prepared;}
float CombatSpecialPlayback::fadeOpacity()const{const auto& s=*impl_;if(!s.prepared)return 0;
    if(!s.started)return std::clamp(float(s.now-s.fadeAt)/float(std::max(1u,s.fadeOut)),0.f,1.f);
    return std::clamp(1.f-float(s.now-s.startAt)/float(std::max(1u,s.fadeIn)),0.f,1.f);}
uint64_t CombatSpecialPlayback::absoluteTick()const{return impl_->now;}
uint64_t CombatSpecialPlayback::hitCount()const{return impl_->hits;}
bool CombatSpecialPlayback::running()const{return impl_->started&&!impl_->ended;}
bool CombatSpecialPlayback::consumeGaugeSignal()const{return impl_->gauge;}
int32_t CombatSpecialPlayback::gaugeReduction(uint32_t actor)const{return impl_->callbacks.gaugeReduction?impl_->callbacks.gaugeReduction(actor):0;}
void CombatSpecialPlayback::consumeGauge(uint32_t actor,int32_t cost){auto& s=*impl_;require(s.gauge&&actor==s.request.actor,"Invalid special gauge signal owner");s.callbacks.consumeGauge(actor,cost);s.gauge=false;}
void CombatSpecialPlayback::release(bool started){auto& s=*impl_;require(s.prepared&&started==s.started,"Invalid special release");
    for(const auto& effect:s.selected->effects){const auto node=s.visuals.actor(effect.actor);s.visuals.animation().stopMotion(double(s.now),node);s.visuals.animation().enable(double(s.now),node,false);s.visuals.animation().attach(double(s.now),node,{},false);}
    s.visuals.resumeAfterExternalTimeline(double(s.now));
    if(s.callbacks.release)s.callbacks.release(s.request,started);s.prepared=s.started=false;s.selected=nullptr;}
}
