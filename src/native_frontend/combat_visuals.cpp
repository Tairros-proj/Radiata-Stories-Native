#include "combat_visuals.h"
#include "world_materials.h"
#include <DirectXMath.h>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <set>
#include <stdexcept>
#include <type_traits>

namespace radiata::frontend {
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
std::string string(std::istream& in){std::string value;require(bool(in>>std::quoted(value))&&value.size()<=4096,"Invalid combat visual string");return value;}
uint32_t number(std::istream& in){uint64_t value=0;in>>std::ws;require(in.peek()!='-'&&bool(in>>value)&&value<=UINT32_MAX,"Invalid combat visual integer");return uint32_t(value);}
uint32_t count(std::istream& in,uint32_t maximum){auto value=number(in);require(value<=maximum,"Combat visual catalog exceeds budget");return value;}
scene::Vec3 vector(std::istream& in){scene::Vec3 value;for(auto& v:value)require(bool(in>>v)&&std::isfinite(v)&&std::abs(v)<=1e8f,"Invalid combat visual placement");return value;}
using BirthTracks=std::multimap<std::string,std::pair<std::string,scene::Channel>>;
BirthTracks particleControls(const AssetProfiles& assets,scene::Scene& world){
    BirthTracks result;
    std::filesystem::path path;
    try{path=assets.resolve("Config/combat-particle-controls.txt").path;}
    catch(const std::runtime_error& e){
        if(std::string_view(e.what())=="Missing asset: Config/combat-particle-controls.txt")return result;
        throw;
    }
    require(std::filesystem::file_size(path)<=1024*1024,"Particle controls exceed budget");
    std::ifstream in(path);require(string(in)=="RADIATA_COMBAT_PARTICLE_CONTROLS_V1","Invalid particle controls");
    for(auto n=count(in,1024);n;--n){
        const auto motion=string(in),owner=string(in),kind=string(in);
        scene::Channel c;c.cubic=true;c.axis=count(in,2);
        if(kind=="box")c.property=scene::Property::BirthExtent;
        else if(kind=="velocity_y")c.property=scene::Property::BirthVerticalSpeed;
        else if(kind=="radial")c.property=scene::Property::BirthRadialSpeed;
        else throw std::runtime_error("Unsupported particle control");
        for(auto k=count(in,4096);k;--k){
            scene::Key key{};
            require(bool(in>>key.time)&&key.time<=36000&&(c.keys.empty()?key.time==0:key.time>c.keys.back().time),
                "Invalid particle key time");
            const auto values=vector(in);key.value[0]=values[0];key.incoming[0]=values[1];key.outgoing[0]=values[2];
            c.keys.push_back(key);
        }
        require(!c.keys.empty(),"Empty particle curve");
        result.emplace(motion,std::make_pair(owner,std::move(c)));
    }
    std::string extra;
    if(in>>extra){
        require(extra=="spaces","Trailing particle controls");
        std::set<size_t> touched;
        for(auto n=count(in,256);n;--n){
            const auto name=string(in);const auto velocity=count(in,1),acceleration=count(in,1);
            const auto emitter=std::find_if(world.emitters.begin(),world.emitters.end(),
                [&](const auto& e){return world.nodes.at(e.node).name==name;});
            if(emitter==world.emitters.end())continue;
            require(touched.insert(emitter->node).second,"Duplicate emitter space");
            emitter->worldVelocity=velocity;emitter->worldAcceleration=acceleration;
        }
        require(!(in>>extra),"Trailing particle space assignments");
    }
    return result;
}
}
CombatMarker::CombatMarker(const AssetProfiles& assets,scene::Scene& world){
    const auto markerPath=std::filesystem::path("Combat/Interface/Target.rscene");
    std::filesystem::path markerFile;
    try{markerFile=assets.resolve(markerPath).path;}
    catch(const std::runtime_error& e){if(std::string(e.what())!="Missing asset: "+markerPath.generic_string())throw;}
    if(markerFile.empty())return;
    require(std::filesystem::file_size(markerFile)<=4*1024*1024,"Oversized target marker");
    marker_=std::make_unique<scene::Scene>(markerFile);
    require(!marker_->meshes.empty()&&marker_->nodes.size()<=128&&marker_->emitters.empty(),"Invalid target marker");
    for(const auto& c:marker_->channels)markerDuration_=std::max(markerDuration_,c.keys.back().time);
    require(markerDuration_>0,"Target marker animation has no duration");
    markerBase_=world.nodes.size();const auto firstMesh=world.meshes.size();
    for(auto& mesh:marker_->meshes){
        require(mesh.bones.empty()&&mesh.morphs.empty(),"Target marker must use rigid geometry");
        world.meshes.push_back(std::move(mesh));
    }
    for(const auto& node:marker_->nodes){
        scene::Node slot;slot.name="BattleTarget/"+node.name;slot.visible=false;
        if(node.mesh>=0)slot.mesh=int32_t(firstMesh)+node.mesh;
        world.nodes.push_back(std::move(slot));
    }
}
CombatVisuals::CombatVisuals(const AssetProfiles& assets,const std::filesystem::path& logical){
    const auto file=assets.resolve(logical).path;require(std::filesystem::file_size(file)<=1024*1024,"Combat visual catalog exceeds budget");
    std::ifstream in(file);const auto version=string(in);
    require(version=="RADIATA_COMBAT_VISUALS_V1"||version=="RADIATA_COMBAT_VISUALS_V2","Invalid combat visual catalog");
    const auto sceneFile=assets.resolve(string(in)).path;textures_=string(in);
    (void)assets.resolve(textures_);const auto cameraName=string(in);
    const auto cameraConfig=version=="RADIATA_COMBAT_VISUALS_V2"?string(in):std::string{};
    const auto actionConfig=version=="RADIATA_COMBAT_VISUALS_V2"?string(in):std::string{};
    require(std::filesystem::file_size(sceneFile)<=256*1024*1024,"Combat visual scene exceeds budget");
    world_=std::make_unique<scene::Scene>(sceneFile);require(!world_->motionOnly,"Combat visual scene has no geometry");
    scene::enableOpaqueSubmeshDepth(*world_);
    camera_=world_->find(cameraName);require(world_->nodes[camera_].fov>0,"Combat camera is not an authored camera");
    // Combat and special playback share this camera. Its map-authored near
    // plane is too distant for the special's face close-ups. Reuse the same
    // visible-skeleton fitting policy already used by native story cameras;
    // leave the authored eye/aim paths and field of view unchanged.
    world_->nodes[camera_].fitSkeletalNearPlane=true;
    // Bind render-only slots before constructing the skeleton, map and
    // collision owners. The separate animated marker scene never enters the
    // fighter roster or contributes any geometry to an attack.
    marker_=std::make_unique<CombatMarker>(assets,*world_);
    effects_=std::make_unique<CombatEffects>(assets,*world_);
    animation_=std::make_unique<scene::AnimationController>(*world_);
    for(uint32_t n=count(in,256);n;--n){const auto id=number(in),model=number(in);const auto root=world_->find(string(in)),node=world_->find(string(in));
        require(id>0&&id<0x1000000&&model<256,"Invalid combat visual actor/model");
        auto [entry,added]=actors_.try_emplace(id,Actor{root,{}});
        require((added||entry->second.root==root)&&entry->second.models.emplace(model,node).second,"Duplicate combat visual model");
        animation_->bindModel(root,model,node);}
    require(!actors_.empty(),"Combat visual roster is empty");
    const auto curves=particleControls(assets,*world_);
    auto& keys=motionOwners_;std::map<std::string,uint32_t> motionModels;size_t totalBytes=0;
    for(uint32_t n=count(in,4096);n;--n){const auto key=string(in);const auto id=number(in),model=number(in);const auto path=assets.resolve(string(in)).path;const auto root=string(in);
        require(!key.empty()&&keys.emplace(key,id).second&&actors_.contains(id)&&actors_.at(id).models.contains(model),"Invalid combat motion binding");
        motionModels.emplace(key,model);
        const auto bytes=std::filesystem::file_size(path);require(bytes<=32*1024*1024&&totalBytes+bytes<=256*1024*1024,"Combat motion residency exceeds budget");totalBytes+=size_t(bytes);
        scene::Scene clip(path);require(clip.motionOnly,"Expected skeleton-only combat motion");
        auto [begin,end]=curves.equal_range(key);
        if(key.starts_with("combat-effect/")){
            const auto& modelNode=world_->nodes.at(actors_.at(id).models.at(model));
            const auto prefix=modelNode.name+"/";
            for(auto& node:world_->nodes)
                if(node.mesh>=0&&(&node==&modelNode||node.name.starts_with(prefix)))node.effectSurface=true;
        }
        for(auto it=begin;it!=end;++it){
            const auto& [owner,curve]=it->second;
            const auto prefix=world_->nodes.at(actors_.at(id).models.at(model)).name+"/";
            require(owner.starts_with(prefix),"Particle curve bound to wrong actor");
            auto channel=curve;channel.node=int32_t(clip.find(owner.substr(prefix.size())));
            clip.channels.push_back(std::move(channel));
        }
        animation_->bindMotion(key,actor(id),clip,root.empty()?std::optional<size_t>{}:clip.find(root),actors_.at(id).models.at(model));++motions_;}
    std::set<uint32_t> spawned;
    for(uint32_t n=count(in,256);n;--n){const auto id=number(in),model=number(in);const auto position=vector(in),rotation=vector(in);
        require(actors_.contains(id)&&actors_.at(id).models.contains(model)&&spawned.insert(id).second,"Invalid combat spawn binding");
        spawnedModels_.emplace(id,model);
        const auto node=actor(id);animation_->selectModel(0,node,model);animation_->position(0,node,position);animation_->rotation(0,node,rotation);animation_->enable(0,node,true);}
    equipment_=std::make_unique<scene::EquipmentController>(*world_,*animation_);
    std::set<std::pair<uint32_t,uint32_t>> categories;
    for(uint32_t n=count(in,512);n;--n){const auto id=number(in),category=number(in),prop=number(in),model=number(in);const auto mount=world_->find(string(in));
        require(spawned.contains(id)&&actors_.contains(prop)&&actors_.at(prop).models.contains(model),"Unbound combat equipment actor");
        equipment_->bind({actor(id),category,actor(prop),model,mount});categories.insert({id,category});
        equippedRoots_.emplace(actor(id),actor(prop));}
    for(const auto& [id,category]:categories)equipment_->show(0,actor(id),category);
    std::set<uint32_t> initial;
    for(uint32_t n=count(in,256);n;--n){const auto id=number(in);const auto key=string(in);scene::MotionRequest request;
        require(spawned.contains(id)&&initial.insert(id).second&&keys.contains(key)&&keys.at(key)==id,"Invalid initial combat motion");
        require(motionModels.at(key)==spawnedModels_.at(id),"Initial motion does not match spawned combat model");
        require(bool(in>>request.speed>>request.blend>>request.repeats),"Truncated initial combat motion");
        const auto translate=number(in),rotate=number(in);
        require(translate<=1&&rotate<=1,"Invalid combat root-motion flags");
        request.rootTranslation=translate!=0;request.rootRotation=rotate!=0;
        // AnimationController owns all speed/range/blend/repeat validation.
        animation_->requestMotion(0,key,request);}
    std::string tail;std::map<std::string,std::string> extensions;
    while(in>>tail){require(version=="RADIATA_COMBAT_VISUALS_V2"&&(tail=="support_geometry"||tail=="contact_geometry"||tail=="map_visibility"||tail=="motion_graphs"||tail=="motion_parents"),"Unknown combat visual catalog extension");
        require(extensions.emplace(tail,string(in)).second,"Duplicate combat visual extension");}
    if(extensions.contains("motion_parents")){
        const auto file=assets.resolve(extensions.at("motion_parents")).path;
        require(std::filesystem::file_size(file)<=1024*1024,"Motion reference frames exceed budget");
        std::ifstream frames(file);require(string(frames)=="RADIATA_MOTION_PARENTS_V1","Invalid motion reference frame catalog");
        for(uint32_t n=count(frames,4096);n;--n){const auto key=string(frames),node=string(frames);
            require(keys.contains(key),"Reference frame motion is not bound");
            std::vector<scene::AnimationController::MotionParentKey> parents;
            for(uint32_t k=count(frames,4096);k;--k){float time;require(bool(frames>>time),"Missing reference frame time");
                parents.push_back({time,world_->find(string(frames))});}
            animation_->bindMotionParents(key,world_->find(node),std::move(parents));}
        require(!(frames>>tail),"Trailing motion reference frames");
    }
    if(extensions.contains("motion_graphs")){
        const auto catalog=assets.resolve(extensions.at("motion_graphs")).path;
        require(std::filesystem::file_size(catalog)<=1024*1024,"Combat motion graph catalog exceeds budget");
        std::ifstream graphIn(catalog);require(string(graphIn)=="RADIATA_COMBAT_MOTION_GRAPHS_V1","Invalid combat motion graph catalog");
        for(uint32_t n=count(graphIn,256);n;--n){const auto id=number(graphIn);const auto path=assets.resolve(string(graphIn)).path;
            require(spawned.contains(id)&&!motionGraphs_.contains(id),"Unspawned/duplicate combat motion graph owner");
            const auto graph=scene::MotionGraph::load(path);
            for(const auto& [name,state]:graph.states)require(motionModels.contains(state.motion)&&
                motionModels.at(state.motion)==spawnedModels_.at(id),"Combat graph motion does not match selected model");
            GraphBinding binding;binding.key="combat-locomotion/"+std::to_string(id);
            for(const auto& [action,edge]:graph.entries)binding.actions.insert(action);
            animation_->bindMotionGraph(binding.key,actor(id),graph);motionGraphs_.emplace(id,std::move(binding));}
        require(!(graphIn>>tail),"Trailing combat motion graph catalog");}
    if(extensions.contains("support_geometry")){
        supportGeometry_=std::make_unique<scene::CombatSupportGeometry>(*world_,assets.resolve(extensions.at("support_geometry")).path);
        for(const auto& [id,model]:spawnedModels_)require(supportGeometry_->hasActor(id,model),"Missing spawned model support geometry");}
    if(extensions.contains("contact_geometry")){
        require(supportGeometry_!=nullptr,"Contact geometry requires matching support geometry");
        contactGeometry_=std::make_unique<scene::CombatContactGeometry>(*world_,assets.resolve(extensions.at("contact_geometry")).path);
        for(const auto& [id,model]:spawnedModels_)require(contactGeometry_->hasActor(id,model),"Missing spawned model contact geometry");}
    if(extensions.contains("map_visibility")){
        require(!cameraConfig.empty(),"Map visibility requires a fixed-tick camera owner");
        mapOcclusion_=std::make_unique<scene::MapOcclusion>(*world_,assets.resolve(extensions.at("map_visibility")).path);}
    if(!actionConfig.empty()){
        const auto actions=assets.resolve(actionConfig).path;
        require(std::filesystem::file_size(actions)<=1024*1024,"Combat action motion bindings exceed budget");
        std::ifstream actionIn(actions);require(string(actionIn)=="RADIATA_COMBAT_ACTION_MOTIONS_V1","Invalid combat action motion bindings");
        for(uint32_t n=count(actionIn,4096);n;--n){const auto id=number(actionIn),clip=number(actionIn);const auto key=string(actionIn);
            require(spawned.contains(id)&&clip<=255&&keys.contains(key)&&keys.at(key)==id&&motionModels.at(key)==spawnedModels_.at(id),"Invalid model-specific action motion binding");
            require(actionMotions_.emplace(std::pair{id,uint8_t(clip)},key).second,"Duplicate action motion binding");}
        require(!(actionIn>>tail),"Trailing combat action motion bindings");
    }
    if(!cameraConfig.empty()){
        const auto settings=assets.resolve(cameraConfig).path;
        require(std::filesystem::file_size(settings)<=16384,"Combat camera settings exceed budget");
        std::ifstream cameraIn(settings);require(string(cameraIn)=="RADIATA_COMBAT_CAMERA_V1","Invalid combat camera settings");
        const auto id=number(cameraIn);require(spawned.contains(id),"Combat camera captured actor is not spawned");
        capturedActor_=actor(id);mapRoot_=world_->find(string(cameraIn));
        float offset=0;require(bool(cameraIn>>offset),"Missing combat camera heading");
        scene::CombatCameraCapture capture;capture.offset=vector(cameraIn);
        float initialGain,trackingGain;
        require(bool(cameraIn>>initialGain>>trackingGain>>capture.transitionTicks>>capture.minimumY>>capture.maximumY),"Invalid combat camera capture");
        capture.scriptGains(initialGain,trackingGain);
        const auto absolute=number(cameraIn);require(absolute<=1,"Invalid combat camera height policy");
        capture.absoluteHeightFromMapRoot=absolute!=0;
        require(bool(cameraIn>>capture.boundaryHeightResponse),"Missing combat camera boundary response");
        const auto boundaryFile=string(cameraIn);require(!(cameraIn>>tail),"Trailing combat camera settings");
        scene::CombatCameraBoundary boundary;
        if(boundaryFile!="-")boundary=scene::CombatCameraBoundary(assets.resolve(boundaryFile).path);
        const auto initialFrame=animation_->evaluate(0);
        const auto& eye=initialFrame.nodes.at(camera_).world;const auto& aim=initialFrame.nodes.at(world_->nodes[camera_].cameraTarget).world;
        const auto& actorPose=initialFrame.hierarchy.at(capturedActor_);
        battleCamera_=std::make_unique<scene::CombatCamera>(scene::Vec3{eye[12],eye[13],eye[14]},
            scene::Vec3{aim[12],aim[13],aim[14]},scene::Vec3{actorPose[8],actorPose[9],actorPose[10]},offset,capture,std::move(boundary),initialFrame.hierarchy.at(mapRoot_)[13]);
        battleCamera_->bindCapture({actorPose[12],actorPose[13],actorPose[14]},initialFrame.hierarchy.at(mapRoot_)[13]);
    }
}
void CombatVisuals::placeTargetMarker(scene::Frame& frame,scene::Vec3 ground,bool focused)const{
    marker_->place(frame,camera_,ground,focused);
}
void CombatMarker::place(scene::Frame& frame,size_t camera,scene::Vec3 ground,bool focused)const{
    if(!marker_)return;
    using namespace DirectX;
    const auto sample=marker_->evaluate(std::fmod(frame.ticks,markerDuration_));
    const auto& eye=frame.nodes.at(camera).world;
    const auto translation=XMMatrixTranslation(ground[0],ground[1],ground[2]);
    const auto facing=XMMatrixRotationY(std::atan2(eye[12]-ground[0],eye[14]-ground[2]))*translation;
    for(size_t i=0;i<sample.nodes.size();++i){
        const auto& node=marker_->nodes[i];if(node.mesh<0)continue;
        auto& pose=frame.nodes.at(markerBase_+i);pose=sample.nodes[i];
        if(focused){pose.color[0]*=.58f;pose.color[1]*=1.65f;pose.color[2]*=2.f;}
        auto matrix=reinterpret_cast<XMFLOAT4X4*>(pose.world.data());
        const auto transform=node.name.starts_with("cursor_arrow@")?facing:translation;
        XMStoreFloat4x4(matrix,XMLoadFloat4x4(matrix)*transform);
        frame.hierarchy.at(markerBase_+i)=pose.world;
    }
}
std::vector<uint8_t> CombatVisuals::actorMeshes(uint32_t identity)const{
    std::vector<uint8_t> result(world_->nodes.size());
    const auto root=actor(identity);result[root]=1;
    const auto [first,last]=equippedRoots_.equal_range(root);
    for(auto p=first;p!=last;++p)result[p->second]=1;
    for(size_t i=0;i<result.size();++i){
        const auto parent=world_->nodes[i].parent;
        if(parent>=0&&result.at(parent))result[i]=1;
    }
    return result;
}
size_t CombatVisuals::actor(uint32_t identity)const{
    const auto found=actors_.find(identity);require(found!=actors_.end(),"Missing combat visual actor");return found->second.root;
}
bool CombatVisuals::hasActionMotion(uint32_t id,uint8_t baseClip,uint8_t variant)const{
    return actionMotionKey(id,baseClip,variant).has_value();
}
std::optional<std::string> CombatVisuals::actionMotionKey(uint32_t id,uint8_t baseClip,uint8_t variant)const{
    const auto expanded=uint32_t(baseClip)+50u*variant;if(expanded>255)return {};
    const auto found=actionMotions_.find({id,uint8_t(expanded)});
    return found==actionMotions_.end()?std::nullopt:std::optional<std::string>{found->second};
}
bool CombatVisuals::configureApproachEnvelope(uint32_t id,float offset,float angle){
    if(!supportGeometry_||!spawnedModels_.contains(id))return false;
    // Preflight support coverage and values without mutating either owner.
    // Contact configure validates before its non-throwing primitive writes;
    // the final move is non-throwing and preserves public owner addresses.
    auto prepared=*supportGeometry_;prepared.configureApproachEnvelope(id,offset,angle);
    if(contactGeometry_)contactGeometry_->configureEnvelope(id,offset);
    static_assert(std::is_nothrow_move_assignable_v<scene::CombatSupportGeometry>);
    *supportGeometry_=std::move(prepared);return true;
}
scene::CombatApproachGeometry CombatVisuals::approachGeometry(const scene::Frame& frame,uint32_t self,uint32_t target,bool includeSelfSupport)const{
    require(supportGeometry_&&self!=target,"Unresolved/invalid combat approach geometry");
    // Actor resource +5c is its independent anchor (+90 geometry world), not
    // the selected model's Root node. See the guarded actor-center audit.
    const auto& matrix=frame.nodes.at(actor(self)).world;const scene::Vec3 center{matrix[12],matrix[13],matrix[14]};
    const auto destination=supportGeometry_->query(frame,target,0x20,center);
    const auto point=[](const scene::Vec3& p){return scene::CombatTargetPosition{p[0],p[1],p[2]};};
    if(!includeSelfSupport)return {point(center),point(destination.point),{}, {}};
    const auto support=supportGeometry_->query(frame,self,4,destination.point);
    return {point(center),point(destination.point),point(support.point),point(support.reference)};
}
bool CombatVisuals::canPlayActionMotion(uint32_t id,const scene::CombatActionMotionRequest& source)const{
    if(!std::isfinite(source.speed)||source.speed<0||source.speed>1000||
        !std::isfinite(source.blendFrames)||source.blendFrames<0||source.blendFrames>65535||
        !std::isfinite(source.firstFrame)||!std::isfinite(source.lastFrame)||source.firstFrame<0||source.lastFrame<0||
        (source.flags&~0x01000087u)!=0)return false;
    const auto key=actionMotionKey(id,source.baseClip,source.variant);if(!key)return false;
    const auto duration=animation_->motionDuration(*key);if(!duration)return false;
    const auto last=source.lastFrame==0?*duration:source.lastFrame;
    if(source.firstFrame>=last||last>*duration)return false;
    return (source.flags&1)||animation_->queuedMotions(actor(id))<8;
}
bool CombatVisuals::playActionMotion(double tick,uint32_t id,const scene::CombatActionMotionRequest& source){
    require(std::isfinite(tick)&&tick>=0&&std::isfinite(source.speed)&&source.speed>=0&&source.speed<=1000&&
        std::isfinite(source.blendFrames)&&source.blendFrames>=0&&source.blendFrames<=65535&&
        (source.flags&~0x01000087u)==0,"Unsupported combat action motion policy");
    const auto key=actionMotionKey(id,source.baseClip,source.variant);if(!key)return false;
      require(canPlayActionMotion(id,source),"Invalid combat motion range or queue");
    require(!battleCamera_||tick==std::floor(tick),"Combat actions require a fixed simulation tick");
    advanceSimulation(tick);
    // Source391380 preserves an already-selected direct clip for replace
    // requests unless the explicit force bit is set. Never restart every AI tick.
    if((source.flags&1)&&!(source.flags&0x01000000)&&animation_->activeMotion(actor(id),tick)==*key)return true;
    scene::MotionRequest request;request.replace=(source.flags&1)!=0;request.repeats=(source.flags&0x80)?-1:0;
    request.rootTranslation=(source.flags&2)!=0;request.rootRotation=(source.flags&4)!=0;
    request.blendTranslation=source.blendTranslation;
    request.speed=source.speed;request.blend=source.blendFrames;
      request.first=source.firstFrame;request.last=source.lastFrame;
    animation_->requestMotion(tick,*key,request);return true;
}
bool CombatVisuals::playMotionState(double tick,uint32_t id,const scene::MotionStateRequest& request){
    const auto graph=motionGraphs_.find(id);if(graph==motionGraphs_.end()||!graph->second.actions.contains(request.action))return false;
    require(std::isfinite(request.speed)&&request.speed>=0&&request.speed<=1000&&(!request.blend||
        (std::isfinite(*request.blend)&&*request.blend>=0&&*request.blend<=65535)),"Invalid combat motion state policy");
    require(!battleCamera_||tick==std::floor(tick),"Combat motion states require a fixed simulation tick");
    advanceSimulation(tick);animation_->requestMotionState(tick,graph->second.key,request);return true;
}
void CombatVisuals::setMotionSpeed(double tick,uint32_t id,float speed){
    const auto node=actor(id);
    require(std::isfinite(speed)&&speed>=0&&speed<=1000,"Invalid combat motion speed");
    require(!battleCamera_||tick==std::floor(tick),"Combat speed changes require a fixed simulation tick");
    advanceSimulation(tick);animation_->setMotionSpeed(tick,node,speed);
}
void CombatVisuals::cameraInput(uint32_t target,bool homing,uint32_t held,uint32_t pressed,float stick){
    cameraOpponent_=target?std::optional<size_t>(actor(target)):std::nullopt;
    cameraInput_.homing=homing;cameraInput_.held=held;cameraInput_.pressed|=pressed;cameraInput_.stick=stick;
}
void CombatVisuals::advanceEntryVisibility(unsigned ticks){
    if(!ticks||!mapOcclusion_||!battleCamera_)return;
    require(ticks<=240&&latestTick_==0,"Invalid entry camera visibility interval");
    const auto frame=animation_->evaluate(0);
    const auto& pose=battleCamera_->pose();
    const auto camera=scene::sourceCameraWorld(pose.eye,pose.target);
    for(unsigned i=0;i<ticks;++i)mapOcclusion_->step(frame,camera);
}
void CombatVisuals::advanceSimulation(double tick){
    require(std::isfinite(tick)&&tick>=latestTick_&&tick<=1e9,"Invalid/nonchronological combat timeline");
    if(battleCamera_){
        const auto wanted=int64_t(std::floor(tick));
        require(wanted>=cameraTick_&&wanted-cameraTick_<=36000,"Battle camera cannot rewind or exceed catch-up budget");
        while(cameraTick_<wanted){const auto next=cameraTick_+1;animation_->advanceMotions(double(next));
            auto sample=animation_->evaluate(double(next));const auto& actorPose=sample.hierarchy.at(capturedActor_);
            cameraInput_.forward=scene::Vec3{actorPose[8],actorPose[9],actorPose[10]};
            cameraInput_.target.reset();
            if(cameraOpponent_){
                const auto& point=sample.hierarchy.at(*cameraOpponent_);
                cameraInput_.target=scene::Vec3{point[12],point[13],point[14]};
            }
            battleCamera_->step({actorPose[12],actorPose[13],actorPose[14]},sample.hierarchy.at(mapRoot_)[13],cameraInput_);
            cameraInput_.pressed=0;
            if(mapOcclusion_){const auto& pose=battleCamera_->pose();
                // Game camera offsets use +Y down/+Z forward; the Direct3D
                // view inverse has the opposite Y/Z axes.
                mapOcclusion_->step(sample,scene::sourceCameraWorld(pose.eye,pose.target));}
            cameraTick_=next;}
    }else animation_->advanceMotions(tick);
    latestTick_=tick;
}
scene::Frame CombatVisuals::frame(double tick){
    advanceSimulation(tick);return sample(tick);
}
scene::Frame CombatVisuals::sample(double tick)const{
    auto result=animation_->evaluate(tick);
    applyCamera(result);
    if(mapOcclusion_)result.geometryOpacity=mapOcclusion_->opacities();
    return result;
}
void CombatVisuals::resumeAfterExternalTimeline(double tick){
    require(std::isfinite(tick)&&tick>=latestTick_&&tick==std::floor(tick)&&tick<=1e9,"Invalid external combat timeline");
    latestTick_=tick;if(battleCamera_)cameraTick_=int64_t(tick);
}
void CombatVisuals::applyCamera(scene::Frame& result)const{
    if(battleCamera_){const auto& pose=battleCamera_->pose();
        const auto place=[&](size_t node,const scene::Vec3& value){for(size_t i=0;i<3;++i){result.nodes.at(node).world[12+i]=value[i];result.hierarchy.at(node)[12+i]=value[i];}};
        place(camera_,pose.eye);place(world_->nodes[camera_].cameraTarget,pose.target);
    }
}
}
