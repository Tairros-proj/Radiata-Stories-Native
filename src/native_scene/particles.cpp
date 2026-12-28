#include "particles.h"
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace radiata::scene {
namespace {
void require(bool ok,const char *why){if(!ok)throw std::runtime_error(why);}
struct Random {
    uint32_t state;
    uint32_t next(){return state=state*1664525u+1013904223u;}
    float unit(){return float(next()&0x7fffffu)/8388608.0f;}
    uint32_t index(uint32_t count){return (next()>>8)%count;}
    template<size_t N> std::array<float,N> draw(const Distribution<N> &d){
        auto v=d.mean;const float shared=d.mode==2?unit()-0.5f:0;
        for(size_t i=0;i<N;++i)if(d.mode)v[i]+=d.spread[i]*(d.mode==2?shared:unit()-0.5f);
        return v;
    }
};
Vec3 sway(const ParticleBirth &b,float age){
    const float a=b.phaseFrequency[0]+b.phaseFrequency[2]*age,c=b.phaseFrequency[1]+b.phaseFrequency[3]*age;
    return {(b.amplitude[0]+b.growth[0]*age)*std::cos(a)*std::cos(c),
            (b.amplitude[1]+b.growth[1]*age)*std::sin(a),
            (b.amplitude[2]+b.growth[2]*age)*std::cos(a)*std::sin(c)};
}
Vec4 vector4(const Vec3 &v,float w=0){return {v[0],v[1],v[2],w};}
float displacement(float velocity,float acceleration,float step,float n){return velocity*step*n+acceleration*step*step*n*(n-1)*0.5f;}
float colorTick(float initial,float velocity,float acceleration,float step,float n){
    // Constant acceleration has at most one reversal. Clamp at the extremum
    // as well, matching a saturating fixed-tick update even after hitting 255.
    const float delta=displacement(velocity,acceleration,step,n);
    if(velocity*acceleration<0){const float pivot=std::ceil(-velocity/(acceleration*step));
        if(n>pivot){const float peak=displacement(velocity,acceleration,step,pivot);
            return std::clamp(std::clamp(initial+peak,0.0f,255.0f)+delta-peak,0.0f,255.0f);}}
    return std::clamp(initial+delta,0.0f,255.0f);
}
float alphaLife(const ParticleBirth &b){
    const float step=b.accelerationStep[3],v=b.colorVelocity[3],a=b.colorAcceleration[3];
    auto alpha=[&](uint32_t n){return colorTick(b.color[3],v,a,step,float(n));};
    if(alpha(1)<1)return step;
    uint32_t hi=2;
    if(a>0){if(v>=0)return std::numeric_limits<float>::max();
        const double pivot=std::ceil(-double(v)/(double(a)*step));
        if(pivot>1e8)return std::numeric_limits<float>::max();
        hi=std::max(2u,uint32_t(pivot));if(alpha(hi)>=1)return std::numeric_limits<float>::max();
    }else{
        if(a==0 && v>=0)return std::numeric_limits<float>::max();
        while(alpha(hi)>=1 && hi<(1u<<26))hi*=2;
        if(alpha(hi)>=1)return std::numeric_limits<float>::max();
    }
    uint32_t lo=1;while(lo+1<hi){const auto mid=lo+(hi-lo)/2;if(alpha(mid)<1)hi=mid;else lo=mid;}
    return float(hi)*step;
}
Vec3 transformed(Vec3 value,DirectX::FXMMATRIX world,bool position){
    using namespace DirectX;const auto v=XMLoadFloat3(reinterpret_cast<const XMFLOAT3*>(value.data()));
    XMStoreFloat3(reinterpret_cast<XMFLOAT3*>(value.data()),position?XMVector3TransformCoord(v,world):XMVector3TransformNormal(v,world));return value;
}
struct BirthSettings {
    Vec3 box,cone,spread;
    float radial,vertical,scale;
    std::optional<Vec3> color;
    BirthSettings(const Emitter& e,const Frame& frame):box(e.box),cone(e.velocity.mean),spread(e.velocity.spread),radial(e.velocity.mean[0]),vertical(e.velocity.mean[1]),scale(e.scale.mean[0]){
        for(const auto& v:frame.birthControls)if(v.node==e.node){
            if(v.property==Property::BirthExtent)box.at(v.axis)=v.value;
            else if(v.property==Property::BirthCone||v.property==Property::BirthVelocity)cone.at(v.axis)=v.value;
            else if(v.property==Property::BirthSpread)spread.at(v.axis)=v.value;
            else if(v.property==Property::BirthRadialSpeed)radial=v.value;
            else if(v.property==Property::BirthVerticalSpeed)vertical=v.value;
            else if(v.property==Property::BirthScale)scale=v.value;
            else if(v.property==Property::ParticleColor){
                if(!color)color=Vec3{};
                color->at(v.axis)=v.value;
            }
        }
    }
};
ParticleBirth makeBirth(const Scene &scene,const Emitter &e,const BirthSettings& settings,const Pose &pose,const Channel *color,Random &random,
                        float ticks,float animationTicks,uint32_t spriteBase,ParticleTrailBirth* trail,
                        std::span<const float> morphWeights){
    using namespace DirectX;const float step=1/scene.ticksPerSecond;
    const auto world=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(pose.world.data()));
    ParticleBirth b{};Vec3 origin{};
    const auto& box=settings.box;
    if(e.shape==11){
        // 1fa798..1fa818, 1fa958..1fac50: the selected part contributes
        // one unweighted vertex plus a local ellipsoid. The parent mesh
        // (not the particle drawable) is also the launch basis at 1fad50.
        const auto& mesh=scene.meshes.at(scene.nodes.at(scene.nodes.at(e.node).parent).mesh);
        const auto& ends=e.birthPartEnds;
        if(ends.empty())origin=mesh.vertices.at(size_t(random.unit()*mesh.vertices.size())).position;
        else{
            // 1fa7a0 calls 1239f0 with partCount-1, then 1fa7e8 with the
            // full selected vertex count. The integer helper uses modulo,
            // so the final part is outside the draw. Parts have equal
            // probability even when they have different numbers of vertices.
            const auto part=random.index(uint32_t(ends.size()-1));
            const auto first=part?ends[part-1]:0;
            const auto index=first+random.index(ends[part]-first);
            origin=mesh.vertices[index].position;
            for(const auto& morph:mesh.morphs){
                require(morph.node<morphWeights.size(),"Missing particle mesh morph weight");
                auto weight=std::clamp(morphWeights[morph.node],morph.minimum,morph.maximum);
                for(size_t k=0;k<3;++k)origin[k]+=morph.deltas[index].position[k]*weight;
            }
        }
        const float r=random.unit(),a=random.unit()*6.283185307f,polar=random.unit()*3.141592654f;
        const float ring=box[1]==0?1.f:std::sin(polar);
        origin[0]+=r*box[0]*std::sin(a)*ring;
        origin[1]+=r*box[1]*std::cos(polar);
        origin[2]+=r*box[2]*std::cos(a)*ring;
    }
    if(e.shape==1){
        if(e.shapeBias==0)for(size_t k=0;k<3;++k)origin[k]=(random.unit()*2-1)*box[k];
        else{
            // 1f9700..1f9910 samples three magnitudes before the signs.
            // 1e98e0 evaluates exp(-bias*u*u) through the sixth term.
            for(size_t k=0;k<3;++k){
                const float u=random.unit(),x=-e.shapeBias*u*u;
                float factor=1;
                for(int n=6;n>0;--n)factor=1+x*factor/float(n);
                origin[k]=(1-factor)*box[k];
            }
            for(auto& value:origin)if(random.unit()<.5f)value=-value;
        }
    }
    if(e.shape==5){
        // 234c68 -> 1fec70; 1f9e50. Independent height and polar draws.
        // The source X/Z lanes store full cone aperture and height.
        require(box[0]>0&&box[0]<3.141592654f&&box[2]>0,"Invalid particle cone");
        const float height=random.unit()*box[2];
        const float azimuth=random.unit()*6.283185307f;
        const float radius=height*std::tan(.5f*box[0]*random.unit());
        origin={radius*std::sin(azimuth),height,radius*std::cos(azimuth)};
    }
    if(e.shape==2){ // Source1f9938..1f9c14, zero shape bias: radial ellipsoid.
        const float radius=random.unit(),azimuth=random.unit()*6.283185307f,polar=box[1]==0?1.570796327f:random.unit()*3.141592654f;
        origin={radius*box[0]*std::sin(azimuth)*std::sin(polar),radius*box[1]*std::cos(polar),radius*box[2]*std::cos(azimuth)*std::sin(polar)};
    }
    if(e.shape==7){
        // 370b20[7] -> 1fa0d8: filled cylinder, uniform radius (not
        // square-root weighted), with a separate vertical draw.
        const float r=random.unit(),azimuth=random.unit()*6.283185307f;
        origin={r*box[0]*std::cos(azimuth),(random.unit()*2-1)*box[1],r*box[2]*std::sin(azimuth)};
    }
    if(e.shape==3||e.shape==8){
        // Shell/cylinder constructors 1f9c18 and 1fa3b8. Even with zero
        // shape bias, the original consumes the initial radius RNG sample.
        const float radius=1+e.shapeBias*(random.unit()-.5f),azimuth=random.unit()*6.283185307f;
        if(e.shape==3){const float polar=random.unit()*3.141592654f;
            const float sinPolar=box[1]==0?1.0f:std::sin(polar);
            origin={radius*box[0]*std::sin(azimuth)*sinPolar,radius*box[1]*std::cos(polar),radius*box[2]*std::cos(azimuth)*sinPolar};
        }else origin={radius*box[0]*std::sin(azimuth),box[1]==0?0:(random.unit()*2-1)*box[1],radius*box[2]*std::cos(azimuth)};
    }
    // Use the renderer's clock expression exactly. Multiplying by the
    // rounded reciprocal can put a birth one ULP in the future; during
    // hit stop that hides the whole first batch until play resumes.
    b.positionTime=vector4(transformed(origin,world,true),ticks/scene.ticksPerSecond);
    if(trail){*trail={};if(e.trailPoints){
        // Birth-mode2 (1fe470..1fe560) applies emitter inverse rotation to
        // the already world-transformed birth point, WITHOUT translation.
        // Its W=0 survives normalization and the drawable inverse. Keep
        // that source convention; this is not the head's velocity pre-offset.
        if(e.birthMode==2){
        const auto direction=transformed(Vec3{b.positionTime[0],b.positionTime[1],b.positionTime[2]},XMMatrixInverse(nullptr,world),false);
        const float length=std::sqrt(direction[0]*direction[0]+direction[1]*direction[1]+direction[2]*direction[2]);
        require(std::isfinite(length)&&length>0,"Trail has zero/nonfinite birth direction");
        const auto center=transformed(Vec3{},world,true);
        for(size_t k=0;k<3;++k)trail->initialTail[k]=center[k]+direction[k]*(e.birthOffsetTicks/length);
        }else if(e.trailHistory==3){
            // 25737c..257464: the local normalized head times zero
            // distance is the drawer pivot. Source color mode 1 does
            // not replace the authored RGBA with a copy of the head.
            std::copy_n(pose.world.begin()+12,3,trail->initialTail.begin());
        }else for(size_t k=0;k<3;++k)trail->initialTail[k]=b.positionTime[k];
        trail->initialTail[3]=(e.birthMode==2||e.trailHistory==3)?1.f:2.f;
        trail->tailColor=e.trailColor;trail->parameters={e.trailStretch,e.trailAlphaLoss,e.trailHalfWidth,float(e.trailHistory)};
    }}
    Vec3 velocity;
    if(e.velocity.mode==2){
        // Source1fb650: independent cone angles around -/+Y and signed speed.
        // The fourth source parameter is LCTP+fc (spread.y), not spread.x/z.
        const float ax=(random.unit()-.5f)*settings.cone[0],az=(random.unit()-.5f)*settings.cone[2];
        const float speed=settings.cone[1]+(random.unit()-.5f)*e.velocity.spread[1];
        velocity={std::sin(ax)*speed,std::cos(ax)*std::cos(az)*speed,std::sin(az)*speed};
    }else if(e.velocity.mode==3){
        // 1fb838..1fba2c: two uniformly sampled angles, independent
        // of the birth point, then the signed speed and its spread.
        const float a=random.unit()*6.283185307f;
        const float latitude=(random.unit()-.5f)*3.141592654f;
        const float speed=settings.radial+e.velocity.spread[0]*(random.unit()-.5f);
        const float plane=speed*std::cos(latitude);
        velocity={plane*std::cos(a),speed*std::sin(latitude),plane*std::sin(a)};
    }else if(e.velocity.mode==4||e.velocity.mode==7){
        // Radial birth velocity, resident constructors 1fba30 / 1fbea8.
        // Mean.z is a radius coefficient, NOT an independent Z velocity.
        const float radius=std::sqrt(origin[0]*origin[0]+origin[1]*origin[1]+origin[2]*origin[2]);
        // Multipart meshes and filled volumes can include the pivot. A
        // zero-length direction there leaves only the independent Y speed.
        require(std::isfinite(radius)&&(radius>0||!e.birthPartEnds.empty()||e.volumeRadial()||e.boxRadial()||e.shape==5),"Invalid radial birth radius");
        const float speed=settings.radial+e.velocity.spread[0]*(random.unit()-.5f);
        const float factor=radius>0?(1/radius+.01f*radius*e.velocity.mean[2])*speed:0;
        velocity={origin[0]*factor,origin[1]*factor,origin[2]*factor};
        if(e.velocity.mode==7)velocity[1]=settings.vertical+e.velocity.spread[1]*(random.unit()-.5f);
    }else{
        auto distribution=e.velocity;
        distribution.mean=settings.cone;
        distribution.spread=settings.spread;
        velocity=random.draw(distribution);
    }
    // Constructor 1fc3f0 multiplies LOCAL velocity by acceleration.mean.
    // Its spread is unused; coordinate-space transforms happen afterwards.
    Vec3 acceleration;
    if(e.acceleration.mode==2)for(size_t k=0;k<3;++k)acceleration[k]=velocity[k]*e.acceleration.mean[k];
    else acceleration=random.draw(e.acceleration);
    if(!e.worldVelocity)velocity=transformed(velocity,world,false);
    if(!e.worldAcceleration)acceleration=transformed(acceleration,world,false);
    b.velocityLife=vector4(velocity);b.accelerationStep=vector4(acceleration,step);
    // Source birth mode 1 offsets position by velocity * ticks / 60
    // (0x1fe158..0x1fe344); this is not alpha aging or a simulation warm-start.
    for(size_t k=0;k<3;++k)b.positionTime[k]+=velocity[k]*e.birthOffsetTicks/60;
    auto colors=e.color;if(settings.color)std::copy(settings.color->begin(),settings.color->end(),colors.mean.begin());
    else if(color){const auto rgb=sample(*color,animationTicks);std::copy(rgb.begin(),rgb.end(),colors.mean.begin());}
    b.color=random.draw(colors);b.colorVelocity=random.draw(e.colorVelocity);b.colorAcceleration=e.colorAcceleration;
    const auto phase=random.draw(e.phase),frequency=random.draw(e.frequency);
    b.phaseFrequency={phase[0],phase[1],frequency[0],frequency[1]};
    b.amplitude=vector4(random.draw(e.amplitude));b.growth=vector4(random.draw(e.growth));
    if(!e.sway){b.amplitude={};b.growth={};}
    // Factory235904 skips these billboard parameter unions for primitive4.
    if(!e.trailPoints){
        auto scale=e.scale;scale.mean[0]=settings.scale;
        b.shape={random.draw(e.angle)[0],random.draw(e.spin)[0],random.draw(scale)[0],random.draw(e.scaleVelocity)[0]};
        b.scaleY={scale.mode==1?random.draw(scale)[0]:b.shape[2],e.scaleVelocity.mode==1?random.draw(e.scaleVelocity)[0]:b.shape[3],1,0};}
    const auto pick=e.spriteStart+uint32_t(random.unit()*float(e.spriteRandomCount))*e.spriteStride;
    const auto initial=pick<e.sprites.size()?pick:0u; // audited wrap in validSpriteRange
    b.sprite={spriteBase,uint32_t(e.sprites.size()),initial,e.spriteLoop};
    if(e.removal==0)b.velocityLife[3]=e.cycleLimit; // 263d18..263d7c: seconds, not sprite cycles.
    else if(e.removal==2)b.velocityLife[3]=alphaLife(b);
    else {
        float period=0,offset=0;for(size_t i=0;i<e.sprites.size();++i){if(i<initial)offset+=e.sprites[i].durationTicks/60;period+=e.sprites[i].durationTicks/60;}
        // Original retires on the update AFTER cycles > floor(limit).
        const float cycle=e.spriteLoop==2?e.sprites.back().durationTicks/60:period;
        b.velocityLife[3]=period-offset+std::floor(e.cycleLimit)*cycle+step;
    }
    return b;
}
}
ParticleState evaluateParticle(const ParticleBirth &b,float seconds){
    require(std::isfinite(seconds),"Invalid particle clock");
    ParticleState s{};const float age=seconds-b.positionTime[3];s.alive=age>=0 && age<b.velocityLife[3];
    if(b.accelerationStep[3]<=0)return s;
    const auto delta=sway(b,age),initial=sway(b,0);
    const float step=b.accelerationStep[3],steps=std::max(0.0f,age/step),whole=std::floor(steps),fraction=steps-whole;
    const float accelerationTime=step*step*(whole*(whole-1)*0.5f+whole*fraction);
    for(size_t k=0;k<3;++k)s.position[k]=b.positionTime[k]+b.velocityLife[k]*age+b.accelerationStep[k]*accelerationTime+delta[k]-initial[k];
    for(size_t k=0;k<4;++k){const auto a=colorTick(b.color[k],b.colorVelocity[k],b.colorAcceleration[k],step,whole);
        const auto z=colorTick(b.color[k],b.colorVelocity[k],b.colorAcceleration[k],step,whole+1);
        s.color[k]=(a+(z-a)*fraction)/128;}
    s.angle=b.shape[0]+b.shape[1]*age;s.scale=b.shape[2]+b.shape[3]*age;return s;
}
ParticleTrailState evaluateParticleTrail(const ParticleBirth& b,const ParticleTrailBirth& t,float seconds){
    require((t.initialTail[3]==1||t.initialTail[3]==2)&&b.accelerationStep[3]>0,"Missing native trail birth");
    const float age=std::max(0.f,seconds-b.positionTime[3]),step=b.accelerationStep[3];
    const float cursor=age/step,whole=std::floor(cursor),fraction=cursor-whole;
    const auto head=evaluateParticle(b,seconds);
    require(t.parameters[3]==1||t.parameters[3]==2||t.parameters[3]==3,"Unsupported native trail history");
    // 256310 copies prior alpha; 2564d4 copies all four prior channels.
    // Alpha loss is clamped per tick, before fractional interpolation.
    const auto priorColor=[&](size_t k,float tick){
        const float prior=colorTick(b.color[k],b.colorVelocity[k],b.colorAcceleration[k],step,std::max(0.f,tick-1));
        return k==3?std::max(0.f,prior-t.parameters[1]):prior;
    };
    ParticleTrailState result{head.position,{},head.color,{}};
    const auto tail=t.initialTail[3]==2?evaluateParticle(b,std::max(seconds-step,b.positionTime[3])).position:
        Vec3{t.initialTail[0],t.initialTail[1],t.initialTail[2]};
    for(size_t k=0;k<3;++k)result.tail[k]=head.position[k]+t.parameters[0]*(tail[k]-head.position[k]);
    for(size_t k=0;k<4;++k){
        if(t.parameters[3]==3||(k<3&&t.parameters[3]==1)){result.tailColor[k]=t.tailColor[k]/128;continue;}
        const float a=priorColor(k,whole),z=priorColor(k,whole+1);
        result.tailColor[k]=(a+(z-a)*fraction)/128;
    }
    return result;
}
uint32_t particleSprite(const ParticleBirth &b,const std::vector<ParticleSprite> &sprites,float age){
    require(std::isfinite(age) && b.sprite[1]>0 && uint64_t(b.sprite[0])+b.sprite[1]<=sprites.size() && b.sprite[2]<b.sprite[1],"Invalid sprite sample");
    const auto base=b.sprite[0],count=b.sprite[1];const float period=sprites[base].timing[2];
    const float offset=b.sprite[2]?sprites[base+b.sprite[2]-1].timing[1]:0;
    float time=std::max(0.0f,age)+offset;bool reverse=false;
    if(b.sprite[3]==0)time=std::fmod(time,period);
    else if(b.sprite[3]==1){time=std::fmod(time,2*period);reverse=time>=period;if(reverse)time=2*period-time;}
    else if(time>=period)return base+count-1;
    for(uint32_t i=0;i<count;++i)if(reverse?time<=sprites[base+i].timing[1]:time<sprites[base+i].timing[1])return base+i;
    return base+count-1;
}
struct ParticleSystem::Impl {
    struct EmitterState {Random random;float credit=0;uint32_t first=0,spriteBase=0;const Channel *rate=nullptr,*color=nullptr;};
    const Scene &scene;uint32_t seed;uint64_t tick=0,totalEmitted=0;
    std::vector<EmitterState> states;
    std::vector<ParticleBirth> slots;
    std::vector<uint32_t> owner,dirty;
    std::vector<ParticleSprite> spriteTable;
    std::vector<ParticleTrailBirth> trailBirths;
    Impl(const Scene &s,uint32_t randomSeed):scene(s),seed(randomSeed){
        require(s.ticksPerSecond>0 && s.ticksPerSecond<=1000,"Invalid particle timestep");
        std::vector<uint32_t> starts(s.emitters.size(),UINT32_MAX);
        for(uint32_t i=0;i<s.emitters.size();++i){const auto &e=s.emitters[i];
            const auto pool=e.poolOwner==UINT32_MAX?i:e.poolOwner;
            require(pool<s.emitters.size(),"Invalid shared particle pool");
            const auto &p=s.emitters[pool];
            require((p.poolOwner==UINT32_MAX||p.poolOwner==pool)&&p.capacity==e.capacity,"Cyclic/mismatched particle pool");
            if(starts[pool]==UINT32_MAX){
                require(p.capacity>0&&p.capacity<=4096&&slots.size()+p.capacity<=65536,"Particle pool budget exceeded");
                starts[pool]=uint32_t(slots.size());slots.resize(slots.size()+p.capacity);owner.insert(owner.end(),p.capacity,pool);
            }
        }
        for(uint32_t i=0;i<s.emitters.size();++i){const auto &e=s.emitters[i];
            require(e.node<s.nodes.size() && !e.sprites.empty() && e.sprites.size()<=256 && e.spriteLoop<=2,"Invalid native emitter data");
            require((e.shape<=3||e.shape==5||e.shape==7||e.shape==8||e.shape==11) &&
                    (e.removal==0||e.removal==2||e.removal==3),"Unsupported particle behavior");
            if(e.birthChild!=UINT32_MAX){
                require(e.birthChild<s.emitters.size()&&!e.birthOffsetTicks,"Invalid particle child request");
                const auto& c=s.emitters[e.birthChild];
                require(c.birthChild==UINT32_MAX&&!c.shape&&!c.rate,"Nested, cyclic or active particle child");
            }
            const Mesh* parent=e.shape==11?&s.meshes.at(s.nodes.at(s.nodes[e.node].parent).mesh):nullptr;
            e.validateBirth(parent);
            if(parent&&e.birthPartEnds.empty()){
                const auto& mesh=*parent;
                require(!mesh.vertices.empty()&&mesh.bones.empty()&&mesh.morphs.empty()&&!e.sway&&
                    std::all_of(mesh.vertices.begin(),mesh.vertices.end(),[&](const auto& v){
                        return std::abs(v.position[0])>e.box[0]||std::abs(v.position[1])>e.box[1]||std::abs(v.position[2])>e.box[2];
                    }),"Unsupported particle sampling mesh");
            }
            require(e.acceleration.mode<=2,"Unsupported particle distribution");
            require((e.trailPoints==0&&e.trailHistory==0&&e.birthMode<2)||(e.sphericalTrail()&&e.trailHalfWidth>0)||(e.trailPoints==2&&
                (e.birthMode==2||(e.birthMode==0&&(e.trailHistory==1||
                  (e.trailHistory==2&&!e.birthOffsetTicks&&e.shape==8&&e.velocity.mode==4))))&&
                (e.trailHistory==1||e.trailHistory==2)&&e.trailHalfWidth>0&&e.sway==0&&
                (e.shape==3||e.shape==8)&&e.box[0]>0&&e.box[2]>0),"Unsupported native trail family");
            require(std::isfinite(e.trailStretch)&&e.trailStretch>=0&&e.trailStretch<=100&&
                std::isfinite(e.trailAlphaLoss)&&e.trailAlphaLoss>=0&&e.trailAlphaLoss<=255&&
                std::isfinite(e.trailHalfWidth)&&e.trailHalfWidth>=0&&e.trailHalfWidth<=10000&&
                std::all_of(e.trailColor.begin(),e.trailColor.end(),[](float c){return std::isfinite(c)&&c>=0&&c<=255;}),"Invalid native trail controls");
            EmitterState state{{seed+i*0x9e3779b9u},0,starts[e.poolOwner==UINT32_MAX?i:e.poolOwner],uint32_t(spriteTable.size())};
            for(const auto &c:s.channels)if(c.node==int32_t(e.node)){
                if(c.property==Property::EmissionRate)state.rate=&c;if(c.property==Property::ParticleColor)state.color=&c;}
            float period=0;for(const auto &f:e.sprites){require(std::isfinite(f.durationTicks)&&f.durationTicks>0,"Invalid sprite duration");period+=f.durationTicks/60;}
            float end=0;for(const auto &f:e.sprites){end+=f.durationTicks/60;spriteTable.push_back({f.bounds,f.uv,{f.durationTicks/60,end,period,0}});}
            states.push_back(state);
        }
        if(std::any_of(s.emitters.begin(),s.emitters.end(),[](const auto& e){return e.trailPoints!=0;}))trailBirths.resize(slots.size());
    }
    void reset(){tick=totalEmitted=0;std::fill(slots.begin(),slots.end(),ParticleBirth{});
        std::fill(trailBirths.begin(),trailBirths.end(),ParticleTrailBirth{});
        for(uint32_t i=0;i<states.size();++i){states[i].credit=0;states[i].random.state=seed+i*0x9e3779b9u;}
        dirty.resize(slots.size());std::iota(dirty.begin(),dirty.end(),0u);
    }
    void step(const ParticleSystem::PoseProvider &poses){++tick;const float time=float(tick)/scene.ticksPerSecond;Frame frame;bool evaluated=false;
        auto evaluate=[&]{if(!evaluated){frame=poses?poses(float(tick)):scene.evaluate(float(tick));
            require(frame.nodes.size()==scene.nodes.size(),"Native particle pose provider returned wrong node count");
            require(frame.animationTicks.empty()||frame.animationTicks.size()==scene.nodes.size(),"Invalid particle actor clock count");
            require(frame.emissionRates.empty()||frame.emissionRates.size()==scene.nodes.size(),"Invalid particle rate count");evaluated=true;}};
        if(poses)evaluate();
        auto spawn=[&](uint32_t id,uint32_t& cursor,const BirthSettings& settings,const Pose& pose,float animationTicks){
            const auto& e=scene.emitters[id];auto& state=states[id];
            while(cursor<state.first+e.capacity && slots[cursor].velocityLife[3]>time-slots[cursor].positionTime[3])++cursor;
            if(cursor==state.first+e.capacity)return false;
            slots[cursor]=makeBirth(scene,e,settings,pose,state.color,state.random,float(tick),animationTicks,state.spriteBase,
                trailBirths.empty()?nullptr:&trailBirths[cursor],frame.morphWeights);
            owner[cursor]=id;
            dirty.push_back(cursor++);++totalEmitted;
            return true;
        };
        for(uint32_t i=0;i<states.size();++i){auto &state=states[i];const auto &e=scene.emitters[i];
            const float animationTicks=frame.animationTicks.empty()?float(tick):frame.animationTicks[e.node];
            const float rate=!frame.emissionRates.empty()?frame.emissionRates[e.node]:state.rate?sample(*state.rate,animationTicks)[0]:e.rate;
            require(std::isfinite(rate)&&rate>=0&&rate<=1000,"Animated emission rate outside budget");
            state.credit+=rate/scene.ticksPerSecond*(e.minPercent+(100-e.minPercent)*state.random.unit())*0.01f;
            const auto count=uint32_t(state.credit);state.credit-=float(count);if(!count)continue;
            evaluate();
            if(!frame.nodes[e.node].visible)continue;
            const auto &pose=frame.nodes.at(e.shape==11?scene.nodes[e.node].parent:e.node);
            const BirthSettings settings(e,frame);
            uint32_t cursor=state.first,childCursor=e.birthChild==UINT32_MAX?0:states[e.birthChild].first;
            for(uint32_t j=0;j<count;++j){
                if(!spawn(i,cursor,settings,pose,animationTicks))break;
                if(e.birthChild!=UINT32_MAX){
                    // 1fe140 -> 1f9220, 1facd0: forward the birth point,
                    // not the parent's velocity or transform. Keep the
                    // child's own launch basis, pre-offset and pool.
                    const auto& child=scene.emitters[e.birthChild];
                    auto local=frame.nodes.at(child.node);
                    std::copy_n(slots[cursor-1].positionTime.begin(),3,local.world.begin()+12);
                    const float clock=frame.animationTicks.empty()?float(tick):frame.animationTicks[child.node];
                    spawn(e.birthChild,childCursor,BirthSettings(child,frame),local,clock);
                }
            }
        }
    }
};
ParticleSystem::ParticleSystem(const Scene &scene,uint32_t seed):impl(std::make_unique<Impl>(scene,seed)){}
ParticleSystem::~ParticleSystem()=default;
void ParticleSystem::advance(double ticks,const PoseProvider &poses){
    require(std::isfinite(ticks)&&ticks>=0&&ticks<=1e9,"Invalid live particle clock");
    auto &p=*impl;const auto target=uint64_t(std::floor(ticks));const auto first=target<p.tick?0:p.tick;
    require(target-first<=36000,"Particle seek/catch-up exceeds 36000 ticks; advance in bounded intervals");
    // Preserve the clock and seek limit without evaluating full scene poses
    // when there are no emitters to consume them.
    if(p.states.empty()){p.tick=target;return;}
    p.dirty.clear();if(target<p.tick)p.reset();while(p.tick<target)p.step(poses);
    std::sort(p.dirty.begin(),p.dirty.end());p.dirty.erase(std::unique(p.dirty.begin(),p.dirty.end()),p.dirty.end());
}
const std::vector<ParticleBirth>& ParticleSystem::births()const{return impl->slots;}
const std::vector<uint32_t>& ParticleSystem::owners()const{return impl->owner;}
const std::vector<uint32_t>& ParticleSystem::changed()const{return impl->dirty;}
const std::vector<ParticleSprite>& ParticleSystem::sprites()const{return impl->spriteTable;}
const std::vector<ParticleTrailBirth>& ParticleSystem::trails()const{return impl->trailBirths;}
uint64_t ParticleSystem::emitted()const{return impl->totalEmitted;}
std::vector<ParticleBatch> produceParticles(const Scene &scene,uint32_t seed){
    float end=0;for(const auto &c:scene.channels)if(!c.keys.empty())end=std::max(end,c.keys.back().time);
    require(end<=36000,"Diagnostic particle export exceeds budget");ParticleSystem system(scene,seed);std::vector<ParticleBatch> result;
    for(uint32_t i=0;i<scene.emitters.size();++i)result.push_back({i,{}});
    for(uint32_t tick=1;float(tick)<=end;++tick){system.advance(tick);for(auto slot:system.changed())result[system.owners()[slot]].births.push_back(system.births()[slot]);}
    return result;
}
}
