#pragma once
#include "scene.h"
#include <map>
namespace radiata::scene {
// Fixed-step native secondary skeleton simulation. Operates on named joints
// and resident constraints; no mesh transforms, guest memory, or draw packets.
class SkeletalDynamics {
public:
    SkeletalDynamics(const Scene&,const std::filesystem::path&,bool collisions=true);
    void load(const std::filesystem::path&);
    void settle(size_t actor,float duration,double tick);
    void translate(size_t actor,Vec3 delta);
    void update(const Frame&,uint64_t tick);
    void apply(Frame&)const;
    size_t count()const{return chains_.size();}
    uint64_t collisionCorrections()const{return collisionCorrections_;}
    float collisionDepth(const Frame&,size_t actor,std::string* detail=nullptr)const;
private:
    struct Particle {size_t node,collider=SIZE_MAX;float mass,radius,angle,damping,weight;std::array<uint32_t,8> flags{};Vec3 position{},velocity{},previous{};float friction=0;};
    struct Edge {size_t a,b;float strength,collisionRadius;uint32_t follow;Vec3 collisionOffset{},collisionExtent{};float startInset=0,endInset=0;};
    struct Collider {size_t node;bool capsule,body,plane;Vec3 dimensions;float friction;};
    struct Chain {size_t actor,owner;std::vector<Particle> particles;std::vector<Edge> edges;std::vector<Collider> colliders;bool primed=false;float blend=0;};
    float collide(Chain&,const Frame&);
    const Scene& scene_;std::vector<Chain> chains_;std::map<size_t,double> settling_;
    struct Correction {size_t parent,child;Vec3 direction;};
    std::map<size_t,std::vector<size_t>> correctionNodes_;
    std::vector<Correction> corrections_;
    uint64_t lastTick_=0;bool started_=false;
    uint64_t collisionCorrections_=0;
    bool collisionsEnabled_=true;
};
}
