#pragma once
#include "field_save.h"
#include "field_kick.h"
#include "animation.h"
#include <istream>
#include <random>
namespace radiata::frontend {
struct RoadEncounter {
    struct Enemy {uint32_t id,marker,level,model,leader,divisor,chance;};
    uint32_t map=0,actor=0,model=0,flag=0,begin=0,end=0,music=0,formation=0;
    uint32_t radius=0,arena=0;
    scene::FieldEntry pose;
    std::vector<Enemy> enemies;
    // 805/1 returns to this resident, not necessarily a member of the
    // hostile team. Never turn a challenge into a population flag.
    uint32_t challenger=0;
    float rearAngle=-1; // live contact only; event and sandbox groups bypass task 10
    uint32_t progressKey()const{return 0x45000000u|flag;}
    bool available(const FieldProgress&)const;
};
class RoadPopulation {
public:
    static constexpr float flightDetection=410.f;
    // Read the same placement and reachability data without instantiating
    // field actors or running the live map's schedule / spawn lottery.
    static std::vector<RoadEncounter> formations(const std::filesystem::path&);
    void load(const std::filesystem::path&,const std::filesystem::path&,const scene::Scene&);
    void enter(scene::AnimationController&,uint64_t,const scene::FieldMesh&,FieldProgress&,scene::Vec3);
    const RoadEncounter* advance(scene::AnimationController&,uint64_t,const scene::FieldMesh&,const FieldProgress&,const scene::Vec3&,bool canEngage,float yaw=0);
    void retire(scene::AnimationController&,uint64_t,const RoadEncounter&);
    void bindResponses(const FieldKick::Responses&);
    enum class Assignment { Normal, Override, Elsewhere };
    Assignment assignment(size_t node,uint32_t map,const FieldProgress&)const;
    uint32_t kickTarget(scene::Vec3,float)const;
    void react(scene::AnimationController&,uint64_t,uint32_t,scene::Vec3,float);
private:
    friend struct MissionProbe;
    void readPlacements(std::istream&);
    struct HomeFlight {
        enum class Phase { Aim, Glide, Hover, TurnHome, Return };
        float leash=0,headingStep=0,turnStep=0,yaw=0,goal=0;
        unsigned duration=0,remaining=0,seed=0;
        std::minstd_rand draw;
        Phase phase=Phase::Aim;
        void start(float heading);
        bool glide(const scene::Vec3& position,const scene::Vec3& home,float arrival);
    };
    struct Agent {
        RoadEncounter data;
        std::string graph;
        size_t node=0;
        scene::Vec3 position{};
        bool active=false,running=false,eligible=false,dormant=false;
        scene::Vec3 destination{};
        float flightStride=0,patrolRate=0,arrival=0;
        HomeFlight patrol;
        FieldKick::Response response{};
        uint64_t fleeStart=0;
        float fleeYaw=0;
        bool returning=false;
    };
    std::vector<Agent> agents_;
    struct Resident {
        struct Tool {
            size_t node=0,mount=0;
            uint32_t model=0;
            scene::Vec3 position{},rotation{};
        };
        std::vector<Tool> tools;
        struct PropCue {
            Tool tool;
            float frame=0;
            enum Mode {Release,Hidden,Shown,Handoff,Drop,World} mode=Release;
        };
        struct PropTrack {
            std::array<std::vector<PropCue>,3> cues;
            std::array<float,3> blend{};
            std::vector<Tool> instances;
            std::string bridge;
            bool loop=false,bridging=false;
            size_t next=0;
            float previous=0;
        };
        std::optional<PropTrack> props;
        std::optional<size_t> anchor;
        bool localAnchor=false;
        void advanceProps(scene::AnimationController&,uint64_t,bool start=false);
        void place(scene::AnimationController&,uint64_t,const scene::FieldEntry&);
        uint32_t map=0,model=0,begin=0,end=0,guard=0;
        size_t node=0;
        std::string graph,activity,lead;
        scene::FieldEntry pose,leadPose;
        std::vector<scene::Vec3> path;
        std::vector<float> distances;
        bool active=false,leading=false,hold=false;
        struct Cycle {
            std::array<std::string,4> clips;
            std::array<unsigned,4> minimum{1,1,1,1},range{1,1,1,1};
            std::minstd_rand draw;
            unsigned next=0;
        };
        std::optional<Cycle> cycle;
        void cycleMotion(scene::AnimationController&,uint64_t);
        void settle(scene::AnimationController&,uint64_t);
        void leave(scene::AnimationController&,uint64_t);
    };
    std::vector<Resident> residents_;
    std::vector<size_t> overrides_;
    // Resource 184 conditional exits suppress the normal timetable, not
    // assignments made explicitly by a story event.
    struct Exclusion {
        size_t node;
        unsigned flag,value;
        bool matches(const FieldProgress&)const;
        bool active=false;
    };
    std::vector<Exclusion> exclusions_;
    struct WorkProp {
        uint32_t map;
        Resident::Tool tool;
        std::optional<size_t> mount;
        bool world=false,active=false;
        void place(scene::AnimationController&,uint64_t);
    };
    std::vector<WorkProp> workProps_;
    void schedule(scene::AnimationController&,uint64_t,const scene::FieldMesh&,const FieldProgress&,scene::Vec3);
    int lastSecond_=-1;
    struct Pool {unsigned id,active;std::vector<uint32_t> options;};
    std::vector<Pool> pools_;
};
}
