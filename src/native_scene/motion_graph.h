#pragma once
#include <map>
#include <optional>
#include <string>
#include <filesystem>

namespace radiata::scene {
// An imported/authorable animation graph. The runtime knows named motions
// and transitions, not original bank indices, profile bits or actor IDs.
struct MotionEdge {
    std::string state;
    float blend=0,first=0;
    bool boundary=false; // Finish the current stride before taking the edge.
    bool blendTranslation=true;
};
struct MotionState {
    std::string motion;
    std::optional<MotionEdge> next;
    std::map<std::string,MotionEdge> actions;
};
struct MotionGraph {
    struct Facing {float rate=0,tolerance=0;};
    std::map<std::string,MotionState> states;
    std::map<std::string,MotionEdge> entries;
    std::map<std::string,MotionEdge> resumes; // Optional transition after a queued external gesture.
    std::optional<Facing> facing;
    static MotionGraph load(const std::filesystem::path& path);
};
struct MotionStateRequest {
    std::string action;
    bool force=false,rootTranslation=false,rootRotation=false;
    float speed=1;
    std::optional<float> blend;
    // Let a collision/steering owner apply the local stride instead of
    // writing the actor transform directly. Mutually exclusive with rootTranslation.
    bool extractTranslation=false;
};
}
