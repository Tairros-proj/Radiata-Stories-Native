#include "paths.h"
#include <cmath>
#include <stdexcept>

namespace radiata::scene {
void validatePath(std::span<const Key> keys,bool captureStart){
    if(keys.empty()||keys.size()>256)throw std::runtime_error("Invalid native path key count");
    float previous=-1;
    for(const auto& key:keys){
        if(!std::isfinite(key.time)||key.time<0||key.time>65535||key.time<=previous)
            throw std::runtime_error("Invalid native path key time");
        for(const auto& values:{key.value,key.incoming,key.outgoing})for(float v:values)
            if(!std::isfinite(v)||std::abs(v)>1e8f)throw std::runtime_error("Invalid native path value");
        previous=key.time;
    }
    if(captureStart!=(keys.front().time>0))throw std::runtime_error("Native path start/capture mismatch");
}
void solvePathTangents(std::vector<Key>& keys,PathTangents policy){
    if(policy!=PathTangents::Stationary&&policy!=PathTangents::WeightedChord&&policy!=PathTangents::Linear)
        throw std::runtime_error("Unknown native path tangent policy");
    for(auto& k:keys)k.incoming=k.outgoing={};
    if(policy==PathTangents::Linear){
        // Equal derivatives at the ends of each Hermite segment reduce
        // it to a straight interpolation, independent of key spacing.
        for(size_t i=1;i<keys.size();++i)for(size_t axis=0;axis<3;++axis)
            keys[i-1].outgoing[axis]=keys[i].incoming[axis]=keys[i].value[axis]-keys[i-1].value[axis];
        return;
    }
    if(policy==PathTangents::Stationary||keys.size()<3)return;
    for(size_t i=1;i+1<keys.size();++i){
        Vec3 before{},after{};float a=0,b=0;
        for(size_t axis=0;axis<3;++axis){
            before[axis]=keys[i].value[axis]-keys[i-1].value[axis];
            after[axis]=keys[i+1].value[axis]-keys[i].value[axis];
            a+=before[axis]*before[axis];b+=after[axis]*after[axis];
        }
        a=std::sqrt(a);b=std::sqrt(b);
        if(a==0||b==0)continue;
        for(size_t axis=0;axis<3;++axis)
            keys[i].incoming[axis]=keys[i].outgoing[axis]=(before[axis]*b+after[axis]*a)/(a+b);
    }
}
}
