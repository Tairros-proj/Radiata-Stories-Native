#include "story_player.h"
#include <fstream>
#include <iomanip>
#include <stdexcept>
#include <algorithm>
#include <map>
namespace radiata::frontend {
void bindActorModels(const AssetProfiles& assets,const std::filesystem::path& models,scene::AnimationController& animation){
    const auto& world=animation.scene();
    const auto path=assets.resolve(models).path;
    if(std::filesystem::file_size(path)>1024*1024)throw std::runtime_error("Actor model catalog exceeds budget");
    std::ifstream in(path);std::string magic,actor,model;size_t count=0;uint32_t variant;
    if(!(in>>magic>>count)||magic!="RADIATA_ACTOR_MODELS_V1"||!count||count>256)throw std::runtime_error("Invalid actor model catalog");
    for(size_t i=0;i<count;++i){if(!(in>>std::quoted(actor)>>variant>>std::quoted(model)))throw std::runtime_error("Truncated actor model catalog");
        animation.bindModel(world.find(actor),variant,world.find(model));}
    if(in>>magic)throw std::runtime_error("Trailing actor model catalog");
}
void bindActorMotions(const AssetProfiles& assets,const std::filesystem::path& name,scene::AnimationController& animation,
                      size_t& total,const std::set<std::string>& owners){
    const auto& world=animation.scene();
    std::string magic,key,actor,file;
    const auto path=assets.resolve(name).path;
    if(std::filesystem::file_size(path)>1024*1024)throw std::runtime_error("Motion catalog exceeds budget");
    std::ifstream in(path);size_t count=0;
    if(!(in>>magic>>count)||(magic!="RADIATA_MOTIONS_V1"&&magic!="RADIATA_MOTIONS_V2"&&magic!="RADIATA_MOTIONS_V3")||!count||count>4096)throw std::runtime_error("Invalid native motion catalog");
    const bool explicitRoots=magic!="RADIATA_MOTIONS_V1",explicitModels=magic=="RADIATA_MOTIONS_V3";
    struct Binding {std::string key,actor,locomotion,model;};
    // Multiple instance slots remap the same source skeleton to different
    // actors. Decode that file once, but give every instance its own binding
    // and account for every copy against the resident budget.
    std::map<std::string,std::vector<Binding>> groups;
    for(size_t i=0;i<count;++i){
        if(!(in>>std::quoted(key)>>std::quoted(actor)>>std::quoted(file)))throw std::runtime_error("Truncated native motion catalog");
        std::string locomotion;if(explicitRoots&&!(in>>std::quoted(locomotion)))throw std::runtime_error("Truncated locomotion binding");
        std::string model;if(explicitModels&&!(in>>std::quoted(model)))throw std::runtime_error("Truncated motion model binding");
        if(!owners.empty()&&!owners.contains(actor))continue;
        groups[file].push_back({key,actor,locomotion,model});
    }
    if(in>>magic)throw std::runtime_error("Trailing motion catalog data");
    for(const auto& [filename,bindings]:groups){
        const auto source=assets.resolve(filename).path;const auto bytes=std::filesystem::file_size(source);
        if(bytes>32*1024*1024||total+bytes*bindings.size()>256*1024*1024)
            throw std::runtime_error("Resident motion bank exceeds budget");
        total+=size_t(bytes)*bindings.size();
        scene::Scene motion(source);if(!motion.motionOnly)throw std::runtime_error("Expected skeleton-only native motion asset");
        for(const auto& row:bindings){
            try{
                animation.bindMotion(row.key,world.find(row.actor),motion,
                    row.locomotion.empty()?std::optional<size_t>{}:motion.find(row.locomotion),
                    row.model.empty()?std::optional<size_t>{}:world.find(row.model));
            }catch(const std::exception& error){
                throw std::runtime_error("Motion binding "+row.key+" ("+filename+"): "+error.what());
            }
        }
    }
}
StoryPlayer::StoryPlayer(const scene::Scene& world,const scene::ScriptProgram& program,scene::ScriptHost& other,
    const AssetProfiles& assets,const std::filesystem::path& dialogue,const std::filesystem::path& timing,const std::filesystem::path& voices,
    const std::filesystem::path& motions,const std::filesystem::path& layout,const std::filesystem::path& names,
    const std::filesystem::path& speakers,std::shared_ptr<AudioSource> background,const std::filesystem::path& faces,const std::filesystem::path& markers,const std::filesystem::path& graphs,const std::filesystem::path& waypoints,const std::filesystem::path& aim,const std::filesystem::path& models)
    :catalog_(assets.resolve(dialogue).path),timing_(assets.resolve(timing).path),layouts_(assets.resolve(layout).path,catalog_),
     names_(assets.resolve(names).path),
     audio_(std::make_shared<DialogueAudio>(VoiceBank(assets,voices),[&world](auto actor){
        try{world.find("Actor/"+std::to_string(actor.character)+":"+std::to_string(actor.variant));return true;}
        catch(const std::exception&){return false;}},std::move(background))),
     dialogue_(catalog_,timing_,*audio_),faces_(world),faceServices_(other,faces_),services_(faceServices_,dialogue_),script_(world,program,services_){
    // Map hinges store a reusable open/close take, not a scene-time
    // animation. Start each one at rest, including decorative doors with
    // no field exit. Script Play (or a field transfer) owns it from then on.
    scene::ClipRequest rest;
    rest.mode=scene::ClipMode::Hold;
    for(size_t i=0;i<world.nodes.size();++i){
        const auto& name=world.nodes[i].name;
        if(name.starts_with("Map/")&&name.find("/EVA_DOOR")!=std::string::npos)
            script_.animation().play(0,i,rest);
    }
    if(!models.empty()){
        bindActorModels(assets,models,script_.animation());
        faces_.resolver([this,&world](const std::string& actor){return world.nodes[script_.animation().poseOwner(world.find(actor))].name;});
    }
    if(!aim.empty())script_.animation().aim().load(assets.resolve(aim).path);
    faces_.gaze([this,&world](const std::string& model){return script_.animation().aim().angles(world.find(model));});
    if(!faces.empty()){
        faces_.load(assets.resolve(faces).path);
        auto actor=[](const scene::DialogueCue& c){return "Actor/"+std::to_string(c.arguments[0])+":"+std::to_string(c.arguments[1]);};
        audio_->expressions([this,actor](const auto& c){
            const auto mode=c.arguments[2]>>8,value=c.arguments[2]&255;
            if(c.arguments[0]>65535||c.arguments[1]>255||mode>2)throw std::runtime_error("Invalid dialogue facial cue");
            faces_.validate(actor(c),mode==0?value:255,mode==1?value:255,mode==2?value:255);
        },[this,actor](const auto& c,double){
            const auto mode=c.arguments[2]>>8,value=c.arguments[2]&255;
            faces_.request(actor(c),mode==0?value:255,mode==1?value:255,mode==2?value:255);
        });
    }
    if(!markers.empty()){
        if(faces.empty())throw std::runtime_error("Speech animation requires facial actors");
        speechMarkers_=SpeechMarkers(assets.resolve(markers).path);hasSpeechMarkers_=true;
        for(const auto& [id,page]:catalog_.pages)for(const auto& cue:page.cues)if(cue.kind==scene::DialogueCue::Kind::Voice){
            if(!speechMarkers_.contains({cue.arguments[0],cue.arguments[1]})||
               !faces_.contains("Actor/"+std::to_string(page.speaker.character)+":"+std::to_string(page.speaker.variant)))
                throw std::runtime_error("Unresolved speech marker/actor binding");
        }
    }
    for(const auto& [id,unused]:timing_.pages)if(!layouts_.pages.contains(id))throw std::runtime_error("Timed dialogue page lacks authored layout");
    {
        const auto file=assets.resolve(speakers).path;
        if(std::filesystem::file_size(file)>1024*1024)throw std::runtime_error("Speaker bindings exceed budget");
        std::ifstream in(file);std::string magic,key;size_t count=0;
        if(!(in>>magic>>count)||magic!="RADIATA_SPEAKER_BINDINGS_V1"||count!=timing_.pages.size())throw std::runtime_error("Invalid speaker bindings");
        for(size_t i=0;i<count;++i){uint32_t page,character,variant;
            if(!(in>>page>>std::quoted(key)>>character>>variant)||!names_.names.contains(key)||!layouts_.pages.contains(page))throw std::runtime_error("Unknown speaker binding");
            const auto& w=layouts_.page(page).window;
            if(w.actor.character!=character||w.actor.variant!=variant||!speakerKeys_.emplace(page,key).second)throw std::runtime_error("Mismatched/duplicate speaker binding");
        }
        if(in>>magic)throw std::runtime_error("Trailing speaker binding data");
    }
    std::string magic,key,actor,file;
    size_t total=0;
    auto bindBank=[&](const auto& path){bindActorMotions(assets,path,script_.animation(),total);};
    bindBank(motions);
    if(motions.filename()=="trainee-cast-motions.txt"){
        bindBank("Config/field-extra-motions.txt");
    }
    if(motions.filename()=="trainee-cast-motions.txt"||motions.filename()=="escort-cast-motions.txt"){
        bindBank("Config/field-door-motions.txt");
    }
    if(!graphs.empty()){
        const auto catalog=assets.resolve(graphs).path;
        if(std::filesystem::file_size(catalog)>1024*1024)throw std::runtime_error("Motion graph catalog exceeds budget");
        std::ifstream input(catalog);size_t n=0;
        if(!(input>>magic>>n)||magic!="RADIATA_MOTION_GRAPHS_V1"||!n||n>256)throw std::runtime_error("Invalid motion graph catalog");
        for(size_t i=0;i<n;++i){
            if(!(input>>std::quoted(key)>>std::quoted(actor)>>std::quoted(file)))throw std::runtime_error("Truncated graph binding");
            script_.animation().bindMotionGraph(key,world.find(actor),scene::MotionGraph::load(assets.resolve(file).path));}
        if(input>>magic)throw std::runtime_error("Trailing motion graph catalog");
    }
    if(!waypoints.empty()){
        const auto catalog=assets.resolve(waypoints).path;
        if(std::filesystem::file_size(catalog)>1024*1024)throw std::runtime_error("Waypoint catalog exceeds budget");
        std::ifstream input(catalog);size_t n=0;std::string graph;
        if(!(input>>magic>>n)||magic!="RADIATA_WAYPOINT_CATALOG_V1"||!n||n>1024)throw std::runtime_error("Invalid waypoint catalog");
        for(size_t i=0;i<n;++i){
            if(!(input>>std::quoted(key)>>std::quoted(actor)>>std::quoted(graph)>>std::quoted(file)))throw std::runtime_error("Truncated waypoint binding");
            script_.animation().bindWaypoints(key,world.find(actor),graph,scene::WaypointPath::load(assets.resolve(file).path));}
        if(input>>magic)throw std::runtime_error("Trailing waypoint catalog");
    }
}
void StoryPlayer::releaseSpeaker(){
    if(!speaking_.empty())faces_.endSpeech(speaking_);
    speaking_.clear();
    voiced_=false;
}
void StoryPlayer::update(uint64_t tick,bool confirmDialogue){
    windows_.update(tick);const auto* previous=dialogue_.page();const auto completed=dialogue_.completedPages();
    const auto before=dialogue_.visibleText().size();
    if(pendingWindow_&&previous){const auto& w=layouts_.page(previous->id).window;
        const auto found=sides_.find({w.actor.character,w.actor.variant});
        auto side=found==sides_.end()?scene::WindowSide::Left:found->second;
        const bool voiceOnly=mode_==scene::DialogueMode::VoiceOnly&&std::any_of(previous->cues.begin(),previous->cues.end(),[](const auto& c){return c.kind==scene::DialogueCue::Kind::Voice;});
        float y=w.y==-32768?92.f:float(w.y);
        if(voiceOnly&&found!=sides_.end()){side=side==scene::WindowSide::Left?scene::WindowSide::Right:scene::WindowSide::Left;y=184;}
        if(!voiceOnly||found!=sides_.end())windows_.open(tick,{speakerKeys_.at(previous->id),side,side==scene::WindowSide::Left?-300.f:300.f,y,
            w.style==1?w.actor.character:0,w.style==1?w.actor.variant:0});
        pendingWindow_=false;
    }
    try{dialogue_.update(tick,confirmDialogue);script_.update(tick);
        const auto* page=dialogue_.page();
        const bool changed=page!=previous||dialogue_.completedPages()!=completed;
        if(changed){
            releaseSpeaker();
            if(page&&page->speaker.character&&faces_.count()){
                const auto& actor=page->speaker;
                const auto key="Actor/"+std::to_string(actor.character)+":"+std::to_string(actor.variant);
                if(faces_.contains(key))speaking_=key;
                voiced_=mode_!=scene::DialogueMode::TextOnly&&std::any_of(page->cues.begin(),page->cues.end(),
                    [](const auto& cue){return cue.kind==scene::DialogueCue::Kind::Voice;});
            }
        }
        // A pending or quiet voiced line still owns its authored markers.
        // Text-only mode suppresses the audio request, not the actor's lips.
        if(!speaking_.empty()){
            if(!voiced_)faces_.speechText(speaking_,layouts_.page(page->id),changed?0:before,dialogue_.visibleText().size());
            else if(hasSpeechMarkers_)if(const auto speech=audio_->speech())
                faces_.speech(speaking_,speechMarkers_.sample(speech->key,speech->frames)!=0);
        }
        if(faces_.count())faces_.update(tick);}
    catch(...){cancelDialogue();throw;}
    if(dialogue_.page()!=previous||dialogue_.completedPages()!=completed){
        if(previous)windows_.close(tick);
        pendingWindow_=dialogue_.page()!=nullptr;
    }
}
}
