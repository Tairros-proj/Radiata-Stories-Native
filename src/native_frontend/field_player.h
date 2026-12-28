#pragma once
#include "field_mesh.h"
#include "road_encounter.h"
#include "resident_challenges.h"
#include "map_occlusion.h"
#include "field_save.h"
#include "field_transport.h"
#include "earth_story.h"
#include "field_talk.h"
#include "field_kick.h"
#include "field_doors.h"
#include "animation.h"
#include "faces.h"
#include "gamepad.h"
#include "asset_profiles.h"
#include "gpu_scene.h"
#include <functional>
#include <memory>
namespace radiata::frontend {
struct FieldEvent {uint32_t file,script,requiredFlag=0;};
// FSS mesh visibility belongs to the room, independent of whether a rail
// camera or a scripted camera currently owns the view.
struct RoomFacing {
    size_t mesh,owner;
    bool fade;
    static std::vector<RoomFacing> read(std::istream&,const scene::Scene&);
    static void apply(const std::vector<RoomFacing>&,scene::Frame&,size_t camera);
};
struct FieldInput {
    float x=0,down=0;
    bool confirm=false,kick=false,skipScene=false;
    static FieldInput sample(uint32_t held,uint32_t pressed,const GamepadFrame& pad,bool dialogue=false);
};
// A second lens over the speaker's live skeleton. The returned GPU mask
// borrows storage from this binding; keep it alive until the frame is drawn.
class ActorPortrait {
public:
    enum class Placement {Paired,Solo,Shop};
    void bind(const scene::Scene& world,size_t actor,const std::string& modelPath,scene::Vec3 tuple);
    std::optional<scene::ActorInset> inset(const scene::AnimationController&,const scene::Frame&,
        size_t camera,size_t other,Placement placement=Placement::Paired)const;
private:
    size_t actor_=0,anchor_=0,body_=0;
    scene::Vec3 tuple_{};
    std::vector<uint8_t> mask_;
};
class FieldPlayer {
    friend struct FieldProbe;
    friend struct MissionProbe;
    friend class StoryScene;
public:
    struct EventPlacement {scene::FieldEntry pose;bool sameMap;};
    FieldPlayer(const AssetProfiles&,const std::filesystem::path& config,scene::AnimationController&,scene::FaceAnimator&,uint32_t map,uint32_t point,
                FieldProgress progress={},std::optional<EventPlacement> placement={});
    void tick(uint64_t tick,FieldInput,std::span<const scene::Vec4> guests={});
    void restore(const FieldSave& save);
    void snapshot(FieldSave& save)const;
    bool atFlag()const{return flag_!=nullptr;}
    bool saveOnly()const{return flag_&&flag_->motion.empty();}
    bool sleeping()const{return sleep_!=Awake;}
    const std::string& reward()const{return rewardDelay_?empty_:kick_.message();}
    bool currency()const{return kick_.currency();}
    bool sparkle()const{return rewardDelay_==41;}
    uint32_t rewardItem()const{return kick_.item();}
    uint32_t rewardAge()const{return rewardAge_;}
    bool announcing()const{return earth_.pendingNotice()!=0;}
    uint32_t announcement()const{return announcementAge_?earth_.pendingNotice():0;}
    unsigned announcementAge()const{return announcementAge_;}
    double walletAge()const{
        return walletDone_&&updated_>=walletDone_?1000.+(updated_-walletDone_):double(updated_-*walletSince_);
    }
    uint32_t takeSound(){return kick_.takeSound();}
    bool showingWallet()const{return walletSince_.has_value();}
    uint32_t displayedBalance()const{return rolling_;}
    uint32_t balance()const{
        const auto it=progress_.inventory.find(0);
        return it==progress_.inventory.end()?0:it->second;
    }
    uint32_t takeCredit(){const auto amount=credit_;credit_=0;return amount;}
    bool shopping()const{return shopping_;}
    bool menuAvailable()const{
        return !atFlag()&&!sleeping()&&!shopping()&&!openingDoor()&&!leaving()&&!cue_&&!choosing()&&!riding()&&!climbing()&&
               !kick_.active()&&!rewardDelay_&&!announcing()&&updated_>=arrived_+12;
    }
    void shopPortrait(bool value){shopPortrait_=value;}
    uint32_t shopCue()const{return shopping_&&speaker_?speaker_->cue:0;}
    void finishShopping(){cue_=shopExit_;shopping_=false;page_=0;pages_=1;}
    void leaveFlag(bool rest);
    const RoadEncounter* encounter()const{return encounter_;}
    void resolveEncounter(bool victory);
    enum RestEvent {NoEvent,Darken,Wake};
    RestEvent restEvent()const{return restEvent_;}
    unsigned fadeTicks()const{return restEvent_==Darken?flag_->dark:flag_->light;}
    const FieldProgress& progress()const{return progress_;}
    FieldProgress& progress(){return progress_;}
    size_t camera()const{return shotCamera_.value_or(area_->camera);}
    uint32_t map()const{return area_->mesh.map();}
    scene::Vec3 position()const{return pose_.position;}
    const std::string& label()const{return area_->label;}
    const std::string& action()const{return action_;}
    uint64_t arrived()const{return arrived_;}
    unsigned arrivalFade()const{return area_->arrivalFade;}
    bool staging()const{return holdingShot_||closingShot_;}
    bool stagedScene()const{return !earth_.stage(cue_).empty();}
    bool canSkipScene()const{
        return cue_&&!encounter_&&!leaving()&&!waitingForDoorReply()&&earth_.skippable(cue_);
    }
    // The movement task can still own the controls after its message has
    // closed. Do not publish the completed page as a new dialogue request.
    uint32_t cue()const{return staging()||(recallClosed_&&transport_.warning(cue_))?0:cue_;}
    // Choice ownership outlives the last line but not the interaction.
    bool choosing()const{return earth_.choosing();}
    auto options()const{return earth_.options();}
    void choose(bool first){
        if(!choosing())return;
        cue_=earth_.answer(first,progress_);
        page_=0;pages_=1;
        if(!cue_)speaker_=nullptr;
    }
    uint32_t page()const{return page_;}
    void pages(uint32_t pages){pages_=pages;}
    std::string residentActor()const;
    void pageActor(uint32_t id,uint32_t variant,bool paired=false,bool allowPortrait=true);
    uint32_t visits()const{return visits_;}
    bool leaving()const{return pending_.has_value()||event_.has_value()||(nextField_&&!announcing());}
    std::optional<scene::FieldExit> nextField()const{
        return updated_>=transferAt_&&!announcing()?nextField_:std::nullopt;
    }
    void resumeWake();
    std::optional<FieldEvent> storyEvent()const{return updated_>=transferAt_?event_:std::nullopt;}
    bool openingDoor()const{return doors_.active();}
    bool waitingForDoorReply()const{return doors_.waitingForReply();}
    bool riding()const{return liftPhase_!=LiftPhase::Free;}
    bool climbing()const{return ladder_!=nullptr;}
    unsigned exitFade()const{
        if(event_&&calendar_.armed&&event_->requiredFlag==calendar_.armed)return calendar_.fade;
        return openingDoor()?doors_.fadeTicks():12u;
    }
    uint32_t doorContact()const{return doors_.probe(area_->mesh,pose_);}
    auto takeDoorSound(){
        if(liftSound_.cue)return std::exchange(liftSound_,FieldDoors::Sound{});
        return doors_.takeSound();
    }
    uint32_t music()const{return musicByMap_.contains(map())?musicByMap_.at(map()):music_;}
    FieldInput direction(float dx,float dz)const;
    void supportDroppedProps(scene::Frame&)const;
    void blendPropTransfers(scene::Frame&,double tick)const;
    void applyCameraVibration(scene::Frame&,double tick)const;
    void applyFacing(scene::Frame&)const;
    float fieldNear(const scene::Frame&)const;
    float distance()const{return distance_;}
    std::optional<scene::ActorInset> inset(const scene::Frame&)const;
private:
    struct Obstacle:FieldBarrier {
        uint32_t flag=0;
    };
    void updateObstacles(uint64_t tick,bool force=false);
    FieldTransport transport_;
    unsigned recallBlocked_=0;
    bool recallClosed_=false;
    struct Area {
        scene::FieldMesh mesh;
        size_t root,camera,target;
        std::string label;
        const scene::Channel *eyeKeys=nullptr,*aimKeys=nullptr;
        std::vector<size_t> hidden;
        std::vector<RoomFacing> facing;
        float authoredNear=0;
        std::optional<scene::MapOcclusion> occlusion;
        struct Rail {size_t camera,target;const scene::Channel *eye,*aim;};
        std::vector<Rail> rails;
        struct Selector {
            size_t rail;
            unsigned ticks;
            scene::Vec3 a,b,c;
            std::optional<float> height(scene::Vec3 p)const;
        };
        std::vector<Selector> selectors;
        std::vector<Obstacle> obstacles;
        uint32_t arrivalHold=15,arrivalFade=13;
        bool scriptedArrival=false;
    };
    struct Resident {
        uint32_t map,model,cue;
        size_t actor;
        std::string motion;
        scene::Vec3 position;
        float yaw,radius;
        float talkReach=0,talkLow=0,talkHigh=0;
        ActorPortrait portrait;
        std::optional<size_t> support;
        std::vector<const FieldTalk::Duty*> duties;
    };
    scene::AnimationController& animation_;
    scene::FaceAnimator& faces_;
    std::function<void(size_t,scene::Vec3)> placedRoot_;
    std::set<size_t> shotFaces_;
    void releaseShotFaces();
    std::map<uint32_t,Area> areas_;
    std::map<uint32_t,uint32_t> musicByMap_;
    std::vector<Resident> residents_;
    void updateResidents(uint64_t tick);
    size_t actor_;
    uint32_t model_,music_,visits_=0;
    std::string graph_,action_;
    scene::MotionGraph::Facing facing_;
    struct {uint64_t at=0;float blend=0,turnRate=0;} launch_;
    float walk_,run_,distance_=0;
    bool powerWalk_=false;
    scene::FieldEntry pose_;
    struct RestSite{
        std::string flag,motion;
        scene::FieldEntry start,wake,end;
        scene::FieldEntry placement;
        unsigned hour=0,dark=0,light=0,wait=0,variable=0,increment=0;
        size_t owner=0;
        uint32_t model=0;
    };
    std::map<std::pair<uint32_t,uint32_t>,RestSite> sites_;
    const RestSite* flag_=nullptr;
    const RestSite* litFlag_=nullptr;
    uint64_t igniteAt_=0;
    void updateFlag(uint64_t tick);
    uint32_t entry_=0;
    uint64_t updated_=0,until_=0;
    FieldProgress progress_;
    struct Lift {
        size_t node=0;
        uint32_t variable=0,initial=0,start=0,stop=0,forced=0;
        const scene::Channel* travel=nullptr;
        uint32_t contact[2]{},board[2]{};
        float frame[3]{};
    };
    enum class LiftPhase {Free,Call,Board,Ride,Leave};
    LiftPhase liftPhase_=LiftPhase::Free;
    unsigned liftFloor_=0,liftDestination_=0;
    uint64_t liftEnd_=0;
    std::map<uint32_t,Lift> lifts_;
    FieldDoors::Sound liftSound_;
    void loadLifts(const AssetProfiles&);
    void enterLift(uint64_t);
    bool useLift(uint64_t);
    void moveLift(uint64_t,LiftPhase);
    void liftTick(uint64_t);
    struct Ladder {
        uint32_t approach=0,pivot=0,landing=0,item=0;
        std::string bank[2];
        uint32_t clips[3]{};
        float blend=0;
        int repeats=0;
        scene::FieldExit transfer{};
    };
    enum class LadderPhase {Approach,Mount,Traverse,Leave};
    LadderPhase ladderPhase_=LadderPhase::Approach;
    std::map<std::pair<uint32_t,uint32_t>,Ladder> ladders_;
    const Ladder* ladder_=nullptr;
    uint32_t equippedItem_=0;
    void loadLadders(const AssetProfiles&);
    bool useLadder(uint64_t);
    void ladderTick(uint64_t);
    std::map<uint32_t,std::string> itemNames_;
    EarthStory earth_;
    unsigned announcementAge_=0;
    uint32_t openingContact_=0;
    bool startFieldEvent(uint32_t contact);
    void stageCue(uint64_t tick,uint32_t previous,const scene::FieldEntry* landing=nullptr);
    void finishCue(uint64_t tick,const scene::FieldEntry* landing=nullptr);
    void skipScene(uint64_t tick);
    void stageTick(uint64_t tick,bool textClosed=false);
    void stageAction(uint64_t tick,const EarthStory::StageAction&);
    void stageCast(uint64_t tick,const std::vector<uint32_t>& permitted);
    std::optional<size_t> shotCamera_;
    scene::CameraVibration vibration_;
    bool shotAim_=false;
    float authoredShotNear_=1;
    struct ShotFade {uint64_t tick;float first,last,duration;};
    std::map<size_t,ShotFade> shotFades_;
    struct ShotDrop {uint64_t tick;float floor=0,duration=0;std::vector<size_t> nodes;};
    std::map<size_t,ShotDrop> shotDrops_;
    struct ShotTether {size_t lead;float radius,gain;bool pullOnly;};
    std::map<size_t,ShotTether> shotTethers_;
    std::set<size_t> shotGrounded_;
    std::vector<EarthStory::StageAction::Surface> shotApron_;
    void advanceShotMovement(uint64_t tick);
    struct PropTransfer {
        uint64_t tick;
        scene::Matrix outgoing;
        std::vector<size_t> nodes;
        static constexpr unsigned duration=8;
    };
    std::map<size_t,PropTransfer> propTransfers_;
    std::set<size_t> shotProps_,shotWaits_;
    std::set<size_t> shotMasked_;
    std::optional<size_t> shotBackdrop_;
    std::vector<EarthStory::StageAudio> shotAudio_;
    struct ScreenFade {float duration;bool out;};
    std::optional<ScreenFade> shotScreen_;
    bool shotScore_=false;
    uint64_t shotStart_=0,shotClose_=0,shotPause_=UINT64_MAX;
    uint64_t shotPoll_=UINT64_MAX;
    size_t shotStep_=0;
    bool holdingShot_=false,closingShot_=false,shotPlayerMotion_=false;
    FieldCalendar calendar_;
    bool calendarEvent(uint64_t tick,FieldCalendar::Source source);
    enum SleepStage {Awake,Approach,LieDown,Fading,ForcedWake,Waking,Rise,Leave} sleep_=Awake;
    RestEvent restEvent_=NoEvent;
    bool walkTo(uint64_t tick,const scene::FieldEntry& target);
    void restTick(uint64_t tick);
    void place(uint64_t tick,scene::FieldEntry pose);
public:
    const auto& site()const{return *flag_;}
private:
    scene::Vec3 forward_{};
    Area* area_=nullptr;
    const Resident* speaker_=nullptr;
    Resident playerPortrait_{};
    std::map<size_t,Resident> partyPortraits_;
    const Resident* offstage_=nullptr;
    const Resident* portrait_=nullptr;
    bool pairedPortrait_=false;
    // Root ranges in the immutable scene. The render mask itself is
    // borrowed by this frame only; tool mounts can change every tick.
    std::vector<std::pair<size_t,size_t>> portraitRoots_;
    mutable std::vector<uint8_t> portraitMask_;
    FieldTalk talk_;
    ResidentChallenges challenges_;
    RoadPopulation population_;
    const RoadEncounter* encounter_=nullptr;
    uint64_t safeUntil_=0;
    FieldKick kick_;
    std::string empty_;
    unsigned rewardDelay_=0,rewardAge_=0;
    FieldDoors doors_;
    std::map<std::pair<uint32_t,uint32_t>,FieldEvent> events_;
    struct RoadGate{
        uint32_t flag,selector,yes,no;
        std::map<uint32_t,bool> guards;
    };
    std::map<std::pair<uint32_t,uint32_t>,RoadGate> gates_;
    struct Landmark { unsigned map,model; size_t actor; scene::FieldEntry pose; };
    std::vector<Landmark> landmarks_;
    uint32_t denial(uint32_t trigger)const;
    std::optional<FieldEvent> event_;
    std::optional<scene::FieldExit> nextField_;
    std::optional<scene::FieldExit> opening_;
    bool shopping_=false,shopPortrait_=true;
    uint32_t shopExit_=0;
    uint32_t cue_=0;
    std::optional<uint64_t> walletSince_;
    uint32_t award_=0,credit_=0,rolling_=0;
    uint64_t walletDone_=0;
    const Resident* nearest(bool kicked)const;
    bool respondsToKick(const Resident&)const;
    void interact(uint64_t tick,const Resident& resident,bool kicked);
    uint32_t page_=0,pages_=1;
    uint64_t arrived_=0;
    uint64_t arrivalClockHoldUntil_=0;
    std::optional<scene::FieldExit> pending_;
    uint64_t transferAt_=0;
    bool doorArmed_=false;
    void loadSupports(const AssetProfiles&);
    void enter(uint32_t map,uint32_t point,uint64_t tick,std::optional<EventPlacement> placement={});
    scene::Vec3 railRoot_{};
    struct RailPose {scene::Vec3 eye{},aim{};float fov=0,nearPlane=0;};
    struct RailTransition {
        RailPose first{},current{};
        double start=0;
        unsigned ticks=0;
    } transition_;
    void loadFieldCameras(const AssetProfiles&);
    void rail(double at,bool follow=false);
};
}
