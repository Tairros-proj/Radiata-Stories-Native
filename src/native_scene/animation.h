#pragma once
#include "scene.h"
#include "paths.h"
#include "lens.h"
#include "root_motion.h"
#include "motion_graph.h"
#include "waypoints.h"
#include "aim.h"
#include <functional>
#include <set>
#include <map>
#include <memory>
#include <deque>

namespace radiata::scene {
enum class ClipMode { Hold, Once, Loop, Timeline };
struct Clip {float first=0,last=0,speed=1;ClipMode mode=ClipMode::Once;};
struct ClipRequest {
    float first=0,last=0,speed=1;
    bool markers=false,nextKey=false,descendants=false,sharedRange=false;
    bool replace=true;
    ClipMode mode=ClipMode::Once;
    uint32_t slot=0;
};
struct MotionRequest {
    float first=0,last=0,speed=1,blend=0; // last=0 selects the clip's duration.
    int32_t repeats=0; // Additional cycles; -1 loops until interrupted/queued.
    bool replace=true;
    bool rootTranslation=false,rootRotation=false;
    bool blendTranslation=true;
};
// Reusable native scene/script boundary. Names are resolved by the caller;
// clocks and query tracks are indexed by actors, never by title-specific names.
// Changes are timestamped so a particle catch-up samples the actual history,
// not the newest cursor pose applied retroactively to older births.
class AnimationController {
public:
    explicit AnimationController(const Scene &scene);
    const Scene& scene()const{return scene_;}
    void timeline(double at,float ticks,float speed=1);
    void play(double at,size_t node,const ClipRequest &request);
    void release(double at,size_t node,bool descendants=false);
    void enable(double at,size_t node,bool visible,bool descendants=false);
    void enableDraws(double at,bool visible);
    void opacity(double at,size_t node,float value);
    void tint(double at,size_t node,Vec4 value,double duration=0);
    void stopMotion(double at,size_t actor);
    void position(double at,size_t node,Vec3 value);
    void positionCurve(double at,size_t node,Vec3 first,Vec3 last,float duration);
    void scaleCurve(double at,size_t node,Vec3 first,Vec3 last,float duration);
    void positionKeys(double at,size_t node,std::vector<Key> keys,bool captureStart,PathTangents tangents);
    bool positionComplete(size_t node,double at)const;
    void resetCameraMovement(double at,size_t camera);
    void rotation(double at,size_t node,Vec3 value);
    void turn(double at,size_t actor,Vec3 target,float maximumRadians,float rateBlend=0);
    void turnTo(double at,size_t actor,size_t target,float yawOffset,float maximumRadians,float rateBlend,float duration);
    float turnRate(size_t actor)const{return turnRates_.contains(actor)?turnRates_.at(actor):3.14159265359f;}
    void seedTurnRate(size_t actor,float rate){turnRates_[actor]=rate;}
    // Optional source movement-facing gate. Suppress pending root displacement
    // unless the post-turn forward angle is strictly below the tolerance.
    // No active turn means zero residual. Null disables; elapsed pose/rotation
    // are never rewound. Independent waypoint steering cannot own this gate.
    void setTurnTranslationTolerance(double at,size_t actor,std::optional<float> radians);
    bool turnComplete(size_t actor)const{const auto i=turns_.find(actor);return i==turns_.end()||i->second.settled;}
    void attach(double at,size_t actor,std::optional<size_t> parent,bool preserveWorld);
    // A logical actor keeps its transform/identity when its resident model
    // changes. Bone ownership, face controls and LOOK resolve to that model.
    void bindModel(size_t actor,uint32_t variant,size_t model);
    bool hasModel(size_t actor,uint32_t variant)const;
    int32_t attachmentParent(size_t node,double at)const;
    void selectModel(double at,size_t actor,uint32_t variant);
    void unloadActor(double at,size_t actor);
    size_t resolve(const std::string& name)const;
    size_t poseOwner(size_t actor)const;
    void cameraFov(double at,size_t node,float value);
    void cameraParameter(double at,size_t node,LensProperty property,float target,float duration,std::optional<float> first={});
    void cameraParameterKeys(double at,size_t node,LensProperty property,std::vector<Key> keys);
    // Immutable native curves are rebound once by actor-local names. Geometry,
    // textures and skeleton GPU buffers are shared across every motion.
    void bindMotion(const std::string& key,size_t actor,const Scene& clip,std::optional<size_t> locomotionNode={},std::optional<size_t> model={});
    // Authored step-key reference frames (source type1a) belong to the clip,
    // not mutable actor attachment history. Replacing/looping/seeking a clip
    // selects the reference with that clip's own clock.
    struct MotionParentKey {float time=0;size_t parent=0;};
    void bindMotionParents(const std::string& key,size_t node,std::vector<MotionParentKey> keys);
    void playMotion(double at,const std::string& key,ClipMode mode=ClipMode::Once,float speed=1);
    void requestMotion(double at,const std::string& key,const MotionRequest& request);
    // Retimes the current event-owned clip without restarting its pose, blend,
    // root cursor, or queued requests. Natural graph successors inherit it.
    // Native zero pauses; source travel's zero/no-override must not call this.
    void setMotionSpeed(double at,size_t actor,float speed);
    // Desired graph action includes a deferred graph request; direct external
    // replacement relinquishes it. Speed is the actual current owner clock,
    // not the future speed of a queued gesture/transition.
    std::optional<std::string> motionGraphAction(size_t actor)const;
    std::optional<MotionGraph::Facing> motionFacing(const std::string& graph)const{return motionGraphs_.at(graph)->data.facing;}
    std::optional<float> motionSpeed(size_t actor)const;
    // Unrotated graph displacement integrated by the last positive-time
    // advance. Same-tick state changes never double-step or erase it.
    Vec3 extractedTranslation(size_t actor)const;
    // Native passive local quaternion, including timestamped turn/root changes.
    // Independent combat anchors use this as their source resource orientation.
    Vec4 orientation(size_t node,double at)const;
    // Read back a root-motion step without evaluating the entire field scene.
    Vec3 localPosition(size_t node,double at)const{return localTransform(node,at).position;}
    // Native anchors store absolute local orientation; the original separate
    // turn-offset transform is folded into this value. Snapshot it without
    // resetting placement or rates. A direct turn retargets to this orientation
    // (source290bb0 writes both target and smoothed-current), not its old goal.
    void rebaseOrientation(double at,size_t actor);
    std::optional<float> motionDuration(const std::string& key)const;
    bool hasMotionTravel(const std::string& key)const;
    float planarStride(const std::string& key)const;
    void bindMotionGraph(const std::string& key,size_t actor,MotionGraph graph);
    void requestMotionState(double at,const std::string& graph,const MotionStateRequest& request);
    void bindWaypoints(const std::string& key,size_t actor,const std::string& graph,WaypointPath path);
    void prepareWaypoints(double at,const std::string& key);
    void startWaypoints(double at,size_t actor);
    void suspendWaypoints(double at,size_t actor,bool hold);
    void stopWaypoints(double at,size_t actor);
    bool waypointsComplete(size_t actor)const;
    AimController& aim(){return aim_;}
    const AimController& aim()const{return aim_;}
    void updateAim(double at);
    Frame evaluateWithAimUpdate(double at);
    void advanceMotions(double at);
    // Long-running gameplay has no backwards seeking. Preserve the sample
    // immediately before the oldest retained tick for interpolation.
    void discardHistoryBefore(double oldest);
    size_t queuedMotions(size_t actor)const;
    // Live externally requested clips only; graph-owned locomotion is not an
    // override. Read after advanceMotions for the current scheduler update.
    size_t ownedDirectMotions(size_t actor)const;
    uint64_t motionGeneration(size_t actor)const;
    std::string activeMotion(size_t actor,double at)const;
    float animationTime(size_t node,double at) const;
    float timelineTime(double at) const;
    std::optional<float> query(size_t node,double at,uint32_t slot=0) const;
    bool complete(size_t node,double at) const;
    bool motionComplete(size_t actor,double at) const;
    // An event can continue into a held pose while combat still owns its clip.
    bool eventMotionReady(size_t actor,double at) const;
    Frame evaluate(double at) const;
    size_t boundControls() const;
    const std::set<std::pair<size_t,uint32_t>> &usedControls()const{return usedControls_;}
    float duration() const{return duration_;}
private:
    struct Clock {double at;Clip clip;bool authored=false;float repeatFirst=0;int32_t repeats=0;
        double elapsed=0;std::optional<size_t> motionOwner;}; // Time consumed before this rate segment.
    struct Gate {double at;bool visible;float opacity;bool explicitVisibility=false;};
    struct Placement {double at;Vec3 value;float duration=0;Vec3 last{};std::shared_ptr<const Channel> curve;};
    const Scene &scene_;
    float duration_=0;
    std::vector<Clock> timeline_;
    std::vector<std::vector<Clock>> clocks_;
    std::vector<std::vector<Gate>> gates_;
    struct Tint {
        double at,duration;
        Vec4 from,value;
        Vec4 sample(double tick)const;
    };
    std::map<size_t,std::vector<Tint>> tints_;
    std::vector<std::vector<Placement>> positions_,rotations_;
    std::vector<std::vector<Placement>> scales_;
    struct Parent {double at;int32_t node=-1;};
    std::map<size_t,std::vector<Parent>> parents_;
    struct Orientation {double at;Vec4 value;};
    std::map<size_t,std::vector<Orientation>> orientations_;
    struct Turn {Vec4 target;float rate=3.14159265359f,previousRate=3.14159265359f,blend=0;double at=0,tick=0;
        std::optional<size_t> targetNode;float yawOffset=0,duration=0;bool settled=false;
        Vec4 rootDelta{0,0,0,1};bool hasRootDelta=false;};
    std::map<size_t,Turn> turns_;
    std::map<size_t,float> turnRates_;
    std::map<size_t,float> turnTranslationTolerances_;
    std::map<size_t,Vec3> pendingTurnPositions_;
    struct ModelOwner {std::map<uint32_t,size_t> variants;uint32_t selected=0;bool loaded=false;};
    std::map<size_t,ModelOwner> models_;
    LensController lenses_;
    AimController aim_;
    struct Motion {size_t actor;float duration=0;std::vector<size_t> nodes;std::vector<Channel> channels;std::vector<QuaternionChannel> quaternions;
        std::map<size_t,std::vector<MotionParentKey>> parents;
        std::shared_ptr<const RootMotionTrack> locomotion;};
    struct MotionClock {double at;std::shared_ptr<const Motion> motion;std::string key;
        std::vector<Channel> transitions;std::vector<QuaternionChannel> quaternionTransitions;};
    std::map<std::string,std::shared_ptr<const Motion>> motions_;
    std::vector<size_t> motionOwner_;
    std::map<size_t,std::vector<MotionClock>> motionHistory_;
    std::map<size_t,uint64_t> motionGenerations_;
    struct Graph {size_t actor;MotionGraph data;};
    struct GraphPlayback {std::shared_ptr<const Graph> graph;std::string state,action;MotionStateRequest policy;};
    std::map<std::string,std::shared_ptr<const Graph>> motionGraphs_;
    struct PendingMotion {std::string key;MotionRequest request;std::optional<GraphPlayback> graph;};
    struct MotionOwner {std::deque<PendingMotion> pending;double boundary=0,cycle=0;bool active=false,infinite=false;
        std::optional<RootMotionPlayback> locomotion;double travelTick=0;bool rootTranslation=false,rootRotation=false;
        bool extractTranslation=false;Vec3 extracted{};};
    std::map<size_t,GraphPlayback> graphOwners_;
    std::map<size_t,MotionOwner> motionOwners_;
    struct PathBinding {size_t actor;std::string graph;WaypointPath path;};
    struct MovementOwner {
        std::string graph;WaypointFollower follower;double tick=0;RootMotionDelta accumulated;
        bool suspended=false;
    };
    std::map<std::string,PathBinding> waypointPaths_;
    std::map<size_t,MovementOwner> movements_;
    std::vector<bool> authoredTransforms_;
    double motionTick_=0;
    mutable std::set<std::pair<size_t,uint32_t>> usedControls_;
    static const Clock *clockAt(const std::vector<Clock> &history,double at);
    static float time(const Clock &clock,double at);
    Clip resolve(double at,size_t node,const ClipRequest &request) const;
    const Motion *motionAt(size_t node,double at)const;
    const Channel *controlAt(size_t node,double at,uint32_t slot)const;
    void startMotion(double at,const PendingMotion& pending);
    PendingMotion graphMotion(std::shared_ptr<const Graph> graph,const MotionEdge& edge,const MotionStateRequest& policy)const;
    void advanceTravel(size_t actor,MotionOwner& owner,double at);
    Frame evaluateInternal(double at,std::vector<LocalPose>* localPose)const;
    NodeAnimation nodeState(size_t node,double at)const;
    LocalPose localTransform(size_t node,double at)const;
    int32_t parentAt(size_t node,double at)const;
    std::vector<size_t> targets(size_t node,bool descendants)const;
};
}
