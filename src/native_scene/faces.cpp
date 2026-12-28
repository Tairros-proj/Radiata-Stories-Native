#include "faces.h"
#include "dialogue_layout.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <stdexcept>

namespace radiata::scene {
namespace {void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}}
void EyeOffset::request(float x,float y,float speed){
    require(std::isfinite(x)&&std::isfinite(y)&&std::isfinite(speed)&&x>=-100&&x<=100&&y>=-100&&y<=100&&speed>=0&&speed<=65535,"Invalid native eye offset");
    target={x*.06f,y*.03f};
    if(speed==0){value=target;rate={};return;}
    const std::array<float,2> difference{target[0]-value[0],target[1]-value[1]};
    for(size_t i=0;i<2;++i){const auto a=std::abs(difference[i]),b=std::abs(difference[1-i]);
        rate[i]=a==0?0:std::copysign((i? .03f:.06f)*speed*(b>a?a/b:1.f),difference[i]);}
}
void EyeOffset::advance(float delta){
    require(std::isfinite(delta)&&delta>=0,"Invalid eye update");
    for(size_t i=0;i<2;++i){value[i]+=rate[i]*delta;
        if((rate[i]>0&&value[i]>=target[i])||(rate[i]<0&&value[i]<=target[i])){value[i]=target[i];rate[i]=0;}}
}
void FaceEnvelope::request(float base,float peak,float speed,float pause){
    require(std::isfinite(base)&&std::isfinite(peak)&&std::isfinite(speed)&&speed!=0&&std::isfinite(pause),"Invalid face envelope");
    if(base>=0)start=base;else if(rate==0)start=value;
    target=std::abs(peak);rate=std::abs(speed)*(value>target?-1.f:1.f);hold=std::abs(pause);approaching=true;
}
void FaceEnvelope::retargetBase(float base){
    require(std::isfinite(base),"Invalid face base");if(rate==0)return;
    if(!approaching&&!holding)rate=std::abs(rate)*(value<base?1.f:-1.f);start=base;
}
void FaceEnvelope::release(float speed){
    require(std::isfinite(speed),"Invalid face release");if(rate==0)return;hold=0;
    if(speed<=0){value=start;rate=0;}else if(approaching)rate=std::abs(speed)*(rate>0?-1.f:1.f);
}
void FaceEnvelope::update(float delta){
    require(std::isfinite(delta)&&delta>=0,"Invalid face delta");if(rate==0)return;
    if(value==target&&hold!=std::numeric_limits<float>::max())hold=hold<=0?0:hold-delta;
    if(value==target&&hold!=0){holding=true;return;}
    approaching=holding=false;value+=rate*delta;
    if(start<target){
        if(rate>0){if(value>=target){value=target;if(target>=start)rate=-rate;}else approaching=true;}
        else if(value<=start){value=start;rate=0;}
    }else{
        if(rate<0){if(value<=target){value=target;if(target<=start)rate=-rate;}else approaching=true;}
        else if(value>=start){value=start;rate=0;}
    }
}
void FaceAnimator::define(FaceDefinition d){
    require(!started_&&actors_.size()<256&&!actors_.contains(d.actor)&&!d.actor.empty(),"Invalid/duplicate face actor");
    const auto root=scene_.find(d.actor);(void)root;
    if(d.eye)require(*d.eye<scene_.nodes.size()&&scene_.nodes[*d.eye].mesh>=0&&scene_.nodes[*d.eye].name.starts_with(d.actor+"/"),"Invalid native eye mesh");
    require(d.bindings.size()<=15&&d.blinkMinimum<=65535&&d.blinkSpread>0&&d.blinkSpread<=65536&&!d.presets.empty()&&d.presets.size()<=256,"Invalid face definition");
    std::set<size_t> owned;
    for(auto [slot,node]:d.bindings){
        require(slot>=1&&slot<=15&&node<scene_.nodes.size()&&scene_.nodes[node].name.starts_with(d.actor+"/")&&owned.insert(node).second,"Invalid face binding");
        bool found=false;for(const auto& mesh:scene_.meshes)for(const auto& shape:mesh.morphs)found|=shape.node==node;
        require(found,"Face binding has no morph shape");
        for(const auto& [name,a]:actors_)for(auto [other,existing]:a.definition.bindings)require(existing!=node,"Overlapping face owners");
    }
    for(const auto& p:d.presets){require(p.flags<=255&&std::isfinite(p.blinkAmplitude)&&p.blinkAmplitude>=0&&p.blinkAmplitude<=255&&p.weights.size()<=15,"Invalid face preset");
        for(auto [slot,weight]:p.weights)require(slot>=1&&slot<=15&&std::isfinite(weight)&&weight>=0&&weight<=255,"Invalid face preset weight");}
    const auto name=d.actor;Actor actor;actor.definition=std::move(d);actor.pending=0;
    for(unsigned char c:name)actor.random=actor.random*33+c;
    actor.blinkTimer=randomInterval(actor);
    actors_.emplace(name,std::move(actor));
}
void FaceAnimator::load(const std::filesystem::path& file){
    require(std::filesystem::file_size(file)<=4*1024*1024,"Native face catalog too large");
    std::ifstream in(file);std::string magic;size_t count=0;
    require(bool(in>>magic>>count)&&(magic=="RADIATA_FACES_V1"||magic=="RADIATA_FACES_V2")&&count<=256,"Invalid native face catalog");
    const bool eyes=magic=="RADIATA_FACES_V2";
    std::vector<FaceDefinition> pending;
    for(size_t i=0;i<count;++i){FaceDefinition d;size_t bindings=0,presets=0;
        require(bool(in>>std::quoted(d.actor)>>d.blinkMinimum>>d.blinkSpread>>bindings>>presets)&&bindings<=15&&presets>0&&presets<=256,"Invalid native facial budgets");
        if(eyes){std::string eye;require(bool(in>>std::quoted(eye)),"Truncated eye binding");if(!eye.empty())d.eye=scene_.find(eye);}
        for(size_t j=0;j<bindings;++j){uint32_t slot;std::string name;
            require(bool(in>>slot>>std::quoted(name)),"Truncated native face binding");
            require(d.bindings.emplace(slot,scene_.find(name)).second,"Duplicate facial slot");}
        for(size_t j=0;j<presets;++j){FacePreset p;size_t weights=0;
            require(bool(in>>p.flags>>p.blinkAmplitude>>weights)&&weights<=15,"Invalid native face preset");
            for(size_t k=0;k<weights;++k){uint32_t slot;float weight;
                require(bool(in>>slot>>weight)&&p.weights.emplace(slot,weight).second,"Invalid/duplicate face weight");}
            d.presets.push_back(std::move(p));}
        pending.push_back(std::move(d));
    }
    require(!(in>>magic),"Trailing native face data");
    // A bad last actor cannot leave half a replacement catalog installed.
    auto staged=*this;for(auto& d:pending)staged.define(std::move(d));actors_.swap(staged.actors_);
}
void FaceAnimator::validate(const std::string& actor,uint32_t expression,uint32_t blink,uint32_t mouth)const{
    require(contains(actor)&&expression<=255&&(blink<=7||blink==255)&&
        (mouth<=22||mouth==255),"Unconnected facial actor/control");
}
float FaceAnimator::randomInterval(Actor& a){
    // Same bounded LCG as the source; local seed makes native scene replay
    // deterministic without coupling facial timing to unrelated game RNG.
    return float(a.definition.blinkMinimum+random(a,a.definition.blinkSpread));
}
uint32_t FaceAnimator::random(Actor& a,uint32_t range){a.random=a.random*1664525u+1013904223u;return a.random%range;}
void FaceAnimator::speech(const std::string& actor,bool trigger){
    require(contains(actor),"Unresolved speech face actor");
    // A source marker latches one pulse until the mouth's interval expires.
    // A quiet interval does not discard that pending pulse.
    if(trigger)actors_.at(resolved(actor)).speechTrigger=true;
}
void FaceAnimator::speechText(const std::string& actor,const DialogueLayout& page,size_t before,size_t now){
    // CTalk 2f1350/2eb3d0: an unvoiced speaker gets one pulse when
    // revealing letters, digits or local glyphs. Use decoded glyphs rather
    // than UTF-8 bytes: the curly quote is punctuation (font slot 17).
    if(now<=before)return;
    const auto& glyphs=page.glyphs;
    auto g=std::upper_bound(glyphs.begin(),glyphs.end(),before,
        [](size_t i,const DialogueGlyph& glyph){return i<glyph.endByte;});
    for(;g!=glyphs.end()&&g->endByte<=now;++g){
        const auto c=g->code;
        if((c>='0'&&c<='9')||(c>='A'&&c<='Z')||(c>='a'&&c<='z')||c==0x2014||c==0x266a){
            speech(actor,true);
            return;
        }
    }
}
void FaceAnimator::endSpeech(const std::string& actor){
    auto& a=actors_.at(resolved(actor));
    a.speechTrigger=false;
    if(!a.continuousMouth)a.mouthTimer=0;
}
void FaceAnimator::mouthTiming(const std::string& actor,uint32_t minimum,uint32_t spread){
    require(contains(actor)&&minimum>0&&minimum<=255&&spread<=255,"Invalid mouth timing");
    auto& a=actors_.at(resolved(actor));
    if(minimum!=255)a.mouthMinimum=minimum;
    if(spread!=255)a.mouthSpread=spread;
}
void FaceAnimator::eyes(const std::string& actor,float x,float y,float speed){
    require(contains(actor),"Unresolved eye actor");actors_.at(resolved(actor)).eye.request(x,y,speed);
}
void FaceAnimator::trackEyes(const std::string& actor){require(contains(actor)&&bool(gaze_),"Unresolved eye tracking provider");actors_.at(resolved(actor)).eyeTracking=true;}
void FaceAnimator::resumeEyes(const std::string& actor){
    // 2aeca0 mode4 restores the saved mode ONLY from mode3. The native event
    // importer accepts fixed gaze and temporary head tracking. Returning to
    // fixed mode keeps the last requested target, just like the source.
    require(contains(actor),"Unresolved eye actor");actors_.at(resolved(actor)).eyeTracking=false;
}
void FaceAnimator::selectBlink(Actor& a,uint32_t slot){
    if(a.blinkSlot==slot)return;
    if(a.slots[a.blinkSlot].holding){a.holdBlink=false;a.slots[a.blinkSlot].release(20);}
    a.blinkSlot=slot;
}
void FaceAnimator::request(const std::string& key,uint32_t expression,uint32_t blink,uint32_t mouth,float rate){
    validate(key,expression,blink,mouth);require(std::isfinite(rate)&&rate>=0&&rate<=65535,"Invalid blink rate");auto& a=actors_.at(resolved(key));
    if(expression!=255)a.pending=expression;
    if(blink!=255){
        if(blink==0)a.holdBlink=false;
        else if(blink<=3){selectBlink(a,blink+3);a.blinkTimer=0;a.holdBlink=true;}
        else if(blink==4){if(!a.inhibitBlink){a.inhibitBlink=true;a.blinkTimer=randomInterval(a);}}
        else if(blink==5){if(a.inhibitBlink){a.inhibitBlink=false;a.blinkTimer=randomInterval(a);}}
        else if(blink==6){if(!a.holdBlink)a.blinkTimer=0;}
        else {a.holdBlink=false;selectBlink(a,5);if(a.inhibitBlink){a.inhibitBlink=false;a.blinkTimer=randomInterval(a);}}
        a.blinkRate=rate==0?20:rate;
    }
    if(mouth!=255){
        // US 2aeed0 dispatch (372750), shape sets at 32e118. Periodic
        // selection and speech inhibition are independent of held shapes.
        constexpr uint32_t masks[]={2,4,8,6,10,12,14};
        auto inhibit=[&](bool value){
            if(a.inhibitMouth==value)return;
            a.inhibitMouth=value;a.speechTrigger=false;a.mouthTimer=0;
        };
        if(mouth>=4&&mouth<=10){
            a.mouthMask=masks[mouth-4];a.continuousMouth=true;
        }else if(mouth==11){
            a.mouthMask=6;a.continuousMouth=false;
        }else if(mouth==12||mouth==13){
            // 502/2 switches Ridley to a posed expression, then restores
            // speech. Only a change of gate clears the pending pulse.
            inhibit(mouth==13);
        }else if(mouth==14){
            a.speechTrigger=true;
        }else if(mouth>=15&&mouth<=21){
            a.mouthMask=masks[mouth-15];
        }else if(mouth>=1&&mouth<=3){
            if(a.definition.bindings.contains(mouth))a.slots[mouth].request(-1,100,20,std::numeric_limits<float>::max());
        }else{
            // Release the hold, not the expression underneath it. 2aef40
            // and 2af0f8 clear only the indefinite pause; the return leg
            // still belongs to the channel that opened this shape.
            for(size_t i=1;i<=3;++i)if(a.slots[i].hold==std::numeric_limits<float>::max())a.slots[i].hold=0;
            // 2af0f8 resets selection and releases inhibition. The
            // configured pulse interval and jitter survive this reset.
            if(mouth==22){a.mouthMask=6;a.continuousMouth=false;inhibit(false);}
        }
    }
}
void FaceAnimator::advance(Actor& a){
    if(a.pending!=255){
        auto set=[&](uint32_t slot,float value){if(!a.definition.bindings.contains(slot))return;auto& e=a.slots[slot];
            if(e.hold==std::numeric_limits<float>::max())e.retargetBase(value);
            else {e.rate=0;e.target=0;e.request(value,value,20,0);}};
        for(auto [slot,value]:a.definition.presets[a.preset].weights)set(slot,0);
        a.preset=a.pending<a.definition.presets.size()?a.pending:0;a.pending=255;
        for(auto [slot,value]:a.definition.presets[a.preset].weights)set(slot,value);
        a.blinkAmplitude=a.definition.presets[a.preset].blinkAmplitude;
    }
    if(!a.inhibitMouth&&(a.speechTrigger||a.continuousMouth)&&(a.definition.presets[a.preset].flags&32)){
        std::array<uint32_t,3> slots{};uint32_t count=0;
        for(uint32_t slot=1;slot<=3;++slot)if((a.mouthMask&(1u<<slot))&&a.definition.bindings.contains(slot))slots[count++]=slot;
        if(count&&--a.mouthTimer<=0){
            // 2af82c: a zero spread is a fixed interval and consumes no RNG.
            a.mouthTimer=float(a.mouthMinimum+(a.mouthSpread?random(a,a.mouthSpread):0));a.speechTrigger=false;
            auto& mouth=a.slots[slots[random(a,count*16)>>4]];
            if(mouth.rate==0){const float peak=float(40+random(a,60));mouth.request(-1,peak,1.6f*peak/a.mouthTimer,0);}
        }
    }
    auto& blink=a.slots[a.blinkSlot];
    if(blink.holding){if(!a.holdBlink)blink.release(20);}
    else if(a.definition.blinkMinimum&&blink.rate==0&&(a.definition.presets[a.preset].flags&16)){
        if(!a.inhibitBlink)--a.blinkTimer;
        if(a.blinkTimer<=0){a.blinkTimer=randomInterval(a);
            if(a.definition.bindings.contains(a.blinkSlot))blink.request(-1,a.blinkAmplitude,a.blinkRate,a.holdBlink?std::numeric_limits<float>::max():0);}
    }
    for(auto [slot,node]:a.definition.bindings)a.slots[slot].update(1);
    a.eye.advance(1);
}
void FaceAnimator::update(uint64_t tick){
    require(tick<=1000000000&&(!started_||tick>=tick_)&&(!started_?tick<=10000:tick-tick_<=10000),"Invalid facial timeline/catchup");
    const auto first=started_?tick_+1:0;
    for(auto t=first;t<=tick;++t)for(auto& [name,a]:actors_){
        if(a.eyeTracking){const auto angles=gaze_(name);
            // 2ae7a0: head pitch +/-15 degrees maps to vertical -/+100%,
            // yaw +/-30 degrees to horizontal +/-100%, at 25%/tick.
            a.eye.request(std::clamp(angles[1]/.52359879f,-1.f,1.f)*100,
                -std::clamp(angles[0]/.261799395f,-1.f,1.f)*100,25);}
        advance(a);}
    tick_=tick;started_=true;
}
void FaceAnimator::apply(Frame& frame,double tick)const{
    require(started_&&std::isfinite(tick)&&tick>=tick_&&tick<=tick_+1&&frame.morphWeights.size()==scene_.nodes.size(),"Face frame/timeline mismatch");
    for(const auto& [name,a]:actors_){for(auto [slot,node]:a.definition.bindings){auto e=a.slots[slot];e.update(float(tick-tick_));frame.morphWeights[node]=e.value;}
        if(a.definition.eye){auto e=a.eye;e.advance(float(tick-tick_));frame.nodes.at(*a.definition.eye).uvOffset={e.value[0]/128.f,e.value[1]/128.f};}}
}
void FaceServices::request(const std::string& service,std::span<const int32_t> args,double tick){
    if(service=="eye_target"||service=="eye_resume"||service=="eye_track"){
        require(args.size()==(service=="eye_target"?5:2)&&args[0]>0&&args[0]<=65535&&args[1]>=0&&args[1]<=255,"Invalid eye service request");
        const auto actor="Actor/"+std::to_string(args[0])+":"+std::to_string(args[1]);
        if(service=="eye_target")faces_.eyes(actor,float(args[2]),float(args[3]),float(args[4]));else if(service=="eye_track")faces_.trackEyes(actor);else faces_.resumeEyes(actor);return;
    }
    if(service!="face"){other_.request(service,args,tick);return;}
    require(args.size()==6&&args[0]>0&&args[0]<=65535&&args[1]>=0&&args[1]<=255&&std::isfinite(tick)&&tick>=0,"Invalid face service request");
    faces_.request("Actor/"+std::to_string(args[0])+":"+std::to_string(args[1]),uint32_t(args[2]),uint32_t(args[3]),uint32_t(args[4]),float(args[5])*.5f);
}
bool FaceServices::busy(const std::string& service,uint32_t selector,double tick){return other_.busy(service,selector,tick);}
}
