#include "combat_dialogue.h"
#include "combat_visuals.h"
#include "camera.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

namespace radiata::frontend {
namespace {
void check(bool ok){if(!ok)throw std::runtime_error("Malformed native combat dialogue binding");}
constexpr uint32_t warning=0xcd,weakAttack=0xd4,weakHit=0xd5;
constexpr float left=16,top=292,right=194,bottom=466;
}
CombatDialogue::CombatDialogue(const AssetProfiles& assets,const gpu::TextureAssets& ui,
        const CombatEncounter& encounter,const CombatVisuals& visuals,int voices):
    manager_(assets.resolve("Config/combat-speech-rules.txt").path,
             scene::SpeechConditions(assets.resolve("Config/combat-speech-conditions.txt").path)),
    font_(assets.resolve("Config/dialogue-font.txt").path,ui),animation_(visuals.animation()),voices_(voices){
    std::vector<Member> members;
    for(auto handle:encounter.participants()){
        roster_.push_back(encounter.speaker(handle));
        auto actor=encounter.battle().actor(handle).actor;
        if(auto m=visuals.spawnedModel(actor))members.push_back({handle,actor,*m,visuals.actor(actor)});
    }
    load(assets,"Config/combat-",visuals.world(),members,&visuals);
    loadFaces(assets,visuals);
}
CombatDialogue::CombatDialogue(const AssetProfiles& assets,const gpu::TextureAssets& ui,const scene::Scene& world,
        const scene::AnimationController& anim,std::span<const Member> members,int voices):
    manager_(assets.resolve("Config/roadbattle-speech-rules.txt").path,
             scene::SpeechConditions(assets.resolve("Config/combat-speech-conditions.txt").path)),
    font_(assets.resolve("Config/dialogue-font.txt").path,ui),animation_(anim),voices_(voices){
    load(assets,"Config/roadbattle-",world,members,nullptr);
    // Recruitment does not imply an authored dialogue or portrait camera
    // for this encounter. Keep the handles stable, even for silent members.
    for(auto& member:members)identities_.try_emplace(member.handle,member.id);
}
void CombatDialogue::typeset(Row& row,const std::string& text,const std::string& item)const{
    auto rendered=text;
    if(!item.empty()){
        rendered.replace(rendered.find("{item}"),6,item);
        // The RMF anchor centers the fixed part of the line. Measure the
        // new advance using the same per-glyph integer rounding as the font.
        const auto sample=font_.typeset(item+"!",row.w,row.h);
        row.x-=sample.back().bounds[0]*.5f;
    }
    row.glyphs=font_.typeset(rendered,row.w,row.h);
    for(auto& g:row.glyphs){g.bounds[1]*=448.f/480.f;g.bounds[3]*=448.f/480.f;}
}
void CombatDialogue::readLines(const std::filesystem::path& path,std::span<const Member> members,bool conditional){
    check(std::filesystem::file_size(path)<=1048576);
    std::ifstream in(path);std::string key;uint32_t count=0;
    check(bool(in>>key>>count)&&key==(conditional?"RADIATA_FORM_SPEECH_V1":"RADIATA_COMBAT_SPEECH_V2")&&count>0&&count<=4096);
    for(uint32_t n=0;n<count;++n){
        uint32_t model=0;
        if(conditional)check(bool(in>>model)&&model&&model<256);
        Line line;std::string text,wav;int32_t x,y,windowY;uint32_t w,h,wait,policy,rows;
        check(bool(in>>line.actor>>line.event>>line.page>>w>>h));
        for(auto& channel:line.color){uint32_t value;check(bool(in>>value)&&value<=255);channel=std::min(1.f,value/128.f);}
        check(bool(in>>wait>>policy>>line.bank>>line.sound>>line.volume>>windowY>>rows)&&
            line.actor>0&&line.actor<10000&&line.volume<=127&&wait==65535&&policy==2&&
            rows>0&&rows<=8&&windowY>=-448&&windowY<=448);
        for(uint32_t j=0;j<rows;++j){
            check(bool(in>>x>>y>>std::quoted(text))&&!text.empty()&&text.size()<=2048&&x>=-640&&x<=640&&y>=-448&&y<=448);
            // RMF uses the owner's 640x480 text plane (30c824,30d298).
            // BitmapFont is also used by 640x448 scenes; convert here only.
            constexpr float scaleY=448.f/480.f;
            auto& row=line.rows.emplace_back();
            row.x=320.f+x;row.y=224.f+y*scaleY;row.w=w;row.h=h;
            if(text.find("{item}")!=std::string::npos){
                check(line.event==225||line.event==226);
                row.pattern=text;
            }else typeset(row,text);
        }
        check(bool(in>>std::quoted(wav))&&!wav.empty());
        if(conditional&&std::none_of(members.begin(),members.end(),[&](const Member& m){
            return m.id==line.actor&&m.model==model;
        }))continue;
        check(lines_.emplace(std::pair{line.actor,line.event},std::move(line)).second);
    }
    check(!(in>>key));
}
void CombatDialogue::load(const AssetProfiles& assets,std::string stem,const scene::Scene& world,
                          std::span<const Member> members,const CombatVisuals* visuals){
    const auto resolve=[&](const auto& name){const auto f=assets.resolve(name);return gpu::TextureAssets::File{f.path,f.original};};
    gpu::TextureAssets portrait(assets.resolve("Config/combat-portrait-art.txt").path,resolve);
    gpu::TextureAssets skin(assets.resolve("Config/dialogue-window-textures.txt").path,resolve);
    frame_=portrait.find("portrait/frame");outline_=skin.find("dialogue/outline");
    readLines(assets.resolve(stem+"speech.txt").path,members,false);
    if(std::any_of(members.begin(),members.end(),[](const Member& m){return m.conditionalVoice;}))
        readLines(assets.resolve("Config/party-form-speech.txt").path,members,true);
    const auto portraits=assets.resolve(stem+"portraits.txt").path;
    check(frame_&&outline_&&std::filesystem::file_size(portraits)<=65536);
    std::ifstream camera(portraits);std::string key;uint32_t count=0;
    check(bool(camera>>key>>count)&&key=="RADIATA_COMBAT_PORTRAITS_V1"&&count<=512);
    for(uint32_t i=0;i<count;++i){
        uint32_t id,model;Binding spec;
        check(bool(camera>>id>>model>>spec.height>>spec.x>>spec.y>>spec.z)&&spec.height>0&&spec.height<10000&&
              std::abs(spec.x)<10000&&std::abs(spec.y)<10000&&spec.z>0&&spec.z<10000);
        for(auto [handle,actor,active,root,conditionalVoice]:members){
            if(actor!=id||active!=model)continue;
            auto b=spec;b.root=root;b.anchor=b.body=b.root;
            const auto& nodes=world.nodes;
            if(visuals)b.meshes=visuals->actorMeshes(id);
            else{
                b.meshes.resize(nodes.size());b.meshes.at(root)=1;
                for(size_t k=0;k<nodes.size();++k)
                    if(nodes[k].parent>=0&&b.meshes.at(nodes[k].parent))b.meshes[k]=1;
            }
            identities_[handle]=id;
            const auto prefix=nodes[b.root].name+"/Model/"+std::to_string(model)+"/";
            const auto anchor=prefix+"BustupBase@",body=prefix+"Bip01@";
            for(size_t j=0;j<nodes.size();++j){
                if(nodes[j].name.starts_with(anchor))b.anchor=j;
                if(nodes[j].name.starts_with(body))b.body=j;
            }
            if(b.anchor==b.root)b.anchor=b.body;
            check(bindings_.emplace(handle,std::move(b)).second);
        }
    }
    check(!(camera>>key));
}
void CombatDialogue::loadFaces(const AssetProfiles& assets,const CombatVisuals& visuals_){
    // Older battle packages have no normal-action sidecars. A present
    // catalog must be complete; never ignore a bad track or missing mesh.
    std::filesystem::path file;
    try{file=assets.resolve("Config/combat-motion-faces.txt").path;}
    catch(const std::runtime_error& error){
        if(std::string_view(error.what())=="Missing asset: Config/combat-motion-faces.txt")return;
        throw;
    }
    check(std::filesystem::file_size(file)<=1048576);
    std::ifstream in(file);std::string key;uint32_t count;
    check(bool(in>>key>>count)&&key=="RADIATA_COMBAT_MOTION_FACES_V1"&&count>0&&count<=256);
    faces_.emplace(visuals_.world());
    const auto& owners=visuals_.motionOwners();
    for(uint32_t i=0;i<count;++i){
        uint32_t actor,n;std::string catalog;FaceTrack track;
        check(bool(in>>actor>>std::quoted(track.model)>>std::quoted(catalog)>>n)&&n>0&&n<=4096);
        track.root=visuals_.actor(actor);
        for(const auto& old:faceTracks_)check(old.root!=track.root);
        const auto model=visuals_.spawnedModel(actor);
        check(model&&track.model==visuals_.world().nodes.at(track.root).name+"/Model/"+std::to_string(*model));
        faces_->load(assets.resolve(catalog).path);
        check(faces_->count()==i+1&&faces_->contains(track.model));
        for(uint32_t j=0;j<n;++j){
            uint32_t size;
            check(bool(in>>std::quoted(key)>>size)&&size>0&&size<=4096&&
                  owners.contains(key)&&owners.at(key)==actor&&!track.motions.contains(key));
            const auto duration=visuals_.animation().motionDuration(key);
            auto& markers=track.motions[key];
            for(uint32_t k=0;k<size;++k){
                FaceMarker m;
                check(bool(in>>m.frame>>m.preset>>m.blink>>m.mouth>>m.rate>>m.minimum>>m.spread)&&
                      (m.frame==-999||m.frame>=0)&&duration&&m.frame<=*duration&&
                      (markers.empty()||markers.back().frame<m.frame)&&m.minimum>0&&m.minimum<=255&&
                      m.spread<=255&&m.rate>=0&&m.rate<=127.5f);
                faces_->validate(track.model,m.preset,m.blink,m.mouth);
                markers.push_back(m);
            }
        }
        faceTracks_.push_back(std::move(track));
    }
    check(!(in>>key));
    advanceFaces(0);
}
void CombatDialogue::advanceFaces(double at){
    if(!faces_)return;
    const auto& animation=animation_;
    for(auto& actor:faceTracks_){
        const auto generation=animation.motionGeneration(actor.root);
        const auto active=animation.activeMotion(actor.root,at);
        const float cursor=animation.animationTime(actor.root,at);
        const bool replaced=actor.generation!=generation||actor.active!=active;
        const bool wrapped=!replaced&&cursor<actor.cursor;
        actor.generation=generation;actor.active=active;actor.cursor=cursor;
        auto it=actor.motions.find(active);
        if(it==actor.motions.end())continue;
        const auto& markers=it->second;
        // -999 is an activation marker. Replacing a clip with itself
        // re-arms it; wrapping a looping pose must NOT reset its blink.
        if(replaced)actor.next=0;
        else if(wrapped)actor.next=markers.front().frame<0?1:0;
        while(actor.next<markers.size()&&markers[actor.next].frame<=cursor){
            const auto& m=markers[actor.next++];
            faces_->request(actor.model,m.preset,m.blink,m.mouth,m.rate);
            faces_->mouthTiming(actor.model,m.minimum,m.spread);
        }
    }
    faces_->update(faceTick_++);
}
void CombatDialogue::applyFaces(scene::Frame& frame)const{
    if(faces_&&faceTick_)faces_->apply(frame,double(faceTick_-1));
}
void CombatDialogue::advanceEntryFaces(double elapsed){
    if(!faces_)return;
    // Entry samples an idle pose on the reveal clock before simulation
    // starts. Repeated draws and sub-tick presentation never retrigger it.
    check(std::isfinite(elapsed)&&elapsed>=0&&elapsed<=double(faceTick_)+10000.);
    while(double(faceTick_)<=elapsed+1e-9)advanceFaces(double(faceTick_));
}
void CombatDialogue::contacts(const CombatEncounter& encounter,std::span<const scene::CombatBattleEvent> events){
    using Kind=scene::CombatBattleEventKind;
    const auto& battle=encounter.battle();
    // Each committed contact serializes optional D4/D5, reaction, then
    // normal tail. Reconstitute HP-before-notification without a second RNG
    // draw or inferring a contact from overlapping geometry/render frames.
    size_t begin=0;
    for(size_t i=0;i<events.size();++i){
        const auto& e=events[i];
        if(e.kind!=Kind::NormalContactTail&&e.kind!=Kind::SpecialDamage)continue;
        auto target=encounter.speaker(e.target);target.hp=e.targetHp;
        const auto targetId=battle.actor(e.target).actor;
        if(lines_.contains({targetId,warning})&&bindings_.contains(e.target))
            manager_.damaged(target);
        for(size_t j=begin;j<i;++j){
            const auto& msg=events[j];
            if(msg.kind!=Kind::RootD4&&msg.kind!=Kind::TargetD5)continue;
            const auto handle=msg.kind==Kind::RootD4?battle.actor(msg.attacker).rootHandle:msg.target;
            const auto event=msg.kind==Kind::RootD4?weakAttack:weakHit;
            if(handle&&bindings_.contains(handle)&&lines_.contains({battle.actor(handle).actor,event}))
                manager_.submit(encounter.speaker(handle),event);
        }
        if(e.kind==Kind::NormalContactTail&&bindings_.contains(e.target))
            manager_.reacted(target,uint8_t(e.reactionKind));
        begin=i+1;
    }
}
bool CombatDialogue::obstructed(const CombatEncounter& encounter,const CombatVisuals& visuals,uint32_t player,scene::ViewLayout layout)const{
    using namespace DirectX;
    const auto pose=encounter.frame();
    const auto m=scene::cameraMatrices(visuals.world(),pose,visuals.camera(),640,448,layout);
    const auto vp=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(m.view.data()))*
                  XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(m.projection.data()));
    for(auto h:{player,encounter.battle().actor(player).target}){
        const auto slot=bindings_.find(h);if(slot==bindings_.end())continue;
        const auto& root=pose.hierarchy.at(slot->second.root);
        const auto project=[&](float y){
            XMFLOAT4 p;XMStoreFloat4(&p,XMVector4Transform(XMVectorSet(root[12],y,root[14],1),vp));
            if(p.w<=0)return XMFLOAT2{-1,-1};
            // Portrait and lines retain their original distance from the
            // left edge. Measure obstruction in those same logical units.
            return XMFLOAT2{(p.x/p.w+1)*(.5f*layout.logicalWidth()),(1-p.y/p.w)*240};
        };
        const auto a=project(root[13]),b=project(root[13]-.5f*slot->second.height);
        if(scene::CombatSpeech::obstructed(a.x,a.y,b.x,b.y))return true;
    }
    return false;
}
void CombatDialogue::clear(){manager_.clear();portrait_={};line_=nullptr;}
void CombatDialogue::update(const CombatEncounter& encounter,const CombatVisuals& visuals,uint32_t player,bool cinematic,SceneAudio* audio,scene::ViewLayout layout){
    if(cinematic){clear();return;}
    // This belongs to the actor, not a text page. Advance even without
    // speech, and defer to the independent special timeline during Volty.
    advanceFaces(std::max(visuals.timelineTime(),double(encounter.ticks()?encounter.ticks()-1:0)));
    for(const auto& request:encounter.ambientRequests()){
        const auto id=encounter.battle().actor(request.handle).actor;
        if(bindings_.contains(request.handle)&&lines_.contains({id,request.event}))
            manager_.submit(encounter.speaker(request.handle),request.event);
    }
    if(!manager_.pending()&&!manager_.current()){portrait_.step({});return;}
    for(auto& a:roster_)a=encounter.speaker(a.handle);
    manager_.step(1,roster_,obstructed(encounter,visuals,player,layout));
    present(audio,encounter.ticks());
}
void CombatDialogue::stepParty(std::span<const scene::CombatSpeechActor> speakers,SceneAudio& sound,uint64_t ticks,bool blocked){
    manager_.step(1,speakers,blocked);
    present(&sound,ticks);
}
void CombatDialogue::victory(const scene::CombatSpeechActor& winner,uint64_t elapsed,SceneAudio& sound){
    clear();sound.stopEffects(0x53000000,0xff000000,3);
    manager_.victory(winner,elapsed);
}
void CombatDialogue::theft(const scene::CombatSpeechActor& actor,bool lost,unsigned id,const std::string& name){
    if(manager_.submit(actor,lost?226:225,id))itemNames_.try_emplace(id,name);
}
void CombatDialogue::present(SceneAudio* audio,uint64_t ticks){
    const auto cue=manager_.current();
    portrait_.step(cue);
    if(!cue){line_=nullptr;return;}
    if(sequence_==cue->sequence)return;
    sequence_=cue->sequence;
    const auto id=identities_.at(cue->handle);
    const auto selected=lines_.find({id,cue->event});
    if(selected==lines_.end()||!bindings_.contains(cue->handle)){line_=nullptr;return;}
    line_=&selected->second;
    if(cue->item){
        itemLine_=*line_;
        for(auto& row:itemLine_.rows)if(!row.pattern.empty())
            typeset(row,row.pattern,itemNames_.at(cue->item));
        line_=&itemLine_;
    }
    if(audio&&voices_!=2){
        const auto tag=0x53000000u|id;
        audio->stopEffects(tag,0xffffffffu);
        audio->effect(line_->bank,line_->sound,uint8_t(line_->volume),64,tag);++sounds_;
    }
    std::cout<<"battle_speech actor="<<id<<" event="<<cue->event<<" page="<<line_->page
             <<" tick="<<ticks<<'\n';
}
std::optional<scene::ActorInset> CombatDialogue::inset(const scene::Frame& pose)const{
    using namespace DirectX;
    if(!portrait_.handle)return {};
    const auto& b=bindings_.at(portrait_.handle);
    const auto& root=pose.hierarchy.at(b.root);const auto& base=pose.hierarchy.at(b.anchor);
    const auto world=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(root.data()));
    // 2ef650: when the active clip requests it, follow Bip01's height but
    // keep the portrait anchor's horizontal offset; do not track the head.
    const auto control=animation_.query(b.anchor,pose.ticks);
    const auto y=control.value_or(0.f)+.01f>=1.f?pose.hierarchy.at(b.body)[13]:base[13];
    const auto origin=XMVector3TransformCoord(XMVectorSet(base[12],y,base[14],1),XMMatrixInverse(nullptr,world));
    const auto center=origin+XMVectorSet(0,-b.y,0,0);
    // 2ee7e0,2ef590,2f00a0: a shifted full-frame camera clipped to a
    // small HUD rectangle. A portrait-sized FOV would show the whole body.
    const auto view=XMMatrixInverse(nullptr,world)*XMMatrixLookAtRH(center+XMVectorSet(0,0,b.z,0),center,XMVectorSet(0,-1,0,0));
    const float focal=320/std::tan(XM_PI/12),fy=focal*480/448;
    // The camera offset is in physical 576x416 framebuffer pixels, unlike
    // the scissor which is in 640x480 UI units (2eea90 vs 2f0050).
    constexpr float bufferWidth=576.f;
    const float cx=320+3*b.x*640.f/bufferWidth,cy=240,nearZ=focal*bufferWidth/(16.f*640.f);
    auto projection=XMMatrixPerspectiveOffCenterRH((left-cx)*nearZ/focal,(right-cx)*nearZ/focal,
        (cy-bottom)*nearZ/fy,(cy-top)*nearZ/fy,nearZ,16700000);
    scene::ActorInset result{{},{left/640,top/480,right/640,bottom/480},b.meshes,portrait_.opacity()};
    XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(result.viewProjection.data()),view*projection);
    return result;
}
void CombatDialogue::append(std::vector<scene::CanvasSprite>& out)const{
    if(portrait_.handle)out.push_back({frame_,{5.f/640,277.f/480,203.f/640,477.f/480},{0,0,1,1},{1,1,1,portrait_.opacity()}});
    if(!manager_.current()||!line_||portrait_.replacing)return;
    // The EVD sound selector is separate from inline RMF voice. These
    // messages remain readable even in “Voice Only” (2f13ac, CTalk+2b=0).
    const auto start=out.size();
    for(const auto& row:line_->rows)font_.appendPositioned(out,row.glyphs,row.x,row.y,line_->color);
    BitmapFont::outline(out,start,outline_);
}
}
