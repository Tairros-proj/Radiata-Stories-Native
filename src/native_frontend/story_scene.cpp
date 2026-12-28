#include "story_scene.h"
#include "combat_entry.h"
#include "field_bag.h"
#include "healing.h"
#include "field_store.h"
#include "field_menu.h"
#include "field_gear.h"
#include "story_continuation.h"
#include "world_materials.h"
#include <iostream>
#include <fstream>
#include <format>
#include <iomanip>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <cstdlib>
#include <sstream>
namespace radiata::frontend {
float cinematicNear(const scene::Scene&,const scene::Frame&,size_t,size_t);
namespace {
gpu::TextureAssets textures(const AssetProfiles& a,const std::filesystem::path& name){return gpu::TextureAssets(a.resolve(name).path,[&a](const auto& name){const auto f=a.resolve(name);return gpu::TextureAssets::File{f.path,f.original};});}
bool hasWardrobe(const StoryBundle& bundle){
    const auto& name=bundle.name();
    return name=="trainee"||name=="escort"||name=="meeting"||name=="departure"||
           name=="summons"||name=="helencia"||name=="elfborder";
}
template<class F>void wardrobe(const AssetProfiles& assets,const StoryBundle& bundle,F consume){
    if(!hasWardrobe(bundle))return;
    const FieldGear gear(assets);
    for(const auto& [item,row]:gear.records())
        if(row.category==2&&row.editable&&item!=gear.base()[1])
            consume(item,std::filesystem::path(std::format("Combat/Gear/{:04}",item)));
}
gpu::TextureAssets storyTextures(const AssetProfiles& assets,const StoryBundle& bundle){
    auto atlas=textures(assets,bundle.config("scene-textures"));
    wardrobe(assets,bundle,[&](unsigned,const auto& path){atlas.append(textures(assets,path/"textures.txt"));});
    return atlas;
}
scene::Scene storyWorld(const AssetProfiles& assets,const StoryBundle& bundle,Costume& costume){
    scene::Scene world(assets.resolve(bundle.scene("scene.rscene")).path);
    if(bundle.name()=="trainee"||bundle.name()=="escort"){
        FieldKick::bind(world,assets,bundle.name()=="escort");
        FieldEffects::bind(world,assets);
    }
    if(bundle.name()=="meeting")FieldEffects::bind(world,assets,"knock");
    wardrobe(assets,bundle,[&](unsigned item,const auto& path){
        costume.bind(world,scene::Scene(assets.resolve(path/"rig.rscene").path),item);
    });
    scene::enableOpaqueSubmeshDepth(world);return world;
}
void leaf(std::string_view name){if(name.empty()||name.find("..")!=std::string_view::npos||name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.")!=std::string_view::npos)
    throw std::runtime_error("Invalid native story asset name");}
}
void bindWorldLights(scene::GpuScene& gpu){
    // Selected FISP groups for the house fire and castle torches use
    // ALPHA 0x48. Never apply this to character, weather or combat emitters.
    for(auto owner:{"Map/6/","Map/135/","Map/384/"})
        gpu.setParticleMaterial(owner,scene::Blend::Add,true);
}
void appendStoryMatte(std::vector<scene::CanvasSprite>& sprites){
    // 26 logical scanlines at each edge, darkening toward the image. Keep
    // these as resident one-column gradients, not scaled scene snapshots.
    static const auto edges=[]{
        std::array<gpu::TextureHandle,2> result;
        for(unsigned side=0;side<2;++side){
            gpu::Image column{1,28,std::vector<uint32_t>(28)};
            for(unsigned row=0;row<28;++row){
                const uint32_t shade=20-(row*19)/27;
                const uint32_t alpha=row<25?255:row==25?218:row==26?106:28;
                column.pixels[side?27-row:row]=(alpha<<24)|(shade*0x010101);
            }
            result[side]=std::make_shared<gpu::Texture>(std::move(column),1.f);
        }
        return result;
    }();
    constexpr float h=28.f/448;
    sprites.push_back({edges[0],{0,0,1,h}});
    sprites.back().coverViewport=true;
    sprites.push_back({edges[1],{0,1-h,1,1}});
    sprites.back().coverViewport=true;
}
StoryBundle::StoryBundle(std::string_view component):component_(component){
    if(component=="opening")directory_="Opening";
    else if(component=="precombat")directory_="Precombat";
    else if(component=="postcombat")directory_="Postcombat";
    else if(component=="trainee")directory_="Trainee";
    else if(component=="meeting")directory_="Meeting";
    else if(component=="departure")directory_="Departure";
    else if(component=="escort")directory_="Escort";
    else if(component=="arrival")directory_="Arrival";
    else if(component=="gate")directory_="Gate";
    else if(component=="summons")directory_="Summons";
    else if(component=="helencia")directory_="Helencia";
    else if(component=="elfborder")directory_="ElfBorder";
    else throw std::runtime_error("Unknown native story component");
}
std::filesystem::path StoryBundle::scene(std::string_view name)const{leaf(name);return std::filesystem::path("Scenes")/directory_/name;}
std::filesystem::path StoryBundle::config(std::string_view suffix)const{leaf(suffix);return std::filesystem::path("Config")/(component_+"-"+std::string(suffix)+".txt");}
std::filesystem::path StoryBundle::dialogue(std::string_view extension)const{leaf(extension);return std::filesystem::path("Dialogue")/(component_+"."+std::string(extension));}
std::filesystem::path StoryBundle::speakers()const{return std::filesystem::path("Dialogue")/(component_=="opening"?"speakers.rnames":component_+"-speakers.rnames");}
StoryScene::StoryScene(const AssetProfiles& a,const std::filesystem::path& shader,std::shared_ptr<gpu::PresentationMailbox> mailbox,const GameSettings& settings,std::string_view component,scene::CombatSetupState* campaign)
    :bundle_(component),world_(storyWorld(a,bundle_,costume_)),program_(a.resolve(bundle_.scene("event.rscript")).path),sound_(SceneAudio::load(a,bundle_.config("audio"))),services_(world_,sound_),
    textures_(storyTextures(a,bundle_)),ui_(textures(a,"Config/newgame-textures.txt")),panels_(textures(a,"Config/dialogue-window-textures.txt")),
    renderer_(world_,textures_,shader,640,448,std::move(mailbox)),shadows_(world_,a.resolve(bundle_.config("shadows")).path),dynamics_(world_,a.resolve(bundle_.config("dynamics")).path),environment_(world_,a.resolve(bundle_.config("environment")).path),font_(a.resolve("Config/dialogue-font.txt").path,ui_),artwork_(font_,panels_,SpeakerArtwork::Frame::Cinematic),
    player_(world_,program_,services_,a,bundle_.dialogue("rdialogue"),bundle_.dialogue("rtiming"),bundle_.config("voices"),
        bundle_.config("cast-motions"),bundle_.dialogue("rlayout"),bundle_.speakers(),bundle_.config("speakers"),sound_,
        bundle_.config("faces"),bundle_.config("speech-markers"),bundle_.config("motion-graphs"),bundle_.config("waypoints"),bundle_.config("aim"),bundle_.config("models")),equipment_(world_,player_.script().animation()){
    guestSelection_=settings.enabledMods;
    const auto equipmentPath=bundle_.config("equipment");
    try{equipment_.load(a.resolve(equipmentPath).path);}
    catch(const std::runtime_error& e){if(std::string(e.what())!="Missing asset: "+equipmentPath.generic_string())throw;}
    services_.equipmentShow=[this](uint32_t actor,uint32_t category,double at){equipment_.show(at,world_.find("Actor/"+std::to_string(actor&65535)+":"+std::to_string(actor>>16)),category);};
    services_.equipmentHide=[this](uint32_t actor,uint32_t category,double at){equipment_.hide(at,world_.find("Actor/"+std::to_string(actor&65535)+":"+std::to_string(actor>>16)),category);};
    services_.campaign=campaign;
    if(component=="summons"||component=="helencia"||component=="elfborder")
        services_.loadPersonalGear(a.resolve("Config/field-status-gear.txt").path);
    services_.palette=[this](uint32_t actor,uint32_t model,uint32_t index){
        renderer_.selectPalette("Actor/"+std::to_string(actor&65535)+":"+std::to_string(actor>>16)+"/Model/"+std::to_string(model)+"/",index,textures_);
    };
    if(component=="meeting"||component=="summons"){
        std::ifstream facing(a.resolve(bundle_.config("facing")).path);
        facing_=RoomFacing::read(facing,world_);
        std::string extra;
        if(facing>>extra)throw std::runtime_error("Trailing story facing selectors");
    }
    if(component=="meeting"){
        effects_.load(a);
        services_.fieldEffect=[this](uint32_t actor,uint32_t clip,double at){
            if(actor!=1||clip!=3)throw std::runtime_error("Unbound story contact");
            effects_.play(player_.script().animation(),uint64_t(at),player_.script().camera().value_or(world_.find("StoryCamera")),"knock");
        };
    }
    services_.loadWorld(a.resolve(bundle_.config("world")).path);
    applyDialogueSettings(settings);
    services_.dynamics=[this](uint32_t actor,float value,double at){dynamics_.settle(world_.find("Actor/"+std::to_string(actor&65535)+":"+std::to_string(actor>>16)),value,at);};
    services_.cameraEffects=[this](uint32_t flags,double){lensEffects_=flags;};
    services_.moveDynamics=[this](size_t actor,scene::Vec3 delta){dynamics_.translate(actor,delta);};
    renderer_.setSourceOpticalLens(true);
    bindWorldLights(renderer_);
    const auto noticeFile=bundle_.config("notices");
    std::filesystem::path noticePath;
    try{noticePath=a.resolve(noticeFile).path;}
    catch(const std::runtime_error& e){if(std::string(e.what())!="Missing asset: "+noticeFile.generic_string())throw;}
    auto loadNotices=[&](const std::filesystem::path& noticePath){
        std::ifstream in(noticePath);std::string magic;unsigned count;
        if(!(in>>magic>>count)||count>4096)throw std::runtime_error("Invalid story notices");
        const bool rich=magic=="RADIATA_NOTICES_V2";
        if(!rich&&magic!="RADIATA_NOTICES_V1")throw std::runtime_error("Invalid notice version");
        std::optional<gpu::TextureAssets> paper,icons;
        for(unsigned i=0;i<count;++i){
            uint32_t id,lines;Notice n;
            if(!(in>>id>>n.kind>>lines)||n.kind>(rich?2u:1u)||!lines||lines>32)throw std::runtime_error("Invalid story notice");
            if(n.kind==2){
                if(!paper)paper.emplace(textures(a,"Config/field-flag-textures.txt"));
                if(!icons)icons.emplace(textures(a,"Config/training-icons.txt"));
                n.help.load(in,lines,font_,*paper,*icons);
            }else n.lines.resize(lines);
            for(auto& s:n.lines){
                if(!(in>>std::quoted(s))||s.size()>512)throw std::runtime_error("Invalid notice text");
            }
            if(!notices_.emplace(id,std::move(n)).second)throw std::runtime_error("Duplicate story notice");
        }
        if(in>>magic)throw std::runtime_error("Trailing story notice data");
    };
    if(!noticePath.empty())loadNotices(noticePath);
    if(component=="trainee"||component=="escort"||component=="summons"||component=="helencia"||component=="elfborder")awardArt_.load(a);
    if(component=="trainee")loadNotices(a.resolve("Config/field-lines.txt").path);
    // Preparing a scene does not advance it or claim audio. The owner starts
    // its PCM stream only once the first native frame has replaced the movie.
}
void StoryScene::advance(double seconds,bool confirm){
    if(!std::isfinite(seconds)||seconds<0||seconds>10)throw std::runtime_error("Invalid story timestep");
    ticks_+=seconds*60;
    pendingConfirm_|=confirm;
    for(;double(nextTick_)<=ticks_&&!finished();++nextTick_){
        const auto before=services_.notice;
        if(before){
            const bool acquisition=notices_.at(*before).kind==0;
            if(acquisition){
                const auto duration=FieldNotice::timeout(*before);
                ++noticeAge_;
                if(pendingConfirm_)noticeAge_=std::max(noticeAge_,duration-FieldNotice::closing(*before));
                if(noticeAge_>=duration)services_.notice.reset();
            }else{
                ++noticeAge_;
                if(pendingConfirm_)services_.notice.reset();
            }
            pendingConfirm_=false;
        }
        player_.update(nextTick_,pendingConfirm_);pendingConfirm_=false;
        if(services_.notice&&(!before||services_.notice!=before||
            (notices_.at(*before).kind==0&&noticeAge_>=FieldNotice::timeout(*before)))){
            noticeAge_=0;
            std::cout<<"story_notice id="<<*services_.notice<<" tick="<<nextTick_<<'\n';
            if(notices_.at(*services_.notice).kind==0)acquisition(6,nextTick_);
        }
        const auto pose=player_.frame(double(nextTick_));
        dynamics_.update(pose,nextTick_);
        services_.updateSpatial(pose,player_.script().camera().value_or(world_.find("StoryCamera")));
        if(services_.screen.needsCapture())drawAt(double(nextTick_));
        if(lastPages_!=pages()){lastPages_=pages();std::cout<<"story_dialogue_complete pages="<<lastPages_<<" tick="<<nextTick_<<'\n';}
    }
}
void StoryScene::beginField(const AssetProfiles& assets,FieldHandoff entry,const StoryScene& source){
    auto save=source.snapshot();
    save.point=entry.resolvePoint(save.map,save.point);
    // A story-to-story transition already carries a journal, even on New
    // Game. A nonzero map identifies a real field visit (required by saves);
    // an empty wallet or inventory does not identify a new player.
    if(!save.map){
        FieldStore::initialize(assets,save.progress);
        FieldMenu::seedItems(assets,save.progress);
    }
    save.map=entry.map;
    std::optional<FieldPlayer::EventPlacement> landing;
    if(entry.placement){
        const auto& p=*entry.placement;
        landing=FieldPlayer::EventPlacement{{{p[0],p[1],p[2]},p[3]},!entry.point};
    }
    // A same-map handoff resumes in place. It does not cross a new
    // area boundary and must not replay the default location banner.
    if(entry.bannerTicks||!entry.point)arrivalLabelTicks_=entry.bannerTicks;
    beginField(assets,save,false,landing);
}
void StoryScene::continueFromField(FieldSave entry){
    if(nextTick_||field_||fieldOrigin_)throw std::runtime_error("Field event requires a fresh story");
    if(auto it=entry.progress.counters.find(FieldGear::slotKey(1));it!=entry.progress.counters.end())
        costume_.select(it->second);
    services_.clock=entry.progress.clock;
    services_.itemChanges=entry.itemChanges;
    services_.equippedItems=entry.equippedItems;
    services_.schedules=entry.schedules;
    services_.companions=entry.companions;
    fieldOrigin_=std::move(entry);
}
FieldSave StoryScene::snapshot()const{
    FieldSave save=fieldOrigin_.value_or(FieldSave{});
    save.progress.clock=services_.clock;
    save.itemChanges=services_.itemChanges;save.equippedItems=services_.equippedItems;
    save.schedules=services_.schedules;
    save.companions=services_.companions;
    if(services_.campaign)save.campaign=*services_.campaign;
    if(field_)field_->snapshot(save);
    if(services_.clockRunning)save.progress.setClockRunning(*services_.clockRunning);
    for(auto [bit,value]:services_.storyFlags)save.progress.counters[FieldProgress::storyKey(bit)]=value;
    return save;
}
bool StoryScene::setChain(const FieldGear& gear,const std::vector<unsigned>& moves){
    if(!field_||!services_.campaign||!field_->menuAvailable())return false;
    auto s=snapshot();
    if(!gear.setChain(s,moves))return false;
    const auto key=gear.comboKey(gear.records().at(gear.current(s)[0]).family());
    field_->progress().counters[key]=s.progress.counters.at(key);
    return true;
}
bool StoryScene::equip(const FieldGear& gear,unsigned slot,unsigned item){
    if(!field_||!services_.campaign||!field_->menuAvailable())return false;
    auto s=snapshot();
    if(!gear.change(s,slot,item))return false;
    auto& live=field_->progress();
    live.inventory.swap(s.progress.inventory);
    for(auto k:{FieldGear::slotKey(slot),FieldGear::walkKey,FieldGear::walkCarryKey,FieldGear::speedKey,FieldGear::mirrorKey}){
        if(auto it=s.progress.counters.find(k);it!=s.progress.counters.end())live.counters[k]=it->second;
        else live.counters.erase(k);
    }
    services_.itemChanges.swap(s.itemChanges);
    services_.campaign->actors.at(1)=s.campaign.actors.at(1);
    syncFieldGear();
    return true;
}
bool StoryScene::discard(const BagRemoval& request){
    if(!field_||!field_->menuAvailable())return false;
    auto state=snapshot();
    if(!request.apply(state))return false;
    field_->progress().inventory.swap(state.progress.inventory);
    services_.itemChanges.swap(state.itemChanges);
    return true;
}
bool StoryScene::applyHealing(const HealingCatalog& medicine,unsigned item,unsigned actor){
    if(!field_||!services_.campaign)return false;
    auto s=snapshot();
    const auto before=s.progress.counters;
    if(!medicine.use(s,item,actor))return false;
    // Publish only changed food/book rows. A snapshot also contains
    // scene-owned flags, whose ownership and ordering must not change.
    for(const auto& [key,value]:s.progress.counters){
        const auto previous=before.find(key);
        if(previous==before.end()||previous->second!=value)field_->progress().counters[key]=value;
    }
    field_->progress().inventory.swap(s.progress.inventory);
    services_.itemChanges.swap(s.itemChanges);
    services_.campaign->actors.swap(s.campaign.actors);
    return true;
}
void StoryScene::settleBattle(const FieldSave& rewards,bool victory,bool fled){
    fieldPose_.reset();
    if(!field_||!services_.campaign||!field_->encounter()||
       (fled?(victory||!field_->encounter()->flag||field_->encounter()->challenger):(!victory&&!field_->encounter()->challenger)))
        throw std::logic_error("No field battle to settle");
    *services_.campaign=rewards.campaign;
    services_.itemChanges=rewards.itemChanges;
    field_->progress()=rewards.progress;
    field_->resolveEncounter(victory);
    if(field_->cue()){
        // Settlement occurs between field updates. A new page must start
        // at the last committed tick, not before advancing the next tick.
        fieldDialogue_->sync(nextTick_-1);
    }
}
void StoryScene::applyDialogueSettings(const GameSettings& settings){
    const auto voices=settings.get("voices");
    const auto mode=voices==0?scene::DialogueMode::VoiceOnly:voices==1?scene::DialogueMode::VoiceAndText:scene::DialogueMode::TextOnly;
    if(fieldDialogue_)fieldDialogue_->setMode(mode);
    if(player_.dialogueMode()!=mode)player_.setDialogueMode(mode);
}
void StoryScene::reloadGuests(const AssetProfiles& assets,const GameSettings& settings){
    // Compare against the selection used to create this field, not the
    // launcher preferences (the New Game setup menu may have changed them).
    if(guestSelection_==settings.enabledMods)return;
    guestSelection_=settings.enabledMods;
    if(field_){
        guests_.load(assets.modDirectory(),guestSelection_,world_,renderer_);
        if(guests_.loaded())guests_.update(field_->map(),player_.frame(ticks_),ticks_);
    }
}
void StoryScene::syncFieldGear(){
    // Re-evaluate on load, on scripted joins/leaves and after changing
    // formation. Walking checks can use the cached intervals each tick.
    const auto slots=fieldGear_->current(snapshot());
    costume_.select(slots[1]);
    field_->equippedItem_=slots[1];
    field_->powerWalk_=fieldGear_->bonus(slots).effects.contains(0x2074);
    walkingParty_=fieldGear_->fieldParty(field_->progress(),slots,services_.companions);
}
void StoryScene::beginField(const AssetProfiles& assets,const FieldSave& entry,bool restore,
                            std::optional<FieldPlayer::EventPlacement> placement){
    if(nextTick_||field_)throw std::runtime_error("Field requires fresh scene clocks");
    if(restore&&placement)throw std::runtime_error("Competing field placements");
    scene::orientFieldSurfaces(world_);
    renderer_.setParticleMaterial("FieldFX/find/",scene::Blend::Add,true);
    renderer_.setParticleMaterial("Actor/2126:100/Model/1/",scene::Blend::Alpha,true);
    renderer_.setParticleMaterial("Actor/2126:101/Model/3/",scene::Blend::Alpha,true);
    services_.companions=entry.companions;
    renderer_.setEffectGlow(.36f,4.f);
    services_.clock=entry.progress.clock;
    services_.itemChanges=entry.itemChanges;
    services_.equippedItems=entry.equippedItems;
    services_.schedules=entry.schedules;
    field_=std::make_unique<FieldPlayer>(assets,bundle_.config("fields"),player_.script().animation(),player_.fieldFaces(),
                                         entry.map,entry.point,entry.progress,placement);
    field_->placedRoot_=[this](size_t actor,scene::Vec3 delta){services_.placedRoot(actor,delta);};
    if(restore)field_->restore(entry);
    fieldGear_=std::make_shared<FieldGear>(assets);
    // Queries run on award, not every tick. Use the authoritative item
    // deltas and worn slots, including equipment changed after map entry.
    auto bag=std::make_shared<BagCatalog>(assets);
    field_->kick_.freeSpace=field_->earth_.freeSpace=[this,bag](unsigned id){
        const auto state=snapshot();
        return bag->space(state,fieldGear_->current(state),id);
    };
    syncFieldGear();
    guests_.load(assets.modDirectory(),guestSelection_,world_,renderer_);
    fieldDialogue_=std::make_unique<FieldDialogue>(assets,*field_,player_,*sound_,font_,panels_);
    std::ifstream catalog(assets.resolve(bundle_.config("ambient")).path);
    std::string magic;uint32_t count;
    if(!(catalog>>magic>>count)||magic!="RADIATA_FIELD_AMBIENT_V1"||count>1024)throw std::runtime_error("Invalid field ambience catalog");
    for(uint32_t i=0;i<count;++i){
        Ambient cue;uint32_t map;
        if(!(catalog>>map>>cue.bank>>cue.id>>cue.volume>>cue.pan)||!map||cue.volume>127||cue.pan>127||
            !sound_->hasEffect(cue.bank,cue.id)||ambience_.count(map)>=16)throw std::runtime_error("Invalid field ambience binding");
        ambience_.emplace(map,cue);
    }
    if(catalog>>magic)throw std::runtime_error("Trailing field ambience data");
    move(0,{});
    if(restore&&services_.campaign)*services_.campaign=entry.campaign;
}
void StoryScene::acquisition(uint32_t cue,uint64_t tick){
    sound_->effect(0,cue,cue==7?127:112,64,0x10000000);
    std::cout<<"field_award_sound cue="<<cue<<" tick="<<tick<<'\n';
}
#include "field_reference.inl"
void StoryScene::drawRoadTransition(float tick,uint32_t seed){
    using Entry=scene::CombatEntry;
    renderer_.radialTransition(tick,Entry::build,Entry::release,Entry::dissolve,Entry::sweepAngle(seed),Entry::nominalClose);
    renderer_.renderCanvas({},false);
}
void StoryScene::move(double seconds,FieldInput input){
    if(!field_||!std::isfinite(seconds)||seconds<0||seconds>1)throw std::runtime_error("Invalid field update");
    constexpr uint32_t stageImpact=0x13000000;
    fieldPose_.reset();
    catchupPoses_.clear();
    ticks_+=seconds*60;pendingConfirm_|=input.confirm;pendingKick_|=input.kick;
    pendingFieldSkip_|=input.skipScene&&field_->canSkipScene();
    for(;double(nextTick_)<=ticks_;++nextTick_){
        input.confirm=pendingConfirm_;pendingConfirm_=false;
        input.kick=pendingKick_;pendingKick_=false;
        const bool leaving=field_->leaving();
        const auto music=soundingMap_?field_->music():0u;
        const bool showing=!field_->reward().empty();
        input.skipScene=pendingFieldSkip_&&field_->canSkipScene();
        pendingFieldSkip_=false;
        if(input.skipScene){
            input.confirm=input.kick=false;
            fieldDialogue_->cancel();
            // Do not let a suspended mine impact ring again on battle
            // return. Door, reward and ambience channels are independent.
            sound_->stopEffects(stageImpact,UINT32_MAX);
            // A skipped cinematic may be holding black between shots.
            // Normal transfer fades, if any, are issued below this tick.
            services_.screen.fade(nextTick_,0,false,false);
        }
        // Cancellation drops the active page, not the simulation clock.
        // Tick the empty timeline too, so the next page sees no missing tick.
        input.confirm=fieldDialogue_->advance(nextTick_,input.confirm);
        const float beforeDistance=field_->distance_;
        const auto priorCue=field_->cue_;
        field_->tick(nextTick_,input,guests_.obstacles());
        if(services_.campaign&&field_->distance_>beforeDistance){
            const auto travel=field_->distance_-beforeDistance;
            FieldGear::walked(field_->progress(),*services_.campaign,travel);
            for(auto [actor,interval]:walkingParty_)
                FieldGear::walked(field_->progress(),*services_.campaign,travel,actor,interval);
        }
        if(auto party=field_->earth_.takeParty()){
            services_.companions=std::move(*party);
            syncFieldGear();
        }
        for(const auto& [actor,shift]:field_->earth_.takeSchedules())services_.schedules[actor]=shift;
        if(services_.clock[1]!=field_->progress().clock[1])
            fieldGear_->forms.remember(field_->progress(),services_.companions);
        services_.clock=field_->progress().clock;
        if(field_->storyEvent()||field_->nextField())break;
        if(field_->encounter())ticks_=double(nextTick_);
        fieldDialogue_->sync(nextTick_);
        if(field_->announcementAge()==1){
            const auto id=field_->announcement();
            if(notices_.at(id).kind!=0)throw std::runtime_error("Unexpected party window type");
            acquisition(6,nextTick_);
            std::cout<<"field_party_notice id="<<id<<" map="<<field_->map()<<" tick="<<nextTick_<<'\n';
        }
        if(field_->sparkle())acquisition(7,nextTick_);
        if(!showing&&!field_->reward().empty())acquisition(field_->rewardItem()==UINT32_MAX?15:6,nextTick_);
        if(field_->takeCredit())acquisition(15,nextTick_);
        const auto [bank,doorSound,volume]=field_->takeDoorSound();
        // Timed gates have a tagged positional loop. Neither the ambient
        // map mix nor ordinary door impacts own that channel.
        const auto& moving=field_->doors_.movingSound();
        constexpr uint32_t movingTag=0x12000000;
        if(movingGateBank_&&(!moving||moving->sound.bank!=movingGateBank_)){
            sound_->stopEffects(movingTag,0xffffffff);
            movingGateBank_=0;
        }
        if(!movingGateBank_&&moving){
            const auto& s=moving->sound;
            services_.spatialEffect(moving->source,s.bank,s.cue,uint8_t(s.volume),movingTag);
            movingGateBank_=s.bank;
        }
        if(doorSound){
            sound_->effect(bank,doorSound,volume,64,0x10000000);
            std::cout<<"field_door_sound bank="<<bank<<" cue="<<doorSound<<" tick="<<nextTick_<<'\n';
        }
        if(const auto cue=field_->takeSound())sound_->effect(0,cue,48,64,0x10000000);
        if(field_->restEvent()==FieldPlayer::Darken)services_.screen.fade(nextTick_,field_->fadeTicks(),true,true);
        if(field_->restEvent()==FieldPlayer::Wake){
            services_.screen.fade(nextTick_,field_->fadeTicks(),false,false);
            if(auto* c=services_.campaign){
                const auto& site=field_->site();
                // Task locals (1000+) belong to 800/5, not the campaign.
                // A forced morning transfer even bypasses the local add.
                if(site.variable<1000)c->eventVariables[site.variable]+=site.increment;
                for(auto& [who,stats]:c->actors)if(who==1)stats.hp=stats.maxHp;
            }
        }
        if(!leaving&&field_->leaving())services_.screen.fade(nextTick_,field_->exitFade()-1,true,true);
        if(leaving&&!field_->leaving())services_.screen.fade(nextTick_,field_->arrivalFade(),false,false);
        // A same-map cinematic can own both ends of a transfer. Its
        // requested fade replaces the generic field transition this tick.
        if(const auto fade=field_->shotScreen_){
            services_.screen.fade(nextTick_,fade->duration,fade->out,fade->out);
            field_->shotScreen_.reset();
        }
        // A dialogue tick can issue several effects and music changes.
        // Keep their original order and suppress the destination's default
        // track while a scripted score owns the field.
        bool resume=false;
        for(const auto& a:field_->shotAudio_){
            using S=EarthStory::StageAudio;
            switch(a.op){
            case S::Effect:{
                if(input.skipScene)break;
                const bool loop=sound_->loopingEffect(a.source,a.id);
                const auto tag=loop?0x11000000:stageImpact;
                if(a.actor)
                    services_.spatialEffect(world_.find("Actor/"+std::to_string(a.actor)+":0"),
                                            a.source,a.id,uint8_t(a.gain),tag);
                else sound_->effect(a.source,a.id,uint8_t(a.gain),uint8_t(a.pan),tag);
                shotLoopPlaying_|=loop;
                break;
            }
            case S::Music:
                if(!field_->shotScore_&&a.source!=0)sound_->stop(0,0);
                sound_->prepare(a.source,a.id,a.gain);sound_->start(a.source);
                field_->shotScore_=true;
                break;
            case S::Stop:sound_->stop(a.source,a.fade);break;
            case S::ResumeField:resume=true;field_->shotScore_=false;break;
            }
        }
        if(field_->cue_&&(field_->cue_!=priorCue||!field_->shotAudio_.empty()||nextTick_%120==0))
            sound_->anticipate(field_->earth_.nextScore(field_->progress(),field_->shotClose_!=0,field_->shotStep_));
        field_->shotAudio_.clear();
        // Normal cuts can leave impacts ringing; never carry loops over.
        if(shotLoopPlaying_&&(!field_->stagedScene()||field_->encounter()||leaving||field_->leaving())){
            sound_->stopEffects(0x11000000,0xffffffff);
            shotLoopPlaying_=false;
        }
        if(!field_->shotScore_&&(resume||(soundingMap_!=field_->map()&&music!=field_->music()))){
            sound_->prepare(0,field_->music(),25000);sound_->start(0);
        }
        if(soundingMap_!=field_->map()){
            if(soundingMap_)sound_->stopEffects(0x40000000,0x70000000);
            soundingMap_=field_->map();
            const auto [first,end]=ambience_.equal_range(soundingMap_);
            for(auto i=first;i!=end;++i){
                const auto& c=i->second;
                sound_->effect(c.bank,c.id,uint8_t(c.volume),uint8_t(c.pan),0x40000000);
            }
        }
        // The dialogue timeline owns authored page boundaries, not line pairs.
        player_.updateField(nextTick_);
        // Physics and guest collision only read visibility and transforms,
        // not face UVs or morphs. Keep their raw pose for particle births.
        auto& rig=player_.script().animation();
        auto frame=field_->shotAim_?rig.evaluateWithAimUpdate(double(nextTick_)):rig.evaluate(double(nextTick_));
        if(movingGateBank_)services_.updateSpatial(frame,field_->camera());
        static const bool reference=std::getenv("RADIATA_REFERENCE_TRACE")!=nullptr;
        if(reference)traceField(frame,nextTick_);
        if(guests_.loaded())guests_.update(field_->map(),frame,double(nextTick_));
        dynamics_.update(frame,nextTick_);
        if(ticks_==double(nextTick_))fieldPose_.emplace(std::move(frame));
        else if(!world_.emitters.empty()&&ticks_-double(nextTick_)<=14){
            // Particle birth samples are integral even when presentation
            // missed a slot. Keep the raw emitter pose, not a copy of the
            // field's full skeleton or skinning data, for this batch only.
            scene::Frame saved;
            saved.ticks=float(nextTick_);
            saved.nodes=std::move(frame.nodes);
            saved.animationTicks=std::move(frame.animationTicks);
            saved.emissionRates=std::move(frame.emissionRates);
            saved.morphWeights=std::move(frame.morphWeights);
            saved.birthControls=std::move(frame.birthControls);
            catchupPoses_.push_back(std::move(saved));
        }
    }
}
void StoryScene::drawNotice(std::vector<scene::CanvasSprite>& out,const Notice& n)const{
    const float top=n.kind?225-16*float(n.lines.size()):198,bottom=n.kind?255+16*float(n.lines.size()):250;
    out.push_back({ui_.find("newgame/paper"),{.105f,top/448,.895f,bottom/448},{.08f,.15f,.92f,.85f},{1,.99f,.94f,.98f}});
    auto line=[&](size_t index,float x,float y,float maxWidth,float size,scene::Vec4 color){
        if(index>=n.lines.size())return;
        auto text=font_.typeset(n.lines[index],4096,4096);
        if(text.empty())return;
        const float width=text.back().bounds[0]+28;
        const auto scale=std::min(size,maxWidth/width);
        for(auto& g:text){
            g.bounds[0]*=scale;g.bounds[2]*=scale;
            g.bounds[1]*=size;g.bounds[3]*=size;
        }
        font_.appendPositioned(out,text,x<0?(640-width*scale)*.5f:x,y,color);
    };
    const float first=n.kind?238-15*float(n.lines.size()-1):236;
    for(size_t i=0;i<n.lines.size();++i)line(i,n.kind?113.f:-1.f,first+i*30,427,.8f,{.16f,.10f,.07f,1});
    if(auto corner=panels_.find("dialogue/page-corner")){
        const float x=530,y=bottom-28+float(std::sin(ticks_/9)*3);
        out.push_back({corner,{x/640,y/448,(x+24)/640,(y+24)/448}});
    }
}
void StoryScene::drawAt(double tick){
    const bool reuse=fieldPose_&&tick==ticks_&&tick==double(nextTick_-1);
    auto frame=reuse?*fieldPose_:player_.frame(tick);
    if(reuse&&player_.fieldFaces().count())player_.fieldFaces().apply(frame,tick);
    dynamics_.apply(frame);environment_.apply(frame,services_.clock);
    if(!field_)frame.environmentColour=services_.environmentColour(tick);
    costume_.apply(frame);
    if(field_){
        field_->blendPropTransfers(frame,tick);
        field_->supportDroppedProps(frame);
        field_->applyCameraVibration(frame,tick);
    }
    const auto camera=field_?field_->camera():player_.script().camera().value_or(world_.find("StoryCamera"));
    detail_.select(frame,camera);
    auto shadows=shadows_.evaluate(frame);
    // A spotlight can contribute 100% of a light's direct component.
    // Preserve the ambient contribution on the receiver in interior fields.
    if(field_||!notices_.empty())for(auto& draw:shadows.draws)draw.applyFieldAmbient();
    if(field_){
        field_->applyFacing(frame);
        guests_.submit(field_->map(),frame,shadows_,tick,renderer_);
        world_.nodes[field_->camera()].nearPlane=field_->fieldNear(frame);
        if(field_->shotCamera_)
            world_.nodes[*field_->shotCamera_].fitSkeletalNearPlane=!field_->earth_.scriptedRoom();
        FieldEffects::orient(frame,world_,field_->camera());
        auto inset=field_->inset(frame);
        const auto& view=renderer_.layout();
        using Layout=scene::ViewLayout;
        const bool right=inset&&inset->bounds[0]>0;
        // Shop portraits are part of the centered shop overlay. Speech
        // portraits belong against the outside edge of the live field.
        if(inset)view.place(inset->bounds,field_->shopping()?Layout::Center:right?Layout::Right:Layout::Left);
        std::vector<scene::CanvasSprite> sprites;
        if(field_->cue()&&inset){
            appendStoryMatte(sprites);
            inset->backdrop=sprites;
        }
        renderer_.render(frame,field_->camera(),[this,reuse,tick](float at){
            if(reuse&&at==tick)return std::move(*fieldPose_);
            for(auto& p:catchupPoses_)if(p.ticks==at&&!p.nodes.empty())return std::move(p);
            return player_.script().animation().evaluate(at);
        },
            &services_.screen,&shadows,0,true,inset?&*inset:nullptr);
        fieldPose_.reset();
        catchupPoses_.clear();
        sprites.clear();
        // A staged field shot uses the story matte even when its RMF
        // directs us to keep the speaker in the world. The overlay spans
        // lead-in and tail too; notices and ordinary talk are not shots.
        if(!inset&&field_->stagedScene())appendStoryMatte(sprites);
        auto anchor=Layout::Center;
        if(field_->showingWallet()){
            awardArt_.wallet(sprites,font_,field_->displayedBalance(),field_->walletAge());
            anchor=Layout::Left;
        }
        else if(field_->cue()){
            // Portraits hug the viewport edge; dialogue is centered on the
            // original canvas. Wide displays already separate the two.
            const float edge=(view.logicalWidth()-640.f)*.5f;
            fieldDialogue_->draw(sprites,right,inset&&!field_->shopping()?std::max(0.f,226.f-edge):0.f);
        }
        else if(field_->announcing()){
            if(const auto id=field_->announcement())
                awardArt_.append(sprites,font_,notices_.at(id).lines.front(),id,field_->announcementAge());
        }
        else if(!field_->reward().empty())awardArt_.append(sprites,font_,field_->reward(),field_->rewardItem(),field_->rewardAge());
        else if(!field_->shopping()&&!field_->leaving()&&!field_->atFlag()&&
                tick-field_->arrived()<(field_->arrived()?180u:arrivalLabelTicks_)){
            anchor=Layout::Right;
            const auto& name=field_->label();
            const float scale=name.size()>19?.70f:.88f;
            auto letters=font_.typeset(name,uint32_t(4096*scale),4096);
            if(!letters.empty()){
                const unsigned duration=field_->arrived()?180:arrivalLabelTicks_;
                const float alpha=std::min({1.f,float(duration-tick+field_->arrived())/24,float(tick-field_->arrived())/14});
                font_.appendPositioned(sprites,letters,606-letters.back().bounds[0],54,{.83f,.94f,.39f,alpha});
                BitmapFont::outline(sprites,0,panels_.find("dialogue/outline"));
            }
        }
        view.place(sprites,anchor);
        renderer_.renderCanvas(sprites,false);return;
    }
    RoomFacing::apply(facing_,frame,camera);
    // Shared event camera inherits a field lens on load. Recompute the
    // projector plane for each shot, including when the map changes.
    if((component()=="summons"||component()=="helencia"||component()=="elfborder")&&!frame.cameraFov.empty()){
        for(size_t i=0;i<world_.nodes.size();++i){
            const auto& root=world_.nodes[i];
            if(root.parent>=0||!frame.nodes[i].visible||!root.name.starts_with("Map/"))continue;
            auto& lens=world_.nodes[camera];
            lens.fitSkeletalNearPlane=false;
            lens.nearPlane=cinematicNear(world_,frame,camera,i);
            break;
        }
    }
    renderer_.render(frame,camera,
        [this](float at){return player_.script().animation().evaluate(at);},&services_.screen,&shadows,lensEffects_,true);
    std::vector<scene::CanvasSprite> sprites;
    const auto& overlay=services_.overlay;
    if(overlay.layer&&overlay.opacity(tick)>0){
        static const auto solid=std::make_shared<gpu::Texture>(gpu::Image{1,1,{0xffffffffu}},1.f);
        const auto rgb=overlay.color;
        sprites.push_back({solid,{0,0,1,1},{0,0,1,1},
            {float(rgb&255)/255,float((rgb>>8)&255)/255,float(rgb>>16)/255,float(overlay.opacity(tick)/128)}});
        sprites.back().coverViewport=true;
    }
    appendStoryMatte(sprites);
    artwork_.append(sprites,player_.windows(),player_.names());
    if(player_.page())artwork_.appendLine(sprites,*player_.layout(),player_.visibleText(),player_.promptAge());
    if(services_.notice){
        const auto& notice=notices_.at(*services_.notice);
        if(notice.kind==0)awardArt_.append(sprites,font_,notice.lines.front(),*services_.notice,noticeAge_);
        else if(notice.kind==2)notice.help.append(sprites,noticeAge_);
        else drawNotice(sprites,notice);
    }
    // Preserve the authored width of the nameplates, lines and notices.
    // The event tint and cinematic matte cover the entire widened shot.
    renderer_.layout().place(sprites,scene::ViewLayout::Center);
    renderer_.renderCanvas(sprites,false);
}
void StoryScene::draw(){drawAt(ticks_);}
void StoryScene::skipToContinuation(){
    if(finished())return;
    const auto continuation=storyContinuation(program_);
    // A fresh owner prevents replaying partly prepared battle arithmetic.
    SceneServices destination(world_,sound_);
    destination.clock=services_.clock;
    destination.personalGear=services_.personalGear;
    if(fieldOrigin_){
        destination.clock=fieldOrigin_->progress.clock;
        destination.itemChanges=fieldOrigin_->itemChanges;
        destination.equippedItems=fieldOrigin_->equippedItems;
        destination.schedules=fieldOrigin_->schedules;
        destination.companions=fieldOrigin_->companions;
    }
    auto staged=services_.campaign?*services_.campaign:scene::CombatSetupState{};
    if(services_.campaign)destination.campaign=&staged;
    for(const auto& i:continuation.code)if(i.op==scene::ScriptOp::Service)destination.request(i.name,i.integers,ticks_);
    if(int(bool(destination.nextEvent))+int(bool(destination.battle))+int(bool(destination.field))!=1)throw std::runtime_error("Ambiguous story skip destination");
    if(services_.campaign)*services_.campaign=std::move(staged);
    services_.itemChanges=std::move(destination.itemChanges);
    services_.equippedItems=std::move(destination.equippedItems);
    services_.schedules=std::move(destination.schedules);
    services_.companions=std::move(destination.companions);
    services_.nextFile=destination.nextFile;
    services_.storyFlags=std::move(destination.storyFlags);
    services_.clockRunning=destination.clockRunning;
    if(destination.field||destination.nextEvent)services_.clock=destination.clock;
    player_.cancelDialogue();services_.notice.reset();services_.field=destination.field;
    services_.nextEvent=destination.nextEvent;services_.battle=std::move(destination.battle);skipped_=true;
}
uint32_t StoryScene::nextEvent()const{if(!finished()||!services_.nextEvent)throw std::runtime_error("Story ended without an explicit next event");return *services_.nextEvent;}
}
