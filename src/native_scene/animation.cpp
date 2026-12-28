#include "animation.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <limits>
#include <type_traits>
#include <DirectXMath.h>

namespace radiata::scene {
namespace {
void require(bool ok,const char *message){if(!ok)throw std::runtime_error(message);}
void validTime(double at){require(std::isfinite(at)&&at>=0&&at<=1e9,"Invalid native script time");}
template<class T> void append(std::vector<T> &history,T value){
    validTime(value.at);
    require(history.empty()||value.at>=history.back().at,"Native script commands must be chronological");
    if(!history.empty()&&value.at==history.back().at)history.back()=value;
    else {require(history.size()<65536,"Native animation history budget exceeded");history.push_back(value);}
}
}
AnimationController::AnimationController(const Scene &scene):scene_(scene),clocks_(scene.nodes.size()),gates_(scene.nodes.size()),
    positions_(scene.nodes.size()),rotations_(scene.nodes.size()),scales_(scene.nodes.size()),lenses_(scene),aim_(scene),authoredTransforms_(scene.nodes.size()){
    for(const auto &c:scene.channels)if(!c.keys.empty())duration_=std::max(duration_,c.keys.back().time);
    for(const auto &c:scene.quaternions)if(!c.keys.empty())duration_=std::max(duration_,c.keys.back().time);
    for(const auto& c:scene.channels)if(c.node>=0&&(c.property==Property::Position||c.property==Property::Rotation||c.property==Property::Scale))authoredTransforms_.at(c.node)=true;
    for(const auto& c:scene.quaternions)authoredTransforms_.at(c.node)=true;
    timeline_.push_back({0,{0,duration_,1,ClipMode::Once}});
}
const AnimationController::Clock *AnimationController::clockAt(const std::vector<Clock> &history,double at){
    const auto i=std::upper_bound(history.begin(),history.end(),at,[](double t,const Clock &c){return t<c.at;});
    return i==history.begin()?nullptr:&*(i-1);
}
float AnimationController::time(const Clock &c,double at){
    if(c.clip.mode==ClipMode::Hold)return c.clip.first;
    double elapsed=c.elapsed+std::max(0.0,at-c.at)*c.clip.speed;
    if(c.authored){
        const double cursor=c.clip.first+elapsed,length=double(c.clip.last)-c.repeatFirst;
        if(cursor<c.clip.last)return float(cursor);
        if(c.repeats==0||(c.repeats>0&&cursor>=c.clip.last+length*c.repeats))return c.clip.last;
        return float(c.repeatFirst+std::fmod(cursor-c.clip.last,length));
    }
    const double length=double(c.clip.last)-c.clip.first;
    if(c.clip.mode==ClipMode::Loop&&length>0&&elapsed>length)elapsed=std::fmod(elapsed,length);
    return float(c.clip.first+std::min(elapsed,length));
}
void AnimationController::discardHistoryBefore(double oldest){
    validTime(oldest);
    auto trim=[oldest](auto& history){
        if(history.size()<2||history[1].at>oldest)return;
        auto after=std::upper_bound(history.begin(),history.end(),oldest,[](double t,const auto& key){return t<key.at;});
        history.erase(history.begin(),after-1);
    };
    trim(timeline_);
    for(auto& h:positions_)trim(h);
    for(auto& h:rotations_)trim(h);
    for(auto& h:scales_)trim(h);
    for(auto& h:clocks_)trim(h);
    for(auto& h:gates_)trim(h);
    for(auto& [id,h]:orientations_)trim(h);
    for(auto& [id,h]:motionHistory_)trim(h);
}
void AnimationController::timeline(double at,float ticks,float speed){
    require(std::isfinite(ticks)&&ticks>=0&&ticks<=duration_&&std::isfinite(speed)&&speed>=0,"Invalid native timeline");
    append(timeline_,Clock{at,{ticks,duration_,speed,speed==0?ClipMode::Hold:ClipMode::Once}});
}
const AnimationController::Motion *AnimationController::motionAt(size_t node,double at)const{
    // Binding rejects overlapping actor skeletons, so only one history can
    // own this node. A different clip for that actor may omit the node.
    if(node>=motionOwner_.size()||motionOwner_[node]==size_t(-1))return nullptr;
    const auto owner=motionHistory_.find(motionOwner_[node]);
    if(owner==motionHistory_.end())return nullptr;
    const auto& history=owner->second;
    const auto found=std::upper_bound(history.begin(),history.end(),at,[](double t,const MotionClock& c){return t<c.at;});
    if(found==history.begin()||!(found-1)->motion)return nullptr;
    const auto& motion=*(found-1)->motion;
    return std::find(motion.nodes.begin(),motion.nodes.end(),node)!=motion.nodes.end()?&motion:nullptr;
}
const Channel *AnimationController::controlAt(size_t node,double at,uint32_t slot)const{
    require(node<scene_.nodes.size()&&slot<=15,"Invalid control binding query");
    if(const auto motion=motionAt(node,at)){
        for(const auto& channel:motion->channels)if(channel.node==int32_t(node)&&channel.property==Property::Control&&channel.axis==slot)return &channel;
        return nullptr; // A new clip must not inherit markers from an older bank.
    }return scene_.control(node,slot);
}
Clip AnimationController::resolve(double at,size_t node,const ClipRequest &r)const{
    require(node<scene_.nodes.size()&&r.slot<=15,"Invalid native clip binding");
    require(std::isfinite(r.first)&&std::isfinite(r.last)&&std::isfinite(r.speed)&&r.speed>=0,"Invalid native clip request");
    require(!(r.markers&&r.nextKey),"Ambiguous native clip selection");
    Clip c{r.first,r.last,r.speed,r.mode};const auto *control=controlAt(node,at,r.slot);
    const auto motion=motionAt(node,at);const float duration=motion?motion->duration:duration_;
    if(control&&(r.markers||r.nextKey))usedControls_.emplace(node,r.slot);
    // Original marker controller starts with the animation's full range and
    // replaces endpoints for matching markers. Last duplicate wins.
    if(r.markers){c.first=0;c.last=duration;if(control){c.first=markerTime(*control,r.first).value_or(c.first);c.last=markerTime(*control,r.last).value_or(c.last);}}
    else if(r.nextKey)c.last=control?nextKeyTime(*control,r.first).value_or(duration):duration;
    require(c.first>=0&&c.last>=c.first,"Invalid native clip range");return c;
}
void AnimationController::play(double at,size_t node,const ClipRequest &r){
    validTime(at);const auto root=resolve(at,node,r);std::vector<std::pair<size_t,Clip>> selected;
    for(const auto i:targets(node,r.descendants))selected.emplace_back(i,r.sharedRange?root:resolve(at,i,r));
    // Validate the whole subtree before changing any actor.
    for(const auto &[i,c]:selected){(void)c;require(clocks_[i].empty()||at>=clocks_[i].back().at,"Native script commands must be chronological");
        require(clocks_[i].size()<65536,"Native animation history budget exceeded");}
    for(const auto &[i,c]:selected)if(r.replace||!clockAt(clocks_[i],at)||complete(i,at))append(clocks_[i],Clock{at,c});
}
std::vector<size_t> AnimationController::targets(size_t node,bool descendants)const{
    require(node<scene_.nodes.size(),"Invalid native actor");std::vector<size_t> result{node};
    if(descendants)for(size_t i=node+1;i<scene_.nodes.size();++i){
        int32_t parent=scene_.nodes[i].parent;size_t limit=scene_.nodes.size();
        while(parent>=0&&size_t(parent)!=node){require(limit--!=0,"Cyclic native actor hierarchy");parent=scene_.nodes.at(size_t(parent)).parent;}
        if(parent>=0)result.push_back(i);
    }return result;
}
void AnimationController::release(double at,size_t node,bool descendants){
    const auto selected=targets(node,descendants);
    for(const auto i:selected)append(clocks_.at(i),Clock{at,{0,0,0,ClipMode::Timeline}});
    for(auto &[root,history]:motionHistory_)if(std::find(selected.begin(),selected.end(),root)!=selected.end()){
        append(history,MotionClock{at,{}});++motionGenerations_[root];motionOwners_.erase(root);graphOwners_.erase(root);movements_.erase(root);}
}
void AnimationController::enable(double at,size_t node,bool visible,bool descendants){
    for(const auto i:targets(node,descendants)){auto &history=gates_.at(i);const auto opacity=history.empty()?1:history.back().opacity;append(history,Gate{at,visible,opacity,true});}
}
void AnimationController::stopMotion(double at,size_t actor){
    validTime(at);advanceMotions(at);const auto selected=targets(actor,true);
    // The source destroys the motion controller, not the evaluated skeleton.
    // Retain its immutable curves at the last sample (including pre-roll),
    // while releasing queues and root travel. Historical frames stay intact.
    for(const auto node:selected){const auto held=animationTime(node,at);append(clocks_[node],Clock{at,{held,held,0,ClipMode::Hold}});}
    motionOwners_.erase(actor);graphOwners_.erase(actor);movements_.erase(actor);
}
Vec4 AnimationController::Tint::sample(double tick)const{
    if(!duration||tick>=at+duration)return value;
    auto result=from;
    const float amount=float(std::clamp((tick-at)/duration,0.,1.));
    for(size_t i=0;i<result.size();++i)result[i]+=amount*(value[i]-from[i]);
    return result;
}
void AnimationController::tint(double at,size_t node,Vec4 value,double duration){
    require(node<scene_.nodes.size(),"Invalid tint actor");for(float f:value)require(std::isfinite(f)&&f>=0&&f<=16,"Invalid material multiplier");
    require(duration>=0&&duration<=65535,"Invalid tint duration");
    auto& history=tints_[node];
    const auto from=history.empty()?Vec4{1,1,1,1}:history.back().sample(at);
    append(history,Tint{at,duration,from,value});
}
void AnimationController::enableDraws(double at,bool visible){
    for(size_t i=0;i<scene_.nodes.size();++i)if(scene_.nodes[i].mesh>=0)enable(at,i,visible);
    for(const auto &emitter:scene_.emitters)enable(at,emitter.node,visible);
}
void AnimationController::opacity(double at,size_t node,float value){
    require(std::isfinite(value)&&value>=0&&value<=1,"Invalid native actor opacity");
    auto &history=gates_.at(node);const auto visible=history.empty()?true:history.back().visible;
    const auto explicitVisibility=!history.empty()&&history.back().explicitVisibility;append(history,Gate{at,visible,value,explicitVisibility});
}
float AnimationController::timelineTime(double at)const{validTime(at);return time(*clockAt(timeline_,at),at);}
void AnimationController::position(double at,size_t node,Vec3 value){
    for(float x:value)require(std::isfinite(x),"Nonfinite actor placement");append(positions_.at(node),Placement{at,value});
}
void AnimationController::rotation(double at,size_t node,Vec3 value){
    for(float x:value)require(std::isfinite(x),"Nonfinite actor orientation");append(rotations_.at(node),Placement{at,value});turns_.erase(node);
}
void AnimationController::turn(double at,size_t actor,Vec3 target,float rate,float blend){
    using namespace DirectX;validTime(at);require(actor<scene_.nodes.size()&&std::isfinite(rate)&&rate>0&&rate<=3.14159265359f&&std::isfinite(blend)&&blend>=0&&blend<=65535,"Invalid native turn policy");
    for(float x:target)require(std::isfinite(x)&&std::abs(x)<=6.28318531f,"Invalid turn target");advanceMotions(at);
    Vec4 q;XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(q.data()),XMQuaternionConjugate(XMQuaternionRotationRollPitchYaw(target[0],target[1],target[2])));
    float previous=turnRates_.contains(actor)?turnRates_.at(actor):3.14159265359f;
    if(const auto old=turns_.find(actor);old!=turns_.end()&&old->second.blend>0){const auto& t=old->second;previous=t.previousRate+(t.rate-t.previousRate)*float(std::clamp((at-t.at)/t.blend,0.0,1.0));}
    turns_.insert_or_assign(actor,Turn{q,rate,previous,blend,at,at});turnRates_[actor]=rate;
}
void AnimationController::turnTo(double at,size_t actor,size_t target,float yawOffset,float rate,float blend,float duration){
    require(target<scene_.nodes.size()&&std::isfinite(yawOffset)&&std::abs(yawOffset)<=6.28318531f&&
        std::isfinite(duration)&&(duration==-1||(duration>0&&duration<=65535)),"Invalid turn target owner");
    advanceMotions(at);
    const auto yaw=[&]{
        if(attachmentParent(actor,at)<0&&attachmentParent(target,at)<0){
            const auto a=localTransform(actor,at).position,b=localTransform(target,at).position;
            return std::atan2(b[0]-a[0],b[2]-a[2]);
        }
        const auto frame=evaluateInternal(at,nullptr);const auto& a=frame.hierarchy[actor];const auto& b=frame.hierarchy[target];
        return std::atan2(b[12]-a[12],b[14]-a[14]);
    }();
    turn(at,actor,{0,yaw+yawOffset,0},rate,blend);
    auto& t=turns_.at(actor);t.targetNode=target;t.yawOffset=yawOffset;t.duration=duration;
}
void AnimationController::setTurnTranslationTolerance(double at,size_t actor,std::optional<float> radians){
    validTime(at);require(actor<scene_.nodes.size()&&(!radians||(std::isfinite(*radians)&&*radians>=0)),"Invalid turn translation tolerance");
    const auto movement=movements_.find(actor);
    require(!radians||movement==movements_.end()||!movement->second.follower.active(),"Turn translation gate conflicts with waypoint ownership");
    advanceMotions(at);
    if(radians)turnTranslationTolerances_.insert_or_assign(actor,*radians);else turnTranslationTolerances_.erase(actor);
}
int32_t AnimationController::parentAt(size_t node,double at)const{
    const auto found=parents_.find(node);if(found==parents_.end())return scene_.nodes.at(node).parent;
    const auto end=std::upper_bound(found->second.begin(),found->second.end(),at,[](double t,const Parent& p){return t<p.at;});
    return end==found->second.begin()?scene_.nodes.at(node).parent:(end-1)->node;
}
void AnimationController::attach(double at,size_t actor,std::optional<size_t> parent,bool preserveWorld){
    using namespace DirectX;validTime(at);require(actor<scene_.nodes.size()&&scene_.nodes[actor].parent==-1&&(!parent||*parent<scene_.nodes.size()),"Invalid attachment actor/parent");
    int32_t next=parent?int32_t(*parent):-1;size_t budget=scene_.nodes.size();
    for(auto n=next;n>=0;n=parentAt(size_t(n),at)){require(budget--&&n!=int32_t(actor),"Cyclic actor attachment");}
    advanceMotions(at);if(parentAt(actor,at)==next)return;
    Vec3 positionValue{},scaleValue{};Vec4 qValue{};
    if(preserveWorld){const auto frame=evaluateInternal(at,nullptr);auto matrix=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(frame.hierarchy[actor].data()));
        if(parent){const auto p=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(frame.hierarchy[*parent].data()));
            require(std::abs(XMVectorGetX(XMMatrixDeterminant(p)))>1e-8f,"Cannot attach to singular transform");matrix=matrix*XMMatrixInverse(nullptr,p);}
        XMVECTOR scale,q,position;require(XMMatrixDecompose(&scale,&q,&position,matrix),"Attachment would require a sheared local transform");
        XMStoreFloat3(reinterpret_cast<XMFLOAT3*>(positionValue.data()),position);XMStoreFloat3(reinterpret_cast<XMFLOAT3*>(scaleValue.data()),scale);
        XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(qValue.data()),XMQuaternionConjugate(q));
    }
    if(preserveWorld){position(at,actor,positionValue);append(scales_[actor],Placement{at,scaleValue});
        // Clear an earlier same-tick Euler setter so preserved orientation is
        // authoritative; subsequent authored setters may still replace it.
        if(!rotations_[actor].empty()&&rotations_[actor].back().at==at)rotations_[actor].pop_back();
        append(orientations_[actor],Orientation{at,qValue});}
    append(parents_[actor],Parent{at,next});turns_.erase(actor);
}
bool AnimationController::hasModel(size_t actor,uint32_t variant)const{
    const auto found=models_.find(actor);return found!=models_.end()&&found->second.variants.contains(variant);
}
int32_t AnimationController::attachmentParent(size_t node,double at)const{
    validTime(at);require(node<scene_.nodes.size(),"Invalid attachment query node");
    if(const auto* motion=motionAt(node,at)){const auto frames=motion->parents.find(node);
        if(frames!=motion->parents.end()){const auto& keys=frames->second;const auto time=animationTime(node,at);
            const auto end=std::upper_bound(keys.begin(),keys.end(),time,[](float t,const MotionParentKey& k){return t<k.time;});
            return int32_t((end==keys.begin()?keys.front():*(end-1)).parent);}}
    return parentAt(node,at);
}
void AnimationController::bindModel(size_t actor,uint32_t variant,size_t model){
    require(motionTick_==0&&actor<scene_.nodes.size()&&model<scene_.nodes.size()&&scene_.nodes[actor].parent<0&&scene_.nodes[model].parent==int32_t(actor),"Invalid actor model hierarchy");
    for(const auto& [other,owner]:models_)for(const auto& [v,n]:owner.variants)require(n!=model,"Model belongs to multiple actor variants");
    auto& owner=models_[actor];require(owner.variants.size()<256&&!owner.variants.contains(variant),"Duplicate/excessive actor model");
    if(owner.variants.empty())owner.selected=variant;owner.variants.emplace(variant,model);enable(0,model,false);
}
size_t AnimationController::poseOwner(size_t actor)const{
    const auto owner=models_.find(actor);return owner==models_.end()?actor:owner->second.variants.at(owner->second.selected);
}
size_t AnimationController::resolve(const std::string& name)const{
    // Exact logical roots stay stable. Only actor-local bone names follow the
    // selected skeleton; unrelated scene nodes use the normal exact lookup.
    for(size_t i=0;i<scene_.nodes.size();++i)if(scene_.nodes[i].name==name)return i;
    for(const auto& [actor,owner]:models_){const auto& root=scene_.nodes[actor].name;
        if(name==root)return actor;
        if(name.size()>root.size()&&name.starts_with(root)&&name[root.size()]=='/')
            return scene_.find(scene_.nodes[poseOwner(actor)].name+name.substr(root.size()));
    }
    return scene_.find(name);
}
void AnimationController::selectModel(double at,size_t actor,uint32_t variant){
    const auto found=models_.find(actor);require(found!=models_.end()&&found->second.variants.contains(variant),"Unknown actor model variant");
    advanceMotions(at);release(at,actor,true);turns_.erase(actor);auto& owner=found->second;
    for(const auto& [v,model]:owner.variants)enable(at,model,v==variant);
    // Asset residency is separate from the event's render activation. A newly
    // loaded actor must stay hidden until Enable; model swaps on an already
    // loaded actor preserve its explicit visibility (including hidden actors).
    if(!owner.loaded)enable(at,actor,false);
    owner.selected=variant;owner.loaded=true;
}
void AnimationController::unloadActor(double at,size_t actor){
    require(models_.contains(actor),"Unbound actor unload");advanceMotions(at);release(at,actor,true);turns_.erase(actor);
    models_.at(actor).loaded=false;enable(at,actor,false);
}
void AnimationController::positionCurve(double at,size_t node,Vec3 first,Vec3 last,float duration){
    for(float x:first)require(std::isfinite(x),"Nonfinite curve start");
    for(float x:last)require(std::isfinite(x),"Nonfinite curve end");
    require(std::isfinite(duration)&&duration>0&&duration<=65535,"Invalid native position duration");
    append(positions_.at(node),Placement{at,first,duration,last});
}
void AnimationController::scaleCurve(double at,size_t node,Vec3 first,Vec3 last,float duration){
    for(float x:first)require(std::isfinite(x),"Nonfinite scale start");
    for(float x:last)require(std::isfinite(x),"Nonfinite scale end");
    require(std::isfinite(duration)&&duration>0&&duration<=65535,"Invalid native scale duration");
    append(scales_.at(node),Placement{at,first,duration,last});
}
void AnimationController::positionKeys(double at,size_t node,std::vector<Key> keys,bool captureStart,PathTangents tangents){
    validTime(at);require(node<scene_.nodes.size(),"Invalid native path node");validatePath(keys,captureStart);
    if(captureStart){
        // Capture the evaluated LOCAL placement before replacing its owner.
        // World space would apply parent transforms twice for attached actors.
        keys.insert(keys.begin(),Key{0,localTransform(node,at).position,{},{}});
    }
    solvePathTangents(keys,tangents);
    auto curve=std::make_shared<Channel>();curve->node=int32_t(node);curve->property=Property::Position;
    curve->dimensions=3;curve->cubic=true;curve->keys=std::move(keys);
    append(positions_.at(node),Placement{at,curve->keys.front().value,curve->keys.back().time,curve->keys.back().value,std::move(curve)});
}
bool AnimationController::positionComplete(size_t node,double at)const{
    validTime(at);const auto& h=positions_.at(node);
    if(!waypointsComplete(node))return false;
    const auto p=std::upper_bound(h.begin(),h.end(),at,[](double t,const Placement& v){return t<v.at;});
    return p==h.begin()||at>=(p-1)->at+(p-1)->duration;
}
void AnimationController::resetCameraMovement(double at,size_t camera){
    validTime(at);require(camera<scene_.nodes.size()&&scene_.nodes[camera].fov>0,"Invalid camera movement owner");
    const auto target=scene_.nodes[camera].cameraTarget;
    require(target<scene_.nodes.size()&&target!=camera,"Invalid camera target");
    for(auto node:{camera,size_t(target)})require(positions_[node].empty()||at>=positions_[node].back().at,"Camera reset must be chronological");
    // Cancels eye/aim movement only. Independent scalar lens controllers keep
    // running, and attached cameras capture local coordinates, not world space.
    const auto eye=localTransform(camera,at).position,aim=localTransform(target,at).position;
    position(at,camera,eye);position(at,target,aim);
}
void AnimationController::cameraFov(double at,size_t node,float value){
    lenses_.request(at,node,LensProperty::FieldOfView,value,0);
}
void AnimationController::cameraParameter(double at,size_t node,LensProperty property,float target,float duration,std::optional<float> first){
    lenses_.request(at,node,property,target,duration,first);
}
void AnimationController::cameraParameterKeys(double at,size_t node,LensProperty property,std::vector<Key> keys){
    lenses_.requestKeys(at,node,property,std::move(keys));
}
void AnimationController::bindMotion(const std::string& key,size_t actor,const Scene& clip,std::optional<size_t> locomotionNode,std::optional<size_t> model){
    require(!key.empty()&&!motions_.contains(key)&&motions_.size()<4096&&actor<scene_.nodes.size(),"Invalid/duplicate native motion binding");
    require(clip.meshes.empty()&&clip.emitters.empty()&&!clip.nodes.empty()&&clip.nodes.size()<=4096,"Motion asset must contain curves and a skeleton only");
    require(clip.ticksPerSecond==scene_.ticksPerSecond,"Motion/scene clock rates differ");
    const auto skeleton=model.value_or(actor);require(skeleton<scene_.nodes.size()&&(!model||scene_.nodes[skeleton].parent==int32_t(actor)),"Invalid motion model owner");
    auto motion=std::make_shared<Motion>();motion->actor=actor;
    if(locomotionNode)motion->locomotion=std::make_shared<RootMotionTrack>(clip,*locomotionNode);
    motion->nodes.reserve(clip.nodes.size());
    const auto prefix=scene_.nodes[skeleton].name+"/";
    if(motionOwner_.size()<scene_.nodes.size())motionOwner_.resize(scene_.nodes.size(),size_t(-1));
    for(size_t i=0;i<clip.nodes.size();++i){const auto &node=clip.nodes[i];
        require(node.mesh<0&&node.parent<int32_t(i)&&node.parent>=-1,"Invalid native motion skeleton");
        const auto target=scene_.find(prefix+node.name);
        // Embedded lenses are part of some combat skeletons. They can
        // only bind to a camera under this same actor, never the arena.
        require(!node.fov||(model&&scene_.nodes[target].fov>0),"Motion camera does not match actor");
        require(motionOwner_[target]==size_t(-1)||motionOwner_[target]==actor,"Overlapping native motion actors");
        require(scene_.nodes[target].parent==(node.parent<0?int32_t(skeleton):int32_t(motion->nodes.at(node.parent))),"Motion skeleton does not match actor hierarchy");
        motion->nodes.push_back(target);
    }
    std::set<std::pair<size_t,uint32_t>> properties;std::set<size_t> rotations;
    for(auto channel:clip.channels){
        require(channel.node>=0&&size_t(channel.node)<motion->nodes.size()&&!channel.keys.empty(),"Invalid motion channel target");
        const bool birth=channel.property==Property::BirthExtent||channel.property==Property::BirthVerticalSpeed||
            channel.property==Property::BirthRadialSpeed;
        require(birth||channel.property==Property::Position||channel.property==Property::Scale||channel.property==Property::Rotation||
            channel.property==Property::Visibility||channel.property==Property::Opacity||channel.property==Property::Color||channel.property==Property::UvOffset||channel.property==Property::Control||channel.property==Property::MorphWeight||channel.property==Property::EmissionRate||channel.property==Property::ParticleColor,
            "Motion channel requires an unconnected service");
        motion->duration=std::max(motion->duration,channel.keys.back().time);
        // Locomotion has one owner: its sampled delta moves the actor wrapper.
        // Applying the absolute curve to the skeleton as well doubles travel
        // and teleports the mesh backwards each time the clip loops.
        if(locomotionNode&&size_t(channel.node)==*locomotionNode&&
           (channel.property==Property::Position||channel.property==Property::Rotation))continue;
        channel.node=int32_t(motion->nodes[channel.node]);
        if(birth){
            const auto emitter=std::find_if(scene_.emitters.begin(),scene_.emitters.end(),
                [&](const auto& e){return e.node==uint32_t(channel.node);});
            require(emitter!=scene_.emitters.end()&&channel.dimensions==1&&channel.axis<3&&
                ((channel.property==Property::BirthExtent&&emitter->shape!=11)||
                 (channel.property==Property::BirthVerticalSpeed&&channel.axis==1&&emitter->velocity.mode==7)||
                 (channel.property==Property::BirthRadialSpeed&&channel.axis==0&&(emitter->velocity.mode==4||emitter->velocity.mode==7))),
                "Unsupported emitter motion binding");
        }
        if(channel.property==Property::UvOffset)require(scene_.nodes[channel.node].mesh>=0,"Motion UV curve has no actor material");
        if(channel.property==Property::EmissionRate||channel.property==Property::ParticleColor)require(channel.axis==0&&std::any_of(scene_.emitters.begin(),scene_.emitters.end(),[&](const auto& e){return e.node==uint32_t(channel.node);}),
            "Motion emission curve has no admitted actor emitter");
        if(channel.property==Property::MorphWeight){bool bound=false;for(const auto& mesh:scene_.meshes)for(const auto& shape:mesh.morphs)bound|=shape.node==uint32_t(channel.node);
            require(bound&&channel.axis==0,"Motion morph curve has no actor shape");}
        require(properties.emplace(channel.node,uint32_t(channel.property)*16+channel.axis).second,"Duplicate motion channel");
        if(channel.property==Property::Rotation)rotations.insert(channel.node);
        motion->duration=std::max(motion->duration,channel.keys.back().time);motion->channels.push_back(std::move(channel));
    }
    std::set<size_t> quaternions;
    for(auto channel:clip.quaternions){require(channel.node<motion->nodes.size()&&!channel.keys.empty(),"Invalid quaternion motion target");
        motion->duration=std::max(motion->duration,channel.keys.back().time);
        if(locomotionNode&&channel.node==*locomotionNode)continue;
        channel.node=uint32_t(motion->nodes[channel.node]);require(!rotations.contains(channel.node)&&quaternions.insert(channel.node).second,"Conflicting motion rotation");
        motion->duration=std::max(motion->duration,channel.keys.back().time);motion->quaternions.push_back(std::move(channel));
    }
    // Older native assets infer their range for compatibility. New imports
    // retain the authored endpoint, which may precede editing/support keys.
    if(clip.motionDuration){require(std::isfinite(*clip.motionDuration)&&*clip.motionDuration>=0&&*clip.motionDuration<=1e9f,"Invalid authored motion range");motion->duration=*clip.motionDuration;}
    require(!motion->channels.empty()||!motion->quaternions.empty()||motion->locomotion,"Empty native motion");
    // Commit ownership only after all validation; the same actor may
    // legitimately bind hundreds of clips over the same skeleton.
    motions_.emplace(key,motion);
    for(auto node:motion->nodes)motionOwner_[node]=actor;
}
void AnimationController::bindMotionParents(const std::string& key,size_t node,std::vector<MotionParentKey> keys){
    const auto found=motions_.find(key);require(found!=motions_.end(),"Unknown reference-frame motion");
    auto prepared=std::make_shared<Motion>(*found->second);auto& motion=*prepared;
    if(const auto history=motionHistory_.find(motion.actor);history!=motionHistory_.end())
        for(const auto& entry:history->second)require(entry.motion!=found->second,"Reference frames must bind before this clip plays");
    require(!motion.parents.contains(node)&&!keys.empty()&&keys.size()<=4096&&
        std::find(motion.nodes.begin(),motion.nodes.end(),node)!=motion.nodes.end(),"Invalid/duplicate reference-frame owner");
    float previous=-1;
    for(const auto& k:keys){require(std::isfinite(k.time)&&k.time>=0&&k.time>previous&&k.time<=motion.duration&&k.parent!=node&&
        std::find(motion.nodes.begin(),motion.nodes.end(),k.parent)!=motion.nodes.end(),"Invalid reference-frame key");
        // Each referenced node must be outside the driven node's subtree.
        for(int32_t p=int32_t(k.parent);p>=0;p=scene_.nodes[size_t(p)].parent)require(size_t(p)!=node,"Cyclic reference-frame key");
        previous=k.time;}
    require(keys.front().time==0,"Reference-frame curve requires an initial key");
    motion.parents.emplace(node,std::move(keys));
    std::set<float> times;for(const auto& [owner,curve]:motion.parents)for(const auto& k:curve)times.insert(k.time);
    for(float time:times)for(const auto& [owner,curve]:motion.parents){
        std::set<size_t> visited;int32_t p=int32_t(owner);
        while(p>=0){require(visited.insert(size_t(p)).second,"Cyclic combined reference frames");
            const auto frames=motion.parents.find(size_t(p));
            if(frames==motion.parents.end())p=scene_.nodes[size_t(p)].parent;
            else{const auto end=std::upper_bound(frames->second.begin(),frames->second.end(),time,[](float t,const MotionParentKey& k){return t<k.time;});p=int32_t((end==frames->second.begin()?frames->second.front():*(end-1)).parent);}}
    }
    found->second=std::move(prepared);
}
void AnimationController::playMotion(double at,const std::string& key,ClipMode mode,float speed){
    const auto found=motions_.find(key);require(found!=motions_.end()&&mode!=ClipMode::Timeline,"Unknown/invalid native motion request");
    require(!found->second->locomotion,"Locomotion-bound clips require the event motion queue");
    const auto &motion=found->second;auto &history=motionHistory_[motion->actor];
    require(history.empty()||at>=history.back().at,"Motion commands must be chronological");
    require(history.size()<65536,"Motion history budget exceeded");
    ClipRequest request;request.last=motion->duration;request.speed=speed;request.mode=mode;request.descendants=request.sharedRange=true;
    play(at,motion->actor,request);append(history,MotionClock{at,motion,key});++motionGenerations_[motion->actor];motionOwners_.erase(motion->actor);graphOwners_.erase(motion->actor);
}
void AnimationController::startMotion(double at,const PendingMotion& pending){
    using namespace DirectX;
    const auto motion=motions_.at(pending.key);const auto& r=pending.request;
    const auto last=r.last==0?std::max(1.f,motion->duration):std::min(r.last,std::max(1.f,motion->duration));
    const auto first=r.blend>0?-r.blend:r.first;
    // The source inserts a pre-key from the current local pose. It does not
    // advance the destination clip during the blend or cross-fade world matrices.
    MotionClock entry{at,motion,pending.key};++motionGenerations_[motion->actor];
    if(r.blend>0){std::vector<LocalPose> local;double captureAt=at;
        const auto owner=motionOwners_.find(motion->actor);
        if(at>0&&owner!=motionOwners_.end()&&owner->second.active&&owner->second.infinite&&owner->second.boundary==at)
            captureAt=std::nextafter(at,-std::numeric_limits<double>::infinity());
        // A cut can ask several actors to blend on the same tick. When
        // changing clips on an identical skeleton, only that skeleton's
        // channels can own the outgoing local pre-keys. Do not evaluate the
        // entire map once per actor. Keep the general capture for a change
        // of model, morph clamping, and the first clip after a release.
        std::map<size_t,LocalPose> sampled;
        auto capture=[&]{
            const auto it=motionHistory_.find(motion->actor);
            if(it==motionHistory_.end()||it->second.empty())return false;
            const auto& prev=it->second.back();
            if(prev.at>captureAt||!prev.motion||prev.motion->nodes!=motion->nodes)return false;
            for(const auto& c:motion->channels)if(c.transition){
                if(c.property==Property::MorphWeight)return false;
                sampled.try_emplace(c.node);
            }
            for(const auto& c:motion->quaternions)if(c.transition)sampled.try_emplace(c.node);
            for(auto& [i,p]:sampled){
                const auto& node=scene_.nodes.at(i);
                p={node.position,node.scale,{},node.rotation,node.color,false,node.visible};
                if(node.mesh>=0)p.uvOffset=scene_.meshes.at(node.mesh).material.uvOffset;
            }
            auto apply=[&](const auto& curves,bool transition){
                for(const auto& c:curves){
                    auto match=sampled.find(c.node);
                    if(match==sampled.end())continue;
                    const auto time=animationTime(c.node,captureAt);
                    if(transition&&time>=c.keys.back().time)continue;
                    auto& p=match->second;
                    if constexpr(std::is_same_v<std::decay_t<decltype(c)>,QuaternionChannel>){
                        p.rotation=sample(c,time);
                    }else{
                        const auto v=sample(c,time);
                        switch(c.property){
                        case Property::Position:p.position=v;break;
                        case Property::Scale:p.scale=v;break;
                        case Property::Rotation:p.euler[c.axis]=v[0];p.rotationDriven=true;break;
                        case Property::Color:std::copy(v.begin(),v.end(),p.color.begin());break;
                        case Property::Opacity:p.color[3]=v[0];break;
                        case Property::UvOffset:p.uvOffset.at(c.axis)=v[0];break;
                        default:break;
                        }
                    }
                }
            };
            apply(prev.motion->channels,false);apply(prev.motion->quaternions,false);
            apply(prev.transitions,true);apply(prev.quaternionTransitions,true);
            for(auto& [i,p]:sampled){
                const auto script=nodeState(i,captureAt);
                if(script.position)p.position=*script.position;
                if(script.scale)p.scale=*script.scale;
                if(script.rotation){p.euler=*script.rotation;p.rotationDriven=true;}
                if(script.passiveRotation){p.rotation=*script.passiveRotation;p.rotationDriven=false;}
            }
            return true;
        };
        const bool partial=capture();
        if(!partial)evaluateInternal(captureAt,&local);
        auto pose=[&](size_t i)->const LocalPose&{return partial?sampled.at(i):local.at(i);};
        for(const auto& c:motion->channels)if(c.transition){const auto& p=pose(c.node);Vec3 value{};
            switch(c.property){
            case Property::Position:value=p.position;break;
            case Property::Scale:value=p.scale;break;
            case Property::Color:std::copy_n(p.color.begin(),3,value.begin());break;
            case Property::Opacity:value[0]=p.color[3];break;
            case Property::UvOffset:value[0]=p.uvOffset.at(c.axis);break;
            case Property::MorphWeight:value[0]=p.morphWeight;break;
            case Property::Rotation:{auto angles=p.euler;
                if(!p.rotationDriven){const auto q=XMQuaternionConjugate(XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(p.rotation.data())));
                    XMFLOAT4X4 m;XMStoreFloat4x4(&m,XMMatrixRotationQuaternion(XMQuaternionNormalize(q)));
                    angles[0]=std::asin(std::clamp(-m._32,-1.f,1.f));
                    if(std::abs(std::cos(angles[0]))>1e-5f){angles[1]=std::atan2(m._31,m._33);angles[2]=std::atan2(m._12,m._22);}
                    else{angles[1]=std::atan2(-m._13,m._11);angles[2]=0;}}
                value[0]=angles.at(c.axis);break;}
            default:throw std::runtime_error("Unconnected native pre-roll property");}
            auto curve=c;curve.repeatBefore=curve.repeatAfter=false;
            curve.keys={{first,value,{},{}},c.keys.front()};entry.transitions.push_back(std::move(curve));
        }
        for(const auto& c:motion->quaternions)if(c.transition){const auto& p=pose(c.node);auto rotation=p.rotation;
            if(p.rotationDriven)XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(rotation.data()),XMQuaternionConjugate(XMQuaternionRotationRollPitchYaw(p.euler[0],p.euler[1],p.euler[2])));
            auto curve=c;curve.repeatBefore=curve.repeatAfter=false;
            const float tangent=c.transition==2?1.f:0.f;
            auto target=c.keys.front();if(c.transition==2)target.incoming=1;
            curve.keys={{first,rotation,tangent,tangent},target};entry.quaternionTransitions.push_back(std::move(curve));
        }
    }
    // Validate before publishing clocks. Bone-level clip edits retain their
    // normal history, while an event motion takes ownership of the whole actor.
    const auto selected=targets(motion->actor,true);auto& history=motionHistory_[motion->actor];
    require(history.empty()||at>=history.back().at,"Motion commands must be chronological");
    require(history.size()<65536,"Motion history budget exceeded");
    for(auto node:selected)require((clocks_[node].empty()||at>=clocks_[node].back().at)&&clocks_[node].size()<65536,"Motion clock history conflict/budget");
    for(auto node:selected)append(clocks_[node],Clock{at,{first,last,r.speed,ClipMode::Once},true,r.first,r.repeats,0,motion->actor});
    append(history,std::move(entry));
    auto& owner=motionOwners_[motion->actor];owner.active=true;owner.infinite=r.repeats==-1;
    const auto previousVelocity=owner.locomotion?owner.locomotion->velocity():Vec3{};
    owner.locomotion.reset();owner.travelTick=at;owner.rootTranslation=r.rootTranslation;owner.rootRotation=r.rootRotation;
    owner.extractTranslation=pending.graph&&pending.graph->policy.extractTranslation;
    if(motion->locomotion)owner.locomotion.emplace(motion->locomotion,
        RootMotionPlaybackOptions{r.first,last,r.speed,r.blend,r.repeats,r.rootTranslation,r.rootRotation,r.blendTranslation},previousVelocity);
    owner.cycle=r.speed>0?(last-r.first)/r.speed:std::numeric_limits<double>::infinity();
    owner.boundary=first==last?at:(r.speed>0?at+(last-first+(r.repeats>0?(last-r.first)*double(r.repeats):0))/r.speed:std::numeric_limits<double>::infinity());
    if(pending.graph)graphOwners_.insert_or_assign(motion->actor,*pending.graph);
    else graphOwners_.erase(motion->actor);
}
void AnimationController::setMotionSpeed(double at,size_t actor,float speed){
    validTime(at);require(actor<scene_.nodes.size()&&std::isfinite(speed)&&speed>=0&&speed<=1000,
        "Invalid motion playback speed");
    require(at>=motionTick_&&motionOwners_.contains(actor),"Missing/nonchronological motion rate owner");
    advanceMotions(at);
    const auto* current=clockAt(clocks_[actor],at);
    require(current&&current->authored&&current->motionOwner==actor,"Motion rate owner has no authored clock");
    auto& owner=motionOwners_.at(actor);
    std::vector<std::pair<size_t,Clock>> changes;
    for(const auto node:targets(actor,true)){
        const auto* clock=clockAt(clocks_[node],at);
        // Independently overridden bone clocks are not owned by this motion.
        if(!clock||clock->motionOwner!=actor||clock->clip.speed==speed)continue;
        require(clocks_[node].back().at<=at&&(clocks_[node].back().at==at||clocks_[node].size()<65536),
            "Motion rate history conflict/budget");
        auto next=*clock;next.elapsed+=std::max(0.0,at-next.at)*next.clip.speed;
        next.at=at;next.clip.speed=speed;changes.emplace_back(node,next);
    }
    // Keep the original clip range and repeat count in each immutable segment.
    // This preserves pre-roll curves and historical samples across pauses and
    // any number of completed cycles, without resetting a root-motion sampler.
    const double elapsed=current->elapsed+std::max(0.0,at-current->at)*current->clip.speed;
    const double length=double(current->clip.last)-current->repeatFirst;
    const double cursor=current->clip.first+elapsed;
    double endpoint=current->clip.last;
    if(owner.infinite&&cursor>=endpoint)endpoint+=(std::floor((cursor-endpoint)/length)+1)*length;
    else if(!owner.infinite)endpoint+=length*current->repeats;
    const auto infinity=std::numeric_limits<double>::infinity();
    const double cycle=speed>0?length/speed:infinity;
    const double boundary=speed>0?at+std::max(0.0,endpoint-cursor)/speed:infinity;
    for(auto& [node,clock]:changes)append(clocks_[node],std::move(clock));
    owner.cycle=cycle;if(owner.active)owner.boundary=boundary;
    if(owner.locomotion)owner.locomotion->setSpeed(speed);
    if(const auto graph=graphOwners_.find(actor);graph!=graphOwners_.end())graph->second.policy.speed=speed;
}
std::optional<std::string> AnimationController::motionGraphAction(size_t actor)const{
    require(actor<scene_.nodes.size(),"Invalid graph action query actor");
    if(const auto owner=motionOwners_.find(actor);owner!=motionOwners_.end()){
        for(auto i=owner->second.pending.rbegin();i!=owner->second.pending.rend();++i)if(i->graph)return i->graph->action;
    }
    const auto graph=graphOwners_.find(actor);
    return graph==graphOwners_.end()?std::nullopt:std::optional<std::string>(graph->second.action);
}
Vec3 AnimationController::extractedTranslation(size_t actor)const{
    require(actor<scene_.nodes.size(),"Invalid extracted translation actor");
    const auto found=motionOwners_.find(actor);
    return found==motionOwners_.end()?Vec3{}:found->second.extracted;
}
std::optional<float> AnimationController::motionSpeed(size_t actor)const{
    require(actor<scene_.nodes.size(),"Invalid motion speed query actor");
    const auto clock=clockAt(clocks_[actor],motionTick_);
    if(!motionOwners_.contains(actor)||!clock||!clock->authored||clock->motionOwner!=actor)return std::nullopt;
    return clock->clip.speed;
}
Vec4 AnimationController::orientation(size_t node,double at)const{
    validTime(at);require(node<scene_.nodes.size(),"Invalid native orientation query node");
    const auto pose=localTransform(node,at);if(!pose.rotationDriven)return pose.rotation;
    Vec4 result;DirectX::XMStoreFloat4(reinterpret_cast<DirectX::XMFLOAT4*>(result.data()),
        DirectX::XMQuaternionConjugate(DirectX::XMQuaternionRotationRollPitchYaw(pose.euler[0],pose.euler[1],pose.euler[2])));
    return result;
}
void AnimationController::rebaseOrientation(double at,size_t actor){
    validTime(at);require(actor<scene_.nodes.size(),"Invalid orientation rebase actor");
    advanceMotions(at);const auto value=orientation(actor,at);
    // No inverse-turn-offset multiply is needed: the native orientation owner
    // already holds the composed quaternion, including root/turn deltas.
    append(orientations_[actor],Orientation{at,value});
    if(const auto turn=turns_.find(actor);turn!=turns_.end())turn->second.target=value;
}
std::optional<float> AnimationController::motionDuration(const std::string& key)const{
    const auto found=motions_.find(key);
    return found==motions_.end()?std::nullopt:std::optional<float>{found->second->duration};
}
bool AnimationController::hasMotionTravel(const std::string& key)const{
    return bool(motions_.at(key)->locomotion);
}
float AnimationController::planarStride(const std::string& key)const{
    const auto& motion=*motions_.at(key);
    if(!motion.locomotion||motion.duration<=0)return 0;
    const auto delta=motion.locomotion->between(0,motion.duration).translation;
    return std::hypot(delta[0],delta[2])/motion.duration;
}
void AnimationController::bindMotionGraph(const std::string& key,size_t actor,MotionGraph data){
    require(!key.empty()&&!motionGraphs_.contains(key)&&motionGraphs_.size()<256&&actor<scene_.nodes.size(),"Invalid motion graph binding");
    require(!data.states.empty()&&data.states.size()<=256&&!data.entries.empty()&&data.entries.size()<=256,"Invalid motion graph size");
    auto edge=[&](const MotionEdge& e){require(data.states.contains(e.state)&&std::isfinite(e.blend)&&std::isfinite(e.first)&&
        e.blend>=0&&e.blend<=65535&&e.first>=0&&!(e.blend>0&&e.first>0),"Invalid motion graph edge");
        const auto m=motions_.find(data.states.at(e.state).motion);require(m!=motions_.end()&&m->second->actor==actor,"Unresolved/cross-actor graph motion");
        require(e.first<std::max(1.f,m->second->duration),"Empty motion graph playback range");};
    for(const auto& [name,state]:data.states){require(!name.empty()&&name.size()<=256&&state.actions.size()<=256,"Invalid motion state");
        edge({name});if(state.next){require(!state.next->boundary,"Automatic graph edge cannot defer itself");edge(*state.next);}
        for(const auto& [action,e]:state.actions){require(data.entries.contains(action),"Unknown motion graph action");edge(e);}}
    for(const auto& [action,e]:data.entries){require(!action.empty()&&action.size()<=256,"Invalid graph action name");edge(e);}
    for(const auto& [action,e]:data.resumes){require(data.entries.contains(action),"Unknown graph resume action");edge(e);}
    motionGraphs_.emplace(key,std::make_shared<Graph>(Graph{actor,std::move(data)}));
}
AnimationController::PendingMotion AnimationController::graphMotion(std::shared_ptr<const Graph> graph,const MotionEdge& edge,const MotionStateRequest& policy)const{
    const auto& state=graph->data.states.at(edge.state);MotionRequest r;
    r.first=edge.first;r.blend=policy.blend.value_or(edge.blend);if(r.first>0)r.blend=0;
    r.speed=policy.speed;r.rootTranslation=policy.rootTranslation||policy.extractTranslation;r.rootRotation=policy.rootRotation;
    r.blendTranslation=policy.blend.has_value()||edge.blendTranslation;
    // A self-successor is a repeating pose/stride, with no repeated pre-roll.
    r.repeats=state.next&&state.next->state==edge.state?-1:0;
    const auto motion=motions_.at(state.motion);
    require(!(r.rootTranslation||r.rootRotation)||motion->locomotion,"Graph travel needs an explicit locomotion binding");
    return {state.motion,r,GraphPlayback{std::move(graph),edge.state,policy.action,policy}};
}
void AnimationController::requestMotionState(double at,const std::string& key,const MotionStateRequest& policy){
    validTime(at);require(at>=motionTick_,"Motion state requests must be chronological");
    const auto found=motionGraphs_.find(key);require(found!=motionGraphs_.end(),"Unknown motion graph");
    const auto graph=found->second;require(graph->data.entries.contains(policy.action),"Unknown motion action");
    require(std::isfinite(policy.speed)&&policy.speed>=0&&policy.speed<=1000&&(!policy.blend||
        (std::isfinite(*policy.blend)&&*policy.blend>=0&&*policy.blend<=65535)),"Invalid motion state timing");
    require(!policy.extractTranslation||(!policy.rootTranslation&&!policy.rootRotation),"Graph travel must have one transform owner");
    if(policy.rootTranslation||policy.rootRotation||policy.extractTranslation)for(const auto& [name,state]:graph->data.states)
        require(bool(motions_.at(state.motion)->locomotion),"Graph travel contains an unbound locomotion state");
    advanceMotions(at);auto& owner=motionOwners_[graph->actor];MotionEdge edge=graph->data.entries.at(policy.action);
    const auto current=graphOwners_.find(graph->actor);bool defer=owner.active&&!policy.force;
    if(defer&&current==graphOwners_.end()&&graph->data.resumes.contains(policy.action))edge=graph->data.resumes.at(policy.action);
    if(!policy.force&&current!=graphOwners_.end()&&current->second.graph==graph){
        // Persistent requests do not restart a stride every simulation tick.
        // Speed/policy changes are explicit re-requests, never render-driven.
        const auto& old=current->second.policy;
        if(current->second.action==policy.action&&old.speed==policy.speed&&old.rootTranslation==policy.rootTranslation&&
           old.rootRotation==policy.rootRotation&&old.extractTranslation==policy.extractTranslation&&!policy.blend){
            // Reasserting the current gait before a foot boundary cancels
            // the superseded transition without restarting this stride.
            std::erase_if(owner.pending,[](const auto& p){return p.graph.has_value();});
            return;
        }
        const auto& transitions=graph->data.states.at(current->second.state).actions;
        const auto transition=transitions.find(policy.action);
        require(transition!=transitions.end(),"Unresolved motion state transition");edge=transition->second;defer=edge.boundary;
    }
    auto pending=graphMotion(graph,edge,policy);
    if(defer){
        // A new desired state replaces a pending state transition, but never
        // discards direct authored gestures already queued before it.
        auto state=std::find_if(owner.pending.begin(),owner.pending.end(),[](const auto& p){return p.graph.has_value();});
        if(state!=owner.pending.end())*state=std::move(pending);
        else{require(owner.pending.size()<8,"Native motion queue is full");owner.pending.push_back(std::move(pending));}
    }else{startMotion(at,pending);owner.pending.clear();}
}
void AnimationController::advanceTravel(size_t actor,MotionOwner& owner,double at){
    using namespace DirectX;
    if(!owner.locomotion){owner.travelTick=at;return;}
    if(at==owner.travelTick)return;
    if(owner.locomotion->finished()||!(owner.rootTranslation||owner.rootRotation)){
        if(owner.locomotion->finished())owner.locomotion->step(1); // Zero stale velocity after a hold.
        owner.travelTick=at;return;
    }
    require(at>=owner.travelTick&&at-owner.travelTick<=65536,"Locomotion catch-up exceeds native history budget");
    while(owner.travelTick<at){
        const double end=std::min(at,owner.travelTick+1.0);const float dt=float(end-owner.travelTick);
        auto next=*owner.locomotion;const auto delta=next.step(dt);
        const auto movement=movements_.find(actor);
        if(movement!=movements_.end()&&movement->second.follower.active()){
            auto& total=movement->second.accumulated;
            for(size_t i=0;i<3;++i)total.translation[i]+=delta.translation[i];
            auto q=XMQuaternionMultiply(XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(delta.rotation.data())),XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(total.rotation.data())));
            XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(total.rotation.data()),XMQuaternionNormalize(q));
        }else if(owner.extractTranslation){
            for(size_t i=0;i<3;++i)owner.extracted[i]+=delta.translation[i];
        }else if(owner.rootTranslation||owner.rootRotation){
            const auto p=localTransform(actor,owner.travelTick);
            auto q=XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(p.rotation.data()));
            if(p.rotationDriven)q=XMQuaternionConjugate(XMQuaternionRotationRollPitchYaw(p.euler[0],p.euler[1],p.euler[2]));
            if(owner.rootTranslation){
                // Source 28ae60 applies displacement through the existing
                // actor matrix before its separate quaternion update at
                // 28b090. Using the new orientation leads turns by one tick.
                const auto d=XMLoadFloat3(reinterpret_cast<const XMFLOAT3*>(delta.translation.data()));XMFLOAT3 offset;
                XMStoreFloat3(&offset,XMVector3Rotate(d,XMQuaternionConjugate(q)));
                if(turnTranslationTolerances_.contains(actor)){
                    // Source29f560 checks facing only AFTER smoothing, then
                    // may zero the entire pending XYZ displacement. Keep pose
                    // clocks and root rotation advancing while movement waits.
                    auto& pending=pendingTurnPositions_.try_emplace(actor,p.position).first->second;
                    pending[0]+=offset.x;pending[1]+=offset.y;pending[2]+=offset.z;
                }else position(end,actor,{p.position[0]+offset.x,p.position[1]+offset.y,p.position[2]+offset.z});
            }
            if(owner.rootRotation){const auto d=XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(delta.rotation.data()));
                q=XMQuaternionNormalize(XMQuaternionMultiply(d,q));
                Vec4 rotation;XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(rotation.data()),q);
                append(orientations_[actor],Orientation{end,rotation});
                if(const auto turn=turns_.find(actor);turn!=turns_.end()&&!turn->second.targetNode){
                    // Direct-turn mode0 (source29ea48..80) consumes the same
                    // authored delta for BOTH current and desired orientation.
                    // Preserve the exact product across fractional clip edges;
                    // the turn owner applies it before its angular rate limit.
                    auto& t=turn->second;const auto previous=XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(t.rootDelta.data()));
                    XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(t.rootDelta.data()),XMQuaternionNormalize(XMQuaternionMultiply(d,previous)));
                    t.hasRootDelta=true;
                }}
        }
        owner.locomotion=std::move(next);owner.travelTick=end;
    }
}
void AnimationController::advanceMotions(double at){
    validTime(at);require(at>=motionTick_,"Native motion queue must advance chronologically");
    for(const auto& [actor,m]:movements_)if(m.follower.active())require(at-m.tick<=1,"Waypoint movement requires consecutive simulation ticks");
    if(at-motionTick_>1&&std::any_of(motionOwners_.begin(),motionOwners_.end(),[&](const auto& entry){
        const auto& owner=entry.second;return owner.locomotion&&
            ((turns_.contains(entry.first)&&(owner.rootTranslation||owner.rootRotation))||
             (turnTranslationTolerances_.contains(entry.first)&&owner.rootTranslation));})){
        // Travel and steering share one source update. Completing every root
        // step first would both use stale heading for later displacement and
        // backdate the turn writes behind the newly generated root history.
        // Keep isolated root/turn catch-up unchanged; interleave combined owners.
        require(at-motionTick_<=65536,"Combined travel/turn catch-up exceeds history budget");
        while(motionTick_<at)advanceMotions(std::min(at,motionTick_+1.0));
        return;
    }
    for(auto& [actor,owner]:motionOwners_){unsigned budget=0;
        if(at>motionTick_)owner.extracted={};
        while(owner.active&&owner.boundary<=at){
            advanceTravel(actor,owner,owner.boundary);
            if(owner.pending.empty()){
                const auto graph=graphOwners_.find(actor);
                if(graph!=graphOwners_.end()&&!owner.infinite){
                    const auto playback=graph->second;const auto& next=playback.graph->data.states.at(playback.state).next;
                    if(next){require(++budget<=1024,"Native motion graph catch-up budget exceeded");
                        auto policy=playback.policy;policy.blend.reset();
                        startMotion(owner.boundary,graphMotion(playback.graph,*next,policy));continue;}
                }
                if(owner.infinite)owner.boundary+=(std::floor((at-owner.boundary)/owner.cycle)+1)*owner.cycle;
                else owner.active=false;
                break;
            }
            require(++budget<=1024,"Native motion catch-up budget exceeded");
            const auto next=owner.pending.front();const auto boundary=owner.boundary;
            startMotion(boundary,next);owner.pending.pop_front();
        }
        advanceTravel(actor,owner,at);
    }
    motionTick_=at;
    using namespace DirectX;
    struct Desired {std::string graph;MotionStateRequest policy;};std::vector<Desired> desired;
    for(auto& [actor,m]:movements_)if(m.follower.active()&&at>m.tick){
        // A held route keeps its cursor, steering and final easing phase.
        // Idle/gesture motion still advances but cannot bank root displacement
        // for one large step when the dialogue releases the route.
        if(m.suspended){m.tick=at;m.accumulated={};continue;}
        const auto p=localTransform(actor,m.tick);
        auto q=XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(p.rotation.data()));
        if(p.rotationDriven)q=XMQuaternionConjugate(XMQuaternionRotationRollPitchYaw(p.euler[0],p.euler[1],p.euler[2]));
        XMFLOAT4X4 matrix;XMStoreFloat4x4(&matrix,XMMatrixRotationQuaternion(XMQuaternionConjugate(q)));
        const auto step=m.follower.step(float(at-m.tick),p.position,std::atan2(matrix._31,matrix._33),m.accumulated.translation);
        position(at,actor,step.position);
        if(step.steering)q=XMQuaternionConjugate(XMQuaternionRotationRollPitchYaw(0,step.yaw,0));
        q=XMQuaternionMultiply(XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(m.accumulated.rotation.data())),q);
        Vec4 orientation;XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(orientation.data()),XMQuaternionNormalize(q));
        append(orientations_[actor],Orientation{at,orientation});
        if(step.holdTranslation){auto& owner=motionOwners_.at(actor);owner.rootTranslation=false;owner.rootRotation=true;
            if(owner.locomotion)owner.locomotion->travelPolicy(false,true);}
        if(step.actionChanged)desired.push_back({m.graph,{step.action,false,!step.holdTranslation,true,step.speed,{}}});
        m.tick=at;m.accumulated={};
    }
    // Requests are committed after all actors have advanced, at the same
    // authored tick. Re-entering the zero-length advance cannot move an actor
    // twice, and a gait request does not discard an existing gesture queue.
    for(const auto& request:desired)requestMotionState(at,request.graph,request.policy);
    auto commitTurnPosition=[&](size_t actor,float residual){
        const auto pending=pendingTurnPositions_.find(actor);if(pending==pendingTurnPositions_.end())return;
        if(residual<turnTranslationTolerances_.at(actor))position(at,actor,pending->second);
        pendingTurnPositions_.erase(pending);
    };
    for(auto it=turns_.begin();it!=turns_.end();){auto& t=it->second;const auto actor=it->first;bool reached=false;
        require(at-t.tick<=65536,"Turn catch-up exceeds history budget");
        while(t.tick<at){const auto end=std::min(at,t.tick+1.0);const auto p=localTransform(actor,t.tick);
            if(t.targetNode&&(t.duration<0||t.tick-t.at<t.duration)){
                float yaw=t.yawOffset;
                if(attachmentParent(actor,t.tick)<0&&attachmentParent(*t.targetNode,t.tick)<0){
                    const auto b=localTransform(*t.targetNode,t.tick).position;
                    yaw+=std::atan2(b[0]-p.position[0],b[2]-p.position[2]);
                }else{
                    const auto frame=evaluateInternal(t.tick,nullptr);const auto& a=frame.hierarchy[actor];const auto& b=frame.hierarchy[*t.targetNode];
                    yaw+=std::atan2(b[12]-a[12],b[14]-a[14]);
                }
                XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(t.target.data()),XMQuaternionConjugate(XMQuaternionRotationRollPitchYaw(0,yaw,0)));
            }
            auto q=p.rotationDriven?XMQuaternionConjugate(XMQuaternionRotationRollPitchYaw(p.euler[0],p.euler[1],p.euler[2])):XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(p.rotation.data()));
            if(t.hasRootDelta){
                // 1eab90 is Hamilton current*delta (DirectX reverses its
                // operands). The target must rotate too: applying a delta only
                // after slerp changes the source forward-angle rate policy for
                // noncommuting pitch/yaw/roll. turnTo uses source mode1 instead.
                const auto d=XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(t.rootDelta.data()));
                q=XMQuaternionNormalize(XMQuaternionMultiply(d,q));
                const auto goal=XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(t.target.data()));
                XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(t.target.data()),XMQuaternionNormalize(XMQuaternionMultiply(d,goal)));
                t.rootDelta={0,0,0,1};t.hasRootDelta=false;
            }
            const auto target=XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(t.target.data()));
            const auto forward=XMVectorSet(0,0,1,0);const auto a=XMVector3Rotate(forward,XMQuaternionConjugate(q)),b=XMVector3Rotate(forward,XMQuaternionConjugate(target));
            const auto angle=std::acos(std::clamp(XMVectorGetX(XMVector3Dot(a,b)),-1.f,1.f));
            const float rate=t.blend>0?t.previousRate+(t.rate-t.previousRate)*float(std::clamp((t.tick-t.at)/t.blend,0.0,1.0)):t.rate;
            const float weight=angle>0?std::min(1.f,rate*float(end-t.tick)/angle):0;
            const auto result=XMQuaternionNormalize(XMQuaternionSlerp(q,target,weight));
            Vec4 value;XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(value.data()),result);
            if(pendingTurnPositions_.contains(actor)){
                const auto facing=XMVector3Rotate(forward,XMQuaternionConjugate(result));
                const auto residual=std::acos(std::clamp(XMVectorGetX(XMVector3Dot(facing,b)),-1.f,1.f));
                commitTurnPosition(actor,residual);
            }
            append(orientations_[actor],Orientation{end,value});t.tick=end;
            t.settled=weight==1||angle==0;
            reached=t.settled&&(!t.targetNode||(t.duration>=0&&end-t.at>=t.duration));if(reached)break;
        }
        if(reached)it=turns_.erase(it);else ++it;
    }
    // A settled/unrequested turn has zero residual; strict source comparison
    // means an explicit zero tolerance still blocks translation in this case.
    while(!pendingTurnPositions_.empty())commitTurnPosition(pendingTurnPositions_.begin()->first,0);
}
void AnimationController::bindWaypoints(const std::string& key,size_t actor,const std::string& graph,WaypointPath path){
    const auto g=motionGraphs_.find(graph);require(!key.empty()&&key.size()<=256&&!waypointPaths_.contains(key)&&waypointPaths_.size()<1024&&
        actor<scene_.nodes.size()&&scene_.nodes[actor].parent<0&&g!=motionGraphs_.end()&&g->second->actor==actor,"Invalid waypoint actor/graph binding");
    WaypointFollower validate(path);
    for(const auto& p:path.points)if(!p.action.empty())require(g->second->data.entries.contains(p.action)&&g->second->data.entries.contains("idle"),"Unresolved waypoint gait");
    waypointPaths_.emplace(key,PathBinding{actor,graph,std::move(path)});
}
void AnimationController::prepareWaypoints(double at,const std::string& key){
    require(waypointPaths_.contains(key),"Unknown native waypoint path");advanceMotions(at);const auto& path=waypointPaths_.at(key);
    movements_.insert_or_assign(path.actor,MovementOwner{path.graph,WaypointFollower(path.path),at,{}});
}
void AnimationController::startWaypoints(double at,size_t actor){
    using namespace DirectX;require(movements_.contains(actor),"Actor has no prepared waypoint path");
    require(!turnTranslationTolerances_.contains(actor),"Waypoint ownership conflicts with turn translation gate");advanceMotions(at);auto& m=movements_.at(actor);
    const auto p=localTransform(actor,at);auto q=XMLoadFloat4(reinterpret_cast<const XMFLOAT4*>(p.rotation.data()));
    if(p.rotationDriven)q=XMQuaternionConjugate(XMQuaternionRotationRollPitchYaw(p.euler[0],p.euler[1],p.euler[2]));
    XMFLOAT4X4 matrix;XMStoreFloat4x4(&matrix,XMMatrixRotationQuaternion(XMQuaternionConjugate(q)));
    // Validate/commit the initial animation before activating the path. A
    // failed retained-gait start must not leave a live movement owner behind.
    const auto point=m.follower.first();const auto owner=motionOwners_.find(actor);
    Vec3 previousDelta{};if(owner!=motionOwners_.end()&&owner->second.locomotion)previousDelta=owner->second.locomotion->velocity();
    if(!point.action.empty())requestMotionState(at,m.graph,{point.action,false,true,true,point.speed,{}});
    else require(owner!=motionOwners_.end()&&owner->second.locomotion,"Retained-gait path requires an active locomotion clip");
    m.follower.start(p.position,std::atan2(matrix._31,matrix._33),previousDelta);m.tick=at;m.accumulated={};m.suspended=false;
}
void AnimationController::suspendWaypoints(double at,size_t actor,bool hold){
    require(actor<scene_.nodes.size(),"Invalid waypoint actor");advanceMotions(at);
    const auto found=movements_.find(actor);
    if(found==movements_.end())return;
    auto& m=found->second;
    if(!m.follower.active()||hold==m.suspended)return;
    const auto& point=m.follower.current();
    if(!m.follower.settling()&&!point.action.empty()){
        // Use the same graph boundary/gesture queues as normal travel.
        // Releasing resumes the current point's gait, never the first one.
        requestMotionState(at,m.graph,{hold?"idle":point.action,false,!hold,true,hold?1.f:point.speed,{}});
    }
    m.suspended=hold;m.tick=at;m.accumulated={};
}
void AnimationController::stopWaypoints(double at,size_t actor){
    require(actor<scene_.nodes.size(),"Invalid waypoint actor");advanceMotions(at);const auto m=movements_.find(actor);
    if(m!=movements_.end()){const bool idle=m->second.follower.active()&&!m->second.follower.current().action.empty();
        m->second.follower.stop();m->second.accumulated={};m->second.tick=at;m->second.suspended=false;
        if(idle){auto& owner=motionOwners_.at(actor);owner.rootTranslation=false;owner.rootRotation=true;
            if(owner.locomotion)owner.locomotion->travelPolicy(false,true);
            requestMotionState(at,m->second.graph,{"idle",false,false,true,1,{}});}}
}
bool AnimationController::waypointsComplete(size_t actor)const{
    require(actor<scene_.nodes.size(),"Invalid waypoint actor");const auto m=movements_.find(actor);return m==movements_.end()||!m->second.follower.active();
}
void AnimationController::requestMotion(double at,const std::string& key,const MotionRequest& r){
    validTime(at);const auto found=motions_.find(key);require(found!=motions_.end(),"Unknown native motion request");
    require(at>=motionTick_,"Native motion requests must be chronological");
    require(std::isfinite(r.first)&&std::isfinite(r.last)&&std::isfinite(r.speed)&&std::isfinite(r.blend)&&
        r.first>=0&&r.last>=0&&r.speed>=0&&r.speed<=1000&&r.blend>=0&&r.blend<=65535&&r.repeats>=-1&&r.repeats<=65535,
        "Invalid native motion request parameters");
    const float end=r.last==0?std::max(1.f,found->second->duration):std::min(r.last,std::max(1.f,found->second->duration));
    require(r.first<=end&&!(r.first>0&&r.blend>0)&&(r.first<end||r.repeats==0),"Invalid motion range/pre-roll combination");
    require(!(r.rootTranslation||r.rootRotation)||found->second->locomotion,"Motion travel requires an explicit locomotion binding");
    advanceMotions(at);auto& owner=motionOwners_[found->second->actor];graphOwners_.erase(found->second->actor);
    std::erase_if(owner.pending,[](const auto& p){return p.graph.has_value();});
    if(r.replace||!owner.active){startMotion(at,{key,r});owner.pending.clear();}
    else{require(owner.pending.size()<8,"Native motion queue is full");owner.pending.push_back({key,r});}
}
size_t AnimationController::queuedMotions(size_t actor)const{const auto found=motionOwners_.find(actor);return found==motionOwners_.end()?0:found->second.pending.size();}
size_t AnimationController::ownedDirectMotions(size_t actor)const{
    require(actor<scene_.nodes.size(),"Invalid direct-motion owner");
    const auto found=motionOwners_.find(actor);if(found==motionOwners_.end())return 0;
    size_t result=found->second.active&&!graphOwners_.contains(actor)?1:0;
    for(const auto& pending:found->second.pending)if(!pending.graph)++result;
    return result;
}
uint64_t AnimationController::motionGeneration(size_t actor)const{
    require(actor<scene_.nodes.size(),"Invalid motion generation owner");
    const auto found=motionGenerations_.find(actor);return found==motionGenerations_.end()?0:found->second;
}
std::string AnimationController::activeMotion(size_t actor,double at)const{
    validTime(at);const auto found=motionHistory_.find(actor);if(found==motionHistory_.end())return {};
    const auto i=std::upper_bound(found->second.begin(),found->second.end(),at,[](double t,const MotionClock& c){return t<c.at;});
    return i==found->second.begin()?std::string{}:(i-1)->key;
}
float AnimationController::animationTime(size_t node,double at)const{
    validTime(at);const auto *c=clockAt(clocks_.at(node),at);return c&&c->clip.mode!=ClipMode::Timeline?time(*c,at):timelineTime(at);
}
std::optional<float> AnimationController::query(size_t node,double at,uint32_t slot)const{
    const auto ticks=animationTime(node,at);const auto* control=controlAt(node,at,slot);
    if(!control)return std::nullopt;usedControls_.emplace(node,slot);return sample(*control,ticks)[0];
}
bool AnimationController::eventMotionReady(size_t actor,double at)const{
    validTime(at);require(actor<scene_.nodes.size(),"Invalid motion wait actor");
    const auto owner=motionOwners_.find(actor);
    // 2f39bc checks queued transitions before 2f39f0 exempts a held loop.
    // This is the story wait policy, not a completion of the combat action.
    if(owner!=motionOwners_.end()&&owner->second.pending.empty()&&owner->second.active&&
        owner->second.infinite&&!graphOwners_.contains(actor))return true;
    return motionComplete(actor,at);
}
bool AnimationController::motionComplete(size_t actor,double at)const{
    validTime(at);require(actor<scene_.nodes.size(),"Invalid motion wait actor");
    const auto owner=motionOwners_.find(actor);
    if(owner==motionOwners_.end())return true;
    if(!owner->second.pending.empty())return false;
    if(!owner->second.active)return true;
    const auto graph=graphOwners_.find(actor);
    // Actor-event completion (source 2f39bc..2f3aa4) differs from a clip
    // endpoint: the repeating rest state is complete AFTER its pre-roll.
    // Waiting for that idle loop to end would deadlock every queued gesture.
    if(graph!=graphOwners_.end()){
        const auto idle=graph->second.graph->data.entries.find("idle");
        if(idle!=graph->second.graph->data.entries.end()&&graph->second.state==idle->second.state)
            return animationTime(actor,at)>=0;
    }
    return complete(actor,at);
}
bool AnimationController::complete(size_t node,double at)const{
    validTime(at);const auto *c=clockAt(clocks_.at(node),at);
    if(c&&c->authored){const double remaining=c->clip.last-c->clip.first+(c->clip.last-c->repeatFirst)*double(c->repeats)-c->elapsed;
        return c->clip.first==c->clip.last||(c->repeats>=0&&(remaining<=0||(c->clip.speed>0&&at>=c->at+remaining/c->clip.speed)));}
    return !c||c->clip.mode==ClipMode::Timeline||c->clip.first==c->clip.last||(c->clip.mode!=ClipMode::Loop&&animationTime(node,at)>=c->clip.last);
}
Frame AnimationController::evaluate(double at)const{
    if(aim_.empty()||!aim_.started())return evaluateInternal(at,nullptr);
    std::vector<LocalPose> local;auto frame=evaluateInternal(at,&local);aim_.apply(at,frame,local);return frame;
}
void AnimationController::updateAim(double at){if(!aim_.empty())aim_.update(at,evaluateInternal(at,nullptr));}
Frame AnimationController::evaluateWithAimUpdate(double at){
    if(aim_.empty())return evaluateInternal(at,nullptr);
    // Solve the head targets against the unmodified hierarchy, then apply
    // them to that same evaluation. Rebuilding the entire field for the
    // aim pass costs a second skinning/pose traversal on every script tick.
    std::vector<LocalPose> local;
    auto frame=evaluateInternal(at,&local);
    aim_.update(at,frame);
    aim_.apply(at,frame,local);
    return frame;
}
NodeAnimation AnimationController::nodeState(size_t i,double at)const{
    NodeAnimation state;state.ticks=animationTime(i,at);const auto &h=gates_[i];
        if(const auto found=tints_.find(i);found!=tints_.end()){
            const auto end=std::upper_bound(found->second.begin(),found->second.end(),at,[](double t,const Tint& v){return t<v.at;});
            if(end!=found->second.begin())state.tint=(end-1)->sample(at);
        }
        const auto gate=std::upper_bound(h.begin(),h.end(),at,[](double t,const Gate &g){return t<g.at;});
        if(gate!=h.begin()){state.enabled=(gate-1)->visible;state.opacity=(gate-1)->opacity;
            state.activate=(gate-1)->explicitVisibility&&(gate-1)->visible;}
        auto placement=[at](const auto &history)->std::optional<Vec3>{
            const auto p=std::upper_bound(history.begin(),history.end(),at,[](double t,const Placement &v){return t<v.at;});
            if(p==history.begin())return std::nullopt;const auto& value=*(p-1);
            if(value.curve)return sample(*value.curve,float(at-value.at));
            if(!value.duration)return value.value;
            const auto u=float(std::clamp((at-value.at)/value.duration,0.0,1.0));
            // The certified one/two-point source policy is zero-tangent
            // Hermite. This is shared by camera, target and actor placements.
            const auto weight=u*u*(3-2*u);Vec3 result;
            for(size_t axis=0;axis<3;++axis)result[axis]=value.value[axis]+(value.last[axis]-value.value[axis])*weight;
            return result;};
        state.position=placement(positions_[i]);state.rotation=placement(rotations_[i]);state.scale=placement(scales_[i]);
        if(parents_.contains(i))state.parent=parentAt(i,at);
        const auto hq=orientations_.find(i);if(hq!=orientations_.end()){
            const auto q=std::upper_bound(hq->second.begin(),hq->second.end(),at,[](double t,const Orientation& v){return t<v.at;});
            const auto r=std::upper_bound(rotations_[i].begin(),rotations_[i].end(),at,[](double t,const Placement& v){return t<v.at;});
            if(q!=hq->second.begin()&&(r==rotations_[i].begin()||(q-1)->at>(r-1)->at)){
                state.rotation.reset();state.passiveRotation=(q-1)->value;}
        }
    return state;
}
LocalPose AnimationController::localTransform(size_t node,double at)const{
    // Actor wrappers have no skeletal curves. Sampling their script-owned
    // placement does not require rebuilding every mesh/bone in the scene for
    // every moving actor. Retain the general path for authored transform nodes.
    if(authoredTransforms_.at(node)||motionAt(node,at)){
        std::vector<LocalPose> local;evaluateInternal(at,&local);return local.at(node);
    }
    const auto& n=scene_.nodes.at(node);const auto state=nodeState(node,at);
    LocalPose p{state.position.value_or(n.position),state.scale.value_or(n.scale),{},n.rotation,n.color,false,n.visible};
    if(state.rotation){p.euler=*state.rotation;p.rotationDriven=true;}
    if(state.passiveRotation){p.rotation=*state.passiveRotation;p.rotationDriven=false;}
    return p;
}
Frame AnimationController::evaluateInternal(double at,std::vector<LocalPose>* localPose)const{
    validTime(at);std::vector<NodeAnimation> states(scene_.nodes.size());
    // Only a handful of roots are positioned, attached or tinted by a
    // script. The rest carry a clip clock (bones) or just the timeline
    // (terrain). Walk the ordered overrides once instead of doing three
    // tree searches and several empty-history queries for every node.
    auto tint=tints_.begin();
    auto parent=parents_.begin();
    auto rotation=orientations_.begin();
    const float timeline=timelineTime(at);
    for(size_t i=0;i<states.size();++i){
        const bool t=tint!=tints_.end()&&tint->first==i;
        const bool p=parent!=parents_.end()&&parent->first==i;
        const bool q=rotation!=orientations_.end()&&rotation->first==i;
        if(t||p||q||!gates_[i].empty()||!positions_[i].empty()||!rotations_[i].empty()||!scales_[i].empty()){
            states[i]=nodeState(i,at);
            if(t)++tint;
            if(p)++parent;
            if(q)++rotation;
        }else states[i].ticks=clocks_[i].empty()?timeline:animationTime(i,at);
    }
    std::vector<MotionSample> motions;motions.reserve(motionHistory_.size());
    for(const auto &[root,history]:motionHistory_){const auto found=std::upper_bound(history.begin(),history.end(),at,[](double t,const MotionClock& c){return t<c.at;});
        if(found==history.begin()||!(found-1)->motion)continue;const auto& entry=*(found-1);const auto &motion=*entry.motion;
        for(const auto& [node,keys]:motion.parents){
            const auto time=animationTime(node,at);
            const auto end=std::upper_bound(keys.begin(),keys.end(),time,[](float t,const MotionParentKey& k){return t<k.time;});
            states[node].parent=int32_t((end==keys.begin()?keys.front():*(end-1)).parent);
        }
        motions.push_back({motion.nodes,motion.channels,motion.quaternions,animationTime(root,at),entry.transitions,entry.quaternionTransitions});
    }
    auto frame=scene_.evaluate(timelineTime(at),states,motions,localPose);lenses_.apply(frame,at);frame.ticks=float(at);return frame;
}
size_t AnimationController::boundControls()const{
    return size_t(std::count_if(scene_.channels.begin(),scene_.channels.end(),[](const Channel &c){return c.property==Property::Control;}));
}
}
