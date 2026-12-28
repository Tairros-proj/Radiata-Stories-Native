#pragma once
#include "asset_profiles.h"
#include "camera_vibration.h"
#include "field_save.h"
#include "road_encounter.h"
#include <cmath>
#include <fstream>
#include <functional>
#include <iomanip>
#include <optional>
#include <source_location>
#include <stdexcept>
#include <utility>

namespace radiata::frontend {
// The field owns interaction, presentation, and transfer animations. A rule
// consumes one contact, requests complete field cues, and commits its state
// once, only after the final wait. There is no elapsed-time scene shortcut.
class EarthStory {
public:
    std::function<unsigned(unsigned)> freeSpace;
    struct StageAudio {
        enum Op {Effect,Music,Stop,ResumeField} op=Effect;
        uint32_t source=0,id=0,gain=0,pan=64,fade=0,actor=0;
    };
    // Commands are relative to a shot's first frame or to the end of its
    // dialogue. Neither advancing the text nor saving rewrites the clock.
    struct StageAction {
        enum Kind {Camera,Rail,Aim,Pan,Look,Clip,Idle,Show,Place,Rotate,Attach,Detach,Audio,Fade,Grow,Wait,
                   Cut,Lens,Wall,Head,Face,TurnRate,Turn,Route,StopRoute,Tether,Floor,Apron,MovePoint,State,StateBlend,WaitMotion,WaitPath,WaitTurn,WaitText,Backdrop,Eye,
                   Screen,Visible,TurnTo,Gaze,Shake,ShakeClear,WaitCamera,CastList,CameraStop,
                   Expression,EyeTarget,EyeTrack,EyeResume} kind;
        uint32_t at=0,actor=0,model=0;
        struct Facial {uint32_t preset=255,blink=255,mouth=255;} facial;
        uint32_t timeout=0,period=0;
        std::vector<uint32_t> cast;
        using Surface=std::array<scene::Vec3,3>;
        std::vector<Surface> apron;
        std::string path;
        StageAudio audio;
        scene::VibrationSpec vibration{};
        scene::Vec3 a{},b{};
        float duration=0,scale=1,zoom=1;
        float first=0,last=0,speed=1,blend=0;
        int repeats=0;
        bool replace=false,travel=false,turn=false,linear=false;
    };
    struct Shot {
        uint32_t lead=0,release=0,tail=0;
        bool continuous=false;
        std::vector<StageAction> start,close;
    };
private:
    std::map<uint32_t,Shot> shots_;
    std::map<uint32_t,std::pair<uint32_t,bool>> cueGates_;
    using Schedules=std::map<uint32_t,std::pair<uint32_t,uint32_t>>;
    using Party=std::vector<uint32_t>;
    using Blocking=std::map<uint32_t,scene::FieldEntry>;
    struct Rule {
        uint32_t map=0,contact=0,guard=0,event=0,hour=255;
        bool wakeOnArrival=false;
        std::optional<bool> clockRunning;
        uint32_t actor=0,start=0,end=86400,item=0,full=0;
        std::array<uint32_t,2> targets{};
        std::array<std::string,2> labels;
        std::map<uint32_t,uint32_t> tests;
        std::vector<uint32_t> cues;
        std::vector<uint32_t> notices;
        std::map<uint32_t,uint32_t> writes;
        std::optional<scene::FieldExit> transfer;
        std::optional<scene::FieldEntry> pose;
        std::optional<Party> party;
        Schedules shifts;
        std::map<uint32_t,Blocking> stages;
        std::optional<RoadEncounter> battle;
    };
    std::vector<Rule> rules_;
    struct Cooldown {uint32_t seconds=0;std::set<uint32_t> latches;};
    std::map<uint32_t,Cooldown> cooldowns_;
    struct Greeting {
        uint32_t sequence=0;
        std::vector<std::pair<uint32_t,uint32_t>> offDuty;
    };
    std::map<uint32_t,Greeting> greetings_;
    std::set<uint32_t> friendMilestones_,friends_;
    std::map<std::pair<uint32_t,uint32_t>,float> faces_;
    std::map<std::pair<uint32_t,uint32_t>,std::pair<uint32_t,uint32_t>> witnesses_;
    std::optional<size_t> current_;
    std::optional<size_t> pendingBattle_;
    size_t index_=0;
    std::optional<scene::FieldExit> transfer_;
    bool wakeOnArrival_=false;
    std::optional<scene::FieldEntry> pose_;
    std::optional<Party> party_;
    std::vector<uint32_t> notices_;
    size_t noticeIndex_=0;
    Schedules shifts_;
    bool choosing_=false,inventoryFull_=false;
    uint32_t item_=0,retry_=0;
    uint32_t timer_=0,days_=0,begins_=0,ends_=0;
    static constexpr uint32_t startDay=0x55010000;
    static constexpr uint32_t talkStamp=0x55020000;
    static constexpr uint32_t year=365u*86400;
    static uint32_t gameSeconds(const FieldProgress& s){
        const auto& c=s.clock;
        return uint32_t(((c[0]*24+c[1])*60+c[2])*60+c[3]);
    }
    const Cooldown* expired(uint32_t actor,const FieldProgress& s)const{
        auto timer=cooldowns_.find(actor);
        if(timer==cooldowns_.end())return nullptr;
        auto last=s.counters.find(talkStamp+actor);
        if(last==s.counters.end())return nullptr;
        const auto elapsed=(gameSeconds(s)+year-last->second%year)%year;
        return elapsed>=timer->second.seconds?&timer->second:nullptr;
    }
    // Keep continuation latches in the same persisted journal, separate
    // from disc story bits. Only this namespace is writable by the table.
    static constexpr uint32_t continuation=0x55000001;
    static uint32_t key(uint32_t flag){
        return flag>=continuation?flag:FieldProgress::storyKey(flag);
    }
    static bool enabled(const FieldProgress& s,uint32_t flag){
        const auto it=s.counters.find(key(flag));
        return it!=s.counters.end()&&it->second!=0;
    }
public:
    void load(const AssetProfiles& assets){load(assets.resolve("Config/earth-story.txt").path);}
    void load(const std::filesystem::path& path){
        auto check=[](bool ok,unsigned line=std::source_location::current().line()){
            if(!ok)throw std::runtime_error("Invalid field story rule at reader line "+std::to_string(line));
        };
        auto valid=[](uint32_t flag){return (flag&&flag<8000)||(flag>=continuation&&flag<continuation+1024);};
        std::ifstream in(path);
        uint32_t count=0;
        std::string tag;
        check(!active()&&!pendingNotice()&&bool(in>>tag>>count)&&tag=="RADIATA_EARTH_STORY_V2"&&count&&count<=1024);
        std::vector<Rule> rules(count);
        std::set<std::array<uint32_t,3>> bindings;
        for(auto& r:rules){
            uint32_t map=0,point=0,nc=0,nf=0,ns=0,np=0,nn=0;
            int party=0;
            check(bool(in>>r.map>>r.contact>>r.guard>>r.event>>map>>point>>r.hour>>nc>>nf>>ns>>party>>np>>nn)
                &&nn<=3&&(!nn||(party>=0&&nn==unsigned(party?party:1)))
                &&r.map&&r.map<1000&&valid(r.guard)&&r.event&&map<1000&&point<64&&(map||!point)
                &&(r.hour<24||r.hour==254||r.hour==255)&&nc>0&&nc<=512&&nf<=1024&&ns<=304&&party>=-1&&party<=3
                &&np<=1&&!(np&&map)&&bindings.insert({r.map,r.contact,r.guard}).second);
            if(map)r.transfer=scene::FieldExit{map,point};
            r.cues.resize(nc);
            for(auto& cue:r.cues)check(bool(in>>cue)&&cue);
            while(nf--){
                uint32_t flag,value;
                check(bool(in>>flag>>value)&&valid(flag)&&value<=1&&r.writes.emplace(flag,value).second);
            }
            while(ns--){
                uint32_t actor,slot,mode;
                check(bool(in>>actor>>slot>>mode)&&actor&&actor<=304&&slot<=65535&&mode==5
                      &&r.shifts.emplace(actor,std::pair{slot,mode}).second);
            }
            if(party>=0){
                r.party.emplace();
                std::set<uint32_t> distinct;
                while(party--){
                    uint32_t actor;
                    check(bool(in>>actor)&&actor>1&&actor<=304&&distinct.insert(actor).second);
                    r.party->push_back(actor);
                }
            }
            if(np){
                auto& p=r.pose.emplace();
                for(auto& v:p.position)check(bool(in>>v)&&std::isfinite(v));
                check(bool(in>>p.yaw)&&std::isfinite(p.yaw));
            }
            for(unsigned n=0;n<nn;++n){
                uint32_t id;
                check(bool(in>>id)&&id==(r.party->empty()?0x50000u:0x10000u+r.party->at(n)));
                r.notices.push_back(id);
            }
        }
        check(bool(in>>tag>>count>>retry_)&&tag=="RADIATA_FIELD_BRANCHES_V1"&&count<=1024&&valid(retry_));
        std::set<uint32_t> labels;
        for(uint32_t i=0;i<count;++i){
            auto& r=rules.emplace_back();
            uint32_t dest=0,point=0,nt=0,nc=0,nw=0;
            check(bool(in>>r.map>>r.contact>>r.actor>>r.start>>r.end>>dest>>point>>nt>>nc>>nw
                         >>r.item>>r.full>>r.targets[0]>>r.targets[1]>>std::quoted(r.labels[0])>>std::quoted(r.labels[1]))
                  &&r.map<1000&&r.actor<=304&&r.start<r.end&&r.end<=86400&&dest<1000&&point<64&&nt<=64&&nc&&nc<=512
                  &&nw<=1024&&r.item<1024&&(r.item||!r.full)&&(!r.item||r.full||!r.map)
                  &&bool(r.targets[0])==bool(r.targets[1]));
            if(!r.map)check(!r.actor&&r.contact&&labels.insert(r.contact).second);
            if(dest)r.transfer=scene::FieldExit{dest,point};
            auto read=[&](auto& table,uint32_t n){
                while(n--){
                    uint32_t flag=0,value=0;
                    check(bool(in>>flag>>value)&&valid(flag)&&
                          value<=1&&table.emplace(flag,value).second);
                }
            };
            read(r.tests,nt);
            r.cues.resize(nc);
            for(auto& id:r.cues)check(bool(in>>id)&&id);
            read(r.writes,nw);
        }
        for(const auto& r:rules)for(size_t i=0;i<2;++i)
            if(r.targets[i])check(labels.contains(r.targets[i])&&!r.labels[i].empty()&&r.labels[i].size()<=128);
        check(bool(in>>tag>>count)&&tag=="RADIATA_FIELD_COOLDOWNS_V1"&&count<=304);
        cooldowns_.clear();
        std::set<uint32_t> owned;
        while(count--){
            uint32_t actor,n,seconds;
            check(bool(in>>actor>>seconds>>n)&&actor&&actor<=304&&!cooldowns_.contains(actor)
                &&seconds&&seconds<year&&n&&n<=32);
            auto& timer=cooldowns_[actor];timer.seconds=seconds;
            while(n--){
                uint32_t latch;
                check(bool(in>>latch)&&valid(latch)&&latch>=continuation&&owned.insert(latch).second);
                bool used=false;
                for(const auto& r:rules)if(r.writes.contains(latch)){
                    check(r.actor==actor);
                    used=true;
                }
                check(used);
                timer.latches.insert(latch);
            }
        }
        uint32_t hits=0;
        faces_.clear();witnesses_.clear();
        check(bool(in>>tag>>count>>hits)&&tag=="RADIATA_FIELD_INTERACTIONS_V1"&&count<=4096&&hits<=4096);
        while(count--){
            uint32_t area,contact;float yaw;
            check(bool(in>>area>>contact>>yaw)&&area&&area<1000&&contact>=256&&contact<=65535&&
                  std::isfinite(yaw)&&std::abs(yaw)<=6.284f&&faces_.emplace(std::pair{area,contact},yaw).second);
        }
        while(hits--){
            uint32_t area,owner,phase,actor,exclude;
            check(bool(in>>area>>owner>>phase>>actor>>exclude)&&area&&area<1000&&owner&&owner<256&&
                phase<=1&&actor&&actor<=304&&witnesses_.emplace(std::pair{area,fixture(owner,phase!=0)},
                    std::pair{actor,exclude}).second);
        }
        greetings_.clear();friendMilestones_.clear();friends_.clear();
        check(bool(in>>tag));
        if(tag=="RADIATA_FIELD_GREETINGS_V1"){
            check(bool(in>>count)&&count<=304);
            while(count--){
                uint32_t actor,periods;
                Greeting g;
                check(bool(in>>actor>>g.sequence>>periods)&&actor&&actor<=304&&g.sequence&&
                      g.sequence<0x10000000&&periods<=128);
                while(periods--){
                    uint32_t begin,end;
                    check(bool(in>>begin>>end)&&begin<end&&end<=86400&&
                          (g.offDuty.empty()||g.offDuty.back().second<=begin));
                    g.offDuty.emplace_back(begin,end);
                }
                check(greetings_.emplace(actor,std::move(g)).second);
            }
            check(bool(in>>tag));
        }
        if(tag=="RADIATA_FIELD_FRIENDS_V1"){
            check(bool(in>>count)&&count&&count<64);
            while(count--){
                uint32_t flag;
                check(bool(in>>flag)&&flag&&flag<8000&&friendMilestones_.insert(flag).second);
            }
            check(bool(in>>count)&&count<=304);
            while(count--){
                uint32_t actor;
                check(bool(in>>actor)&&actor&&actor<=304&&friends_.insert(actor).second);
            }
            check(bool(in>>tag));
        }
        check(tag=="RADIATA_FIELD_TIMER_V1"&&bool(in>>timer_>>days_>>begins_>>ends_)
                &&valid(timer_)&&days_>0&&days_<365&&begins_<ends_&&ends_<86400);
        check(bool(in>>tag>>count)&&tag=="RADIATA_FIELD_STAGE_V1"&&count<=1024);
        for(uint32_t i=0;i<count;++i){
            uint32_t cue,n;
            check(bool(in>>cue>>n)&&n&&n<=32);
            Rule* target=nullptr;
            for(auto& rule:rules)for(auto id:rule.cues)if(id==cue){
                check(!target&&!rule.actor&&!rule.stages.contains(cue));
                target=&rule;
            }
            check(target!=nullptr);
            auto& actors=target->stages[cue];
            while(n--){
                uint32_t actor;
                scene::FieldEntry p;
                check(bool(in>>actor)&&actor&&actor<=304&&!actors.contains(actor));
                for(auto& v:p.position)check(bool(in>>v)&&std::isfinite(v)&&std::abs(v)<1e6);
                check(bool(in>>p.yaw)&&std::isfinite(p.yaw));
                actors[actor]=p;
            }
            check(actors.contains(1));
        }
        // Event formations use the same combatant bindings and arena
        // markers as field encounters, but never the field respawn journal.
        if(in>>tag){
            check(tag=="RADIATA_FIELD_BATTLES_V1"&&bool(in>>count)&&count<=128);
            std::set<uint32_t> continuations;
            while(count--){
                uint32_t map,guard,n;
                RoadEncounter battle;
                check(bool(in>>map>>guard>>battle.formation>>battle.music>>battle.arena>>n)
                      &&map&&guard&&battle.music&&battle.arena&&n&&n<=10
                      &&labels.contains(battle.formation)&&continuations.insert(battle.formation).second);
                battle.map=map;
                battle.end=1440;
                std::set<uint32_t> markers;
                while(n--){
                    RoadEncounter::Enemy enemy{};
                    check(bool(in>>enemy.id>>enemy.marker>>enemy.level>>enemy.model>>enemy.leader)
                          &&enemy.id&&enemy.id<65536&&enemy.marker>=160&&enemy.marker<170
                          &&enemy.level<=255&&enemy.model<=255&&markers.insert(enemy.marker).second);
                    enemy.divisor=1;
                    enemy.chance=100;
                    battle.enemies.push_back(enemy);
                }
                battle.actor=battle.enemies.front().id;
                battle.model=battle.enemies.front().model;
                Rule* owner=nullptr;
                for(auto& r:rules)if(r.map==map&&!r.actor&&r.tests.contains(guard)&&r.tests.at(guard)){
                    check(!owner&&!r.battle&&!r.transfer&&!r.targets[0]&&!r.item&&r.writes.contains(guard)&&!r.writes.at(guard));
                    owner=&r;
                }
                check(owner!=nullptr);
                owner->battle=std::move(battle);
            }
        }
        shots_.clear();
        if(in>>tag){
            check(tag=="RADIATA_FIELD_SHOTS_V1"&&bool(in>>count)&&count&&count<=1024);
            std::map<uint32_t,uint32_t> props;
            uint32_t nextPage=0;
            while(count--){
                uint32_t cue,n;
                check(bool(in>>cue)&&cue&&!shots_.contains(cue));
                const Rule* owner=nullptr;
                for(auto& rule:rules)if(rule.stages.contains(cue)){
                    check(owner==nullptr);
                    owner=&rule;
                }
                check(owner!=nullptr);
                auto& shot=shots_[cue];
                check(bool(in>>shot.lead>>shot.release>>shot.tail>>n)&&n&&n<=256&&
                      shot.lead<=3600&&shot.release<=3600&&shot.tail<=3600&&
                      (!shot.tail||owner->cues.back()==cue));
                auto available=owner->stages.at(cue);
                // A continuous shot can release a prop it picked up several
                // pages earlier. Never borrow props from another scene.
                if(nextPage!=cue)props.clear();
                nextPage=0;
                while(n--){
                    std::string phase,op;
                    check(bool(in>>phase)&&(phase=="start"||phase=="close"));
                    const bool close=phase=="close";
                    auto& list=close?shot.close:shot.start;
                    const auto minimum=list.empty()?0:list.back().at;
                    using A=StageAction;
                    auto& a=list.emplace_back();
                    check(bool(in>>a.at>>op)&&a.at>=minimum&&
                          a.at<=(close?shot.tail:shot.lead+shot.release));
                    if(close&&!shot.tail)check(op=="shake-clear"||op=="cast-list");
                    auto vector=[&](scene::Vec3& p){
                        for(auto& v:p)check(bool(in>>v)&&std::isfinite(v)&&std::abs(v)<1e6);
                    };
                    auto duration=[&](bool snap=false){
                        check(bool(in>>a.duration)&&a.duration>=(snap?0:1)&&a.duration<=65535);
                    };
                    if(op=="timeline"){
                        check(!shot.continuous&&!close&&!a.at&&list.size()==1);
                        shot.continuous=true;
                        auto page=std::find(owner->cues.begin(),owner->cues.end(),cue);
                        check(page!=owner->cues.end());
                        if(++page!=owner->cues.end())nextPage=*page;
                        list.pop_back();
                    }else if(op=="cast-list"){
                        a.kind=A::CastList;
                        unsigned size=0;
                        check(shot.continuous&&bool(in>>size)&&size<=256);
                        while(size--){
                            uint32_t id;
                            check(bool(in>>id)&&(id&65535)&&id<0x1000000&&
                                  (a.cast.empty()||id>a.cast.back()));
                            a.cast.push_back(id);
                        }
                    }else if(op=="wait-text"){
                        a.kind=A::WaitText;
                        check(shot.continuous&&!close&&a.at>=shot.lead&&bool(in>>a.timeout>>a.period)&&
                              a.period&&a.timeout&&a.timeout<=3600&&a.timeout%a.period==0);
                    }else if(op=="sound"||op=="sound-actor"||op=="music"||op=="music-stop"||op=="field-music"){
                        a.kind=A::Audio;
                        auto& s=a.audio;
                        if(op=="sound"){
                            s.op=StageAudio::Effect;
                            check(bool(in>>s.source>>s.id>>s.gain>>s.pan)&&s.gain<=127&&s.pan<=127);
                        }else if(op=="sound-actor"){
                            s.op=StageAudio::Effect;
                            check(bool(in>>s.source>>s.id>>s.gain>>s.actor)&&s.gain<=127&&available.contains(s.actor));
                        }else if(op=="music"){
                            s.op=StageAudio::Music;
                            check(bool(in>>s.source>>s.id>>s.gain)&&s.source<3&&s.id<=65535&&s.gain<=32767);
                        }else if(op=="music-stop"){
                            s.op=StageAudio::Stop;
                            check(bool(in>>s.source>>s.fade)&&s.source<3&&s.fade<=65535);
                        }else s.op=StageAudio::ResumeField;
                    }else if(op=="shake"||op=="shake-clear"){
                        auto& v=a.vibration;
                        check(bool(in>>v.mask)&&v.mask>=1&&v.mask<=3);
                        if(op=="shake-clear")a.kind=A::ShakeClear;
                        else{
                            a.kind=A::Shake;
                            check(bool(in>>v.attr>>v.lifetime>>v.frequency>>v.frequencyDelta
                                         >>v.amplitude>>v.amplitudeDelta>>v.noise>>v.probability)&&v.valid());
                        }
                    }else if(op=="screen"){
                        a.kind=A::Screen;duration(true);
                        check(shot.continuous&&bool(in>>a.replace));
                    }else if(op=="camera-stop"){
                        check(shot.continuous);a.kind=A::CameraStop;
                    }else if(op=="cut"){
                        a.kind=A::Cut;vector(a.a);vector(a.b);check(a.a!=a.b);
                    }else if(op=="lens"){
                        a.kind=A::Lens;
                        check(bool(in>>a.model>>a.replace)&&a.model<=5);
                        vector(a.a);
                        check(a.a[1]>=0&&a.a[1]<=65535);
                    }else if(op=="wall"){
                        a.kind=A::Wall;
                        check(bool(in>>a.path>>a.replace)&&a.path.starts_with("Map/")&&a.path.size()<160);
                    }else if(op=="camera"){
                        a.kind=A::Camera;vector(a.a);vector(a.b);
                        check(a.a!=a.b&&bool(in>>a.scale>>a.zoom)&&a.scale>0&&a.scale<16&&a.zoom>0&&a.zoom<16);
                    }else if(op=="rail")a.kind=A::Rail;
                    else if(op=="backdrop"){
                        a.kind=A::Backdrop;check(bool(in>>a.model)&&a.model&&a.model<1000);
                    }else if(op=="apron"){
                        a.kind=A::Apron;
                        unsigned size=0;
                        check(shot.continuous&&!close&&!a.at&&bool(in>>a.model>>size)&&
                              a.model&&a.model<1000&&size&&size<=4096);
                        a.apron.resize(size);
                        for(auto& face:a.apron)for(auto& p:face)vector(p);
                    }
                    else if(op=="aim"||op=="eye"){a.kind=op=="eye"?A::Eye:A::Aim;vector(a.a);vector(a.b);duration();}
                    else if(op=="wait-camera")a.kind=A::WaitCamera;
                    else if(op=="pan"||op=="look"||op=="pan-linear"||op=="look-linear"){
                        a.kind=op.starts_with("pan")?A::Pan:A::Look;
                        a.linear=op.ends_with("-linear");duration();vector(a.b);
                    }else{
                        check(bool(in>>a.actor)&&(a.actor&65535)&&a.actor<0x1000000);
                        if(op=="show"){
                            a.kind=A::Show;
                            check(bool(in>>a.model)&&a.model&&a.model<=255&&!owner->stages.at(cue).contains(a.actor));
                            if(shot.continuous)check(props.try_emplace(a.actor,a.model).first->second==a.model);
                            available.try_emplace(a.actor);
                            continue;
                        }
                        if(shot.continuous&&props.contains(a.actor)){
                            check(op=="attach"||op=="detach"||op=="place"||op=="rotate"||op=="turn"||op=="visible"||
                                  op=="fade"||op=="grow"||op=="wait-turn"||op=="clip"||op=="tether"||op=="floor"||op=="move-point"||
                                  op=="state"||op=="state-blend"||op=="route"||op=="stop-route"||op=="wait-path"||op=="wait-motion");
                            available.try_emplace(a.actor);
                        }
                        check(available.contains(a.actor));
                        if(op=="place"){a.kind=A::Place;duration(true);vector(a.b);}
                        else if(op=="rotate"){a.kind=A::Rotate;vector(a.a);}
                        else if(op=="visible"){
                            a.kind=A::Visible;
                            check(shot.continuous&&bool(in>>a.replace));
                        }else if(op=="expression"){
                            a.kind=A::Expression;
                            auto& f=a.facial;
                            check(shot.continuous&&bool(in>>f.preset>>f.blink>>f.mouth>>a.speed)&&
                                  f.preset<=255&&(f.blink<=7||f.blink==255)&&(f.mouth<=22||f.mouth==255)&&
                                  a.speed>=0&&a.speed<=255);
                        }else if(op=="eye_target"){
                            a.kind=A::EyeTarget;
                            check(shot.continuous&&bool(in>>a.a[0]>>a.a[1]>>a.speed)&&
                                  std::abs(a.a[0])<=100&&std::abs(a.a[1])<=100&&a.speed>=0&&a.speed<=65535);
                        }else if(op=="eye_track"||op=="eye_resume"){
                            check(shot.continuous);
                            a.kind=op=="eye_track"?A::EyeTrack:A::EyeResume;
                        }else if(op=="gaze"){
                            a.kind=A::Gaze;
                            check(bool(in>>a.model>>a.a[0]>>a.a[1])&&(!a.model||available.contains(a.model))&&
                                  std::abs(a.a[0])<=6.284f&&std::abs(a.a[1])<=6.284f);
                            duration();check(bool(in>>a.replace));
                        }else if(op=="turn-to"){
                            a.kind=A::TurnTo;
                            check(bool(in>>a.model>>a.speed>>a.blend)&&available.contains(a.model)&&a.model!=a.actor&&
                                  a.speed>0&&a.speed<=3.1415927f&&a.blend>=0&&a.blend<=65535);
                            duration();
                        }else if(op=="head"){
                            a.kind=A::Head;
                            check(bool(in>>a.a[0]>>a.a[1])&&std::abs(a.a[0])<=6.284f&&std::abs(a.a[1])<=6.284f);
                        }else if(op=="face"){
                            a.kind=A::Face;
                            check(bool(in>>a.model)&&available.contains(a.model));
                        }else if(op=="turn-rate"){
                            a.kind=A::TurnRate;
                            check(bool(in>>a.speed)&&a.speed>0&&a.speed<=3.141592654f);
                        }else if(op=="turn"){
                            a.kind=A::Turn;
                            check(bool(in>>a.speed>>a.blend)&&a.speed>0&&a.speed<=3.141592654f&&a.blend>=0&&a.blend<=65535);
                            check(bool(in>>a.a[1])&&std::abs(a.a[1])<=6.284f);
                        }else if(op=="state"||op=="state-blend"){
                            a.kind=op=="state"?A::State:A::StateBlend;
                            check(bool(in>>a.path>>a.model>>a.replace>>a.travel>>a.turn)&&(a.model==1||a.model==3)&&
                                  a.path.starts_with("cast/"+std::to_string(a.actor)+"/")&&a.path.size()<128);
                            if(a.kind==A::StateBlend)check(bool(in>>a.blend)&&a.blend>=0&&a.blend<=65535);
                        }else if(op=="floor"){
                            a.kind=A::Floor;
                            check(shot.continuous&&bool(in>>a.replace));
                        }else if(op=="tether"){
                            a.kind=A::Tether;
                            unsigned mode=0;
                            check(shot.continuous&&props.contains(a.actor)&&
                                  bool(in>>a.model>>mode>>a.scale>>a.speed)&&a.model!=a.actor&&
                                  props.contains(a.model)&&a.scale>0&&a.scale<1e6f&&
                                  ((mode==2&&a.speed==1)||(mode==4&&a.speed>0&&a.speed<=1)));
                            a.turn=mode==2;
                        }else if(op=="move-point"){
                            a.kind=A::MovePoint;
                            check(shot.continuous&&bool(in>>a.speed)&&a.speed>=1&&a.speed<=65.535f);
                            vector(a.b);
                        }else if(op=="route"){
                            a.kind=A::Route;
                            check(bool(in>>a.path)&&a.path.starts_with("field/")&&a.path.size()<128);
                        }else if(op=="stop-route")a.kind=A::StopRoute;
                        else if(op=="wait-motion")a.kind=A::WaitMotion;
                        else if(op=="wait-turn")a.kind=A::WaitTurn;
                        else if(op=="wait-path")a.kind=A::WaitPath;
                        else if(op=="grow"){a.kind=A::Grow;duration();vector(a.a);vector(a.b);}
                        else if(op=="fade"){
                            a.kind=A::Fade;duration();
                            check(bool(in>>a.first>>a.last)&&a.first>=0&&a.first<=1&&a.last>=0&&a.last<=1);
                        }else if(op=="attach"){
                            a.kind=A::Attach;
                            check(bool(in>>a.path)&&a.path.starts_with("Actor/")&&a.path.size()<160);
                        }else if(op=="detach"){
                            check(props.contains(a.actor)||owner->stages.at(cue).contains(a.actor));
                            a.kind=A::Detach;
                        }else if(op=="wait")a.kind=A::Wait;
                        else{
                            check((op=="clip"||op=="idle")&&bool(in>>a.path>>a.replace)&&
                                  a.path.starts_with("cast/"+std::to_string(a.actor)+"/")&&a.path.size()<128);
                            a.kind=op=="clip"?A::Clip:A::Idle;
                            if(a.kind==A::Clip)
                                check(bool(in>>a.repeats>>a.travel>>a.turn>>a.first>>a.last>>a.speed>>a.blend)
                                      &&a.repeats>=-1&&a.repeats<=65535&&a.first>=0&&a.first<=65535&&a.last>=0&&a.last<=65535
                                      &&a.speed>0&&a.speed<=1000&&a.blend>=0&&a.blend<=65535);
                        }
                    }
                }
            }
            cueGates_.clear();
            if(in>>tag){
                check(tag=="RADIATA_FIELD_BRANCH_CUES_V1"&&bool(in>>count)&&count<=512);
                while(count--){
                    unsigned cue,flag,expected;
                    check(bool(in>>cue>>flag>>expected)&&valid(flag)&&expected<=1&&
                          cueGates_.emplace(cue,std::pair{flag,expected!=0}).second);
                    unsigned owners=0;
                    for(auto& r:rules)if(std::find(r.cues.begin(),r.cues.end(),cue)!=r.cues.end()){
                        check(r.cues.front()!=cue&&r.cues.back()!=cue);
                        ++owners;
                    }
                    check(owners==1);
                }
                check(bool(in>>tag>>count)&&tag=="RADIATA_FIELD_HANDOFFS_V1"&&count<=128);
                while(count--){
                    unsigned cue;
                    check(bool(in>>cue)&&cue);
                    auto it=std::find_if(rules.begin(),rules.end(),[&](const Rule& r){return r.cues.front()==cue;});
                    check(it!=rules.end()&&!it->pose&&!it->transfer&&!it->battle);
                    auto& p=it->pose.emplace();
                    for(auto& v:p.position)check(bool(in>>v)&&std::isfinite(v));
                    check(bool(in>>p.yaw)&&std::isfinite(p.yaw));
                }
                if(in>>tag){
                    check(tag=="RADIATA_FIELD_CLOCKS_V1"&&bool(in>>count)&&count<=128);
                    std::set<unsigned> clocks;
                    while(count--){
                        unsigned cue,hour;
                        int running;
                        check(bool(in>>cue>>hour>>running)&&cue&&clocks.insert(cue).second&&
                              (hour<24||hour==254||hour==255)&&running>=-1&&running<=1&&
                              (hour!=255||running!=-1));
                        auto it=std::find_if(rules.begin(),rules.end(),[&](const Rule& r){return r.cues.front()==cue;});
                        check(it!=rules.end()&&(it->event?it->hour==hour:it->hour==255));
                        it->hour=hour;
                        if(running>=0)it->clockRunning=bool(running);
                    }
                    if(in>>tag){
                        check(tag=="RADIATA_FIELD_RESUMES_V1"&&bool(in>>count)&&count<=128);
                        while(count--){
                            unsigned cue,map,file,script;
                            check(bool(in>>cue>>map>>file>>script)&&file==800&&script==5);
                            auto it=std::find_if(rules.begin(),rules.end(),[&](const Rule& r){return r.cues.front()==cue;});
                            check(it!=rules.end()&&it->transfer&&it->transfer->map==map&&!it->wakeOnArrival);
                            it->wakeOnArrival=true;
                        }
                        check(!(in>>tag));
                    }
                }
            }
        }
        rules_=std::move(rules);
    }
    const Shot* shot(uint32_t cue)const{
        auto i=shots_.find(cue);
        return i==shots_.end()?nullptr:&i->second;
    }
    uint32_t nextScore(const FieldProgress& state,bool closing,size_t step)const{
        if(!current_)return 0;
        const auto& cues=rules_[*current_].cues;
        for(auto i=index_;i<cues.size();++i){
            if(i!=index_&&!allowed(cues[i],state))continue;
            const auto* page=shot(cues[i]);
            if(!page)continue;
            for(bool tail:{false,true}){
                if(i==index_&&closing&&!tail)continue;
                const auto& list=tail?page->close:page->start;
                for(size_t j=(i==index_&&closing==tail)?step:0;j<list.size();++j){
                    const auto& action=list[j];
                    if(action.kind==StageAction::Audio&&action.audio.op==StageAudio::Music)return action.audio.id;
                }
            }
        }
        return 0;
    }
    const Blocking& stage(uint32_t cue)const{
        static const Blocking empty;
        if(cue)for(const auto& rule:rules_){
            const auto it=rule.stages.find(cue);
            if(it!=rule.stages.end())return it->second;
        }
        return empty;
    }
    static uint32_t fixture(uint32_t id,bool closing){return 0x10000+2*id+uint32_t(closing);}
    uint32_t witness(uint32_t map,uint32_t contact,uint32_t duty)const{
        auto it=witnesses_.find({map,contact});
        return it==witnesses_.end()||!duty||it->second.second==duty?0:it->second.first;
    }
    std::optional<float> face(uint32_t map,uint32_t contact)const{
        const auto it=faces_.find({map,contact});
        if(it==faces_.end())return {};
        return it->second;
    }
    bool active()const{return current_.has_value()||pendingBattle_.has_value();}
    bool scriptedRoom()const{
        return current_&&rules_[*current_].event&&rules_[*current_].transfer&&
            shots_.contains(rules_[*current_].cues.front())&&shots_.at(rules_[*current_].cues.front()).continuous;
    }
    // A cue can belong to a resident, a door, or a staged event. Only the
    // active event owns a skip. Include the short arrival/wake transfers,
    // but never answer a question or interrupt a door's spoken invitation.
    bool skippable(uint32_t cue)const{
        if(!current_||choosing_||inventoryFull_)return false;
        const auto& r=rules_[*current_];
        return !r.actor&&!r.targets[0]&&index_<r.cues.size()&&r.cues[index_]==cue&&
               (r.stages.contains(cue)||(r.event&&r.transfer));
    }
    // Visit the remaining authored pages without starting their dialogue.
    // The caller then uses advance() for the final page, so flags, rewards,
    // roster changes, transfers and battle ownership have just one writer.
    template<class Visit> void seekEnd(uint32_t cue,const FieldProgress& state,Visit visit){
        if(!skippable(cue))throw std::logic_error("No skippable field event");
        const auto& r=rules_[*current_];
        visit(cue);
        for(size_t i=index_+1;i<r.cues.size();++i){
            if(!allowed(r.cues[i],state))continue;
            index_=i;
            visit(r.cues[i]);
        }
    }
    bool transferring()const{return transfer_.has_value();}
    bool walkTrigger(uint32_t map,uint32_t contact)const{
        if(contact<256||contact>=65536)return false;
        for(const auto& r:rules_)
            if(r.map==map&&r.contact==contact&&!r.actor&&(r.battle||r.event))return true;
        return false;
    }
    // Enumerating a script's combat definitions never activates the
    // owning rule, consumes a quest flag or follows its continuation.
    std::vector<RoadEncounter> formations()const{
        std::vector<RoadEncounter> result;
        for(const auto& rule:rules_)if(rule.battle)result.push_back(*rule.battle);
        return result;
    }
    const RoadEncounter* battle()const{
        return pendingBattle_?&*rules_.at(*pendingBattle_).battle:nullptr;
    }
    uint32_t resolveBattle(bool victory,FieldProgress& state){
        if(!pendingBattle_)return 0;
        const auto label=battle()->formation;
        pendingBattle_.reset();
        return victory?match(0,label,0,state):0;
    }
    bool choosing()const{return choosing_;}
    std::array<std::string,2> options()const{
        return choosing_?rules_.at(*current_).labels:std::array<std::string,2>{};
    }
    uint32_t trigger(uint32_t map,uint32_t contact,FieldProgress& state){
        if(contact==UINT32_MAX&&timer_&&state.counters.contains(startDay)&&!due(state,true))return 0;
        return match(map,contact,0,state);
    }
    // Scheduler dispatch and the inn both run the same departure program.
    // The elapsed day count, not total playtime or frame ticks, survives
    // a save, crossing New Year, and fast-forwarding to morning.
    uint32_t poll(const FieldProgress& state){
        if(active()||!due(state,false))return 0;
        for(size_t i=0;i<rules_.size();++i){
            const auto& r=rules_[i];
            if(r.contact==UINT32_MAX&&enabled(state,r.guard)){
                current_=i;
                index_=0;
                return r.cues.front();
            }
        }
        return 0;
    }
    void restoreIntroductions(FieldProgress& state)const{
        // Preserve read (2) and unread (1) independently of the active party.
        // Old saves retain clear writes for both initial mission milestones.
        for(auto flag:friendMilestones_)
            if(!state.counters.contains(FieldProgress::storyKey(flag)))return;
        for(auto actor:friends_)state.counters.try_emplace(0x48000000u|actor,1u);
    }
    uint32_t interact(uint32_t actor,uint32_t map,FieldProgress& state){
        if(auto hello=greetings_.find(actor);hello!=greetings_.end()){
            // The ordinary duty owns rest and first introductions, including
            // when a previous task-5 reaction has already marked the NPC met.
            const auto met=state.counters.find(0x50000000u|hello->second.sequence);
            if(met==state.counters.end()||!met->second)return 0;
            const auto now=gameSeconds(state)%86400;
            for(const auto& [begin,end]:hello->second.offDuty)
                if(now>=begin&&now<end)return 0;
        }
        return actor?match(map,0,actor,state):0;
    }
    uint32_t answer(bool first,FieldProgress& state){
        if(!choosing_)return 0;
        const auto label=rules_.at(*current_).targets[first?0:1];
        choosing_=false;
        current_.reset();
        return match(0,label,0,state);
    }
private:
    bool due(const FieldProgress& state,bool sleep)const{
        if(!timer_||!enabled(state,timer_))return false;
        const auto i=state.counters.find(startDay);
        if(i==state.counters.end())return false;
        const auto elapsed=(uint32_t(state.clock[0])+365-i->second%365)%365;
        const auto now=uint32_t((state.clock[1]*60+state.clock[2])*60+state.clock[3]);
        return elapsed>=days_&&(sleep||(now>=begins_&&now<=ends_));
    }
    uint32_t match(uint32_t map,uint32_t contact,uint32_t actor,const FieldProgress& state){
        if(active()||pendingNotice())return 0;
        const auto* reset=expired(actor,state);
        const auto now=uint32_t((state.clock[1]*60+state.clock[2])*60+state.clock[3]);
        for(size_t i=0;i<rules_.size();++i){
            const auto& r=rules_[i];
            if(r.map!=map||r.contact!=contact||r.actor!=actor||now<r.start||now>=r.end)continue;
            if(r.guard&&!enabled(state,r.guard))continue;
            bool passed=true;
            for(auto [flag,value]:r.tests){
                const bool set=(!reset||!reset->latches.contains(flag))&&enabled(state,flag);
                if(set!=bool(value)){passed=false;break;}
            }
            if(!passed)continue;
            // Task 0 disables first-visit dispatch during a scripted reload.
            if(r.guard&&!contact&&r.guard!=continuation&&enabled(state,220))continue;
            current_=i;
            index_=0;
            return r.cues.front();
        }
        return 0;
    }
    bool allowed(uint32_t cue,const FieldProgress& state)const{
        const auto i=cueGates_.find(cue);
        return i==cueGates_.end()||enabled(state,i->second.first)==i->second.second;
    }
public:
    uint32_t advance(FieldProgress& state){
        if(!current_||choosing_)return 0;
        const auto& r=rules_[*current_];
        if(inventoryFull_){
            inventoryFull_=false;
            current_.reset();
            return 0;
        }
        while(++index_<r.cues.size())if(allowed(r.cues[index_],state))return r.cues[index_];
        if(r.targets[0]){
            choosing_=true;
            return 0;
        }
        // Old mission saves predating the full gate journal have bit 240
        // only. Restore the gate invariants before clearing that milestone;
        // never overwrite an explicit zero or an existing rule's writes.
        if(r.guard==240){
            for(uint32_t flag:{4533u,4538u,4754u})state.counters.try_emplace(key(flag),1u);
        }
        // Failed targeting and partial conversations never spend the timer.
        // Reset only this actor's count, then apply the selected page's write.
        if(cooldowns_.contains(r.actor)){
            if(auto reset=expired(r.actor,state))
                for(auto flag:reset->latches)state.counters.erase(flag);
            state.counters[talkStamp+r.actor]=gameSeconds(state);
        }
        for(const auto& [flag,value]:r.writes)state.counters[key(flag)]=value;
        if(timer_&&r.writes.contains(timer_)){
            if(r.writes.at(timer_))state.counters[startDay]=uint32_t(state.clock[0]);
            else state.counters.erase(startDay);
        }
        if(r.item){
            auto& quantity=state.inventory[r.item];
            const bool fits=freeSpace?freeSpace(r.item)!=0:quantity<99;
            if(!fits&&r.full){
                state.counters[key(retry_)]=1;
                inventoryFull_=true;
                return r.full;
            }
            // A quest item awarded by the common result task has no
            // resident retry page. Never overflow it or set another job’s retry.
            if(fits){
                ++quantity;
                item_=r.item;
            }
        }
        // 255: no write. 254: C5 FF:FF restamps current HH:MM at
        // whole-minute precision, even if the hour didn't change.
        if(r.hour<24)state.clock={state.clock[0],int(r.hour),0,0,0};
        else if(r.hour==254)state.clock[3]=state.clock[4]=0;
        if(r.clockRunning)state.setClockRunning(*r.clockRunning);
        // Stamp the report's packed countdown on the outgoing date.
        // The 800/5 wake can change that date in the next field bundle.
        if(r.wakeOnArrival)state.counters[FieldProgress::calendarDay]=uint32_t(state.clock[0]);
        transfer_=r.transfer;
        wakeOnArrival_=r.wakeOnArrival;
        pose_=r.pose;
        party_=r.party;
        notices_=r.notices;
        noticeIndex_=0;
        shifts_=r.shifts;
        if(r.battle)pendingBattle_=current_;
        current_.reset();
        return 0;
    }
    auto takeTransfer(){return std::exchange(transfer_,std::nullopt);}
    bool takeWake(){return std::exchange(wakeOnArrival_,false);}
    uint32_t takeItem(){return std::exchange(item_,0u);}
    auto takePose(){return std::exchange(pose_,std::nullopt);}
    // Window 20 finishes after the transfer, before roster/schedule changes.
    uint32_t pendingNotice()const{return noticeIndex_<notices_.size()?notices_[noticeIndex_]:0;}
    void closeNotice(){if(pendingNotice())++noticeIndex_;}
    std::optional<Party> takeParty(){
        if(pendingNotice())return {};
        return std::exchange(party_,std::nullopt);
    }
    Schedules takeSchedules(){
        if(pendingNotice())return {};
        return std::exchange(shifts_,Schedules{});
    }
};
}
