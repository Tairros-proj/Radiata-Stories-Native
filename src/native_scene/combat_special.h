#pragma once
#include <cstdint>
#include <optional>

namespace radiata::scene {
struct CombatSpecialRequest {uint32_t actor=0,target=0;uint8_t script=0;};
struct CombatSpecialEligibility {
    bool actionReady=false,statusAllowed=false,targetAvailable=false,targetAlive=false;
    float readiness=0;
    uint8_t deathPhase=0;
};
bool combatSpecialEligible(const CombatSpecialEligibility&);
int32_t combatSpecialGaugeCost(int32_t reduction);
// The event host owns the actual compiled script, temporary actor resources,
// fade/audio ownership and source context copies. Missing resources are an
// error at prepare(), not a successful request followed by a fabricated hit.
class CombatSpecialHost {
public:
    virtual ~CombatSpecialHost()=default;
    virtual CombatSpecialEligibility eligibility(uint32_t actor)=0;
    virtual void prepare(const CombatSpecialRequest&)=0;
    virtual void beginFade(uint32_t outTicks,uint32_t inTicks)=0;
    virtual bool fadeReady()const=0;
    virtual bool start(const CombatSpecialRequest&)=0;
    virtual bool running()const=0;
    virtual bool consumeGaugeSignal()const=0;
    virtual int32_t gaugeReduction(uint32_t actor)const=0;
    // Atomically subtract the meter cost and clear the event's signal.
    virtual void consumeGauge(uint32_t actor,int32_t cost)=0;
    virtual void release(bool started)=0;
};
class CombatSpecial {
public:
    enum class Phase {Idle,Fading,Playing,Finishing};
    explicit CombatSpecial(CombatSpecialHost& host):host_(host){}
    bool request(CombatSpecialRequest);
    void update();
    Phase phase()const{return phase_;}
    bool busy()const{return phase_!=Phase::Idle;}
    const std::optional<CombatSpecialRequest>& owner()const{return owner_;}
private:
    CombatSpecialHost& host_;
    Phase phase_=Phase::Idle;
    std::optional<CombatSpecialRequest> owner_;
};
}
