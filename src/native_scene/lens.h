#pragma once
#include "scene.h"
#include <map>
namespace radiata::scene {
enum class LensProperty:uint32_t {Scale,Zoom,Roll,FieldOfView,Aperture,Focus};
// Native, time-stamped scalar camera controls. The base angle and the two
// focal multipliers remain independent; interpolating an angle instead of
// the authored multiplier produces a different shot.
class LensController {
public:
    explicit LensController(const Scene& scene):scene_(scene){}
    void request(double at,size_t camera,LensProperty property,float target,float duration,
        std::optional<float> first={});
    void requestKeys(double at,size_t camera,LensProperty property,std::vector<Key> keys);
    float value(size_t camera,LensProperty property,double at)const;
    void apply(Frame& frame,double at)const;
private:
    struct Change{double at;float first,last,duration;Channel curve;};
    const Scene& scene_;
    std::map<std::pair<size_t,LensProperty>,std::vector<Change>> history_;
};
}
