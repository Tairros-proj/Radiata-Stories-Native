#include "combat_player.h"
#include "story_scene.h"
#include <cmath>
#include <stdexcept>
#include <iostream>

namespace radiata::frontend {
CombatPlayer::CombatPlayer(const AssetProfiles& assets,PreparedCombatResources& resources,
    const scene::CombatStatsCatalog& stats,std::vector<CombatEncounterActivation> activation,
    const CombatGroundClearance& clearance,uint32_t seed,uint32_t player,uint32_t target,
    const std::filesystem::path& shader,std::shared_ptr<gpu::PresentationMailbox> mailbox)
    :resources_(resources),clearance_(clearance),encounter_(resources,stats,std::move(activation),clearance,seed),player_(player),target_(target),
     textures_(assets.resolve(resources.visuals->textures()).path,[&assets](const auto& name){
         const auto file=assets.resolve(name);return gpu::TextureAssets::File{file.path,file.original};},gpu::TextureAssets::Storage::Streamed),
     renderer_(resources.visuals->world(),textures_,shader,640,448,std::move(mailbox)){
    // Validate input ownership now, not after a window has been shown. Empty
    // input does not start an action or advance the encounter clock.
    encounter_.submitPlayerInput(player_,{},target_);
}
void CombatPlayer::sample(const GamepadFrame& pad,uint32_t held,uint32_t pressed,bool enabled){
    if(entry_||returning()||paused_||!enabled){input_.reset();encounter_.flushPlayerInput(player_);return;}
    input_.sample(pad,held,pressed,enabled);
}
void CombatPlayer::beginEntry(const AssetProfiles& assets,StoryScene* outgoing,uint32_t scriptWord){
    if(resources_.handoff.script!=1)return;
    if(entry_||encounter_.ticks()||!hud_)throw std::runtime_error("Invalid battle entry lifecycle");
    const auto& visuals=*resources_.visuals;
    const auto leader=visuals.actor(encounter_.battle().actor(player_).actor);
    entry_.emplace(assets.resolve("Config/combat-entry.txt").path,visuals.world(),
                   visuals.sample(0).hierarchy.at(leader),scriptWord);
    if(outgoing){
        outgoing->retainForTransition(renderer_);
        if(battleAudio_&&battleAudio_->hasEffect(0,99))battleAudio_->effect(0,99,112,64,0);
    }else entryTick_=scene::CombatEntry::nominalClose;
    if(!outgoing&&battleAudio_&&battleAudio_->hasEffect(0,100))battleAudio_->effect(0,100,127,64,0);
    std::cout<<"battle_entry variant="<<entry_->variant<<" transition="<<bool(outgoing)<<" duration="<<entry_->end()-entryTick_<<'\n';
}
void CombatPlayer::drawEntry(){
    const auto& e=*entry_;
    auto& v=*resources_.visuals;
    // Read-only idle poses; the simulation's first tick, hit generation and
    // random draw count are independent of the number of presentation frames.
    auto pose=v.sample(entryTick_>=e.railEnd()&&entryBlend_.frame(0).transition?0.:
                       std::max(0.,std::min(entryTick_,e.railEnd())-e.build));
    pose.ticks=0; // do not age world emitters before their owner is running
    const auto paint=[&](size_t camera,double effectTime=0){
        if(dialogue_)dialogue_->applyFaces(pose);
        if(environment_)environment_->apply(pose,{});
        const auto shadows=shadows_?shadows_->evaluate(pose):scene::ShadowFrame{};
        renderer_.render(pose,camera,[&](float at){return v.sample(at);},&entryBlend_,shadows_?&shadows:nullptr,0,true,nullptr,effectTime);
    };
    if(entryTick_>=e.railEnd()&&!entryBlend_.frame(0).transition){
        e.pose(pose,e.railEnd());entryBlend_.transition(0,e.blend,e.hold);paint(e.camera);
        pose=v.sample(0);
    }
    std::vector<scene::CanvasSprite> ui;
    if(entryTick_<e.railEnd()){
        e.pose(pose,entryTick_);paint(e.camera);
        renderer_.radialTransition(float(entryTick_),e.build,e.release,e.dissolve,e.angle,e.nominalClose);
    }else{
        // The incoming camera already owns the player, marker and meters
        // during the dissolve. Never run AI/contacts to draw this preview.
        const auto elapsed=entryTick_-e.railEnd();
        const auto& battle=encounter_.battle();
        if(v.hasTargetMarker()){
            const auto& opponent=battle.actor(target_);
            const auto& root=pose.hierarchy.at(v.actor(opponent.actor));
            scene::Vec3 ground{root[12],root[13],root[14]};
            if(opponent.numeric.hp>0)if(auto height=clearance_.floorHeight(ground)){
                ground[1]=*height;v.placeTargetMarker(pose,ground);
            }
        }
        paint(v.camera(),elapsed);
        const auto weight=1.f-entryBlend_.frame(elapsed).snapshotOpacity;
        if(weight>0){
            // Use the live HUD's layout during the rail dissolve too. Otherwise
            // the meter changes width and position on the first playable tick.
            const auto& view=renderer_.layout();
            hud_->append(ui,[&](uint32_t handle){
                return CombatHud::project(v.world(),pose,v.camera(),v.actor(battle.actor(handle).actor),view);
            },view);
            for(auto& sprite:ui)for(auto& alpha:sprite.edgeAlpha)alpha*=weight;
        }
    }
    renderer_.renderCanvas(ui,false);
}
void CombatPlayer::beginReturn(){
    if(!outcome()||returning())throw std::runtime_error("Invalid battle return");
    returnTick_=0;
    if(battleAudio_)battleAudio_->stop(0,120);
}
void CombatPlayer::advance(double seconds){
    if(!std::isfinite(seconds)||seconds<0||seconds>1)throw std::runtime_error("Invalid battle elapsed time");
    if(returning()){returnTick_+=seconds*60;return;}
    if(paused_||outcome())return;
    if(entry_){
        const double before=entryTick_;
        entryTick_+=seconds*60.;
        if(dialogue_)dialogue_->advanceEntryFaces(std::clamp(entryTick_-entry_->build,0.,entry_->end()-entry_->build));
        if(before<entry_->nominalClose&&entryTick_>=entry_->nominalClose&&battleAudio_&&battleAudio_->hasEffect(0,100))
            battleAudio_->effect(0,100,127,64,0);
        // Camera visibility and meter ingress advance under the rail
        // snapshot even when no frame was presented during the hold.
        const auto elapsed=std::clamp(entryTick_-entry_->railEnd(),0.,entry_->end()-entry_->railEnd());
        const uint64_t handoff=uint64_t(std::floor(elapsed+1e-9));
        if(handoff>hudClock_){
            resources_.visuals->advanceEntryVisibility(unsigned(handoff-hudClock_));
            hudClock_=handoff;
            hud_->update(hudClock_,encounter_.battle().actor(player_).numeric,false);
        }
        if(entryTick_<entry_->end())return;
        entry_.reset();input_.reset();
        std::cout<<"battle_entry_complete ticks="<<entryTick_<<" simulation="<<encounter_.ticks()<<'\n';
        return;
    }
    pendingTicks_+=seconds*60.;
    while(pendingTicks_+1e-9>=1.){
        pendingTicks_=std::max(0.,pendingTicks_-1.);
        flash_.step();
        // A committed normal contact holds the entire pose, not just the
        // floating digits. Leave input edges latched until play resumes.
        // HUD consumes its own recorded hold on the unpaused 60 Hz clock.
        if(contactHold_){
            --contactHold_;
            hud_->update(++hudClock_,encounter_.battle().actor(player_).numeric,false);
            continue;
        }
        if(specialPlayback_)specialPlayback_->advance(encounter_.ticks());
        if(cinematic()){input_.reset();encounter_.cinematicTick();}
        else{
            const auto input=input_.consume();
            if(hud_){
                const auto& battle=encounter_.battle();const auto selection=battle.actor(player_).target;
                const auto& opponent=battle.actor(selection?selection:target_);
                resources_.visuals->cameraInput(opponent.numeric.hp>0?opponent.actor:0,cameraHoming_,
                    input.held,input.pressed,127.f*std::hypot(input.movement.x,input.movement.y));
            }
            encounter_.submitPlayerInput(player_,input,target_);encounter_.update();
        }
        if(specialPlayback_){specialPlayback_->advance(encounter_.ticks());special_->update();}
        // Normal combat renders the completed tick (ticks()-1), whereas the
        // cinematic owns an absolute animation clock. Do not let an aura's
        // motion request advance the shared animation controller a tick early.
        if(chargeAuras_){const double at=specialPlayback_&&specialPlayback_->active()
            ?double(specialPlayback_->absoluteTick())
            :std::max(resources_.visuals->timelineTime(),double(encounter_.ticks()?encounter_.ticks()-1:0));
            chargeAuras_->advance(at);}
        if(hud_){
            auto& battle=encounter_.battle();
            auto& visuals=*resources_.visuals;
            auto& fx=visuals.effects();
            fx.advance(visuals,encounter_.ticks()-1,specialPlayback_->active());
            if(battleAudio_&&!specialPlayback_->active())for(auto handle:encounter_.participants()){
                const auto id=battle.actor(handle).actor;
                if(visuals.spawnedModel(id))
                    vocals_.advance(*battleAudio_,visuals.animation(),visuals.actor(id),double(encounter_.ticks()-1));
            }
            const auto& player=battle.actor(player_);
            bool armed=false;
            hud_->update(++hudClock_,player.numeric,specialPlayback_->active());
            if(!battle.events().empty()){
                // Drain at the completed-tick boundary, outside contact transactions.
                // Only committed contact tails and special damage generate digits.
                const auto events=battle.takeEvents();
                if(dialogue_&&!cinematic())dialogue_->contacts(encounter_,events);
                for(const auto& e:events){
                    if(e.kind==scene::CombatBattleEventKind::HitEffect)fx.impact(visuals,battle,e);
                    if(e.kind==scene::CombatBattleEventKind::HitSound&&battleAudio_){
                        if(e.sound.volume>255||e.sound.pan>127)throw std::runtime_error("Invalid source combat sound gain/pan");
                        battleAudio_->effect(0,e.sound.sound,uint8_t(e.sound.volume),uint8_t(e.sound.pan),0);
                    }
                    if(e.kind!=scene::CombatBattleEventKind::NormalContactTail&&e.kind!=scene::CombatBattleEventKind::SpecialDamage)continue;
                    hud_->contact(e,e.target==player_||((battle.actor(e.target).orderFlags^player.orderFlags)&15)==0);
                    if(e.kind==scene::CombatBattleEventKind::NormalContactTail){
                        if(e.critical)flash_.critical(cinematic()||returning());
                        armed|=player.target==e.target&&battle.actor(e.attacker).rootHandle==player_;
                        if(!cinematic())contactHold_=std::max(contactHold_,uint32_t(e.sourceHitStopFrames));
                        std::cout<<"battle_hit actor="<<e.attacker<<" target="<<e.target<<" damage="<<e.damage<<" hp="<<e.targetHp<<" tick="<<e.battleTime<<" hold="<<contactHold_<<" action="<<e.action<<" reaction="<<int(e.reactionKind)<<'\n';
                    }
                }
            }
            hud_->chain(player.target?battle.actor(player.target).reaction.normalCount190:0,armed);
        }
        if(dialogue_)dialogue_->update(encounter_,*resources_.visuals,player_,cinematic(),battleAudio_.get(),renderer_.layout());
        // Sample the final model transforms on the simulation clock, even
        // on frames we won't draw. Contact holds and pause freeze this
        // clock. These corrections never enter reach, AI or damage queries.
        if(dynamics_){
            const auto pose=specialPlayback_->active()?specialPlayback_->frame():encounter_.frame();
            // The pre-fade and completed event keep returning a frozen pose.
            if(pose.ticks!=dynamicsPoseTime_){
                dynamics_->update(pose,dynamicsTick_++);
                dynamicsPoseTime_=pose.ticks;
            }
        }
        if(completion_&&completion_->advance(encounter_.battle().finishActors(player_),cinematic())){
            if(dialogue_)dialogue_->clear();
            resources_.visuals->effects().finish();
            pendingTicks_=0;contactHold_=0;break;
        }
    }
}
void CombatPlayer::draw(){
    if(entry_){drawEntry();return;}
    const bool special=specialPlayback_&&specialPlayback_->active();
    auto frame=special?specialPlayback_->frame():encounter_.frame();
    if(dynamics_)dynamics_->apply(frame);
    if(dialogue_&&!special)dialogue_->applyFaces(frame);
    if(environment_)environment_->apply(frame,{});
    if(hud_&&!special&&!outcome()&&resources_.visuals->hasTargetMarker()){
        const auto& battle=encounter_.battle();const auto selection=battle.actor(player_).target;
        const auto& opponent=battle.actor(selection?selection:target_);
        const auto& root=frame.hierarchy.at(resources_.visuals->actor(opponent.actor));
        scene::Vec3 ground{root[12],root[13],root[14]};
        if(opponent.numeric.hp>0)if(auto height=clearance_.floorHeight(ground)){
            ground[1]=*height;resources_.visuals->placeTargetMarker(frame,ground,false);
        }
    }
    if(chargeAuras_)chargeAuras_->apply(frame,frame.ticks);
    if(hud_&&!special)resources_.visuals->effects().apply(frame,*resources_.visuals);
    const auto shadows=shadows_?shadows_->evaluate(frame):scene::ShadowFrame{};
    // Historical particle poses are read-only evaluations. Do not call
    // visuals.frame(at): that also advances the simulation-owned camera.
    const auto camera=special?specialPlayback_->camera():resources_.visuals->camera();
    renderer_.setEffectGlow(special?.48f:.36f,special?6.f:4.f);
    const auto& view=renderer_.layout();
    auto inset=dialogue_?dialogue_->inset(frame):std::nullopt;
    if(inset)view.place(inset->bounds,scene::ViewLayout::Left);
    renderer_.render(frame,camera,[this](float at){
        auto history=resources_.visuals->animation().evaluate(at);
        if(chargeAuras_)chargeAuras_->apply(history,at);
        if(hud_)resources_.visuals->effects().apply(history,*resources_.visuals);
        return history;
    },nullptr,shadows_?&shadows:nullptr,0,bool(hud_),inset?&*inset:nullptr);
    if(hud_)resources_.visuals->effects().presented(frame.ticks);
    if(font_){
        std::vector<scene::CanvasSprite> ui;
        if(!returning())hud_->append(ui,[&](uint32_t handle){
            return CombatHud::project(resources_.visuals->world(),frame,camera,
                resources_.visuals->actor(encounter_.battle().actor(handle).actor),view);
        },view);
        if(dialogue_){
            const auto first=ui.size();
            dialogue_->append(ui);
            view.place(std::span(ui).subspan(first),scene::ViewLayout::Left);
        }
        if(flash_.active()&&!special&&!returning()&&!outcome()){
            constexpr float gray=128.f/255;
            ui.push_back({solid_,{0,0,1,1},{0,0,1,1},{gray,gray,gray,32.f/128}});
        }
        if(returning()){
            // Common event 1/1, outcome branch at 2060, style 8 (32e1b0):
            // 30-tick ramp with corner delays, not a timer from the fatal hit.
            const auto shade=[&](int offset)->scene::Vec4{
                const int elapsed=std::clamp(int(returnTick_)-offset,0,30);
                return {0,0,0,float(elapsed*128/30)/128};
            };
            scene::CanvasSprite fade{solid_,{0,0,1,1},{0,0,1,1},shade(0)};
            fade.rightTint=shade(15);fade.bottomLeftTint=shade(15);fade.bottomRightTint=shade(21);
            fade.reverseDiagonal=true;
            ui.push_back(fade);
        }else if(paused_||outcome()){
            ui.push_back({solid_,{0,0,1,1},{0,0,1,1},{0,0,0,.6f}});
            const auto first=ui.size();
                font_->append(ui,paused_?"Paused":"Battle complete",220,185,.85f,350,{1,.94f,.77f,1});
                font_->append(ui,paused_?"Esc / Options: Resume":"Post-battle story is not yet connected.",125,230,.55f,420,{1,1,1,1});
            if(outcome())font_->append(ui,"Return to title",220,290,.65f,260,{1,.94f,.77f,1});
            view.place(std::span(ui).subspan(first),scene::ViewLayout::Center);
        }
        if(special&&specialPlayback_->fadeOpacity()>0)ui.push_back({solid_,{0,0,1,1},{0,0,1,1},{0,0,0,specialPlayback_->fadeOpacity()}});
        renderer_.renderCanvas(ui,false);
    }
}
const std::optional<scene::CombatBattleOutcome>& CombatPlayer::outcome()const{
    static const std::optional<scene::CombatBattleOutcome> none;
    return completion_?completion_->outcome():none;
}
void CombatPlayer::enableLivePresentation(const AssetProfiles& assets,std::shared_ptr<SceneAudio> audio,int voices){
    if(special_||completion_)throw std::runtime_error("Battle presentation already configured");
    const auto shadowCatalog=resources_.visuals->textures().parent_path()/"shadows.txt";
    const auto lighting=shadowCatalog.parent_path()/"environment.txt";
    dynamics_.emplace(resources_.visuals->world(),assets.resolve(shadowCatalog.parent_path()/"dynamics.txt").path);
    try{environment_.emplace(resources_.visuals->world(),assets.resolve(lighting).path);}
    catch(const std::runtime_error& e){if(std::string(e.what())!="Missing asset: "+lighting.generic_string())throw;}
    std::filesystem::path shadowPath;
    try{shadowPath=assets.resolve(shadowCatalog).path;}
    catch(const std::runtime_error& e){if(std::string(e.what())!="Missing asset: "+shadowCatalog.generic_string())throw;}
    if(!shadowPath.empty())shadows_=std::make_unique<scene::ProjectedShadows>(resources_.visuals->world(),shadowPath);
    std::filesystem::path auraCatalog;
    try{auraCatalog=assets.resolve("Config/combat-charge-auras.txt").path;}
    catch(const std::runtime_error& e){if(std::string_view(e.what())!="Missing asset: Config/combat-charge-auras.txt")throw;}
    if(!auraCatalog.empty()){
        CombatChargeAuraCallbacks auraCallbacks;
        auraCallbacks.eligibility=[this](uint32_t identity){return encounter_.chargeAuraEligibility(identity);};
        auraCallbacks.floorHeight=[this](scene::Vec3 position){return clearance_.floorHeight(position);};
        chargeAuras_=std::make_unique<CombatChargeAuraPlayback>(assets,*resources_.visuals,"Config/combat-charge-auras.txt",std::move(auraCallbacks));
        chargeAuras_->advance(double(encounter_.ticks()));
    }
    CombatSpecialPlaybackCallbacks callbacks;
    // Both normal and cinematic sound events share the resident mixer.
    battleAudio_=audio;
    vocals_=AttackVocals(assets,audio&&voices!=2);
    callbacks.audio=[audio](uint32_t bank,uint32_t cue,uint8_t volume,uint8_t pan,uint32_t tag){if(audio)audio->effect(bank,cue,volume,pan,tag);};
    callbacks.eligibility=[this](uint32_t actor){return encounter_.specialEligibility(actor);};
    callbacks.identity=[this](uint32_t actor){return encounter_.battle().actor(actor).actor;};
    callbacks.reactionClass=[this](uint32_t actor){
        const auto value=encounter_.battle().actor(actor).scriptReactionClass;
        if(!value)throw std::runtime_error("Special target has no resolved script reaction class");
        return *value;
    };
    callbacks.physicalResourceFlags=[this](uint32_t actor){return encounter_.resourceFlags(actor);};
    callbacks.scriptedPhysicalState=[this](uint32_t actor,const scene::CombatGroundImpulseState& state,uint8_t mode){
        auto context=encounter_.battle().actor(actor).groundPhysics;
        if(!context)throw std::runtime_error("Scripted recoil lost the live physical owner");
        context->geometryState=mode;encounter_.battle().setScriptPhysics(actor,*context,state);
    };
    callbacks.physicalContext=[this](uint32_t actor){
        const auto& context=encounter_.battle().actor(actor).groundPhysics;
        if(!context)throw std::runtime_error("Special target has no resolved physical context");
        return *context;
    };
    callbacks.physicalState=[this](uint32_t actor,const scene::CombatGroundImpulseState& state){
        const auto context=encounter_.battle().actor(actor).groundPhysics;
        if(!context)throw std::runtime_error("Special target has no resolved physical context");
        encounter_.battle().setGroundPhysics(actor,*context,state);
    };
    callbacks.placedRoot=[this](size_t node,scene::Vec3 delta){if(dynamics_)dynamics_->translate(node,delta);};
    callbacks.begin=[this](const auto& request){encounter_.battle().beginSpecial(request.actor,request.target);
        std::cout<<"battle_special_start actor="<<request.actor<<" target="<<request.target<<" script="<<uint32_t(request.script)<<" tick="<<encounter_.ticks()<<'\n';};
    callbacks.damage=[this](const auto& request,uint32_t action,uint32_t parameter,double tick){
        const auto identity=encounter_.battle().actor(request.actor).actor;
        encounter_.battle().applySpecialHit(request.actor,request.target,resources_.fighters.at(identity).selectedTechniques->action(uint8_t(action)),parameter,float(tick));
        const auto hp=encounter_.battle().actor(request.target).numeric.hp;
        std::cout<<"battle_special_damage actor="<<request.actor<<" target="<<request.target<<" hp="<<hp<<" tick="<<tick<<'\n';return hp;};
    callbacks.gaugeReduction=[](uint32_t){return 0;}; // Fresh campaign has no special-cost modifier grants.
    callbacks.consumeGauge=[this](uint32_t actor,int32_t cost){encounter_.battle().consumeSpecialGauge(actor,cost);};
    callbacks.release=[this](const auto& request,bool started){std::cout<<"battle_special_end actor="<<request.actor<<" started="<<started<<" tick="<<encounter_.ticks()<<'\n';};
    specialPlayback_=std::make_unique<CombatSpecialPlayback>(assets,*resources_.visuals,"Config/combat-specials.txt",std::move(callbacks));
    special_=std::make_unique<scene::CombatSpecial>(*specialPlayback_);encounter_.bindSpecial(*special_);
    std::vector<scene::CombatFinishRule> rules;for(const auto& r:resources_.handoff.conditions)rules.push_back({r.slot,r.preset,r.parameter});
    completion_=std::make_unique<scene::CombatCompletionFlow>(std::move(rules),resources_.handoff.eventFile,resources_.handoff.eventScript);
    uiTextures_=std::make_unique<gpu::TextureAssets>(assets.resolve("Config/newgame-textures.txt").path,[&assets](const auto& name){const auto f=assets.resolve(name);return gpu::TextureAssets::File{f.path,f.original};},gpu::TextureAssets::Storage::Streamed);
    font_=std::make_unique<BitmapFont>(assets.resolve("Config/menu-font.txt").path,*uiTextures_);
    solid_=std::make_shared<const gpu::Texture>(gpu::Texture{gpu::Image{1,1,{0xffffffff}},1});
    hud_=std::make_unique<CombatHud>(assets,encounter_.battle().actor(player_).numeric);
    try{assets.resolve("Config/combat-speech.txt");}
    catch(const std::runtime_error& e){if(std::string_view(e.what())=="Missing asset: Config/combat-speech.txt")return;throw;}
    dialogue_=std::make_unique<CombatDialogue>(assets,*uiTextures_,encounter_,*resources_.visuals,voices);
}
}
