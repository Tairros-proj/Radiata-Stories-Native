#pragma once
#include "scene.h"
#include <string>

namespace radiata::scene {
struct Waypoint {Vec3 position{};float speed=1,arrival=0;std::string action;};
struct WaypointPath {std::vector<Waypoint> points;bool grounded=true,steer=true;static WaypointPath load(const std::filesystem::path& path);};
struct WaypointStep {
    Vec3 position{};float yaw=0;
    bool steering=false,actionChanged=false,holdTranslation=false;
    std::string action;float speed=1;
};
// A simulation owner, independent of skeletons, rendering and actor identity.
// Travel comes from the animation's root delta. Waypoints supply destinations,
// arrival radii and desired named gait, never a hand-estimated walking speed.
class WaypointFollower {
public:
    explicit WaypointFollower(WaypointPath path);
    void start(Vec3 position,float yaw,Vec3 previousDelta={});
    void stop(){active_=false;}
    bool active()const{return active_;}
    bool settling()const{return settling_;}
    size_t index()const{return index_;}
    const Waypoint& current()const{return path_.points.at(index_);}
    const Waypoint& first()const{return path_.points.front();}
    WaypointStep step(float ticks,Vec3 position,float yaw,Vec3 rootDelta);
private:
    WaypointPath path_;size_t index_=0;bool active_=false,settling_=false,replan_=true;
    float headingFirst_=0,headingLast_=0,headingTime_=0,headingDuration_=0,plannedDistance_=0;
    Vec3 settleFirst_{},settleLast_{};float settleTime_=0,settleDuration_=0;
    void turn(Vec3 position,float yaw,float distance,float ticks);
};
}
