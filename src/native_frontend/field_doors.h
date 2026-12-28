#pragma once
#include "animation.h"
#include "field_effects.h"
#include "field_mesh.h"
#include <utility>

namespace radiata::frontend {

struct FieldProgress;
// Shared by story barriers and moving gates. Both are RLF overlays, not
// part of the static navigation floor and not actor-radius tests.
struct FieldBarrier {
    size_t node=0;
    bool closed=false;
    std::vector<std::array<scene::Vec3,3>> faces;
    bool blocks(scene::Vec3 from,scene::Vec3 to)const;
};

// Only mapped, script-driven doors require confirmation. The mesh still
// owns plain passages, floor selection and destination lookup.
class FieldDoors {
public:
    struct Sound {uint32_t bank=0,cue=0,volume=64;};
    void load(const std::filesystem::path&,const scene::AnimationController&);
    void loadKnocks(const AssetProfiles&,const scene::AnimationController&,bool exterior=false);
    bool manual(uint32_t map,uint32_t trigger)const;
    uint32_t lockedNotice(uint32_t map,uint32_t trigger)const;
    uint32_t probe(const scene::FieldMesh&,const scene::FieldEntry&)const;
    bool start(uint64_t tick,const scene::FieldMesh&,uint32_t trigger,const scene::FieldEntry& pose,
               float walkSpeed,const FieldProgress&,uint32_t response=0,bool allowEntry=true);
    bool active()const{return active_!=nullptr;}
    bool waitingForReply()const{return active_&&phase_==Phase::Reply;}
    bool scripted()const{return reply_!=nullptr;}
    void resumeEntry(uint64_t tick,const scene::FieldEntry&);
    // A gate task may claim a validated interaction before the first tick.
    // No arrival will retire that door while the event owns the field.
    void yieldToEvent(){active_=nullptr;}
    // True once, at fade start. Keep ticking during fade to advance the
    // actor's root-motion path; arrive() retires the transition.
    bool tick(scene::AnimationController&,uint64_t tick,scene::FieldEntry& pose,const std::string& graph,size_t camera);
    uint32_t fadeTicks()const{return active_?active_->fade:0;}
    void arrive(scene::AnimationController&,uint64_t tick,uint32_t map,uint32_t point);
    // Automatic contacts own a scenery clip and collision group only;
    // never acquire Jack's motion, consume Confirm, or request travel.
    void automatic(scene::AnimationController&,uint64_t tick,const scene::FieldMesh&,
                   scene::Vec3 position,const FieldProgress&,bool entering=false);
    bool blocked(uint32_t map,scene::Vec3 from,scene::Vec3 to)const;
    struct MovingSound {Sound sound;size_t source;};
    const std::optional<MovingSound>& movingSound()const{return moving_;}
    Sound takeSound(){return std::exchange(sound_,Sound{});}
    uint32_t takeResponse(){return std::exchange(response_,0u);}
private:
    friend struct MissionProbe;
    struct Gate:FieldBarrier {
        enum State {Shut,Opening,Open,Closing} state=Shut;
        uint32_t contact=0,lock=0;
        std::array<float,3> frame{};
        Sound sound;
    };
    std::map<uint32_t,std::vector<Gate>> gates_;
    // Entry-task scenery is independent of plate, collision and exit
    // ownership. A script may leave the gate open but deny the route.
    struct EntryGate {
        size_t node=0,source=0;
        uint32_t opens=0,shuts=0;
        std::array<float,3> frame{};
        Sound sound;
        bool open=false;
    };
    std::map<uint32_t,EntryGate> entry_;
    std::optional<MovingSound> moving_;
    struct Knock {
        struct Beat {float frame; Sound sound; std::string effect;};
        std::string motion;
        std::vector<Beat> beats;
        float blend=0;
    } knock_;
    FieldEffects effects_;
    struct Door {
        size_t node=0;
        std::string motion;
        scene::FieldEntry stand;
        uint32_t settle=0,blend=0,contact=0,fade=0;
        float first=0,last=0;
        Sound sound;
        bool knocks=false,knocksBeforeResponse=false,exterior=false;
        bool promptOnly=false;
        uint32_t notice=0;
        float responseYaw=0;
        float facingYaw=0,halfAngle=0;
    };
    std::map<std::pair<uint32_t,uint32_t>,Door> doors_;
    // A conditional interaction overlays the normal hinge, never replaces
    // the underlying repeat-visit route or the destination's closing arc.
    struct Reply {
        uint32_t guard=0,marker=0;
        Knock knock;
        Door door;
    };
    std::map<std::pair<uint32_t,uint32_t>,Reply> replies_;
    const Reply* reply_=nullptr;
    const Door* active_=nullptr;
    size_t actor_=0;
    scene::FieldEntry from_;
    uint64_t began_=0;
    uint32_t approach_=0;
    enum class Phase {Turn,Knock,Reply,Entry} phase_=Phase::Entry;
    static constexpr float walkRate=1.3f;
    float walkSpeed_=0,walkYaw_=0;
    float turnAngle_=0;
    uint32_t deferred_=0,response_=0;
    size_t nextBeat_=0;
    void approach(uint64_t tick,const scene::FieldEntry& pose);
    bool aligning_=false,playing_=false,opened_=false,knockOnly_=false;
    Sound sound_{};
};

}
