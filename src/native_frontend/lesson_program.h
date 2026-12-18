#pragma once
#include "asset_profiles.h"
#include "scene_services.h"
#include <array>
#include <map>
#include <optional>

namespace radiata::frontend {
// A compiled lesson program owns the control flow. Combat only reports the
// observed outcome; neither the renderer nor the input system selects a page.
struct LessonProgram {
    enum class Op {Say,Wait,Menu,IfMask,Jump,Ask,Finish,Return,Spawn,Reset,Charge,Status,Camera,Target,Sound,Give,Health,Practice,Branch};
    enum class Exercise {None,Attack,Volty,Guard,Counter,Order,Item,Escape};
    struct Instruction {Op op;int a,b,c,d;};
    struct Page {
        int actor,wait,policy;
        std::vector<std::string> lines;
        std::optional<std::pair<int,int>> bark;
    };
    struct Lesson {int task,bit,entry;};
    struct Wander {int idle,travel,headings;float speed,turnRate;} wander{};
    struct Spawn {
        int actor,variant,marker;
        scene::Vec3 position;
        float yaw;
        int model,slot,health,first,end,second,stop,alternate;
        int identity()const{return actor+(variant<<16);}
    };
    int script,map,music,file,event,menu=-1;
    std::vector<Instruction> code;
    std::map<std::pair<int,int>,std::vector<Page>> messages;
    std::vector<Lesson> lessons;
    std::array<Spawn,4> actors;
    explicit LessonProgram(const AssetProfiles&);
    const std::vector<Page>& pages(int task,int message)const{return messages.at({task,message});}
    bool matches(const BattleHandoff&)const;
};
class LessonSession {
public:
    using Op=LessonProgram::Op;
    using Exercise=LessonProgram::Exercise;
    using Instruction=LessonProgram::Instruction;
    enum class State {Running,Waiting,Speaking,Menu,Question,Practice,Finished};
    explicit LessonSession(const LessonProgram& p):program(p){}
    const LessonProgram& program;
    State state=State::Running;
    int mask=0,task=0,message=0,page=0,age=0,focus=0,result=0;
    unsigned serial=0;
    Exercise exercise()const{return state==State::Practice?Exercise(current().a):Exercise::None;}
    const Instruction& current()const{return program.code.at(pc_-1);}
    const LessonProgram::Page& text()const{return program.pages(task,message).at(page);}
    const std::vector<std::string>& choices()const{return program.pages(task,message+1).at(0).lines;}
    void pump(const std::function<void(const Instruction&)>& apply);
    void step(bool confirm,bool back);
    void complete(int outcome);
private:
    int pc_=0,active_=-1,last_=0;
    void enter(State s){state=s;age=0;++serial;}
};
}
