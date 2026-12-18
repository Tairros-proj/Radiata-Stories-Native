#pragma once
#include "scene.h"
#include <memory>

namespace radiata::scene {
struct RootMotionSample {Vec3 position{};Vec4 rotation{0,0,0,1};};
struct RootMotionDelta {
    // Translation in the animation's heading-relative frame. Rotation keeps
    // the passive quaternion convention used by native imported skeletons.
    Vec3 translation{};Vec4 rotation{0,0,0,1};
};
// The importer supplies an explicit locomotion-node binding. No names,
// original archive formats, or character-specific stride constants here.
class RootMotionTrack {
public:
    RootMotionTrack(const Scene& motion,size_t node);
    RootMotionSample sampleAt(float tick)const;
    RootMotionDelta between(float first,float last)const;
    float duration()const{return duration_;}
private:
    RootMotionSample rest_;
    std::vector<Channel> channels_;
    std::vector<QuaternionChannel> quaternions_;
    float duration_=0;
};
// Seeks, new clips, and cycle boundaries prime the sampler without producing
// a teleport. A loop owner samples the outgoing endpoint BEFORE resetting to
// its first key, then consumes any remaining time from the new cycle.
class RootMotionCursor {
public:
    explicit RootMotionCursor(const RootMotionTrack& track):track_(track){}
    void reset(float tick);
    RootMotionDelta advance(float tick);
    float tick()const{return tick_;}
private:
    const RootMotionTrack& track_;float tick_=0;bool primed_=false;
};
struct RootMotionPlaybackOptions {
    float first=0,last=0,speed=1,blend=0;
    int32_t repeats=0;
    bool translation=false,rotation=false;
    bool blendTranslation=true; // Some transitions blend bones but hold travel until clip zero.
};
// Consumes authored clip time, splitting the outgoing endpoint from the next
// cycle's origin. Its owner steps at the simulation cadence, not render rate.
class RootMotionPlayback {
public:
    RootMotionPlayback(std::shared_ptr<const RootMotionTrack> track,RootMotionPlaybackOptions options,Vec3 previousVelocity={});
    RootMotionDelta step(float simulationTicks);
    // Changes the rate of the existing cursor, including an unfinished blend.
    // Zero pauses native playback; source adapters may use zero as no-override.
    void setSpeed(float speed);
    Vec3 velocity()const{return velocity_;}
    float cursor()const{return float(cursor_);}
    bool finished()const{return finished_;}
    void travelPolicy(bool translation,bool rotation){options_.translation=translation;options_.rotation=rotation;}
private:
    std::shared_ptr<const RootMotionTrack> track_;
    RootMotionPlaybackOptions options_;
    Vec3 previousVelocity_{},targetVelocity_{},velocity_{};
    // Keep fractional playback time independently of float curve samples.
    // Subtracting rounded sample distances can leave a tiny positive remainder
    // which is too small to advance the next float sample (e.g. speed 0.1).
    double cursor_=0;int32_t remaining_=0;bool finished_=false;
};
}
