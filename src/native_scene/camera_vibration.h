#pragma once
#include "scene.h"
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace radiata::scene {

// Normalized EVD 57 parameters. Lifetime has already been decoded as a
// float duration, integer wrap count or zero (until cleared), respectively.
struct VibrationSpec {
    unsigned mask=0,attr=0;
    float lifetime=0,frequency=0,frequencyDelta=0,amplitude=0,amplitudeDelta=0,noise=0,probability=0;
    unsigned mode()const{return (attr>>8)&3;}
    bool valid()const{
        // None of the US event commands requests the optional random term.
        // It needs the shared game random stream, not a renderer-side seed.
        if(!mask||mask>3||!(attr&7)||attr>0x3ff||noise!=0||probability!=0)return false;
        if(!(std::abs(frequency)>0&&std::abs(frequency)<=2*std::numbers::pi_v<float>&&
             std::abs(frequencyDelta)<=1&&std::abs(amplitude)<=65535&&std::abs(amplitudeDelta)<=65535))return false;
        switch(mode()){
        case 0:return lifetime>0&&lifetime<=4096;
        case 1:return lifetime>0&&lifetime<=4096&&std::trunc(lifetime)==lifetime;
        case 2:return lifetime==0&&frequencyDelta==0&&amplitudeDelta==0;
        default:return false;
        }
    }
};

// The script clock, not the number of draws, drives each wave. Finite
// envelopes are small; resolve their float phase crossings once at launch.
// Sustained, constant-frequency waves need no history even if dialogue waits.
class CameraVibration {
    struct Key {float phase,rate,amplitude;};
    struct Wave {
        double start;
        VibrationSpec spec;
        std::vector<Key> keys;
        float period()const{return (spec.attr&8)?std::numbers::pi_v<float>:2*std::numbers::pi_v<float>;}
        void prepare(){
            if(spec.mode()==2)return;
            // US executable 2be610..2bea40: take the amplitude before the
            // step, advance phase before evaluation, and wrap only on >.
            float rate=std::abs(spec.frequency),phase=0,level=spec.amplitude,left=spec.lifetime;
            while(left>0){
                if(keys.size()>=4096)throw std::runtime_error("Vibration envelope exceeds tick budget");
                phase+=rate;
                const bool wrapped=phase>period();
                if(wrapped)phase=std::fmod(phase,period());
                if(!spec.mode()||wrapped)left-=1;
                const float before=level;
                if(wrapped||!(spec.attr&16))rate+=spec.frequencyDelta;
                if(wrapped||!(spec.attr&32))level+=spec.amplitudeDelta;
                if((spec.attr&64)&&std::signbit(before)!=std::signbit(level))break;
                if(left==0)break;
                keys.push_back({phase,rate,before});
            }
        }
        bool evaluate(double age,float& value)const{
            if(age<0)return false;
            double angle,level;
            if(spec.mode()==2){
                angle=std::fmod((age+1)*std::abs(spec.frequency),double(period()));
                level=spec.amplitude;
            }else{
                if(age>=keys.size())return false;
                const auto index=static_cast<size_t>(age);
                const auto& key=keys[index];
                angle=key.phase+(age-index)*key.rate;
                if(angle>period())angle=std::fmod(angle,double(period()));
                level=key.amplitude;
            }
            value=float(level*((spec.attr&128)?std::cos(angle):std::sin(angle)));
            return true;
        }
    };
    std::vector<Wave> waves_;
    static void checkTime(double tick){
        if(!(tick>=0&&tick<=1e9))throw std::runtime_error("Invalid camera vibration clock");
    }
public:
    struct Sample {Vec3 eye{},target{};unsigned active=0;};
    void start(double tick,const VibrationSpec& spec){
        checkTime(tick);
        if(!spec.valid()||waves_.size()>=128)throw std::runtime_error("Invalid or excessive camera vibrations");
        Wave wave{tick,spec,{}};
        wave.prepare();
        waves_.push_back(std::move(wave));
    }
    void clear(unsigned mask=3){
        if(!mask||mask>3)throw std::runtime_error("Invalid camera vibration clear mask");
        for(auto& wave:waves_)wave.spec.mask&=~mask;
        std::erase_if(waves_,[](const Wave& wave){return !wave.spec.mask;});
    }
    Sample sample(double tick)const{
        checkTime(tick);
        Sample result;
        for(const auto& wave:waves_){
            float value;
            if(!wave.evaluate(tick-wave.start,value))continue;
            result.active|=wave.spec.mask;
            for(unsigned axis=0;axis<3;++axis)if(wave.spec.attr&(1u<<axis)){
                if(wave.spec.mask&1)result.eye[axis]+=value;
                if(wave.spec.mask&2)result.target[axis]+=value;
            }
        }
        return result;
    }
};
}
