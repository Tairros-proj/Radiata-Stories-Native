#include "lesson_program.h"
#include <fstream>
#include <iomanip>
#include <cmath>
#include <algorithm>

namespace radiata::frontend {
namespace {
void check(bool ok){if(!ok)throw std::runtime_error("Invalid native lesson program");}
using Op=LessonProgram::Op;
const std::map<std::string,Op> names={
    {"SAY",Op::Say},{"WAIT",Op::Wait},{"MENU",Op::Menu},{"IFMASK",Op::IfMask},
    {"JUMP",Op::Jump},{"ASK",Op::Ask},{"FINISH",Op::Finish},{"RETURN",Op::Return},
    {"SPAWN",Op::Spawn},{"RESET",Op::Reset},{"CHARGE",Op::Charge},{"STATUS",Op::Status},
    {"CAMERA",Op::Camera},{"TARGET",Op::Target},{"SOUND",Op::Sound},{"GIVE",Op::Give},
    {"HP",Op::Health},{"PRACTICE",Op::Practice},{"BRANCH",Op::Branch}
};
}
LessonProgram::LessonProgram(const AssetProfiles& a){
    std::string token;
    auto table=[&](std::string id){
        auto path=a.resolve("Config/training-"+id+".txt").path;
        check(std::filesystem::file_size(path)<=1024*1024);
        return std::ifstream(path);
    };
    int n;
    auto text=table("text");
    check(bool(text>>token>>n)&&token=="RADIATA_TRAINING_TEXT_V1"&&n>0&&n<=4096);
    for(int i=0;i<n;++i){
        int task,id,count;Page p{};
        check(bool(text>>task>>id>>p.actor>>p.wait>>p.policy>>count)&&count>0&&count<=16);
        check(p.actor>=0&&p.actor<=2&&p.wait>0&&p.wait<=65535&&(p.policy==2||p.policy==3));
        p.lines.resize(count);
        for(auto& line:p.lines)check(bool(text>>std::quoted(line))&&line.size()<=512);
        messages[{task,id}].push_back(std::move(p));
    }
    check(!(text>>token));
    auto barks=table("barks");
    check(bool(barks>>token>>n)&&token=="RADIATA_TRAINING_BARKS_V1"&&n>=0&&n<=512);
    for(int i=0;i<n;++i){
        int task,id,p,bank,cue;
        check(bool(barks>>task>>id>>p>>bank>>cue));
        auto& voice=messages.at({task,id}).at(p).bark;
        check(!voice);voice.emplace(bank,cue);
    }
    check(!(barks>>token));
    auto t=table("tasks"),f=table("fighters");
    check(bool(t>>token>>script>>map>>music>>file>>event>>n)&&token=="RADIATA_TRAINING_TASKS_V2"&&n==actors.size());
    check(bool(f>>token>>n)&&token=="RADIATA_TRAINING_FIGHTERS_V1"&&n==actors.size());
    for(auto& s:actors){
        auto& v=s.position;int actor,variant;
        check(bool(t>>s.actor>>s.variant>>s.marker>>v[0]>>v[1]>>v[2]>>s.yaw));
        check(s.actor>0&&s.actor<65536&&s.variant>=0&&s.variant<=255&&std::isfinite(s.yaw));
        for(float component:v)check(std::isfinite(component)&&std::abs(component)<1e5);
        check(bool(f>>actor>>variant>>s.model>>s.slot>>s.health>>s.first>>s.end>>s.second>>s.stop>>s.alternate));
        check(actor==s.actor&&variant==s.variant&&s.health>0&&s.health<=999999);
    }
    check(!(f>>token));
    check(bool(t>>token>>wander.idle>>wander.travel>>wander.headings>>wander.speed>>wander.turnRate)&&
          token=="WANDER"&&wander.idle>0&&wander.idle<=36000&&wander.travel>0&&wander.travel<=36000&&
          wander.headings>0&&wander.headings<=360&&wander.speed>0&&wander.speed<=4&&
          wander.turnRate>=0&&wander.turnRate<=3.141593f);
    check(bool(t>>n)&&n>0&&n<=15);
    lessons.resize(n);
    int flags=0;
    for(auto& l:lessons){
        check(bool(t>>l.task>>l.bit>>l.entry)&&l.bit>0&&!(l.bit&(l.bit-1))&&!(flags&l.bit));
        flags|=l.bit;
    }
    check(bool(t>>n)&&n>0&&n<=4096);
    auto destination=[n](int i){check(i>=0&&i<n);};
    for(auto& l:lessons)destination(l.entry);
    for(int i=0;i<n;++i){
        Instruction ins{};auto& [op,x,y,z,w]=ins;
        check(bool(t>>token>>x>>y>>z>>w)&&names.contains(token));op=names.at(token);
        switch(op){
        case Op::Jump:destination(x);break;
        case Op::Branch:case Op::IfMask:destination(y);break;
        case Op::Menu:case Op::Ask:
            if(op==Op::Menu){check(menu<0);menu=i;}else destination(z);
            check(pages(x,y+1).at(0).lines.size()==(op==Op::Menu?lessons.size()+1:2));
            [[fallthrough]];
        case Op::Say:check(!pages(x,y).empty());break;
        case Op::Practice:check(x>=1&&x<=7&&y>=0&&w>=0);break;
        case Op::Wait:check(x>=0&&x<=36000);break;
        case Op::Status:case Op::Spawn:check(x>=0&&x<actors.size()&&y>=0&&y<=9);break;
        case Op::Charge:check(x>=0&&x<=100&&y>=0&&y<=36000);break;
        case Op::Health:check(x>=0&&x<=100&&y>=0&&y<=3);break;
        default:break;
        }
        code.push_back(ins);
    }
    check(menu>=0&&!(t>>token));
}
bool LessonProgram::matches(const BattleHandoff& h)const{
    if(h.script!=script||h.map!=map||h.bgm!=music||h.eventFile!=file||h.eventScript!=event)return false;
    return h.participants.size()==3&&std::all_of(actors.begin(),actors.begin()+3,[&](auto& a){
        return std::any_of(h.participants.begin(),h.participants.end(),[&](auto& p){return p.actor==a.actor;});
    });
}
void LessonSession::pump(const std::function<void(const Instruction&)>& apply){
    for(unsigned budget=256;state==State::Running;){
        check(budget-->0);
        const auto& ins=program.code.at(pc_++);
        auto [op,a,b,c,d]=ins;
        switch(op){
        case Op::IfMask:if(mask==a)pc_=b;break;
        case Op::Jump:pc_=a;break;
        case Op::Branch:if(result==a)pc_=b;break;
        case Op::Return:
            check(active_>=0);mask|=program.lessons.at(active_).bit;
            active_=-1;pc_=program.menu;apply(ins);break;
        case Op::Wait:if(a)enter(State::Waiting);break;
        case Op::Charge:apply(ins);if(b)enter(State::Waiting);break;
        case Op::Say:case Op::Menu:case Op::Ask:
            task=a;message=b;page=0;
            enter(op==Op::Menu?State::Menu:op==Op::Ask?State::Question:State::Speaking);
            focus=d;
            if(op!=Op::Say)check(focus>=0&&focus<choices().size());
            break;
        case Op::Practice:enter(State::Practice);apply(ins);break;
        case Op::Finish:enter(State::Finished);break;
        default:apply(ins);break;
        }
    }
}
void LessonSession::step(bool confirm,bool back){
    ++age;
    if(state==State::Speaking){
        if(text().policy==2?age>=text().wait:confirm){
            ++page;
            enter(page==program.pages(task,message).size()?State::Running:State::Speaking);
        }
    }else if(state==State::Waiting&&age>=(current().op==Op::Charge?current().b:current().a))enter(State::Running);
    else if(state==State::Menu&&(confirm||back)){
        last_=back?int(program.lessons.size()):focus;
        if(last_<program.lessons.size()){
            active_=last_;pc_=program.lessons.at(last_).entry;
        }
        enter(State::Running);
    }else if(state==State::Question&&(confirm||back)){
        if(back||focus!=0)pc_=current().c;
        enter(State::Running);
    }
}
void LessonSession::complete(int outcome){
    check(state==State::Practice&&outcome>=0&&outcome<=3);
    result=outcome;enter(State::Running);
}
}
