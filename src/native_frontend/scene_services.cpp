#include "scene_services.h"
#include "../native_scene/camera.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <fstream>
#include <iomanip>
namespace radiata::frontend {
namespace {void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
std::string actorName(uint32_t id){require((id&65535)>0&&id<0x1000000,"Invalid world actor identity");return "Actor/"+std::to_string(id&65535)+":"+std::to_string(id>>16);}}
uint32_t FieldHandoff::resolvePoint(uint32_t originMap,uint32_t originPoint)const{
    if(point)return point;
    require(placement&&map==originMap&&originPoint,"Missing or mismatched event origin");
    return originPoint;
}
SceneServices::SceneServices(const scene::Scene& world,std::shared_ptr<SceneAudio> audio):world_(world),audio_(std::move(audio)){
    require(bool(audio_),"Story event has no native audio owner");
}
void SceneServices::loadPersonalGear(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=1024*1024,"Personal gear catalog exceeds budget");
    std::ifstream in(path);loadPersonalGear(in);
}
void SceneServices::loadPersonalGear(std::istream& in){
    // The journal stores changes relative to each actor's 800/2 equipment.
    // Do not count loose items in Jack's bag as a recruit's personal stock.
    std::string magic,label;
    unsigned count;
    require(bool(in>>magic>>count)&&count&&count<=304&&
        (magic=="RADIATA_FIELD_GEAR_V1"||magic=="RADIATA_FIELD_GEAR_V2"),"Invalid personal gear header");
    decltype(personalGear) records;
    for(unsigned n=0;n<count;++n){
        uint32_t actor,capacity,attacks,value;
        require(bool(in>>actor)&&actor>0&&actor<=304&&!records.contains(actor),"Invalid personal gear owner");
        for(auto& item:records[actor])require(bool(in>>item)&&item<=65535,"Invalid personal gear item");
        require(bool(in>>capacity>>attacks)&&attacks<=5,"Invalid personal gear attacks");
        if(magic=="RADIATA_FIELD_GEAR_V2")require(bool(in>>value),"Missing personal gear Volty tab");
        for(unsigned j=0;j<attacks;++j)
            require(bool(in>>value>>std::quoted(label))&&value<=capacity,"Invalid personal gear action");
        for(int j=0;j<4;++j)require(bool(in>>value)&&value<=999,"Invalid personal gear stats");
    }
    require(!(in>>label),"Trailing personal gear data");
    personalGear.swap(records);
}
namespace {
constexpr int32_t clockRadix[]{365,24,60,60,60};
}
int32_t SceneServices::clockTicks()const{
    int32_t result=0;
    for(size_t i=0;i<clock.size();++i){
        require(clock[i]>=0&&clock[i]<clockRadix[i],"Invalid active story clock");
        result=result*clockRadix[i]+clock[i];
    }
    return result;
}
void SceneServices::commitClock(int32_t ticks){
    // Counter units are subframes, not simulation updates. The receiving
    // field derives the active schedules from this clock on entry.
    constexpr int64_t year=365LL*24*60*60*60;
    auto remaining=(int64_t(ticks)%year+year)%year;
    for(size_t i=clock.size();i-->0;){
        clock[i]=int32_t(remaining%clockRadix[i]);
        remaining/=clockRadix[i];
    }
}
void SceneServices::loadWorld(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=1024*1024,"World bindings exceed budget");std::ifstream in(path);std::string magic;size_t actors,tasks;
    require(bool(in>>magic>>actors>>tasks)&&magic=="RADIATA_SCENE_WORLD_V1"&&actors<=256&&tasks<=1024,"Invalid world bindings");
    for(size_t i=0;i<actors;++i){uint32_t id,policy;require(bool(in>>id>>policy),"Invalid world actor binding");
        world_.find(actorName(id));require(collision.emplace(id,policy).second,"Duplicate world actor binding");}
    for(size_t i=0;i<tasks;++i){uint32_t map,task;require(bool(in>>map>>task)&&map<1000&&task<65536,"Invalid absent task binding");
        world_.find("Map/"+std::to_string(map));require(absentTasks_.emplace(map,task).second,"Duplicate absent task binding");}
    require(!(in>>magic),"Trailing world bindings");
}
scene::Vec3 SceneServices::environmentColour(double tick)const{
    if(!colour_)return {};
    const auto& ramp=*colour_;
    if(!ramp.duration)return ramp.to;
    const float t=float(std::clamp((tick-ramp.start)/ramp.duration,0.,1.));
    auto rgb=ramp.from;
    for(size_t i=0;i<3;++i)rgb[i]+=t*(ramp.to[i]-ramp.from[i]);
    return rgb;
}
void SceneServices::updateSpatial(const scene::Frame& frame,size_t camera){
    std::erase_if(sources_,[&](auto& s){return !audio_->spatialActive(s.ticket);});
    if(sources_.empty())return;
    auto view=scene::cameraMatrices(world_,frame,camera,640,448).view;
    if(!listenerIsCamera){
        const auto& root=frame.hierarchy.at(world_.find("Actor/1:0"));
        for(unsigned i=0;i<3;++i)view[12+i]=-(view[i]*root[12]+view[4+i]*root[13]+view[8+i]*root[14]);
    }
    for(const auto& s:sources_){
        const auto& pos=frame.hierarchy.at(s.node);
        auto axis=[&](size_t i){return view[12+i]+view[i]*pos[12]+view[4+i]*pos[13]+view[8+i]*pos[14];};
        // The listener is offset forward 500 units, positive Z forward
        // (the renderer uses a right-handed view). Default radius is 1000.
        const float x=axis(0),y=axis(1),z=-axis(2)-500;
        const float level=1e6f/std::max(1e6f,x*x+y*y+z*z);
        // Stereo speaker azimuths 45/135/220/320. Rear lobes use
        // opposite phase, not a second front-facing equal-power pan.
        constexpr float pi=3.14159265f;
        float angle=std::atan2(z,x)*180/pi;
        if(angle<45)angle+=360;
        const float pan=angle<=135?135-angle:
            angle<=220?180-(angle-135)*29/85:
            angle<=320?151-(angle-220)*32/100:119-(angle-320)*29/85;
        float left=std::cos(pan*pi/180),right=std::sin(pan*pi/180);
        if(left<0&&right<.707f){left=-left;right=-right;}
        audio_->spatialGain(s.ticket,level*left,level*right);
    }
}
void SceneServices::request(const std::string& s,std::span<const int32_t> a,double tick){
    const auto count=[&](size_t n){require(a.size()==n,"Invalid native scene service operands");};
    const auto actor=[&](int32_t id){return world_.find(actorName(uint32_t(id)));};
    if(s=="screen_fade"){count(4);require(a[0]>=0&&a[0]<=65535&&a[1]>=0&&a[1]<=1&&a[2]>=0&&a[2]<=1&&a[3]>=0&&a[3]<=0xffffff,"Invalid story fade");
        const auto rgb=uint32_t(a[3]);screen.fade(tick,a[0],a[1]!=0,a[2]!=0,{float(rgb&255)/255,float((rgb>>8)&255)/255,float(rgb>>16)/255});}
    else if(s=="screen_transition"){count(2);screen.transition(tick,a[0],a[1]);}
    else if(s=="frame_blend"){count(1);require(a[0]>=0&&a[0]<=1000,"Invalid frame blend");screen.frameBlend(tick,float(a[0])/1000.f);}
    else if(s=="field_effect"){
        count(2);actor(a[0]);require(bool(fieldEffect)&&a[1]>0,"Unavailable story contact effect");
        fieldEffect(a[0],a[1],tick);
    }
    else if(s=="overlay_bind"){
        count(2);require(!overlay.layer&&a[0]>0&&a[0]<=65535,"Invalid story overlay");
        overlay.layer=a[0];overlay.color=uint32_t(a[1])&0xffffff;
        overlay.from=overlay.to=double(uint32_t(a[1])>>24);
    }
    else if(s=="overlay_opacity"){
        count(2);require(overlay.layer&&a[0]>=0&&a[0]<=65535,"Invalid story opacity");
        const double from=overlay.opacity(tick),to=from+a[1];
        require(to>=0&&to<=128,"Invalid story overlay alpha");
        overlay.start=tick;overlay.duration=a[0];overlay.from=from;overlay.to=to;
    }
    else if(s=="overlay_release"){
        count(1);require(a[0]>0&&uint32_t(a[0])==overlay.layer,"Invalid story overlay release");
        overlay={};
    }
    else if(s=="scene_music_prepare"){count(3);audio_->prepare(a[0],a[1],a[2]);}
    else if(s=="scene_music_start"){count(1);audio_->start(a[0]);}
    else if(s=="scene_music_stop"){count(2);audio_->stop(a[0],a[1]);}
    else if(s=="scene_music_volume"){count(3);audio_->volume(a[0],a[1],a[2]);}
    else if(s=="scene_event_begin"){count(1);require(a[0]>0&&a[0]<=65535,"Invalid event audio owner");
        // Linked native events retain the same mixer, unlike separate source
        // script owners. Release event-owned effects at the ownership boundary;
        // ambient group4 and the separate music/dialogue owners are untouched.
        audio_->stopEffects(0x10000000,0x70000000);effectBank_=0;}
    else if(s=="effect_bank"){count(1);require(a[0]>0,"Invalid effect-bank identity");effectBank_=uint32_t(a[0]);}
    else if(s=="fog_colour"){
        count(3);require(a[0]>=0&&a[0]<=0xffffff&&a[1]>=0&&a[1]<=0xffffff&&a[2]>=-1&&a[2]<=65535,"Invalid environment colour");
        auto rgb=[](int word){return scene::Vec3{float(word&255)/255,float((word>>8)&255)/255,float(word>>16)/255};};
        const auto base=rgb(a[0]);
        colour_=ColourRamp{colour_?environmentColour(tick):base,a[2]<0?base:rgb(a[1]),tick,double(std::max(0,a[2]))};
    }
    else if(s.starts_with("sound_at#")){
        count(3);const bool ambient=a[0]==0x890000,common=a[0]==0x280000;
        require((common||(ambient&&effectBank_))&&a[1]>=0&&a[2]>=0&&a[2]<=127,"Invalid spatial scene sound");
        const auto owner=world_.find(s.substr(9));
        spatialEffect(owner,common?0:effectBank_,a[1],uint8_t(a[2]),ambient?0x40000000:0x10000000);
    }
    else if(s=="sound_effect"){count(4);
        const bool ambient=a[0]==0x890000,common=a[0]==0x280000;
        const auto gain=uint32_t(a[2])&65535u,mode=uint32_t(a[2])>>16;
        require((common||ambient||a[0]==0x290000)&&a[1]>=0&&gain<=127&&(!mode||mode==12)&&a[3]>=0&&a[3]<=127,"Unconnected story effect policy");
        require(common||effectBank_!=0,"Scene effect without a prepared bank");
        audio_->effect(common?0:effectBank_,a[1],uint8_t(gain),uint8_t(a[3]),ambient?0x40000000:0x10000000);}
    else if(s=="scene_effect_stop"){count(1);require(a[0]>=1&&a[0]<=7,"Invalid scene sound group");audio_->stopEffects(uint32_t(a[0])<<28,0x70000000);}
    else if(s=="voice_base"){count(1);require(a[0]>=0,"Invalid voice identity base");voiceBase=uint32_t(a[0]);}
    else if(s=="listener_camera"){count(0);listenerIsCamera=true;}
    else if(s=="listener_player"){count(0);listenerIsCamera=false;}
    else if(s=="story_notice"){count(1);require(!notice&&a[0]>=0,"Invalid or overlapping story notice");notice=a[0];}
    else if(s=="world_clock_running"){
        count(1);require(a[0]==0||a[0]==1,"Invalid world clock control");clockRunning=a[0]!=0;
    }
    else if(s=="clock_capture"||s=="local_add"||s=="clock_commit_schedules"){
        // Skip projection has no active script. Replay its captured local
        // against the pre-scene clock, never against a partially played one.
        count(s=="local_add"?2:1);
        require(a[0]>=0&&a[0]<4096,"Invalid clock variable");
        if(s=="clock_capture")skipLocals_[a[0]]=clockTicks();
        else {
            const auto slot=skipLocals_.find(a[0]);
            require(slot!=skipLocals_.end(),"Missing captured clock in story continuation");
            if(s=="local_add")slot->second=int32_t(uint32_t(slot->second)+uint32_t(a[1]));
            else commitClock(slot->second);
        }
    }
    else if(s=="clock_commit_ticks"){count(1);commitClock(a[0]);}
    else if(s=="world_clock"){count(5);
        for(size_t i=0;i<5;++i){
            require(a[i]>=-1,"Invalid world clock value");
            // C5 resynchronizes an FF hour/minute with current game time.
            if((i==1||i==2)&&a[i]==255)continue;
            if(a[i]>=0)clock[i]=a[i]%clockRadix[i];
        }}
    else if(s=="entry_point"){count(1);require(a[0]>=0&&a[0]<64,"Invalid map entry point");entryPoint=a[0];}
    else if(s=="ambient_remove"){require(!a.empty()&&a.size()<=16,"Invalid ambient removal");for(auto id:a){actorName(uint32_t(id));ambientActors.erase(uint32_t(id));}}
    else if(s=="ambient_autospawn"){count(1);require(a[0]>=0&&a[0]<=1,"Invalid ambient spawn policy");ambientAutospawn=a[0]!=0;}
    else if(s=="collision_active"){count(2);actor(a[0]);require(a[1]>=0&&a[1]<=1,"Invalid collision owner activation");collisionEnabled[a[0]]=a[1]!=0;}
    else if(s=="npc_schedule"){count(3);actorName(a[0]);require(a[1]>=0&&a[1]<=65535&&a[2]==5,"Unconnected NPC schedule mode");schedules[a[0]]={a[1],a[2]};}
    else if(s=="inventory_ensure"||s=="inventory_take_if_present"){
        count(2);actor(a[0]);
        require(a[1]>0&&a[1]<=65535&&personalGear.contains(a[0]),"Invalid personal equipment command");
        const auto& initial=personalGear.at(a[0]);
        const auto key=std::pair{uint32_t(a[0]),uint32_t(a[1])};
        const int32_t base=int32_t(std::count(initial.begin(),initial.end(),key.second));
        const auto it=itemChanges.find(key);
        const int32_t change=it==itemChanges.end()?0:it->second;
        require(change>=-65535&&change<=65535,"Invalid personal inventory delta");
        const auto held=std::max(0,base+change);
        if(s=="inventory_ensure"){
            if(!held)itemChanges[key]=1-base;
        }else if(held){
            itemChanges[key]=change-1;
            if(auto equipped=equippedItems.find(key.first);equipped!=equippedItems.end()&&equipped->second==key.second)
                equippedItems.erase(equipped);
        }
    }
    else if(s=="inventory_adjust"){
        count(3);actor(a[0]);require(a[1]>0&&a[1]<=65535&&a[2]>=-65535&&a[2]<=65535,"Invalid inventory adjustment");
        auto& change=itemChanges[{a[0],a[1]}];
        require(change+a[2]>=-65535&&change+a[2]<=65535,"Invalid inventory delta");change+=a[2];
    }
    else if(s=="equip_item"){count(2);actor(a[0]);require(a[1]>0&&a[1]<=65535,"Invalid equipped item");equippedItems[a[0]]=a[1];}
    else if(s=="collision_mask"){count(3);actor(a[0]);require((uint32_t(a[2])&~uint32_t(a[1]))==0,"Invalid collision policy");
        auto& policy=collision[a[0]];policy=(policy&~uint32_t(a[1]))|uint32_t(a[2]);}
    else if(s=="map_resident"){count(1);world_.find("Map/"+std::to_string(a[0]));}
    else if(s=="motion_resident"){count(3);actor(a[0]);require(a[1]>0&&(a[2]==0||a[2]==3),"Unconnected motion-bank cache policy");
        world_.find(actorName(uint32_t(a[0]))+"/Model/"+std::to_string(a[1]));}
    else if(s=="map_task_start"||s=="map_task_stop"){count(2);require(a[0]>=0&&a[1]>=0,"Invalid map task");
        // A missing source program is a genuine empty lookup (2c62c0), not an
        // unsupported instruction. Only exporter-certified absences are legal.
        require(absentTasks_.contains({uint32_t(a[0]),uint32_t(a[1])}),"Unconnected map task program");}
    else if(s=="dynamics_blend"){count(2);actor(a[0]);require(a[1]>=0&&a[1]<=65535&&bool(dynamics),"Missing native dynamics owner");dynamics(a[0],float(a[1]),tick);}
    else if(s=="camera_effects"){count(1);require(a[0]>=0&&a[0]<=7&&bool(cameraEffects),"Missing native camera-effect owner");cameraEffects(a[0],tick);}
    else if(s=="equipment_show"){count(2);actor(a[0]);require(a[1]>=1&&a[1]<=3&&bool(equipmentShow),"Missing native equipment owner");equipmentShow(a[0],a[1],tick);}
    else if(s=="equipment_hide"){count(2);actor(a[0]);require(a[1]>=1&&a[1]<=3&&bool(equipmentHide),"Missing native equipment owner");equipmentHide(a[0],a[1],tick);}
    else if(s=="restore_hp"||s=="reset_volty"){
        count(1);actor(a[0]);require(campaign&&campaign->actors.contains(a[0]),"Missing returning battle participant");
        auto& stats=campaign->actors.at(a[0]);
        if(s=="restore_hp"){require(stats.maxHp>0,"Missing campaign HP cap");stats.hp=stats.maxHp;}
        else stats.volty=0;
    }
    else if(s=="location_banner"){
        count(2);
        require(!field&&!locationBanner_&&a[0]>0&&a[0]<1024&&a[1]>0&&a[1]<=65535,"Invalid field banner");
        locationBanner_=std::pair{uint32_t(a[0]),uint32_t(a[1])};
    }
    else if(s=="enter_field"){
        require((a.size()==2||a.size()==6)&&a[0]>0&&a[0]<1024&&a[1]>=0&&a[1]<64&&!field&&!nextEvent&&!battle&&!preparingBattle_,"Invalid field handoff");
        require(a[1]||a.size()==6,"Resuming a field requires the final actor pose");
        require(!locationBanner_||locationBanner_->first==uint32_t(a[0]),"Location banner targets a different field");
        field=FieldHandoff{uint32_t(a[0]),uint32_t(a[1])};
        if(locationBanner_)field->bannerTicks=locationBanner_->second;
        if(a.size()==6)field->placement=std::array<float,4>{a[2]/4096.f,a[3]/4096.f,a[4]/4096.f,a[5]/4096.f};
    }
    else if(s=="story_flag"){
        count(2);require(a[0]>0&&a[0]<=65535&&(a[1]==0||a[1]==1),"Invalid world flag");
        storyFlags[uint32_t(a[0])]=a[1];
    }
    else if(s=="actor_palette"){
        count(3);actor(a[0]);require(a[1]>0&&a[1]<=255&&a[2]>=0&&a[2]<=255&&bool(palette),"Invalid actor palette");
        palette(a[0],a[1],a[2]);
    }
    else if(s=="party_join"){
        count(1);require(a[0]>0&&a[0]<=65535,"Invalid companion");
        if(a[0]==1){companions.clear();return;}
        if(std::find(companions.begin(),companions.end(),uint32_t(a[0]))==companions.end()){
            require(companions.size()<3,"Party full");companions.push_back(a[0]);
        }
    }
    else if(s=="next_event"){
        require((a.size()==1||a.size()==2)&&a.front()>0&&a.front()<=65535&&a.back()>0&&a.back()<=65535&&
            !field&&!nextEvent&&!battle&&!preparingBattle_,"Invalid duplicate event handoff");
        nextFile=a.size()==2?uint32_t(a.front()):500;
        nextEvent=uint32_t(a.back());
    }
    else if(s=="combat_initialize"){
        count(7);require(!preparingBattle_&&!battle&&combatInitialization_.size()<4096,"Combat initialization after handoff");
        require(a[0]>=0&&a[0]<=2,"Unsupported native combat arithmetic");
        const auto address=[&](int domain,int value,int property){scene::CombatSetupAddress result;
            require(domain>=0&&domain<=2,"Invalid native combat operand domain");result.domain=scene::CombatSetupDomain(domain);
            if(result.domain==scene::CombatSetupDomain::Literal)result.literal=value;
            else {require(value>=0,"Invalid native combat operand identity");result.id=uint32_t(value);}
            require(property>=0&&property<=2,"Unsupported native combat stat");result.property=scene::CombatStat(property);return result;};
        scene::CombatSetupOperation operation{scene::CombatSetupOperator(a[0]),address(a[1],a[2],a[3]),address(a[4],a[5],a[6])};
        scene::CombatSetup validated(std::vector<scene::CombatSetupOperation>{operation});combatInitialization_.push_back(operation);
    }
    else if(s=="battle_prepare"){
        require(a.size()>=7&&a[6]>=0&&a[6]<=3&&a.size()==7+size_t(a[6])*3&&!preparingBattle_&&!battle&&!field&&!nextEvent,"Invalid battle preparation");
        require(a[0]>=0&&a[0]<1000&&a[1]>=0&&a[1]<=65535&&a[2]>=0&&a[2]<=3&&a[3]>0&&a[3]<=65535&&a[4]>=0&&a[4]<=65535&&a[5]>=0&&a[5]<=32767,"Invalid battle destination");
        BattleHandoff result;result.map=a[0];result.bgm=a[1];result.options=a[2];result.script=a[3];result.eventFile=a[4];result.eventScript=a[5];
        for(size_t i=7;i<a.size();i+=3){require(a[i]>=0&&a[i]<3&&a[i+1]>0&&a[i+1]<=37,"Invalid battle finish condition");
            for(const auto& prior:result.conditions)require(prior.slot!=uint32_t(a[i]),"Duplicate battle finish slot");
            result.conditions.push_back({uint32_t(a[i]),uint32_t(a[i+1]),uint32_t(a[i+2])});}
        result.initialization=combatInitialization_;preparingBattle_=std::move(result);
    }
    else if(s=="battle_actor"||s=="battle_guest"){
        count(9);require(preparingBattle_&&!battle&&preparingBattle_->participants.size()<256,"Battle participant without preparation");
        // A guest spawns in the encounter, not in the preceding cinematic.
        if(s=="battle_guest")actorName(uint32_t(a[0]));else actor(a[0]);
        require(a[1]>=0&&a[1]<=15&&a[2]>=0&&a[2]<=15,"Invalid battle team/leader");
        for(const auto& p:preparingBattle_->participants)require(p.actor!=uint32_t(a[0]),"Duplicate battle participant");
        BattleHandoff::Participant p{uint32_t(a[0]),uint32_t(a[1]),uint32_t(a[2]),{a[3],a[4],a[5],a[6],a[7],a[8]}};
        preparingBattle_->participants.push_back(p);
    }
    else if(s=="battle_ready"){
        count(0);require(preparingBattle_&&!preparingBattle_->participants.empty()&&!battle&&!nextEvent,"Incomplete/duplicate battle handoff");
        battle=std::move(preparingBattle_);preparingBattle_.reset();
    }
    else throw std::runtime_error("Unconnected native story service: "+s);
    ++requests;
}
bool SceneServices::busy(const std::string& service,uint32_t selector,double tick){
    if(service=="screen_fade")return screen.busy(tick,(selector&1)!=0);
    if(service=="story_notice")return notice&&(*notice&65535)==selector;
    if(service=="engine_idle"){
        // Resource owners are synchronous/resident. An audible fade is not.
        // 0x98 combines resident character models, animations and actions.
        // This is a loading barrier, not a wait for the current gait to end.
        if(selector!=0&&(selector&~0x98u)==0)return false;
        if(selector==32||selector==64||selector==56||selector==1152)return false;
        if(selector==1242)return false; // resident map/actor banks, not currently playing music
        if(selector==32768)return audio_->busy();
    }
    throw std::runtime_error("Unconnected native story wait: "+service+"/"+std::to_string(selector));
}
int32_t SceneServices::query(const std::string& service,uint32_t selector,double){
    if(service=="clock_ticks"&&selector==0)return clockTicks();
    if(service=="widescreen"&&selector==0)return widescreen?1:0;
    throw std::runtime_error("Unconnected native story query: "+service);
}
}
