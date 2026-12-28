#include "training_player.h"
#include "world_materials.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>

namespace radiata::frontend {
namespace {
using namespace PadButton;
using Op=LessonProgram::Op;
using Point=scene::Vec3;
float range(Point a,Point b){return std::hypot(a[0]-b[0],a[2]-b[2]);}
float angle(Point a,Point b){return std::atan2(b[0]-a[0],b[2]-a[2]);}
float turn(float a,float b){return std::remainder(b-a,6.2831853f);}
Point blend(Point a,Point b,float f){for(int k=0;k<3;++k)a[k]+=(b[k]-a[k])*f;return a;}
gpu::TextureAssets load(const AssetProfiles& a,const std::string& name){
    return gpu::TextureAssets(a.resolve("Config/"+name+".txt").path,[&a](const auto& p){
        const auto f=a.resolve(p);return gpu::TextureAssets::File{f.path,f.original};
    });
}
scene::Scene arena(const AssetProfiles& a){
    scene::Scene world(a.resolve("Scenes/Training/scene.rscene").path);
    scene::enableOpaqueSubmeshDepth(world);return world;
}
void require(bool ok){if(!ok)throw std::runtime_error("Invalid training resource");}
}
bool TrainingPlayer::accepts(const BattleHandoff& h){return h.map==388&&h.script==5;}
TrainingPlayer::TrainingPlayer(const AssetProfiles& a,const std::filesystem::path& shader,
    std::shared_ptr<gpu::PresentationMailbox> mailbox,const BattleHandoff& h,FieldSave save,const GameSettings& settings,uint32_t targetSeed)
    :origin_(std::move(save)),data_(a),session_(data_),
    voices_(settings.get("voices")!=2),rng_(targetSeed),sound_(SceneAudio::load(a,"Config/training-audio.txt")),attacks_(a),
    vocals_(a,voices_),chain_(a,data_.actors[0].actor),
    world_(arena(a)),marker_(a,world_),order_(a,world_),effects_(a,world_,false),anim_(world_),equipment_(world_,anim_),faces_(world_),
    shadows_(world_,a.resolve("Config/training-shadows.txt").path),
    dynamics_(world_,a.resolve("Config/training-dynamics.txt").path),
    environment_(world_,a.resolve("Config/training-environment.txt").path),
    artwork_(load(a,"training-scene-textures")),ui_(load(a,"newgame-textures")),
    icons_(load(a,"training-icons")),items_(load(a,"field-items-textures")),
    panels_(load(a,"dialogue-window-textures")),paper_(load(a,"field-flag-textures")),
    renderer_(world_,artwork_,shader,640,448,std::move(mailbox)),
    font_(a.resolve("Config/dialogue-font.txt").path,ui_),camera_(world_.find("StoryCamera")){
    require(data_.matches(h));
    bindActorModels(a,"Config/training-models.txt",anim_);
    size_t bytes=0;
    bindActorMotions(a,"Config/training-cast-motions.txt",anim_,bytes);
    equipment_.load(a.resolve("Config/training-equipment.txt").path);
    anim_.aim().load(a.resolve("Config/training-aim.txt").path);
    faces_.resolver([this](const auto& id){return world_.nodes[anim_.poseOwner(world_.find(id))].name;});
    faces_.load(a.resolve("Config/training-faces.txt").path);
    for(int i=0;i<4;++i){
        auto& b=bodies_[i];const auto& s=data_.actors[i];
        b.node=world_.find("Actor/"+std::to_string(s.actor)+":"+std::to_string(s.variant));
        b.stats.hp=b.stats.stats.maxHp=s.health;
        if(i<2&&origin_.campaign.actors.contains(s.actor)){
            const auto& live=origin_.campaign.actors.at(s.actor);
            if(live.maxHp>0){
                b.stats.stats.maxHp=live.maxHp;
                b.stats.hp=std::clamp(live.hp,1,live.maxHp);
                b.stats.volty.meter=live.volty;
            }
        }
        anim_.selectModel(0,b.node,s.model);
        b.visible=i<2;
        anim_.enable(0,b.node,b.visible);
        if(b.visible)equipment_.show(0,b.node,1);
        else{
            const auto fx=world_.find("Actor/4014:"+std::to_string(s.variant));
            anim_.selectModel(0,fx,1);anim_.enable(0,fx,false);
        }
        clip(i,1);
    }
    reset(15,0);
    hud_=std::make_unique<CombatHud>(a,bodies_[0].stats);
    auto strings=[&](const char* file,const char* header,auto& rows){
        std::ifstream in(a.resolve(file).path);int n,id;std::string key;
        require(bool(in>>key>>n)&&key==header&&n>0&&n<=128);
        while(n--)require(bool(in>>id>>std::quoted(rows[id])));
        require(!(in>>key));
    };
    strings("Config/training-names.txt","RADIATA_COMBAT_NAMES_V1",names_);
    strings("Config/field-item-labels.txt","RADIATA_FIELD_ITEM_LABELS_V1",labels_);
    std::ifstream in(a.resolve("Config/field-item-data.txt").path);
    std::string key,description;unsigned n,id,category,flags;
    require(bool(in>>key>>n)&&key=="RADIATA_FIELD_ITEMS_V1"&&n<=1024);
    while(n--){
        require(bool(in>>id));auto& d=supplies_[id];
        require(bool(in>>category>>d.tile>>d.palette>>d.heal>>flags>>std::quoted(d.name)
                    >>std::quoted(key)>>std::quoted(description))&&d.tile<128&&d.palette<5);
    }
    std::ifstream layout(a.resolve("Config/training-layout.txt").path);
    unsigned count;
    require(bool(layout>>key>>n>>count)&&key=="RADIATA_TRAINING_LAYOUT_V1"&&n==2&&count<=4096);
    for(int i=0;i<2;++i){
        Point lens{};int actor,model;
        require(bool(layout>>actor>>model>>lens[0]>>lens[1]>>lens[2])&&actor==data_.actors[i].actor&&model==data_.actors[i].model);
        portraits_[i].bind(world_,bodies_[i].node,world_.nodes[bodies_[i].node].name+"/Model/"+std::to_string(model),lens);
    }
    while(count--){
        std::array<int,3> k;
        require(bool(layout>>k[0]>>k[1]>>k[2])&&!layouts_.contains(k));
        auto& info=layouts_[k];
        require(bool(layout>>info.mode>>info.nameY>>n)&&n==data_.pages(k[0],k[1]).at(k[2]).lines.size());
        info.lines.resize(n);
        for(auto& [x,y]:info.lines)require(bool(layout>>x>>y));
        require(bool(layout>>n)&&n<=64);info.expressions.resize(n);
        for(auto& [who,v]:info.expressions)require(bool(layout>>who>>v)&&who>=1&&who<=2&&v>=0&&v<=255);
    }
    std::ifstream counter(a.resolve("Config/training-counter.txt").path);
    require(bool(counter>>key>>parryWindow_>>protection_>>glow_)&&key=="RADIATA_TRAINING_COUNTER_V1"&&parryWindow_>0&&protection_>0&&glow_>0);
    require(bool(counter>>guardArc_)&&guardArc_>0&&guardArc_<3.15f);
    std::ifstream recovery(a.resolve("Config/training-recovery.txt").path);
    require(bool(recovery>>key>>recoverGoal_>>freezeGoal_>>stickScale_>>wobble_>>recoveryA_>>recoveryB_)&&
            key=="RADIATA_TRAINING_RECOVERY_V1"&&recoverGoal_>0&&freezeGoal_>0&&stickScale_>0);
    sound_->prepare(0,data_.music,25000);sound_->start(0);
    session_.pump([&](auto& cmd){apply(cmd);});pose();
}
void TrainingPlayer::sound(unsigned bank,unsigned cue){
    if(sound_->hasEffect(bank,cue))sound_->effect(bank,cue,112,64,0x10000000);
}
void TrainingPlayer::motion(int i,const std::string& key,bool loop,bool restart){
    auto& b=bodies_.at(i);
    if(!restart&&key==b.motion)return;
    scene::MotionRequest req;req.blend=b.motion.empty()?0.f:4.f;req.repeats=loop?-1:0;
    req.rootTranslation=!i&&!loop&&key.ends_with("/10")&&anim_.hasMotionTravel(key);
    anim_.requestMotion(double(tick_),key,req);b.motion=key;b.clipId=0;
}
void TrainingPlayer::clip(int i,int id,bool loop,bool restart){
    const auto& s=data_.actors.at(i);
    motion(i,"combat/"+std::to_string(s.identity())+"/3/"+std::to_string(s.slot)+"/"+std::to_string(id),loop,restart);
    bodies_[i].clipId=id;
}
void TrainingPlayer::reset(unsigned mask,int duration){
    for(int i=0;i<4;++i)if(mask&(1<<i)){
        auto& b=bodies_[i];const auto& s=data_.actors[i];
        b.reset=b.travel=duration;b.from=b.pos;b.fromYaw=b.yaw;
        b.stun=b.age=b.swing=b.wanderAge=0;
        if(!duration){b.pos=s.position;b.yaw=s.yaw;}
        clip(i,1);
    }
    locked_=false;
    orbit_=angle(data_.actors[0].position,data_.actors[1].position);
    guard_=false;counter_=0;command_.clear();
}
void TrainingPlayer::apply(const Instruction& cmd){
    auto [op,a,b,c,d]=cmd;
    switch(op){
    case Op::Camera:
        baseEye_=eye_;baseAim_=aim_;close_=d!=0;
        destEye_={float(a),float(b),float(c)};length_=tween_=d;break;
    case Op::Target:destAim_={float(a),float(b),float(c)};break;
    case Op::Health:{
        // A zero mask in the original lesson format addressed both trainees.
        const int targets=b?b:3;
        for(int i:{0,1})if(targets&(1<<i)){
            auto& live=bodies_[i].stats;
            live.hp=live.stats.maxHp*a/100;
        }
        break;}
    case Op::Charge:
        chargeTo_=a;charge_=b;
        if(!b)bodies_[0].stats.volty.meter=a;
        break;
    case Op::Give:
        require(supplies_.contains(a));item_=a;carrying_=true;sound(0,6);break;
    case Op::Reset:reset(a,b);break;
    case Op::Status:{
        auto& who=bodies_.at(a);
        who.status=b;clip(a,1,true,true);
        if(b==3||b==5||b==7||b==1)anim_.setMotionSpeed(double(tick_),who.node,b==1?.2f:0.f);
        break;}
    case Op::Spawn:{
        auto& who=bodies_.at(a);who.visible=b!=0;who.fade=c;who.appear=c;
        anim_.enable(double(tick_),who.node,true);
        const int variant=data_.actors.at(a).variant;
        const auto fx=world_.find("Actor/4014:"+std::to_string(variant));
        anim_.enable(double(tick_),fx,true,true);
        anim_.position(double(tick_),fx,{who.pos[0],who.pos[1]-30,who.pos[2]});
        anim_.playMotion(double(tick_),"cast/"+std::to_string(4014+(variant<<16))+"/1/event-1401/2");
        break;}
    case Op::Return:
        misses_=0;goal_=1;carrying_=false;reset(3,0);break;
    case Op::Practice:
        guard_=locked_=counterStrike_=false;charge_=delay_=hits_=counter_=0;
        backstep_={};
        effort_=0;previousStick_={};counterSafe_=flash_=0;shake_=0;
        goal_=bodies_[2].visible?2:1;
        if(session_.exercise()==Exercise::Order)goal_=c;
        command_.clear();
        for(auto& body:bodies_)body.swing=body.stun=body.age=body.wanderAge=0;
        if(session_.exercise()!=Exercise::Escape)for(int i:{0,1})clip(i,1);
        break;
    // SOUND waits for its embedded message marker. The page handler owns playback.
    case Op::Sound:require(sound_->hasEffect(a,b));break;
    default:break;
    }
}
void TrainingPlayer::finish(int result,int after){
    if(after){delay_=after;pending_=result;return;}
    std::cout<<"training_attempt kind="<<int(session_.exercise())<<" result="<<result<<" ticks="<<session_.age<<" hits="<<hits_<<'\n';
    session_.complete(result);
    bag_=Bag::Closed;
    for(int i=0;i<4;++i){
        auto& b=bodies_[i];b.swing=0;
        if(b.visible&&!b.stun)clip(i,1);
    }
    guard_=false;counter_=0;
}
void TrainingPlayer::contact(int attacker,int target,int damage){
    auto& actor=bodies_[target];
    actor.stun=16;actor.wanderAge=0;
    clip(target,24,false,true);
    actor.stats.hp=std::max(1,actor.stats.hp-damage);
    scene::CombatBattleEvent event;
    event.sequence=++hitsTotal_;event.target=target;event.attacker=attacker;
    event.damage=damage;event.targetHp=actor.stats.hp;
    hud_->contact(event,!target);
    auto hit=actor.pos;
    const float yaw=angle(actor.pos,bodies_[attacker].pos);
    hit[0]+=std::sin(yaw)*29;hit[1]-=85;hit[2]+=std::cos(yaw)*29;
    effects_.impactAt(tick_,hitsTotal_,hit,yaw);
    const auto& source=data_.actors.at(attacker);
    const auto swing=bodies_[attacker].swing;
    attacks_.hit(*sound_,source.actor,swing==2?source.alternate:attacker?25:chain_.normal(swing).clip);
}
void TrainingPlayer::startSwing(int i,int kind){
    auto& b=bodies_[i];
    b.swing=kind;b.connected=false;b.age=0;
    clip(i,kind==2?data_.actors.at(i).alternate:i?25:chain_.normal(kind).clip,false,true);
    if(i==0){
        if(kind==2)b.stats.volty.meter-=10;
        command_.clear();
    }
}
void TrainingPlayer::step(Body& who,float dir,float amount){
    auto next=who.pos;
    next[0]+=std::sin(dir)*amount;next[2]+=std::cos(dir)*amount;
    for(auto& b:bodies_)if(&b!=&who&&b.visible&&range(next,b.pos)<66){
        const float push=angle(b.pos,next);
        next[0]=b.pos[0]+66*std::sin(push);next[2]=b.pos[2]+66*std::cos(push);
    }
    auto r=range(next,{});if(r>560)next=blend({},next,560/r);
    who.pos=next;
}
void TrainingPlayer::wander(int i){
    auto& b=bodies_[i];
    if(!b.visible||b.stun||b.reset)return;
    const auto& rule=data_.wander;
    // The first interval is stationary. After each travel interval the
    // target returns to idle before rolling another independent heading.
    const int elapsed=++b.wanderAge-rule.idle;
    if(elapsed<=0)return;
    if(elapsed==1){
        b.heading=std::uniform_int_distribution<int>(0,rule.headings-1)(rng_)*.01745329252f;
        clip(i,2,false);
    }
    if(elapsed>rule.travel+1){
        b.wanderAge=0;
        clip(i,5,false);
        return;
    }
    b.yaw+=std::clamp(turn(b.yaw,b.heading),-rule.turnRate,rule.turnRate);
    if(b.clipId==2&&!anim_.motionComplete(b.node,double(tick_)))return;
    if(b.clipId!=3)clip(i,3);
    const float stride=anim_.planarStride(b.motion);
    require(stride>0);
    auto before=b.pos;
    step(b,b.yaw,stride*rule.speed);
    const float rate=std::min(4.f,range(before,b.pos)/stride);
    if(anim_.motionSpeed(b.node)!=rate)anim_.setMotionSpeed(double(tick_),b.node,rate);
}
void TrainingPlayer::practice(BattleInputFrame input){
    auto& p=bodies_[0];auto& trainer=bodies_[1];
    auto kind=session_.exercise();
    const auto [op,unused,limit,goal,wait]=session_.current();
    if(delay_){if(!--delay_)finish(pending_);return;}
    if(kind==Exercise::Escape){
        const auto s=input.movement;
        const float amount=90*stickScale_*std::hypot(s.x-previousStick_.x,s.y-previousStick_.y)
            +float(bool(input.pressed&recoveryA_))+float(bool(input.pressed&recoveryB_));
        effort_+=amount;previousStick_=s;
        if(amount>wobble_)shake_=6;
        if(effort_>=recoverGoal_)return finish(0);
        if(session_.age>=limit)finish(2);
        return;
    }
    if(limit&&session_.age>=limit+wait)return finish(kind==Exercise::Attack&&hits_?0:2);
    if(kind==Exercise::Item)return;
    if(p.reset||trainer.reset){--session_.age;return;}
    for(int i:{2,3})wander(i);
    const bool defend=kind==Exercise::Guard||kind==Exercise::Counter;
    if(kind==Exercise::Order&&session_.age==wait){sound(0,1);goal_=goal;}
    if(!p.swing&&!command_.pending()){
        if(input.pressed&R1)locked_=!locked_;
        if(input.pressed&R3)locked_=!locked_;
        if(!locked_){
            orbit_+=input.camera.x*.036f;
            if(input.pressed&(Left|Right)&&input.movement.x==0)orbit_+=.08f;
        }
    }
    const auto move=input.movement;
    const float magnitude=std::min(1.f,std::hypot(move.x,move.y));
    const float yaw=orbit_+std::atan2(move.x,-move.y);
    if(p.clipId==10){
        const auto next=anim_.localPosition(p.node,double(tick_));
        const float travel=range(p.pos,next);
        if(travel>0)step(p,angle(p.pos,next),travel);
        if(anim_.motionComplete(p.node,double(tick_)))clip(0,1);
    }
    if(backstep_.advance(input)&&!p.swing&&p.clipId!=10){
        command_.clear();
        p.yaw=angle(p.pos,bodies_[goal_].pos);
        clip(0,10,false,true);
    }
    const bool stepping=p.clipId==10;
    guard_=defend&&!p.swing&&!stepping&&bool(input.held&Cross);
    if(!stepping&&!p.swing&&!command_.pending()&&!counter_&&magnitude>.2f&&!guard_&&!locked_){
        float score=10;
        for(int i=1;i<4;++i)if(bodies_[i].visible&&(kind!=Exercise::Order||i!=1)){
            float rating=std::abs(turn(yaw,angle(p.pos,bodies_[i].pos)))+range(p.pos,bodies_[i].pos)*.00035f;
            if(rating<score){score=rating;goal_=i;}
        }
    }
    auto& target=bodies_[goal_];
    auto face=[&](Body& a,Body& b){a.yaw=angle(a.pos,b.pos);};
    if(stepping||(guard_&&!counter_))command_.clear();
    else command_.submit(input,p.swing!=0,chain_.accepts(p.swing,p.age),p.stats.volty.meter);
    if(!p.swing&&!stepping){
        if(command_.pending()&&(!guard_||counter_)){
            const auto gap=range(p.pos,target.pos);
            if(gap>110){
                face(p,target);step(p,p.yaw,std::min(5.7f,gap-105));clip(0,4);
            }else{
                face(p,target);
                // Qualification belongs to this accepted swing, independently
                // of the duration of the parry glow or invulnerability timer.
                counterStrike_=counter_>0;
                guard_=false;counterSafe_=counter_?protection_:0;flash_=counter_?glow_:0;counter_=0;
                startSwing(0,command_.kind());
            }
        }else if(guard_||counter_){
            if(locked_)face(p,target);
            clip(0,counter_?9:8,false);
        }else if(magnitude>.2f){
            p.yaw+=std::clamp(turn(p.yaw,yaw),-.4f,.4f);
            if(locked_)face(p,target);
            step(p,yaw,magnitude*4.8f);
            clip(0,magnitude<.6f?3:4);
        }else clip(0,1);
    }
    if(p.swing){
        const auto& link=chain_.normal(p.swing);
        attacks_.motion(*sound_,0,data_.actors[0].actor,p.swing==2?data_.actors[0].alternate:link.clip,p.age);
        ++p.age;
        vocals_.advance(*sound_,p.node,anim_.motionGeneration(p.node),p.motion,float(p.age));
        const auto& s=data_.actors[0];
        const bool heavy=p.swing==2;
        if(!p.connected&&p.age>=(heavy?s.second:link.open)&&p.age<(heavy?s.stop:link.close)&&
           range(p.pos,target.pos)<(heavy?164:145)&&std::abs(turn(p.yaw,angle(p.pos,target.pos)))<1.14f){
            p.connected=true;contact(0,goal_,heavy?21:9);++hits_;
            if(!heavy)p.stats.volty.meter=std::min(100,p.stats.volty.meter+1);
            if(kind==Exercise::Guard)return finish(2,18);
            if(kind==Exercise::Counter)return finish(counterStrike_?0:1,18);
            if(kind==Exercise::Order)return finish(session_.age<wait?3:goal_==goal?0:1,18);
            if(goal_==1)return finish(1,18);
            if(kind==Exercise::Attack&&hits_>=goal)return finish(0,18);
            if(kind==Exercise::Volty&&heavy)return finish(misses_>=goal?3:0,18);
        }
        if(p.swing==1&&p.age==int(chain_.branch)&&command_.kind()==1){
            face(p,target);startSwing(0,3);
        }else if(p.age>=anim_.motionDuration(p.motion).value()){
            p.swing=0;clip(0,1);
            if(heavy&&!p.connected&&kind==Exercise::Volty){++misses_;return finish(2);}
        }
    }
    if(!defend)return;
    if(counter_)--counter_;
    if(counter_||counterSafe_)return;
    const auto gap=range(p.pos,trainer.pos);
    if(!trainer.swing){
        face(trainer,p);
        if(gap>112){step(trainer,trainer.yaw,std::min(4.1f,gap-109));clip(1,4);}
        else startSwing(1,1);
    }
    if(trainer.swing){
        const auto& s=data_.actors[1];
        attacks_.motion(*sound_,1,data_.actors[1].actor,25,trainer.age);
        ++trainer.age;
        vocals_.advance(*sound_,trainer.node,anim_.motionGeneration(trainer.node),trainer.motion,float(trainer.age));
        if(trainer.age>=s.first&&trainer.age<s.end&&gap<159&&
           std::abs(turn(trainer.yaw,angle(trainer.pos,p.pos)))<1.23f){
            trainer.swing=0;clip(1,1);
            if(!guard_||std::abs(turn(p.yaw,angle(p.pos,trainer.pos)))>guardArc_){
                contact(1,0,11);return finish(1,18);
            }
            attacks_.hit(*sound_,data_.actors[1].actor,25);clip(0,9,false,true);
            if(kind==Exercise::Guard)return finish(0,18);
            counter_=parryWindow_;command_.clear();
        }else if(trainer.age>=anim_.motionDuration(trainer.motion).value()){
            trainer.swing=0;clip(1,1);
        }
    }
}
std::vector<std::string> TrainingPlayer::choices()const{
    if(session_.state==State::Menu||session_.state==State::Question)return session_.choices();
    switch(bag_){
    case Bag::Menu:return {labels_.at(20)};
    case Bag::Item:return {supplies_.at(item_).name};
    case Bag::Action:return {labels_.at(21),labels_.at(22)};
    case Bag::Confirm:return {labels_.at(25),labels_.at(26)};
    case Bag::Target:return {names_.at(data_.actors[0].actor),names_.at(data_.actors[1].actor)};
    default:return {};
    }
}
void TrainingPlayer::cycle(int& focus,int count,const BattleInputFrame& f){
    auto old=focus;
    if(mouse_.focus&&*mouse_.focus<unsigned(count))focus=int(*mouse_.focus);
    if(mouse_.activate&&*mouse_.activate<unsigned(count))focus=int(*mouse_.activate);
    const int delta=mouse_.steps+int(bool(f.pressed&(Down|Right)))-int(bool(f.pressed&(Up|Left)));
    focus=std::clamp(focus+delta,0,count-1);
    if(old!=focus)sound(0,0);
}
void TrainingPlayer::items(uint32_t keys,bool confirm,bool back){
    if(bag_==Bag::Closed){
        if(!(keys&(L1|Triangle)))return;
        quick_=bool(keys&L1);bag_=quick_?Bag::Item:Bag::Menu;
    }else if(back){
        switch(bag_){
        case Bag::Item:bag_=quick_?Bag::Closed:Bag::Menu;break;
        case Bag::Target:bag_=quick_?Bag::Item:Bag::Action;break;
        case Bag::Confirm:bag_=Bag::Action;break;
        case Bag::Action:bag_=Bag::Item;break;
        default:bag_=Bag::Closed;break;
        }
    }else if(confirm){
        switch(bag_){
        case Bag::Menu:bag_=Bag::Item;break;
        case Bag::Item:bag_=quick_?Bag::Target:Bag::Action;break;
        case Bag::Action:bag_=row_?Bag::Confirm:Bag::Target;break;
        case Bag::Confirm:
            if(!row_){carrying_=false;finish(1);}else bag_=Bag::Action;
            break;
        case Bag::Target:{
            require(carrying_&&unsigned(session_.current().c)==item_);
            auto& actor=bodies_.at(row_).stats;
            const auto heal=supplies_.at(item_).heal;
            actor.hp=std::min(actor.stats.maxHp,actor.hp+int(heal));
            carrying_=false;finish(0);
            break;}
        default:break;
        }
    }else return;
    row_=0;sound(0,back?2:1);
}
void TrainingPlayer::sample(const GamepadFrame& pad,uint32_t held,uint32_t pressed,const MenuActions& m,bool enabled){
    input_.sample(pad,held,pressed,enabled);
    if(!enabled){mouse_={};command_.clear();return;}
    if(m.focus)mouse_.focus=m.focus;
    if(m.activate)mouse_.activate=m.activate;
    mouse_.steps+=m.steps;mouse_.back|=m.back;
}
void TrainingPlayer::advance(double seconds){
    require(seconds>=0&&seconds<=10);
    remainder_+=seconds*60;
    while(remainder_>=1&&!finished()){
        tick(input_.consume());mouse_={};remainder_-=1;
    }
}
void TrainingPlayer::tick(BattleInputFrame input){
    ++tick_;anim_.advanceMotions(double(tick_));
    if(flash_)--flash_;
    if(counterSafe_)--counterSafe_;
    const bool confirm=(input.pressed&Cross)||mouse_.activate;
    const bool back=(input.pressed&Circle)||mouse_.back;
    if(session_.exercise()==Exercise::Item&&(bag_!=Bag::Closed||(input.pressed&(L1|Triangle)))){
        if(bag_!=Bag::Closed)cycle(row_,int(choices().size()),input);
        items(input.pressed,confirm,back);
    }else{
        if(session_.state==State::Menu||session_.state==State::Question){
            cycle(session_.focus,int(session_.choices().size()),input);
            if(confirm||back)sound(0,back?2:1);
        }
        if(confirm&&session_.state==State::Speaking&&!session_.text().actor)sound(0,1);
        if(charge_){
            --charge_;
            auto& vp=bodies_[0].stats.volty.meter;
            vp=chargeTo_-int(std::ceil(float(chargeTo_)*charge_/session_.current().b));
        }
        session_.step(confirm,back);
        if(session_.state==State::Practice)practice(input);
    }
    session_.pump([&](const auto& cmd){apply(cmd);});
    if(finished()){
        // The player returns with the lesson's actual HP and gauge. The
        // coach, practice targets, loaned items and temporary effects do not.
        const auto& player=bodies_.front().stats;
        origin_.campaign.actors[data_.actors.front().actor]=
            {player.hp,player.stats.maxHp,player.volty.meter};
    }
    if(serial_!=session_.serial){
        serial_=session_.serial;
        if(session_.state!=State::Speaking||!session_.page)
            for(int i:{0,1})faces_.request(world_.nodes[bodies_[i].node].name,0);
        if(session_.state==State::Speaking){
            const auto& page=session_.text();
            if(page.actor){
                const auto& info=layouts_.at({session_.task,session_.message,session_.page});
                for(auto [id,v]:info.expressions)faces_.request(world_.nodes[bodies_[id-1].node].name,uint8_t(v));
            }
            if(page.bark&&voices_)sound(page.bark->first,page.bark->second);
        }
    }
    pose();
    if(tick_%240==0)anim_.discardHistoryBefore(double(tick_)-180);
}
void TrainingPlayer::pose(){
    const auto now=double(tick_);
    for(int i=0;i<4;++i){
        auto& b=bodies_[i];const auto& s=data_.actors[i];
        if(b.stun&&!--b.stun&&!b.swing)clip(i,1);
        if(i>=2&&b.clipId==5&&anim_.motionComplete(b.node,now))clip(i,1);
        if(b.reset){
            const float t=1-float(--b.reset)/b.travel;
            const float ease=t*t*(3-2*t);
            b.pos=b.reset?blend(b.from,s.position,ease):s.position;
            b.yaw=b.reset?b.fromYaw+turn(b.fromYaw,s.yaw)*ease:s.yaw;
            clip(i,b.reset&&range(b.from,s.position)>30?3:1);
        }
        if(b.fade){
            const float t=float(--b.fade)/b.appear;
            anim_.opacity(now,b.node,b.visible?1-t:t);
            if(!b.fade){
                anim_.enable(now,b.node,b.visible);
                anim_.enable(now,world_.find("Actor/4014:"+std::to_string(s.variant)),false,true);
            }
        }
        anim_.position(now,b.node,b.pos);
        float yaw=b.yaw;
        if(b.status==2)yaw+=.8f*std::sin(float(now)*.1f);
        if(b.status==7&&i==0&&shake_)yaw+=std::sin(float(tick_)*.9f)*.16f*float(shake_--)/6;
        if(i<2&&!b.reset&&!b.stun&&!b.status&&session_.state!=State::Practice){
            const bool summon=i==1&&session_.state==State::Speaking&&session_.text().policy==2&&session_.message==1;
            if(summon)clip(i,25,false);
            else motion(i,"cast/"+std::to_string(s.actor)+"/"+std::to_string(s.model)+"/base/1",true);
        }
        anim_.rotation(now,b.node,{0,yaw,0});
        static constexpr scene::Vec4 effects[]={{1,1,1,1},{1,.95f,.4f,1},{1,.5f,.9f,1},{.55f,.88f,1,1},{1,.42f,.22f,1},
            {.61f,.61f,.61f,1},{.6f,1,.4f,1},{.94f,.52f,1,1},{.35f,.35f,.45f,1},{.62f,.32f,.77f,1}};
        auto color=effects[b.status];
        if(i==0&&flash_)color={1,1,.45f,1};
        anim_.tint(now,b.node,color);
    }
    if(tween_){
        float t=1.f-float(--tween_)/length_;t=t*t*(3-2*t);
        eye_=blend(baseEye_,destEye_,t);aim_=blend(baseAim_,destAim_,t);
    }else if(!close_){
        const auto& p=bodies_[0];
        // Orbit around Jack, looking along the line from the player to
        // the instructor. Match the exercise reset even with two targets.
        if(!tick_)orbit_=angle(data_.actors[0].position,data_.actors[1].position);
        const float x=std::sin(orbit_),z=std::cos(orbit_);
        const Point center{p.pos[0]+180*x,-75,p.pos[2]+180*z};
        const float amount=tick_?.105f:1.f;
        aim_=blend(aim_,center,amount);
        eye_=blend(eye_,{aim_[0]-910*x,-455,aim_[2]-910*z},amount);
    }
    anim_.position(now,camera_,eye_);anim_.position(now,world_.nodes.at(camera_).cameraTarget,aim_);
    faces_.update(tick_);
    auto frame=anim_.evaluate(now);dynamics_.update(frame,tick_);
    hud_->update(tick_,bodies_[0].stats,false);
}
}
