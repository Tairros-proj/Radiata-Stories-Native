#pragma once
#include "scene.h"

namespace radiata::scene {
struct CombatCameraSegment {std::array<float,2> first{},last{};};
class CombatCameraBoundary {
public:
    CombatCameraBoundary()=default;
    explicit CombatCameraBoundary(std::vector<CombatCameraSegment>,Vec3 origin={});
    explicit CombatCameraBoundary(const std::filesystem::path&);
    // Proper XZ segment intersections only. Endpoint touches and collinear
    // overlaps do not intersect in source2b3430. Nearest hit wins; ties retain
    // source edge order. Empty data explicitly means no clipping boundary.
    std::optional<Vec3> clip(Vec3 first,Vec3 last)const;
    const std::vector<CombatCameraSegment>& segments()const{return segments_;}
    Vec3 origin()const{return origin_;}
private:
    std::vector<CombatCameraSegment> segments_;
    Vec3 origin_{};
};
struct CombatCameraCapture {
    Vec3 offset{};
    float initialRetention=0,retention=0,transitionTicks=0;
    float minimumY=-1e8f,maximumY=1e8f;
    bool absoluteHeightFromMapRoot=false;
    float boundaryHeightResponse=1;
    // Script 55's percentage is follow strength. The resident controller
    // stores its complement, the portion of the PREVIOUS target retained.
    void scriptGains(float initial,float final);
};
struct CombatCameraPose {Vec3 eye{},target{};float trackingGain=0;bool clipped=false;};
struct CombatCameraInput {
    // Selected opponent world position and live captured actor forward.
    std::optional<Vec3> target,forward;
    bool homing=true;
    uint32_t held=0,pressed=0; // Standard pad bits; pressed is a one-tick edge.
    float stick=0; // Change in the source stick sample can end manual holdoff.
    bool lockOn=false;
};
// Native battle orbit/capture owner. Radius and height come from the
// selected authored camera, never fitted to fighter positions. Empty input
// leaves the setup heading alone; cinematic cameras have a different owner.
// Call step once per source simulation tick, not once per rendered frame.
class CombatCamera {
public:
    // Eye/target are world positions. Absolute authored height is measured
    // relative to the selected map root, whose initial Y is supplied once.
    CombatCamera(Vec3 authoredEye,Vec3 authoredTarget,Vec3 capturedForward,float headingOffset,
                 CombatCameraCapture,CombatCameraBoundary={},float authoredMapRootY=0);
    // Bind the leader before the cross-fade and before any target-homing
    // input. This does not consume a simulation tick or a steering impulse.
    void bindCapture(Vec3 capturedPosition,float mapRootY);
    CombatCameraPose step(Vec3 capturedPosition,float mapRootY,const CombatCameraInput& input={});
    const CombatCameraPose& pose()const{return pose_;}
    uint64_t ticks()const{return ticks_;}
    float radius()const{return radius_;}
    float height()const{return height_;}
    float heading()const{return orbit_.heading;}
private:
    struct Orbit {
        float heading=0,velocity=0,accel=0,limit=0,drag=0,stick=0;
        int timer=0;
        std::optional<float> destination;
        bool accelerating=false;
        void seek(float goal,float speed,float acceleration,float friction);
        void step(Vec3 focus,const CombatCameraInput&);
    } orbit_;
    CombatCameraCapture capture_;
    CombatCameraBoundary boundary_;
    CombatCameraPose pose_;
    CombatCameraPose capturePose(Vec3 position,float mapRootY,float heading,float gain)const;
    uint64_t ticks_=0;
    float radius_=0,height_=0;
};
}
