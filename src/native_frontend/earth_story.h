#pragma once
#include "asset_profiles.h"
#include "field_save.h"
#include "road_encounter.h"
#include <cmath>
#include <fstream>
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
    struct StageAudio {
        enum Op {Effect,Music,Stop,ResumeField} op=Effect;
        uint32_t source=0,id=0,gain=0,pan=64,fade=0;
    };
    // Commands are relative to a shot's first frame or to the end of its
    // dialogue. Neither advancing the text nor saving rewrites the clock.
    struct StageAction {
        enum Kind {Camera,Rail,Aim,Pan,Look,Clip,Idle,Show,Place,Rotate,Attach,Detach,Audio,Fade,Grow,Wait,
                   Cut,Lens,Wall,Head,Face,TurnRate,Turn,Route,State,WaitMotion,WaitPath,WaitTurn,WaitText} kind;
        uint32_t at=0,actor=0,model=0;
        uint32_t timeout=0,period=0;
        std::string path;
        StageAudio audio;
        scene::Vec3 a{},b{};
        float duration=0,scale=1,zoom=1;
        float first=0,last=0,speed=1,blend=0;
        int repeats=0;
        bool replace=false,travel=false,turn=false;
    };
    struct Shot {
        uint32_t lead=0,release=0,tail=0;
        bool continuous=false;
        std::vector<StageAction> start,close;
    };
private:
    std::map<uint32_t,Shot> shots_;
    using Schedules=std::map<uint32_t,std::pair<uint32_t,uint32_t>>;
    using Party=std::vector<uint32_t>;
    using Blocking=std::map<uint32_t,scene::FieldEntry>;
    struct Rule {
        uint32_t map=0,contact=0,guard=0,event=0,hour=255;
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
    std::map<std::pair<uint32_t,uint32_t>,float> faces_;
    std::map<std::pair<uint32_t,uint32_t>,std::pair<uint32_t,uint32_t>> witnesses_;
    std::optional<size_t> current_;
    std::optional<size_t> pendingBattle_;
    size_t index_=0;
    std::optional<scene::FieldExit> transfer_;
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
        check(bool(in>>tag>>timer_>>days_>>begins_>>ends_)&&tag=="RADIATA_FIELD_TIMER_V1"
                &&valid(timer_)&&days_>0&&days_<365&&begins_<ends_&&ends_<86400);
        check(bool(in>>tag>>count)&&tag=="RADIATA_FIELD_STAGE_V1"&&count<=1024);
        for(uint32_t i=0;i<count;++i){
            uint32_t cue,n;
            check(bool(in>>cue>>n)&&n&&n<=32);
            Rule* target=nullptr;
            for(auto& rule:rules)for(auto id:rule.cues)if(id==cue){
                check(!target&&((rule.map&&rule.contact==0)||!rule.map)&&!rule.stages.contains(cue));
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
                for(auto& r:rules)if(r.map==map&&!r.actor&&!r.contact&&r.tests.contains(guard)&&r.tests.at(guard)){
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
                    check(bool(in>>phase)&&(phase=="start"||(phase=="close"&&shot.tail)));
                    const bool close=phase=="close";
                    auto& list=close?shot.close:shot.start;
                    const auto minimum=list.empty()?0:list.back().at;
                    using A=StageAction;
                    auto& a=list.emplace_back();
                    check(bool(in>>a.at>>op)&&a.at>=minimum&&
                          a.at<=(close?shot.tail:shot.lead+shot.release));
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
                    }else if(op=="wait-text"){
                        a.kind=A::WaitText;
                        check(shot.continuous&&!close&&a.at>=shot.lead&&bool(in>>a.timeout>>a.period)&&
                              a.period&&a.timeout&&a.timeout<=3600&&a.timeout%a.period==0);
                    }else if(op=="sound"||op=="music"||op=="music-stop"||op=="field-music"){
                        a.kind=A::Audio;
                        auto& s=a.audio;
                        if(op=="sound"){
                            s.op=StageAudio::Effect;
                            check(bool(in>>s.source>>s.id>>s.gain>>s.pan)&&s.gain<=127&&s.pan<=127);
                        }else if(op=="music"){
                            s.op=StageAudio::Music;
                            check(bool(in>>s.source>>s.id>>s.gain)&&s.source<3&&s.id<=65535&&s.gain<=32767);
                        }else if(op=="music-stop"){
                            s.op=StageAudio::Stop;
                            check(bool(in>>s.source>>s.fade)&&s.source<3&&s.fade<=65535);
                        }else s.op=StageAudio::ResumeField;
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
                    else if(op=="aim"){a.kind=A::Aim;vector(a.a);vector(a.b);duration();}
                    else if(op=="pan"||op=="look"){
                        a.kind=op=="pan"?A::Pan:A::Look;duration();vector(a.b);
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
                            check(op=="attach"||op=="detach"||op=="place"||op=="rotate"||op=="turn"||
                                  op=="fade"||op=="grow"||op=="wait-turn");
                            available.try_emplace(a.actor);
                        }
                        check(available.contains(a.actor));
                        if(op=="place"){a.kind=A::Place;duration(true);vector(a.b);}
                        else if(op=="rotate"){a.kind=A::Rotate;vector(a.a);}
                        else if(op=="head"){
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
                        }else if(op=="state"){
                            a.kind=A::State;
                            check(bool(in>>a.path>>a.model>>a.replace>>a.travel>>a.turn)&&(a.model==1||a.model==3)&&
                                  a.path.starts_with("cast/"+std::to_string(a.actor)+"/")&&a.path.size()<128);
                        }else if(op=="route"){
                            a.kind=A::Route;
                            check(bool(in>>a.path)&&a.path.starts_with("field/")&&a.path.size()<128);
                        }else if(op=="wait-motion")a.kind=A::WaitMotion;
                        else if(op=="wait-turn")a.kind=A::WaitTurn;
                        else if(op=="wait-path")a.kind=A::WaitPath;
                        else if(op=="grow"){a.kind=A::Grow;duration();vector(a.a);vector(a.b);}
                        else if(op=="fade"){
                            a.kind=A::Fade;duration();
                            check(bool(in>>a.first>>a.last)&&a.first>=0&&a.last<=1&&a.first<=a.last);
                        }else if(op=="attach"){
                            a.kind=A::Attach;
                            check(bool(in>>a.path)&&a.path.starts_with("Actor/")&&a.path.size()<160);
                        }else if(op=="detach"){
                            check(props.contains(a.actor));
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
            check(!(in>>tag));
        }
        rules_=std::move(rules);
    }
    const Shot* shot(uint32_t cue)const{
        auto i=shots_.find(cue);
        return i==shots_.end()?nullptr:&i->second;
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
    bool transferring()const{return transfer_.has_value();}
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
    uint32_t interact(uint32_t actor,uint32_t map,FieldProgress& state){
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
public:
    uint32_t advance(FieldProgress& state){
        if(!current_||choosing_)return 0;
        const auto& r=rules_[*current_];
        if(inventoryFull_){
            inventoryFull_=false;
            current_.reset();
            return 0;
        }
        if(++index_<r.cues.size())return r.cues[index_];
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
            if(quantity>=99&&r.full){
                state.counters[key(retry_)]=1;
                inventoryFull_=true;
                return r.full;
            }
            // A quest item awarded by the common result task has no
            // resident retry page. Never overflow it or set another job’s retry.
            if(quantity<99){
                ++quantity;
                item_=r.item;
            }
        }
        // 255: no write. 254: C5 FF:FF restamps current HH:MM at
        // whole-minute precision, even if the hour didn't change.
        if(r.hour<24)state.clock={state.clock[0],int(r.hour),0,0,0};
        else if(r.hour==254)state.clock[3]=state.clock[4]=0;
        transfer_=r.transfer;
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
