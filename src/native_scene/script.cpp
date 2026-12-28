#include "script.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool ok,const char *why){if(!ok)throw std::runtime_error(why);}
struct Reader {
    std::ifstream in;
    explicit Reader(const std::filesystem::path &p):in(p,std::ios::binary){require(std::filesystem::file_size(p)<=4*1024*1024,"Native script file too large");}
    template<class T>T value(){T v{};require(bool(in.read(reinterpret_cast<char*>(&v),sizeof(v))),"Truncated native script");return v;}
    uint32_t count(uint32_t max){const auto n=value<uint32_t>();require(n<=max,"Native script count exceeds limit");return n;}
    std::string string(){std::string s(count(256),'\0');require(bool(in.read(s.data(),s.size())),"Truncated native script name");require(s.find('\0')==s.npos,"Invalid native script name");return s;}
};
bool compare(int32_t a,int32_t b,int32_t op){switch(op){case 0:return a==b;case 1:return a<b;case 2:return a<=b;case 3:return a!=b;case 4:return a>=b;case 5:return a>b;default:throw std::runtime_error("Invalid native script comparison");}}
}
ScriptProgram::ScriptProgram(const std::filesystem::path &path){
    Reader r(path);std::string magic;for(unsigned i=0;i<8;++i)magic+=r.value<char>();require(magic=="RNSCRPT1","Unknown native script format");
    const auto n=r.count(65536);for(uint32_t i=0;i<n;++i){Instruction c;c.op=ScriptOp(r.count(uint32_t(ScriptOp::AimWeights)));c.batch=r.count(1)!=0;c.target=r.value<uint32_t>();c.name=r.string();
        for(uint32_t j=0,k=r.count(16);j<k;++j)c.integers.push_back(r.value<int32_t>());
        for(uint32_t j=0,k=r.count(1024);j<k;++j){auto f=r.value<float>();require(std::isfinite(f),"Nonfinite native script operand");c.numbers.push_back(f);}code.push_back(std::move(c));}
    require(r.in.peek()==std::char_traits<char>::eof(),"Trailing native script data");validate();
}
void ScriptProgram::validate()const{
    require(!code.empty()&&code.size()<=65536,"Invalid native program size");
    for(const auto &c:code){size_t ni=0,nf=0;bool name=false;
        switch(c.op){
        case ScriptOp::Stop:case ScriptOp::Yield:case ScriptOp::Jump:case ScriptOp::ResetTimer:case ScriptOp::ClearClipWaits:case ScriptOp::NoOp:break;
        case ScriptOp::HostQuery:ni=2;name=true;break;
        case ScriptOp::StopMotion:name=true;break;
        case ScriptOp::Tint:ni=!c.integers.empty();nf=4;name=true;break;
        case ScriptOp::BranchFlags:ni=4;break;
        case ScriptOp::BranchVariable:case ScriptOp::BranchButtons:ni=3;break;
        case ScriptOp::SetFlags:ni=3;break;
        case ScriptOp::Query:ni=2;name=true;break;
        case ScriptOp::Timeline:nf=2;break;
        case ScriptOp::Play:ni=5;nf=3;name=true;break;
        case ScriptOp::Motion:ni=1;nf=1;name=true;break;
        case ScriptOp::RequestMotion:ni=2;nf=4;name=true;break;
        case ScriptOp::TravelMotion:ni=4;nf=4;name=true;break;
        case ScriptOp::MotionState:ni=4;nf=2;name=true;break;
        case ScriptOp::HeadAim:ni=2;nf=5;name=true;break;
        case ScriptOp::AimWeights:
            nf=c.numbers.size();name=true;
            require(nf<=7&&std::all_of(c.numbers.begin(),c.numbers.end(),[](float weight){return weight>=0&&weight<=1;}),"Invalid aim weights");
            break;
        case ScriptOp::Turn:nf=5;name=true;break;
        case ScriptOp::TurnTo:nf=4;name=true;break;
        case ScriptOp::ReadFlags:ni=3;break;
        case ScriptOp::Attach:case ScriptOp::Detach:ni=1;name=true;break;
        case ScriptOp::SelectModel:ni=1;name=true;break;
        case ScriptOp::UnloadActor:name=true;break;
        case ScriptOp::PrepareWaypoints:case ScriptOp::StartWaypoints:case ScriptOp::StopWaypoints:name=true;break;
        case ScriptOp::Enable:ni=2;name=true;break;
        case ScriptOp::EnableDraws:ni=1;break;
        case ScriptOp::SetVariable:ni=2;break;
        case ScriptOp::QueryClip:case ScriptOp::ReleaseClip:ni=1;name=true;break;
        case ScriptOp::Camera:case ScriptOp::CameraReset:name=true;break;
        case ScriptOp::Position:case ScriptOp::Rotation:nf=3;name=true;break;
        case ScriptOp::PositionCurve:nf=7;name=true;break;
        case ScriptOp::PositionKeys:ni=2;nf=c.numbers.size();name=true;break;
        case ScriptOp::CameraFov:nf=1;name=true;break;
        case ScriptOp::CameraParameter:ni=2;nf=3;name=true;break;
        case ScriptOp::Opacity:nf=1;name=true;break;
        case ScriptOp::WaitClip:case ScriptOp::WaitPosition:case ScriptOp::WaitMotion:case ScriptOp::WaitTurn:name=true;break;
        case ScriptOp::WaitTicks:case ScriptOp::StartTimer:nf=1;break;
        case ScriptOp::WaitService:ni=1;name=true;break;
        case ScriptOp::Service:
            ni=c.integers.size();name=true;
            if(c.name=="clock_capture"||c.name=="clock_commit_schedules"||c.name=="local_add")
                require(ni==(c.name=="local_add"?2u:1u)&&c.integers[0]>=0&&c.integers[0]<4096,"Invalid script clock local");
            if(c.name=="suspend_waypoints"||c.name=="actor_play_speed"){
                require(ni==2&&c.integers[0]>0&&c.integers[0]<0x1000000&&(c.integers[0]&65535)!=0,"Invalid motion owner");
                if(c.name=="suspend_waypoints")require(c.integers[1]==0||c.integers[1]==1,"Invalid route suspension");
                else{
                    const auto speed=std::bit_cast<float>(c.integers[1]);
                    require(std::isfinite(speed)&&speed>=0&&speed<=1000,"Invalid actor playback speed");
                }
            }
            break;
        default:throw std::runtime_error("Unknown native script operation");}
        require(ni<=16&&c.integers.size()==ni&&c.numbers.size()==nf&&c.name.size()<=256&&c.name.find('\0')==c.name.npos&&(!name||!c.name.empty()),"Invalid native instruction operands");
        for(float f:c.numbers)require(std::isfinite(f),"Nonfinite native script operand");
        if(c.op==ScriptOp::Jump||c.op==ScriptOp::BranchFlags||c.op==ScriptOp::BranchVariable||c.op==ScriptOp::BranchButtons)require(c.target<code.size(),"Invalid native script branch");
        if(c.op==ScriptOp::BranchFlags||c.op==ScriptOp::SetFlags)require(c.integers[0]>=0&&c.integers[0]<8192&&c.integers[1]>0&&c.integers[1]<=16&&c.integers[1]<=8192-c.integers[0],"Invalid flag span");
        if(c.op==ScriptOp::BranchVariable||c.op==ScriptOp::Query||c.op==ScriptOp::SetVariable||c.op==ScriptOp::QueryClip)require(c.integers[0]>=0&&c.integers[0]<4096,"Invalid native script variable");
        if(c.op==ScriptOp::BranchFlags)require(c.integers[3]>=0&&c.integers[3]<=5,"Invalid flag comparison");
        if(c.op==ScriptOp::BranchVariable)require(c.integers[2]>=0&&c.integers[2]<=5,"Invalid variable comparison");
        if(c.op==ScriptOp::BranchButtons)require(c.integers[0]>=0&&c.integers[0]<=65535&&c.integers[1]>=0&&c.integers[1]<=1&&c.integers[2]>=0&&c.integers[2]<=1,"Invalid button predicate");
        if(c.op==ScriptOp::Query)require(c.integers[1]>=0&&c.integers[1]<=15,"Invalid query slot");
        if(c.op==ScriptOp::Play){for(auto x:c.integers)require(x>=0&&x<=1,"Invalid clip policy");require(c.numbers[2]>=0,"Negative clip speed");}
        if(c.op==ScriptOp::Enable||c.op==ScriptOp::EnableDraws||c.op==ScriptOp::ReleaseClip)for(auto x:c.integers)require(x==0||x==1,"Invalid visibility/clip policy");
        if(c.op==ScriptOp::Opacity)require(c.numbers[0]>=0&&c.numbers[0]<=1,"Invalid opacity");
        if(c.op==ScriptOp::Tint){
            for(float f:c.numbers)require(f>=0&&f<=16,"Invalid material multiplier");
            if(!c.integers.empty())require(c.integers[0]>=0&&c.integers[0]<=65535,"Invalid tint ramp");
        }
        if(c.op==ScriptOp::CameraFov)require(c.numbers[0]>0&&c.numbers[0]<3.14159265f,"Invalid camera lens");
        if(c.op==ScriptOp::CameraParameter)require(c.integers[0]>=0&&c.integers[0]<=5&&c.integers[1]>=0&&c.integers[1]<=1&&std::abs(c.numbers[1])<=65535,"Invalid camera property");
        if(c.op==ScriptOp::WaitTicks||c.op==ScriptOp::StartTimer)require(c.numbers[0]>=0,"Negative wait duration");
        if(c.op==ScriptOp::Timeline)require(c.numbers[0]>=0&&c.numbers[1]>=0,"Negative timeline");
        if(c.op==ScriptOp::WaitService)require(c.integers[0]>=0&&c.integers[0]<=65535,"Invalid service wait selector");
        if(c.op==ScriptOp::Motion)require(c.integers[0]>=0&&c.integers[0]<=2&&c.numbers[0]>=0,"Invalid native motion request");
        if(c.op==ScriptOp::RequestMotion||c.op==ScriptOp::TravelMotion)require(c.integers[0]>=0&&c.integers[0]<=1&&c.integers[1]>=-1&&c.integers[1]<=65535&&
            c.numbers[0]>=0&&c.numbers[1]>=0&&c.numbers[2]>=0&&c.numbers[2]<=1000&&c.numbers[3]>=0&&c.numbers[3]<=65535&&
            !(c.numbers[0]>0&&c.numbers[3]>0),"Invalid event motion request");
        if(c.op==ScriptOp::TravelMotion)require(c.integers[2]>=0&&c.integers[2]<=1&&c.integers[3]>=0&&c.integers[3]<=1,"Invalid motion travel policy");
        if(c.op==ScriptOp::MotionState){for(auto i:c.integers)require(i==0||i==1,"Invalid state request policy");
            const auto split=c.name.find('#');require(split!=c.name.npos&&split>0&&split+1<c.name.size()&&c.name.find('#',split+1)==c.name.npos,"Expected graph#action binding");
            require(c.numbers[0]>=0&&c.numbers[0]<=1000&&c.numbers[1]>=0&&c.numbers[1]<=65535,"Invalid state request timing");}
        if(c.op==ScriptOp::HeadAim){require(c.integers[0]>=0&&c.integers[0]<=2&&c.integers[1]>=0&&c.integers[1]<=1,"Invalid head aim policy");
            const auto split=c.name.find('#');require(c.integers[0]==2?(split!=c.name.npos&&split>0&&split+1<c.name.size()&&c.name.find('#',split+1)==c.name.npos):split==c.name.npos,"Invalid head target binding");
            for(size_t j=0;j<4;++j)require(std::abs(c.numbers[j])<=6.28318531f,"Invalid head angle");
            require(c.numbers[4]==-1||(c.numbers[4]>0&&c.numbers[4]<=65535),"Invalid head duration");}
        if(c.op==ScriptOp::Turn){for(size_t j=0;j<3;++j)require(std::abs(c.numbers[j])<=6.28318531f,"Invalid turn target");
            require(c.numbers[3]>0&&c.numbers[3]<=3.14159265359f&&c.numbers[4]>=0&&c.numbers[4]<=65535,"Invalid turn limit");}
        if(c.op==ScriptOp::SelectModel)require(c.integers[0]>=0&&c.integers[0]<=65535,"Invalid model variant");
        if(c.op==ScriptOp::HostQuery)require(c.integers[0]>=0&&c.integers[0]<4096&&c.integers[1]>=0&&c.integers[1]<=65535,"Invalid host query");
        if(c.op==ScriptOp::ReadFlags)require(c.integers[0]>=0&&c.integers[0]<4096&&c.integers[1]>=0&&c.integers[2]>0&&c.integers[2]<=16&&c.integers[1]+c.integers[2]<=8192,"Invalid flag query");
        if(c.op==ScriptOp::TurnTo){const auto split=c.name.find('#');require(split!=c.name.npos&&split>0&&split+1<c.name.size()&&c.name.find('#',split+1)==c.name.npos,"Invalid turn binding");
            require(std::abs(c.numbers[0])<=6.28318531f&&c.numbers[1]>0&&c.numbers[1]<=3.14159266f&&c.numbers[2]>=0&&c.numbers[2]<=65535&&
                (c.numbers[3]==-1||(c.numbers[3]>0&&c.numbers[3]<=65535)),"Invalid target turn policy");}
        if(c.op==ScriptOp::Attach||c.op==ScriptOp::Detach){require(c.integers[0]>=0&&c.integers[0]<=1,"Invalid attachment policy");
            const auto split=c.name.find('#');require(c.op==ScriptOp::Attach?(split!=c.name.npos&&split>0&&split+1<c.name.size()&&c.name.find('#',split+1)==c.name.npos):split==c.name.npos,"Invalid attachment binding");}
        if(c.op==ScriptOp::PositionCurve)require(c.numbers[6]>0&&c.numbers[6]<=65535,"Invalid position curve duration");
        if(c.op==ScriptOp::PositionKeys){
            require(nf>=4&&nf<=1024&&nf%4==0&&c.integers[0]>=0&&c.integers[0]<=1&&c.integers[1]>=0&&c.integers[1]<=1,"Invalid keyed path command");
            std::vector<Key> keys;for(size_t j=0;j<nf;j+=4)keys.push_back({c.numbers[j],{c.numbers[j+1],c.numbers[j+2],c.numbers[j+3]},{},{}});
            validatePath(keys,c.integers[0]!=0);
        }
    }
}
SceneScript::SceneScript(const Scene &scene,const ScriptProgram &program,ScriptHost &host)
    :scene_(scene),program_(program),host_(host),ownedAnimation_(std::make_unique<AnimationController>(scene)),animation_(*ownedAnimation_){program.validate();}
SceneScript::SceneScript(const Scene &scene,const ScriptProgram &program,ScriptHost &host,AnimationController& animation)
    :scene_(scene),program_(program),host_(host),animation_(animation){
    require(&animation.scene()==&scene,"Event animation owner belongs to a different scene");program.validate();
}
int32_t ScriptHost::query(const std::string& service,uint32_t,double){throw std::runtime_error("Unconnected native query: "+service);}
void SceneScript::setFlags(uint32_t first,uint32_t width,uint32_t value){require(width>0&&width<=16&&first<8192&&width<=8192-first,"Invalid flag span");for(uint32_t i=0;i<width;++i)flags_[first+i]=((value>>i)&1)!=0;}
uint32_t SceneScript::flags(uint32_t first,uint32_t width)const{require(width>0&&width<=16&&first<8192&&width<=8192-first,"Invalid flag span");uint32_t value=0;for(uint32_t i=0;i<width;++i)if(flags_[first+i])value|=1u<<i;return value;}
void SceneScript::setVariable(uint32_t id,int32_t value){require(id<4096,"Invalid script variable");variables_[id]=value;}
int32_t SceneScript::variable(uint32_t id)const{require(id<4096,"Invalid script variable");const auto i=variables_.find(id);return i==variables_.end()?0:i->second;}
bool SceneScript::waiting(const Wait &w,double tick){
    if(w.op==ScriptOp::WaitTicks||w.op==ScriptOp::StartTimer)return tick<w.until;
    if(w.op==ScriptOp::WaitClip)return !animation_.complete(w.node,tick);
    if(w.op==ScriptOp::WaitMotion)return !animation_.eventMotionReady(w.node,tick);
    if(w.op==ScriptOp::WaitTurn)return !animation_.turnComplete(w.node);
    if(w.op==ScriptOp::WaitPosition)return !animation_.positionComplete(w.node,tick);
    return host_.busy(w.service,w.selector,tick);
}
void SceneScript::update(uint64_t tick,ScriptInput input){
    consumedInput_=0;
    require(tick<=1000000000&&(!started_||tick==lastTick_+1),"Native script requires consecutive authored updates");started_=true;lastTick_=tick;
    animation_.advanceMotions(double(tick)); // Queues continue while script/dialogue waits or has stopped.
    const auto execute=[&](){
    bool blocked=false;for(auto i=waits_.begin();i!=waits_.end();){if(!waiting(*i,double(tick)))i=waits_.erase(i);else{blocked|=!i->background;++i;}}
    // The source's background timeout is a queryable variable, not a blocking
    // wait. The converter assigns it a semantic variable in the native program.
    setVariable(1100,std::any_of(waits_.begin(),waits_.end(),[](const Wait&w){return w.background;})?1:0);
    if(stopped_||blocked)return;
    for(unsigned budget=0;budget<1024;++budget){require(cursor_<program_.code.size(),"Native script fell off program");const auto &c=program_.code[cursor_++];++executed_;bool again=c.batch;
        const auto &i=c.integers;const auto &f=c.numbers;const auto at=double(tick);
        const auto node=[&](const std::string& name){return animation_.resolve(name);};
        switch(c.op){
        case ScriptOp::Stop:stopped_=true;return;
        case ScriptOp::Yield:return;
        case ScriptOp::NoOp:break;
        case ScriptOp::HostQuery:setVariable(i[0],host_.query(c.name,uint32_t(i[1]),at));break;
        case ScriptOp::StopMotion:animation_.stopMotion(at,node(c.name));break;
        case ScriptOp::Tint:animation_.tint(at,node(c.name),{f[0],f[1],f[2],f[3]},i.empty()?0:i[0]);break;
        case ScriptOp::Jump:cursor_=c.target;again=true;break;
        case ScriptOp::BranchFlags:if(compare(int32_t(flags(i[0],i[1])),i[2],i[3])){cursor_=c.target;again=true;}break;
        case ScriptOp::BranchVariable:if(compare(variable(i[0]),i[1],i[2])){cursor_=c.target;again=true;}break;
        case ScriptOp::BranchButtons:{const auto buttons=i[1]?input.held:input.pressed;const bool matched=i[2]?(buttons&uint32_t(i[0]))==uint32_t(i[0]):(buttons&uint32_t(i[0]))!=0;if(matched){consumedInput_|=buttons&uint32_t(i[0]);cursor_=c.target;again=true;}break;}
        case ScriptOp::SetFlags:setFlags(i[0],i[1],i[2]);break;
        case ScriptOp::Query:{const auto value=animation_.query(node(c.name),at,i[1]);require(value.has_value(),"Native script query has no authored control");
            require(std::isfinite(*value)&&double(*value)>=std::numeric_limits<int32_t>::min()&&double(*value)<=std::numeric_limits<int32_t>::max(),"Native query exceeds integer range");setVariable(i[0],int32_t(*value));break;}
        case ScriptOp::Timeline:animation_.timeline(at,f[0],f[1]);break;
        case ScriptOp::Play:{ClipRequest r;r.first=f[0];r.last=f[1];r.speed=f[2];r.markers=i[0]!=0;r.nextKey=i[1]!=0;r.descendants=i[2]!=0;r.sharedRange=i[3]!=0;r.replace=i[4]!=0;animation_.play(at,node(c.name),r);break;}
        case ScriptOp::Motion:animation_.playMotion(at,c.name,ClipMode(i[0]),f[0]);break;
        case ScriptOp::RequestMotion:animation_.requestMotion(at,c.name,MotionRequest{f[0],f[1],f[2],f[3],i[1],i[0]!=0});break;
        case ScriptOp::TravelMotion:animation_.requestMotion(at,c.name,MotionRequest{f[0],f[1],f[2],f[3],i[1],i[0]!=0,i[2]!=0,i[3]!=0});break;
        case ScriptOp::MotionState:{const auto split=c.name.find('#');MotionStateRequest r{c.name.substr(split+1),i[0]!=0,i[1]!=0,i[2]!=0,f[0],{}};
            if(i[3])r.blend=f[1];animation_.requestMotionState(at,c.name.substr(0,split),r);break;}
        case ScriptOp::PrepareWaypoints:animation_.prepareWaypoints(at,c.name);break;
        case ScriptOp::StartWaypoints:animation_.startWaypoints(at,node(c.name));break;
        case ScriptOp::StopWaypoints:animation_.stopWaypoints(at,node(c.name));break;
        case ScriptOp::AimWeights:animation_.aim().setWeights(at,animation_.poseOwner(node(c.name)),f);break;
        case ScriptOp::HeadAim:{const auto split=c.name.find('#');AimRequest request;
            request.kind=AimKind(i[0]);request.smooth=i[1]!=0;request.pitch=f[0];request.yaw=f[1];request.offsetPitch=f[2];request.offsetYaw=f[3];request.duration=f[4];
            if(request.kind==AimKind::Node)request.target=node(c.name.substr(split+1));
            animation_.aim().request(at,animation_.poseOwner(node(c.name.substr(0,split))),request);break;}
        case ScriptOp::SelectModel:animation_.selectModel(at,node(c.name),uint32_t(i[0]));break;
        case ScriptOp::UnloadActor:animation_.unloadActor(at,node(c.name));break;
        case ScriptOp::Turn:animation_.turn(at,node(c.name),{f[0],f[1],f[2]},f[3],f[4]);break;
        case ScriptOp::TurnTo:{const auto split=c.name.find('#');animation_.turnTo(at,node(c.name.substr(0,split)),node(c.name.substr(split+1)),f[0],f[1],f[2],f[3]);break;}
        case ScriptOp::ReadFlags:setVariable(i[0],int32_t(flags(i[1],i[2])));break;
        case ScriptOp::Attach:{const auto split=c.name.find('#');animation_.attach(at,node(c.name.substr(0,split)),node(c.name.substr(split+1)),i[0]!=0);break;}
        case ScriptOp::Detach:animation_.attach(at,node(c.name),{},i[0]!=0);break;
        case ScriptOp::Enable:animation_.enable(at,node(c.name),i[0]!=0,i[1]!=0);break;
        case ScriptOp::EnableDraws:animation_.enableDraws(at,i[0]!=0);break;
        case ScriptOp::SetVariable:setVariable(i[0],i[1]);break;
        case ScriptOp::QueryClip:setVariable(i[0],animation_.complete(node(c.name),at)?0:1);break;
        case ScriptOp::ReleaseClip:animation_.release(at,node(c.name),i[0]!=0);break;
        case ScriptOp::ClearClipWaits:std::erase_if(waits_,[](const Wait &w){return w.op==ScriptOp::WaitClip;});break;
        case ScriptOp::Camera:{const auto camera=scene_.find(c.name);require(scene_.nodes[camera].fov>0,"Script selected a non-camera");camera_=camera;break;}
        case ScriptOp::Position:{
            const auto id=node(c.name);
            const Vec3 next{f[0],f[1],f[2]};
            // Instant root placement (28adb0), not continuous root motion,
            // paths or child-local offsets. Only roots have world-space deltas.
            if(animation_.attachmentParent(id,at)<0){
                const auto old=animation_.localPosition(id,at);
                host_.placedRoot(id,{next[0]-old[0],next[1]-old[1],next[2]-old[2]});
            }
            animation_.position(at,id,next);break;}
        case ScriptOp::PositionCurve:animation_.positionCurve(at,node(c.name),{f[0],f[1],f[2]},{f[3],f[4],f[5]},f[6]);break;
        case ScriptOp::PositionKeys:{std::vector<Key> keys;for(size_t j=0;j<f.size();j+=4)keys.push_back({f[j],{f[j+1],f[j+2],f[j+3]},{},{}});
            animation_.positionKeys(at,node(c.name),std::move(keys),i[0]!=0,PathTangents(i[1]));break;}
        case ScriptOp::Rotation:animation_.rotation(at,node(c.name),{f[0],f[1],f[2]});break;
        case ScriptOp::CameraFov:animation_.cameraFov(at,scene_.find(c.name),f[0]);break;
        case ScriptOp::CameraParameter:animation_.cameraParameter(at,scene_.find(c.name),LensProperty(i[0]),f[0],f[1],i[1]?std::optional<float>(f[2]):std::nullopt);break;
        case ScriptOp::CameraReset:animation_.resetCameraMovement(at,scene_.find(c.name));break;
        case ScriptOp::Opacity:{if(c.name.starts_with("Actor/"))animation_.opacity(at,node(c.name),f[0]);
            else{const auto n=std::find_if(scene_.nodes.begin(),scene_.nodes.end(),[&](const Node &n){return n.name==c.name;});if(n!=scene_.nodes.end())animation_.opacity(at,size_t(n-scene_.nodes.begin()),f[0]);}break;}
        case ScriptOp::WaitClip:case ScriptOp::WaitPosition:case ScriptOp::WaitMotion:case ScriptOp::WaitTurn:waits_.push_back({{},0,0,node(c.name),c.op,false});break;
        case ScriptOp::WaitTicks:waits_.push_back({{},0,at+f[0],0,c.op,false});break;
        case ScriptOp::StartTimer:waits_.push_back({{},0,at+f[0],0,c.op,true});break;
        case ScriptOp::ResetTimer:std::erase_if(waits_,[](const Wait &w){return w.op==ScriptOp::StartTimer;});break;
        case ScriptOp::WaitService:waits_.push_back({c.name,uint32_t(i[0]),0,0,c.op,false});break;
        case ScriptOp::Service:
            // Script locals and animation ownership belong to this exact
            // interpreter, not to a shared audio or dialogue service.
            if(c.name=="suspend_waypoints"||c.name=="actor_play_speed"){
                const auto id=uint32_t(i[0]);
                const auto actor=node("Actor/"+std::to_string(id&65535)+":"+std::to_string(id>>16));
                if(c.name=="suspend_waypoints")animation_.suspendWaypoints(at,actor,i[1]!=0);
                else animation_.setMotionSpeed(at,actor,std::bit_cast<float>(i[1]));
            }else if(c.name=="clock_capture")setVariable(i[0],host_.query("clock_ticks",0,at));
            else if(c.name=="local_add")setVariable(i[0],int32_t(uint32_t(variable(i[0]))+uint32_t(i[1])));
            else if(c.name=="clock_commit_schedules"){
                const int32_t ticks[]{variable(i[0])};
                host_.request("clock_commit_ticks",ticks,at);
            }else host_.request(c.name,i,at);
            break;
        }
        require(waits_.size()<=8,"Native script wait budget exceeded");if(!again)return;
    }
    throw std::runtime_error("Native script instruction budget exceeded (non-yielding loop)");
    };execute();animation_.updateAim(double(tick));
}
}
