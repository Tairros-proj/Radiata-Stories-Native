#pragma once
#include "scene.h"
namespace radiata::scene {
// Resident per-map environment curves. They only update GPU draw constants;
// no texture decoding, guest memory, pixel transfers or event-specific branches.
class Environment {
public:
    Environment(const Scene&,const std::filesystem::path&);
    void apply(Frame&,const std::array<int32_t,5>& clock)const;
    static float phase(const std::array<int32_t,5>& clock);
private:
    struct Binding {size_t owner;int32_t node;uint32_t property,before,after;Channel curve;};
    size_t nodes_=0;
    std::vector<Binding> bindings_;
};
}
