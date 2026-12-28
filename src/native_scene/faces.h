#pragma once
#include "scene.h"
#include "script.h"
#include <map>
#include <array>
#include <functional>

namespace radiata::scene {
struct DialogueLayout;
// Native scalar envelopes shared by facial presets, blinks and speech. Units
// are authored weight/tick; a rate of 20 reaches 100 in FIVE ticks, not 20.
struct FaceEnvelope {
    float value=0,start=0,target=0,rate=0,hold=0;
    bool approaching=false,holding=false;
    void request(float base,float peak,float speed,float pause);
    void retargetBase(float base);
    void release(float speed);
    void update(float delta);
};
struct FacePreset {uint32_t flags=0;float blinkAmplitude=100;std::map<uint32_t,float> weights;};
struct FaceDefinition {
    std::string actor;
    std::map<uint32_t,size_t> bindings;
    uint32_t blinkMinimum=0,blinkSpread=1;
    std::vector<FacePreset> presets;
    std::optional<size_t> eye;
};
// Texture-space eye displacement. Source-authored rates are percentages of
// the horizontal/vertical travel per tick, not durations in frames.
struct EyeOffset {
    std::array<float,2> value{},target{},rate{};
    void request(float x,float y,float speed);
    void advance(float delta);
};
class FaceAnimator {
public:
    explicit FaceAnimator(const Scene& scene):scene_(scene){}
    void load(const std::filesystem::path& file);
    void define(FaceDefinition definition);
    void resolver(std::function<std::string(const std::string&)> resolve){resolve_=std::move(resolve);}
    void gaze(std::function<Vec3(const std::string&)> provider){gaze_=std::move(provider);}
    bool contains(const std::string& actor)const{return actors_.contains(resolved(actor));}
    void validate(const std::string& actor,uint32_t expression,uint32_t blink,uint32_t mouth)const;
    void request(const std::string& actor,uint32_t expression,uint32_t blink=255,uint32_t mouth=255,float blinkRate=0);
    // EVD34's optional mouth pulse interval and jitter are independent bytes;
    // 255 retains the previous value. Motion and dialogue use the same slots.
    void mouthTiming(const std::string& actor,uint32_t minimum,uint32_t spread);
    void speech(const std::string& actor,bool trigger);
    void speechText(const std::string& actor,const DialogueLayout& page,size_t before,size_t now);
    // Discard a pending pulse at an utterance boundary. Already animated
    // lips finish their envelope; explicit held shapes belong to request().
    void endSpeech(const std::string& actor);
    void eyes(const std::string& actor,float x,float y,float speed);
    void resumeEyes(const std::string& actor);
    void trackEyes(const std::string& actor);
    void update(uint64_t tick);
    void apply(Frame& frame,double tick)const;
    size_t count()const{return actors_.size();}
private:
    struct Actor {
        FaceDefinition definition;
        std::array<FaceEnvelope,16> slots;
        uint32_t preset=0,pending=255,blinkSlot=5,random=1;
        bool inhibitBlink=false,holdBlink=false;
        float blinkTimer=0,blinkRate=20,blinkAmplitude=100;
        bool speechTrigger=false,continuousMouth=false,inhibitMouth=false;
        uint32_t mouthMask=6; // bit n selects authored slot n
        float mouthTimer=0;
        uint32_t mouthMinimum=9,mouthSpread=5;
        EyeOffset eye;
        bool eyeTracking=false;
    };
    const Scene& scene_;std::map<std::string,Actor> actors_;
    std::function<std::string(const std::string&)> resolve_;
    std::function<Vec3(const std::string&)> gaze_;
    std::string resolved(const std::string& name)const{return resolve_?resolve_(name):name;}
    uint64_t tick_=0;bool started_=false;
    static float randomInterval(Actor& actor);
    static uint32_t random(Actor& actor,uint32_t range);
    static void selectBlink(Actor& actor,uint32_t slot);
    static void advance(Actor& actor);
};
// Typed scene service; no source EVD or object offsets enter the runtime.
class FaceServices final:public ScriptHost {
public:
    FaceServices(ScriptHost& other,FaceAnimator& faces):other_(other),faces_(faces){}
    void request(const std::string& service,std::span<const int32_t> args,double tick)override;
    bool busy(const std::string& service,uint32_t selector,double tick)override;
    int32_t query(const std::string& service,uint32_t selector,double tick)override{return other_.query(service,selector,tick);}
private:ScriptHost& other_;FaceAnimator& faces_;
};
}
