#pragma once
#include "animation.h"
#include <map>
#include <string>

namespace radiata::frontend {
class AssetProfiles;

// A field cue captures a socket position, not an attachment: its particles
// and billboard can outlive the action which triggered it. The regular
// animation controller and particle clock own the full subsequent lifetime.
class FieldEffects {
public:
    static void bind(scene::Scene&,const AssetProfiles&,std::string_view only={});
    // A moving prop's lamp keeps the animated pivot, but its draw plane
    // faces the current field camera independently of the prop's rotation.
    static void orient(scene::Frame&,const scene::Scene&,size_t camera);
    void load(const AssetProfiles&);
    void play(scene::AnimationController&,uint64_t tick,size_t camera,const std::string& cue)const;
private:
    struct Binding {
        std::string path,mount,facing;
        scene::Vec3 offset{};
        float duration=0;
    };
    std::map<std::string,Binding> entries_;
};
}
