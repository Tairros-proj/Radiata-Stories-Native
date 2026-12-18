#include "motion_graph.h"
#include <fstream>
#include <iomanip>
#include <cmath>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
std::string name(std::istream& in){std::string value;require(bool(in>>std::quoted(value))&&!value.empty()&&value.size()<=256&&value.find('\0')==value.npos,"Invalid motion graph name");return value;}
size_t count(std::istream& in,size_t limit){size_t n=0;require(bool(in>>n)&&n<=limit,"Invalid motion graph count");return n;}
MotionEdge edge(std::istream& in){MotionEdge e;e.state=name(in);unsigned wait,travel;
    require(bool(in>>e.blend>>e.first>>wait>>travel)&&std::isfinite(e.blend)&&std::isfinite(e.first)&&e.blend>=0&&e.blend<=65535&&e.first>=0&&e.first<=1e9f&&
        !(e.first>0&&e.blend>0)&&wait<=1&&travel<=1,"Invalid motion graph edge");e.boundary=wait!=0;e.blendTranslation=travel!=0;return e;}
}
MotionGraph MotionGraph::load(const std::filesystem::path& path){
    require(std::filesystem::file_size(path)<=4*1024*1024,"Motion graph file exceeds budget");
    std::ifstream in(path);std::string magic;require(bool(in>>magic)&&magic=="RADIATA_MOTION_GRAPH_V1","Invalid motion graph header");
    MotionGraph result;const auto states=count(in,256),entries=count(in,256),resumes=count(in,256);
    require(states&&entries,"Empty native motion graph");size_t total=0;
    for(size_t i=0;i<states;++i){auto key=name(in);MotionState state;state.motion=name(in);
        const auto next=count(in,1),actions=count(in,256);total+=actions;require(total<=65536,"Motion graph transition budget exceeded");
        if(next)state.next=edge(in);
        for(size_t a=0;a<actions;++a){auto action=name(in);auto e=edge(in);require(state.actions.emplace(action,std::move(e)).second,"Duplicate graph action");}
        require(result.states.emplace(key,std::move(state)).second,"Duplicate graph state");}
    auto read=[&](size_t n,auto& values){for(size_t i=0;i<n;++i){auto key=name(in);auto e=edge(in);require(values.emplace(key,std::move(e)).second,"Duplicate graph entry");}};
    read(entries,result.entries);read(resumes,result.resumes);
    if(in>>magic){
        Facing facing;
        require(magic=="facing"&&bool(in>>facing.rate>>facing.tolerance)&&
                facing.rate>0&&facing.rate<=3.141593f&&facing.tolerance>0&&facing.tolerance<=3.141593f,
                "Invalid movement facing profile");
        result.facing=facing;
        require(!(in>>magic),"Trailing motion graph data");
    }
    auto valid=[&](const auto& e){require(result.states.contains(e.state),"Unresolved motion graph destination");};
    for(const auto& [key,state]:result.states){if(state.next){require(!state.next->boundary,"Automatic graph edge cannot defer");valid(*state.next);}
        for(const auto& [action,e]:state.actions){require(result.entries.contains(action),"Unresolved motion graph action");valid(e);}}
    for(const auto& [action,e]:result.entries)valid(e);
    for(const auto& [action,e]:result.resumes){require(result.entries.contains(action),"Unresolved motion graph resume");valid(e);}
    return result;
}
}
