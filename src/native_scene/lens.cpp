#include "lens.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace radiata::scene {
namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
void validValue(LensProperty property,float value){
    require(std::isfinite(value)&&std::abs(value)<=1e8f,"Invalid native lens value");
    if(property==LensProperty::Scale||property==LensProperty::Zoom)require(value>0,"Nonpositive native focal multiplier");
    if(property==LensProperty::FieldOfView)require(value>0&&value<3.14159265f,"Invalid base camera angle");
    if(property==LensProperty::Focus)require(value>=0,"Negative native focus distance");
}
}
float LensController::value(size_t camera,LensProperty property,double at)const{
    require(std::isfinite(at)&&at>=0&&at<=1e9&&uint32_t(property)<=uint32_t(LensProperty::Focus)&&scene_.nodes.at(camera).fov>0,"Invalid native lens query");
    if(const auto h=history_.find({camera,property});h!=history_.end()){
        const auto p=std::upper_bound(h->second.begin(),h->second.end(),at,[](double t,const Change& c){return t<c.at;});
        if(p!=h->second.begin()){
            const auto& c=*(p-1);if(!c.curve.keys.empty())return sample(c.curve,float(at-c.at))[0];
            if(c.duration==0)return c.last;
            const auto t=float(std::clamp((at-c.at)/c.duration,0.0,1.0));
            return c.first+(c.last-c.first)*(t*t*(3-2*t));
        }
    }
    switch(property){case LensProperty::Scale:case LensProperty::Zoom:return 1;
    case LensProperty::FieldOfView:return scene_.nodes[camera].fov;
    case LensProperty::Aperture:return 1;
    case LensProperty::Roll:case LensProperty::Focus:return 0;}
    throw std::runtime_error("Unknown native lens property");
}
void LensController::request(double at,size_t camera,LensProperty property,float target,float duration,std::optional<float> first){
    const auto current=value(camera,property,at);
    require(std::isfinite(duration)&&std::abs(duration)<=65535,"Invalid native lens duration");
    // A negative duration cancels the property controller without changing
    // the value. Its discarded target is not applied even for a zero target.
    if(duration<0){target=current;first=current;duration=0;}
    else {validValue(property,target);if(first)validValue(property,*first);}
    const float start=duration>0?first.value_or(current):target;
    auto& history=history_[{camera,property}];
    require(history.empty()||at>=history.back().at,"Lens requests must be chronological");
    const Change change{at,start,target,duration,{}};
    if(!history.empty()&&history.back().at==at)history.back()=change;
    else{require(history.size()<65536,"Native lens history exceeds budget");history.push_back(change);}
}
void LensController::requestKeys(double at,size_t camera,LensProperty property,std::vector<Key> keys){
    (void)value(camera,property,at); // Validate owner, property and request clock.
    require(!keys.empty()&&keys.size()<=1024&&keys.front().time==0,"Invalid lens key count/start");
    float previous=-1;
    for(const auto& key:keys){
        require(std::isfinite(key.time)&&key.time>previous&&key.time<=65535,"Invalid lens key time");
        validValue(property,key.value[0]);
        require(std::isfinite(key.incoming[0])&&std::isfinite(key.outgoing[0])&&
            std::abs(key.incoming[0])<=1e8f&&std::abs(key.outgoing[0])<=1e8f,"Invalid lens tangent");
        previous=key.time;
    }
    auto& history=history_[{camera,property}];
    require(history.empty()||at>=history.back().at,"Lens requests must be chronological");
    Change change{at,keys.front().value[0],keys.back().value[0],keys.back().time,{}};
    change.curve.dimensions=1;change.curve.cubic=true;change.curve.keys=std::move(keys);
    if(!history.empty()&&history.back().at==at)history.back()=std::move(change);
    else{require(history.size()<65536,"Native lens history exceeds budget");history.push_back(std::move(change));}
}
void LensController::apply(Frame& frame,double at)const{
    if(history_.empty())return;
    require(frame.cameraFov.size()==scene_.nodes.size(),"Native lens frame mismatch");
    frame.cameraRoll.resize(scene_.nodes.size());frame.cameraAperture.resize(scene_.nodes.size());frame.cameraFocus.resize(scene_.nodes.size());
    for(size_t i=0;i<scene_.nodes.size();++i)if(scene_.nodes[i].fov>0){
        const auto base=value(i,LensProperty::FieldOfView,at),scale=value(i,LensProperty::Scale,at),zoom=value(i,LensProperty::Zoom,at);
        frame.cameraFov[i]=scale==1&&zoom==1?base:2*std::atan(std::tan(base*.5f)/(scale*zoom));
        frame.cameraRoll[i]=value(i,LensProperty::Roll,at);frame.cameraAperture[i]=std::clamp(value(i,LensProperty::Aperture,at),.5f,44.f);
        frame.cameraFocus[i]=value(i,LensProperty::Focus,at);
    }
}
}
