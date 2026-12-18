#pragma once
#include "animation.h"
#include <array>
#include <unordered_map>

namespace radiata::scene {
enum class ScriptOp : uint32_t { Stop,Yield,Jump,BranchFlags,BranchVariable,BranchButtons,SetFlags,
    Query,Timeline,Play,Enable,Opacity,WaitClip,WaitTicks,ResetTimer,StartTimer,WaitService,Service,
    SetVariable,QueryClip,ReleaseClip,ClearClipWaits,Camera,EnableDraws,Position,Rotation,CameraFov,Motion,PositionCurve,WaitPosition,RequestMotion,PositionKeys,CameraParameter,CameraReset,TravelMotion,MotionState,PrepareWaypoints,StartWaypoints,StopWaypoints,HeadAim,Turn,Attach,Detach,SelectModel,UnloadActor,NoOp,HostQuery,StopMotion,Tint,WaitMotion,WaitTurn,TurnTo,ReadFlags,AimWeights };
struct Instruction {
    ScriptOp op{};bool batch=false;uint32_t target=0;
    std::string name;std::vector<int32_t> integers;std::vector<float> numbers;
};
struct ScriptProgram {
    std::vector<Instruction> code;
    ScriptProgram()=default;
    explicit ScriptProgram(const std::filesystem::path &path);
    void validate() const;
};
// Sound/movie/storage are explicit services. A missing service must report
// unsupported, never silently skip a movie or rewrite the working decoder.
struct ScriptHost {
    virtual ~ScriptHost()=default;
    virtual void placedRoot(size_t,Vec3){}
    virtual void request(const std::string &service,std::span<const int32_t> arguments,double tick)=0;
    virtual bool busy(const std::string &service,uint32_t selector,double tick)=0;
    virtual int32_t query(const std::string& service,uint32_t selector,double tick);
};
struct ScriptInput {uint32_t pressed=0,held=0;};
class SceneScript {
public:
    SceneScript(const Scene &scene,const ScriptProgram &program,ScriptHost &host);
    // Temporary battle/event scripts animate the resident actors, not a
    // second set of poses. The supplied owner must outlive this script.
    SceneScript(const Scene&,const ScriptProgram&,ScriptHost&,AnimationController&);
    SceneScript(const SceneScript&)=delete;
    SceneScript& operator=(const SceneScript&)=delete;
    // Exactly one authored script update. Render cadence is independent; callers
    // catch up integer updates and evaluate fractional scene time separately.
    void update(uint64_t tick,ScriptInput input={});
    AnimationController &animation(){return animation_;}
    const AnimationController &animation()const{return animation_;}
    void setFlags(uint32_t first,uint32_t width,uint32_t value);
    uint32_t flags(uint32_t first,uint32_t width) const;
    void setVariable(uint32_t id,int32_t value);
    int32_t variable(uint32_t id)const;
    size_t cursor()const{return cursor_;}
    bool stopped()const{return stopped_;}
    uint64_t executed()const{return executed_;}
    uint32_t consumedInput()const{return consumedInput_;}
    std::optional<size_t> camera()const{return camera_;}
private:
    struct Wait {std::string service;uint32_t selector=0;double until=0;size_t node=0;ScriptOp op=ScriptOp::WaitTicks;bool background=false;};
    const Scene &scene_;const ScriptProgram &program_;ScriptHost &host_;
    std::unique_ptr<AnimationController> ownedAnimation_;
    AnimationController& animation_;
    std::array<bool,8192> flags_{};std::unordered_map<uint32_t,int32_t> variables_;
    std::vector<Wait> waits_;size_t cursor_=0;bool stopped_=false,started_=false;uint64_t lastTick_=0,executed_=0;
    std::optional<size_t> camera_;
    uint32_t consumedInput_=0;
    bool waiting(const Wait &wait,double tick);
};
}
