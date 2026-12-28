#include "environment.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <set>
#include <stdexcept>
#include <tuple>
namespace radiata::scene {
namespace {void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}}
Environment::Environment(const Scene& scene,const std::filesystem::path& path):nodes_(scene.nodes.size()){
    require(std::filesystem::file_size(path)<=8*1024*1024,"Environment catalog exceeds budget");
    std::ifstream in(path);std::string magic;size_t count=0,total=0;
    require(bool(in>>magic>>count)&&count<=4096,"Invalid environment catalog");
    const bool optics=magic=="RADIATA_SCENE_ENVIRONMENT_V2";
    require(optics||magic=="RADIATA_SCENE_ENVIRONMENT_V1","Unknown environment catalog");
    std::set<std::tuple<size_t,int32_t,uint32_t>> unique;
    for(size_t i=0;i<count;++i){std::string owner,node;Binding b{};uint32_t cubic;size_t keys;
        require(bool(in>>std::quoted(owner)>>std::quoted(node)>>b.property>>cubic>>b.before>>b.after>>keys)&&
            b.property<=(optics?3u:2u)&&cubic<=1&&b.before<=2&&b.after<=2&&keys>0&&keys<=100000,"Invalid environment binding");
        b.owner=scene.find(owner);b.node=node.empty()?-1:int32_t(scene.find(node));
        require((b.property==2)==(b.node==-1),"Invalid environment target");
        if(b.property==3){
            require(scene.nodes[b.node].fov>0&&keys==1&&!cubic&&!b.before&&!b.after,"Invalid map lens binding");
        }else if(b.node>=0){int32_t parent=b.node;while(parent>=0&&size_t(parent)!=b.owner)parent=scene.nodes[parent].parent;
            require(parent>=0,"Environment target escapes map owner");}
        require(unique.emplace(b.owner,b.node,b.property).second,"Duplicate environment property");
        b.curve.cubic=cubic!=0;b.curve.dimensions=(b.property==1||b.property==3)?1:3;
        b.curve.repeatBefore=b.before==1;b.curve.repeatAfter=b.after==1;
        total+=keys;require(total<=100000,"Environment key budget exceeded");
        for(size_t k=0;k<keys;++k){Key key{};require(bool(in>>key.time)&&std::isfinite(key.time),"Invalid environment key time");
            for(auto* vector:{&key.value,&key.incoming,&key.outgoing})for(float& v:*vector)
                require(bool(in>>v)&&std::isfinite(v),"Invalid environment key value");
            if(b.property==3)require(key.value[0]>=.25f&&key.value[0]<=4.f,"Invalid map film gate");
            require(b.curve.keys.empty()||key.time>b.curve.keys.back().time,"Non-increasing environment curve");
            b.curve.keys.push_back(key);}
        bindings_.push_back(std::move(b));}
    require(!(in>>magic),"Trailing environment catalog");
    // The paired sky and stars use the same day sampler as their colours.
    // Keep these visibility curves in the scene format but sample them on
    // the world clock, not on elapsed time since arriving on this map.
    for(const auto& channel:scene.channels){
        if(channel.property!=Property::Visibility||channel.node<0||channel.dimensions!=1)continue;
        const auto& node=scene.nodes.at(channel.node);
        const auto leaf=std::string_view(node.name).substr(node.name.rfind('/')+1);
        if(node.parent<0||!node.name.starts_with("Map/")||
           !(leaf.starts_with("WLD_sky")||leaf.starts_with("WLD_star")))continue;
        if(channel.keys.empty()||channel.keys.front().time!=0||channel.keys.back().time<119)continue;
        bindings_.push_back({size_t(node.parent),channel.node,4,0,0,channel});
    }
}
float Environment::phase(const std::array<int32_t,5>& clock){
    constexpr int32_t ranges[]={365,24,60,60,60};for(size_t i=0;i<5;++i)
        require(clock[i]>=0&&clock[i]<ranges[i],"Invalid environment clock");
    const auto dayTicks=((clock[1]*60+clock[2])*60+clock[3])*60+clock[4];
    // Source world sampler's exact divisor, not an assumed 120/24 mapping.
    return float(dayTicks)/43563.f;
}
void Environment::apply(Frame& frame,const std::array<int32_t,5>& clock)const{
    require(frame.nodes.size()==nodes_,"Environment/frame mismatch");const float time=phase(clock);bool ambient=false,gate=false;
    for(const auto& b:bindings_){if(!frame.nodes[b.owner].visible)continue;
        const auto& keys=b.curve.keys;
        if(keys.size()>1)require(!(b.before==2&&time<keys.front().time)&&!(b.after==2&&time>keys.back().time),
            "World clock exceeds characterized environment curve range");
        const auto value=sample(b.curve,time);
        if(b.property==4){
            frame.nodes[b.node].visible=value[0]>=.5f;
        }else if(b.property==3){
            // The shared event camera outlives individual map roots. Apply the
            // active map's gate to the evaluated focal length, retaining zoom,
            // aspect selection and animation without changing the script.
            require(!gate&&frame.cameraFov.size()==nodes_,"Ambiguous or missing environment camera");
            gate=true;
            auto& angle=frame.cameraFov.at(b.node);
            angle=2.f*std::atan(std::tan(angle*.5f)*value[0]);
        }else if(b.property==2){require(!ambient,"Multiple active ambient map owners");ambient=true;
            for(size_t i=0;i<3;++i)frame.ambient[i]=std::max(0.f,value[i]);}
        else if(b.property==0){for(size_t i=0;i<3;++i)frame.nodes[b.node].color[i]*=value[i];}
        else frame.nodes[b.node].color[3]*=std::clamp(value[0],0.f,1.f);
    }
}
}
