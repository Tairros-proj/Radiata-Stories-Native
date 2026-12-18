#pragma once
#include "scene.h"
#include <map>

namespace radiata::scene {
struct AimBone {size_t node;float yawWeight;};
struct AimDefinition {
    size_t actor=0,look=0;
    std::vector<AimBone> bones; // LOOK parent first, then successive parents.
    float minimumPitch=0,maximumPitch=0,maximumYaw=0;
    bool yawAroundZ=false;
};
enum class AimKind {Reset,Angles,Node};
struct AimRequest {
    AimKind kind=AimKind::Reset;
    size_t target=0;
    float pitch=0,yaw=0,offsetPitch=0,offsetYaw=0,duration=-1;
    bool smooth=true;
};
// Additive skeletal look owner. It never rewrites a clip or mesh. Authored
// neck weights/limits and the 15-tick retargeting rule are shared by all actors.
class AimController {
public:
    explicit AimController(const Scene& scene):scene_(scene){}
    void define(AimDefinition definition);
    void load(const std::filesystem::path& path);
    void request(double tick,size_t actor,const AimRequest& request);
    void setWeights(double tick,size_t actor,std::span<const float> weights);
    void update(double tick,const Frame& unmodified);
    void apply(double tick,Frame& frame,std::span<const LocalPose> local)const;
    bool empty()const{return owners_.empty();}
    bool started()const{return started_;}
    size_t lookNode(size_t owner)const{return owners_.at(owner).definition.look;}
    // A field dialogue may be left open indefinitely. Retain the most
    // recent updates for interpolation without growing with idle time.
    void trimFieldHistory(){
        for(auto& [key,o]:owners_)if(o.history.size()>600)
            o.history.erase(o.history.begin(),o.history.end()-300);
    }
    // A field cutscene borrows the cast, then gives control back to the
    // field for an arbitrary number of ticks. Never replay its look history.
    void resetRequests(){
        started_=false;
        for(auto& [key,o]:owners_){
            o.active=false;o.request={};o.history.clear();
            o.pitch={};o.yaw={};o.desired={};
        }
    }
    Vec3 angles(size_t actor)const;
private:
    struct Axis {
        float value=0,first=0,last=0,clock=15;
        void update(float target,bool smooth,float delta);
    };
    struct Snapshot {double at;Axis pitch,yaw;bool smooth;};
    struct Chain {double at;std::vector<AimBone> bones;};
    struct Owner {AimDefinition definition;AimRequest request;double at=0;Axis pitch,yaw;Vec3 desired{};bool active=false;std::vector<Snapshot> history;std::vector<Chain> chains;};
    const Scene& scene_;std::map<size_t,Owner> owners_;
    double tick_=0;bool started_=false;
};
}
