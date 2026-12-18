#pragma once
#include "asset_profiles.h"
#include "animation.h"
#include "equipment.h"
#include "combat_camera.h"
#include "combat_actions.h"
#include "combat_support_geometry.h"
#include "combat_contacts.h"
#include "combat_locomotion.h"
#include "map_occlusion.h"
#include "combat_effects.h"
#include <memory>

namespace radiata::frontend {
// Append the marker's rigid draw slots before constructing the animation
// controller and renderer. Its own clock never becomes a fighter motion.
class CombatMarker {
public:
    CombatMarker(const AssetProfiles&,scene::Scene&);
    bool available()const{return bool(marker_);}
    void place(scene::Frame&,size_t camera,scene::Vec3 ground,bool focused=false)const;
private:
    std::unique_ptr<scene::Scene> marker_;
    size_t markerBase_=0;
    float markerDuration_=0;
};
// Resident battle visuals use the same scene, skeletal animation and equipment
// handlers as story scenes. Data supplies all identities/poses/initial motions.
// Loading this owner is not a live fight, collision test or AI action request.
class CombatVisuals {
public:
    CombatVisuals(const AssetProfiles&,const std::filesystem::path& catalog);
    CombatVisuals(const CombatVisuals&)=delete;
    CombatVisuals& operator=(const CombatVisuals&)=delete;
    const scene::Scene& world()const{return *world_;}
    scene::AnimationController& animation(){return *animation_;}
    const scene::AnimationController& animation()const{return *animation_;}
    scene::Frame frame(double tick);
    scene::Frame sample(double tick)const; // Read-only view with the live battle camera.
    // A cinematic advanced the same AnimationController while battle-camera
    // simulation was suspended. Do not replay those old ticks on resumption.
    void resumeAfterExternalTimeline(double tick);
    double timelineTime()const{return latestTick_;}
    const std::filesystem::path& textures()const{return textures_;}
    size_t camera()const{return camera_;}
    size_t actor(uint32_t identity)const;
    std::vector<uint8_t> actorMeshes(uint32_t identity)const;
    bool hasModel(uint32_t identity,uint32_t model)const{return actors_.contains(identity)&&actors_.at(identity).models.contains(model);}
    std::optional<uint32_t> spawnedModel(uint32_t identity)const{
        const auto found=spawnedModels_.find(identity);return found==spawnedModels_.end()?std::nullopt:std::optional<uint32_t>{found->second};}
    size_t motionCount()const{return motions_;}
    size_t actorCount()const{return actors_.size();}
    bool hasTargetMarker()const{return marker_->available();}
    CombatEffects& effects(){return *effects_;}
    const CombatEffects& effects()const{return *effects_;}
    void placeTargetMarker(scene::Frame&,scene::Vec3 ground,bool focused=false)const;
    const scene::CombatCamera* battleCamera()const{return battleCamera_.get();}
    void cameraInput(uint32_t target,bool homing,uint32_t held,uint32_t pressed,float stick);
    // Incoming camera-only ticks under the outgoing rail snapshot.
    void advanceEntryVisibility(unsigned ticks);
    bool hasActionMotion(uint32_t actor,uint8_t baseClip,uint8_t variant)const;
    // The native action catalog binds the selected family3 bank. Source
    // 391250 ->2bc234 tests that bank's clip11 even while a direct cinematic
    // clip overrides playback;2bb590 does not change selected manager370.
    bool selectedBankSpecialAvailable(uint32_t actor)const{return hasActionMotion(actor,11,0);}
    std::optional<std::string> actionMotionKey(uint32_t actor,uint8_t baseClip,uint8_t variant)const;
    bool playActionMotion(double tick,uint32_t actor,const scene::CombatActionMotionRequest&);
    bool canPlayActionMotion(uint32_t actor,const scene::CombatActionMotionRequest&)const;
    bool hasMotionGraph(uint32_t actor)const{return motionGraphs_.contains(actor);}
    bool hasMotionState(uint32_t actor,const std::string& action)const{
        const auto graph=motionGraphs_.find(actor);return graph!=motionGraphs_.end()&&graph->second.actions.contains(action);}
    // Named source-selected state graphs reuse the story animation owner.
    // The action/steering coordinator still supplies the movement policy.
    bool playMotionState(double tick,uint32_t actor,const scene::MotionStateRequest&);
    void setMotionSpeed(double tick,uint32_t actor,float speed);
    const scene::CombatSupportGeometry* supportGeometry()const{return supportGeometry_.get();}
    const scene::CombatContactGeometry* contactGeometry()const{return contactGeometry_.get();}
    const scene::MapOcclusion* mapOcclusion()const{return mapOcclusion_.get();}
    scene::CombatApproachGeometry approachGeometry(const scene::Frame&,uint32_t self,uint32_t target,bool includeSelfSupport=true)const;
    bool configureApproachEnvelope(uint32_t actor,float offset,float angle);
    const std::map<std::string,uint32_t>& motionOwners()const{return motionOwners_;}
private:
    struct Actor {size_t root=0;std::map<uint32_t,size_t> models;};
    std::unique_ptr<scene::Scene> world_;
    std::unique_ptr<CombatMarker> marker_;
    std::unique_ptr<CombatEffects> effects_;
    std::unique_ptr<scene::AnimationController> animation_;
    std::unique_ptr<scene::EquipmentController> equipment_;
    std::multimap<size_t,size_t> equippedRoots_;
    std::filesystem::path textures_;
    size_t camera_=0,motions_=0;
    std::map<uint32_t,Actor> actors_;
    std::map<std::string,uint32_t> motionOwners_;
    std::map<uint32_t,uint32_t> spawnedModels_;
    std::unique_ptr<scene::CombatCamera> battleCamera_;
    std::unique_ptr<scene::CombatSupportGeometry> supportGeometry_;
    std::unique_ptr<scene::CombatContactGeometry> contactGeometry_;
    std::unique_ptr<scene::MapOcclusion> mapOcclusion_;
    size_t capturedActor_=0,mapRoot_=0;
    int64_t cameraTick_=-1;
    std::optional<size_t> cameraOpponent_;
    scene::CombatCameraInput cameraInput_;
    double latestTick_=0;
    std::map<std::pair<uint32_t,uint8_t>,std::string> actionMotions_;
    struct GraphBinding {std::string key;std::set<std::string> actions;};
    std::map<uint32_t,GraphBinding> motionGraphs_;
    void advanceSimulation(double tick);
    void applyCamera(scene::Frame&)const;
};
}
