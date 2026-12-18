#pragma once
#include "scene.h"
#include <memory>
#include <functional>

namespace radiata::scene {
// Immutable birth coefficients, produced from native authored controls, not
// captured draws or baked animation. Shared layout with the GPU vertex shader.
struct ParticleBirth {
    Vec4 positionTime,velocityLife,accelerationStep,color,colorVelocity;
    Vec4 phaseFrequency,amplitude,growth,shape,colorAcceleration;
    std::array<uint32_t,4> sprite; // table base, count, initial frame, loop policy
    Vec4 scaleY{}; // independent Y size/speed, enabled, reserved
};
static_assert(sizeof(ParticleBirth)==192);
// Optional immutable companion. Kept separate so existing billboard layouts
// and uploads remain unchanged. Only authored trails allocate this GPU stream.
struct ParticleTrailBirth {Vec4 initialTail,tailColor,parameters;};
static_assert(sizeof(ParticleTrailBirth)==48);
struct ParticleTrailState {Vec3 head,tail;Vec4 headColor,tailColor;};
ParticleTrailState evaluateParticleTrail(const ParticleBirth&,const ParticleTrailBirth&,float seconds);
struct ParticleState {Vec3 position;Vec4 color;float angle,scale;bool alive;};
ParticleState evaluateParticle(const ParticleBirth &birth,float seconds);
struct ParticleSprite {Vec4 bounds,uv,timing;}; // seconds: duration, end, period
static_assert(sizeof(ParticleSprite)==48);
uint32_t particleSprite(const ParticleBirth &birth,const std::vector<ParticleSprite> &sprites,float age);

// Bounded live pools, not an intro-length precomputed schedule. Only births and
// reused slots are transferred to the GPU. Reverse seeks reset/replay emission.
class ParticleSystem {
public:
    using PoseProvider=std::function<Frame(float)>;
    explicit ParticleSystem(const Scene &scene,uint32_t seed=0x52414449);
    ~ParticleSystem();
    // Optional native actor/scene transforms at each simulation tick. Callers
    // seeking external gameplay state must supply its own deterministic history.
    void advance(double ticks,const PoseProvider &poses={});
    const std::vector<ParticleBirth> &births()const;
    const std::vector<uint32_t> &owners()const;
    const std::vector<uint32_t> &changed()const;
    const std::vector<ParticleSprite> &sprites()const;
    const std::vector<ParticleTrailBirth> &trails()const;
    uint64_t emitted()const;
private:
    struct Impl;std::unique_ptr<Impl> impl;
};
struct ParticleBatch {uint32_t emitter;std::vector<ParticleBirth> births;};
// Diagnostic export only, through the last authored key. The renderer uses the
// live ParticleSystem above instead; it never consumes a captured schedule.
std::vector<ParticleBatch> produceParticles(const Scene &scene,uint32_t seed=0x52414449);
}
