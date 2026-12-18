#pragma once
#include "scene.h"
#include <optional>

namespace radiata::scene {
struct ScreenEffectFrame {
    Vec4 overlay{};
    uint64_t transition=0;
    bool capture=false;
    float snapshotOpacity=0;
    float frameWeight=1;
    uint64_t blendSequence=0;
};
// Native screen effects, independent of scene names, source opcodes or the
// movie/audio implementation. A crossfade cannot advance until its GPU copy
// has been submitted. The script waits for this boundary before seeking scenes.
class ScreenEffects {
public:
    void fade(double tick,double duration,bool out,bool hold,Vec3 color={});
    void transition(double tick,double duration,double holdTicks=0);
    // Weight of the current scene in a rolling frame composite; 1 disables
    // history. Independent of scripted fade/capture waits and the audio clock.
    void frameBlend(double tick,float coefficient);
    ScreenEffectFrame frame(double tick)const;
    bool busy(double tick,bool captureOnly=false)const;
    bool needsCapture()const{return transition_.has_value()&&!transition_->captured;}
    void captured(uint64_t id,double tick);
private:
    struct Fade {double at,duration;bool out,hold;Vec3 color;};
    struct Transition {uint64_t id;double requested,duration,hold,at=0;bool captured=false;};
    std::optional<Fade> fade_;
    std::optional<Transition> transition_;
    double blendAt_=0;
    float frameWeight_=1;
    uint64_t blendSequence_=0;
    uint64_t nextId_=1;
    double lastRequest_=0;
    void command(double tick,double duration);
};
}
