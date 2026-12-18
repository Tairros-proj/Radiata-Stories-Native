#pragma once
#include "combat_visuals.h"
#include "combat_special.h"
#include "combat_reaction.h"
#include <functional>

namespace radiata::frontend {
// The battle owns numeric state; this reusable event owner owns cinematic
// placement, native skeletal clips, source camera paths and authored markers.
struct CombatSpecialPlaybackCallbacks {
    std::function<scene::CombatSpecialEligibility(uint32_t)> eligibility;
    std::function<uint32_t(uint32_t)> identity;
    // Cinematic ownership suspends the encounter's map-projected movement.
    // Reuse its actual physical properties and return every consumed velocity
    // to that same live owner; never invent unit mass/drag from an actor ID.
    std::function<scene::CombatGroundImpulseContext(uint32_t)> physicalContext;
    std::function<void(uint32_t,const scene::CombatGroundImpulseState&)> physicalState;
    std::function<uint32_t(uint32_t)> physicalResourceFlags;
    std::function<uint8_t(uint32_t)> reactionClass;
    std::function<void(uint32_t,const scene::CombatGroundImpulseState&,uint8_t)> scriptedPhysicalState;
    std::function<void(const scene::CombatSpecialRequest&)> begin;
    // Return the committed target HP, not a presentation-side damage estimate.
    std::function<int32_t(const scene::CombatSpecialRequest&,uint32_t,uint32_t,double)> damage;
    std::function<int32_t(uint32_t)> gaugeReduction;
    std::function<void(uint32_t,int32_t)> consumeGauge;
    std::function<void(const scene::CombatSpecialRequest&,bool)> release;
    std::function<void(uint32_t,uint32_t,uint8_t,uint8_t,uint32_t)> audio;
    std::function<void(size_t,scene::Vec3)> placedRoot;
};
class CombatSpecialPlayback final:public scene::CombatSpecialHost {
public:
    CombatSpecialPlayback(const AssetProfiles&,CombatVisuals&,const std::filesystem::path& catalog,
                          CombatSpecialPlaybackCallbacks);
    ~CombatSpecialPlayback();
    void advance(uint64_t absoluteTick);
    scene::Frame frame()const; // Pure sampling; cannot advance simulation/RNG.
    size_t camera()const;
    bool active()const;
    float fadeOpacity()const;
    uint64_t absoluteTick()const;
    uint64_t hitCount()const;
    scene::CombatSpecialEligibility eligibility(uint32_t)override;
    void prepare(const scene::CombatSpecialRequest&)override;
    void beginFade(uint32_t,uint32_t)override;
    bool fadeReady()const override;
    bool start(const scene::CombatSpecialRequest&)override;
    bool running()const override;
    bool consumeGaugeSignal()const override;
    int32_t gaugeReduction(uint32_t)const override;
    void consumeGauge(uint32_t,int32_t)override;
    void release(bool)override;
private:
    struct Impl;std::unique_ptr<Impl> impl_;
};
}
