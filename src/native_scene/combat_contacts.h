#pragma once
#include "combat_hit.h"
#include "scene.h"
#include <map>

namespace radiata::scene {
struct CombatContactShape {uint32_t flags=0;Vec3 center{};float radius=0;};
struct CombatContactOwner {
    size_t node=0;uint8_t flags=0,subtreeMask=0;bool siblingEnd=false;
    int32_t child=-1,firstShape=-1;Vec3 broadCenter{};float broadRadius=0;
};
struct CombatContactActorGeometry {
    uint32_t actor=0,model=0;size_t modelRoot=0;
    std::vector<CombatContactOwner> owners;
    std::vector<CombatContactShape> shapes;
};
struct CombatContact {
    uint32_t attacker=0,target=0;
    uint32_t attackerOwner=0,attackerShape=0,targetOwner=0,targetShape=0;
};
struct CombatContactPosedShape {uint32_t index=0,flags=0;Vec3 center{};float radius=0;};
struct CombatContactPosedOwner {
    uint32_t index=0;size_t node=0;uint8_t flags=0,subtreeMask=0;
    Vec3 broadCenter{};float broadRadius=0,radiusScale=0;
    std::vector<CombatContactPosedShape> shapes;
};
// This is the pair test, not a targeting-radius approximation. Source owner
// traversal/broad bounds and first-hit order are retained. The first certified
// primitive is kind1 sphere; other primitive kinds trap. Radius scale follows
// the source maximum geometry-world basis-row length, including affine shear.
// Centers use hierarchy+d0, NOT the geometry-composed+90 support-point matrix.
class CombatContactGeometry {
public:
    CombatContactGeometry(const Scene&,std::vector<CombatContactActorGeometry>);
    CombatContactGeometry(const Scene&,const std::filesystem::path&);
    void add(const Scene& s,const std::filesystem::path& file){
        CombatContactGeometry part(s,file);
        actors_.merge(part.actors_);
        if(!part.actors_.empty())throw std::runtime_error("Duplicate combat contact actor");
    }
    bool hasActor(uint32_t actor,uint32_t model)const;
    // Read-only diagnostic/modding view of the SAME authored posed spheres and
    // bounds used by overlap. No synthetic hitbox or visibility filter.
    std::vector<CombatContactPosedOwner> posedOwners(const Frame&,uint32_t actor)const;
    // Source39ff80 replaces eligible mask4/8 sphere radii and their/root
    // broad bounds. Zero leaves prior radii intact; angle is stored by the
    // strike/support owner and does not change the RTA pair test.
    void configureEnvelope(uint32_t actor,float radius);
    std::optional<CombatContact> overlap(const Frame&,uint32_t attacker,uint8_t attackerMask,
                                        uint32_t target,uint8_t targetMask)const;
    // Battle component 601 filters the first overlapping pair by its posed
    // owners' horizontal direction before any hit resolution or RNG draws.
    std::optional<CombatContact> strikeOverlap(const Frame&,uint32_t attacker,uint8_t attackerMask,
                                              uint32_t target,uint8_t targetMask,float fullAngleRadians)const;
private:
    size_t nodes_=0;
    std::map<uint32_t,CombatContactActorGeometry> actors_;
};
// 3b6800/3b7b40 filter each requested owner mask by the live geometry component.
// Absence of that optional component retains the requested mask in source.
uint8_t combatContactOwnerMask(uint8_t requested,std::optional<uint32_t> geometryFlags);

struct CombatContactRosterActor {
    // rootHandle is the resolved source parent-chain result, including SELF
    // for ordinary actors<2000. Zero means an actually null special chain;
    // mode1 does not apply mode2's fallback-to-owner rule.
    uint32_t handle=0,rootHandle=0;
    uint8_t lifecycle=0,team=0,actionF8=0;
    std::optional<uint32_t> geometryFlags;
};
struct CombatContactSelectionState {
    uint32_t ownerHandle=0,handleFlags=0,statsActor40=0;
    uint8_t statsStatus60=0;bool status19=false;
};
// Registered source roster order is retained (maximum196). Target mode comes
// from authored action.metadata[3], not a guessed enemy flag. Team15's special
// resource-identity lookup remains unsupported for modes3/4.
std::vector<uint32_t> combatContactCandidates(std::span<const CombatContactRosterActor>,
    const CombatContactSelectionState&,const CombatTechniqueAction&,const CombatTechniqueParameter&);

struct CombatContactCooldown {uint32_t attacker=0;float remainingTicks=0;};
class CombatContactCooldowns {
public:
    bool contains(uint32_t attacker)const;
    void advance(float deltaTicks);
    void clearFirst(uint32_t attacker);
    // Source appends without deduplication; a full30-entry list drops the new
    // registration. Nonpositive duration removes the first matching entry.
    void record(uint32_t attacker,float durationTicks);
    const std::vector<CombatContactCooldown>& entries()const{return entries_;}
private:std::vector<CombatContactCooldown> entries_;
};
struct CombatContactTargetGate {
    uint32_t action78=0;float timer2a4=0,timer2ac=0;uint8_t action2c0=0;
};
enum class CombatContactRejection {None,NoOverlap,Cooldown,Action78,Transient};
CombatContactRejection combatContactGate(uint32_t attacker,const CombatContactCooldowns&,
                                        const CombatContactTargetGate&,bool bypassTransient);
struct CombatNeutralContactState {
    // Explicit live source state, not inferred from an idle-looking pose.
    uint32_t coordinatorState=0,targetStatus5c=0;
    int32_t targetModifier24=0,targetModifier2a=-1;
    uint8_t targetAction2c1=0;
    bool targetStatus61=false,rootAttackerStatus80=false;
};
struct CombatContactResult {
    CombatContactRejection rejection=CombatContactRejection::NoOverlap;
    std::optional<CombatHitResult> hit;
    CombatContactCooldowns targetCooldowns;
    uint8_t initialReaction=0; // Early s1 classification, NOT final reaction/animation.
};
struct CombatContactIdentity {uint32_t handle=0,geometryActor=0;};
// Caller supplies a candidate after the source lifecycle/team/target/F8 list
// filters. This bounded normal/neutral branch proves contact+gate+reaction RNG
// before calling arithmetic. Guarding, filtered damage, reflected statuses,
// nonempty numeric effects and special attacks remain explicit errors.
// HP/meters/cooldowns are returned together for the owner to commit. RNG is
// externally mutable; exceptions after draws do not roll it back.
CombatContactResult resolveNeutralCombatContact(const std::optional<CombatContact>&,
    CombatContactIdentity attackerId,CombatContactIdentity targetId,const CombatTechniqueAction&,uint32_t parameterIndex,
    const CombatHitActor& attacker,const CombatHitActor& target,const CombatContactCooldowns&,
    const CombatContactTargetGate&,const CombatNeutralContactState&,CombatHitContext,CombatDamageRandom&);

struct CombatContactExitEntry {uint32_t target=0;int32_t sourceValue=0;};
struct CombatContactExitReaction {uint32_t roll=0;int32_t quotient=0,score=0;bool passed=false;};
//387ac0 uses signed /200 (magic51eb851f, high product >>6), NOT /100.
CombatContactExitReaction combatContactExitReaction(int32_t sourceValue,uint32_t attackerStatAc,
    uint32_t targetStatA4,CombatDamageRandom&);
class CombatContactExitHost {
public:
    virtual ~CombatContactExitHost()=default;
    // Must certify targetE8 and every possibly reached event/progress callback.
    // A negative E8 is not assumed merely because reactions aren't implemented.
    virtual bool canReconcile(uint32_t attacker,uint32_t target)const=0;
    virtual uint32_t statAc(uint32_t actor)const=0;
    virtual uint32_t statA4(uint32_t actor)const=0;
    virtual uint8_t team(uint32_t actor)const=0;
    // Source397560 is MUTATING: a forced HP/death request, then action state.
    virtual int32_t applyTargetE8(uint32_t target)=0;
    virtual bool hasEventReceiver()const=0;
    virtual bool hasWeaponProgressOwner()const=0;
    virtual void notifyD0(uint32_t attacker)=0;
    virtual void setTeamZeroCredit(uint32_t attacker)=0;
    virtual void awardWeaponProgress(uint32_t attacker)=0;
};
struct CombatContactExitResult {
    uint32_t target=0;CombatContactExitReaction reaction;
    std::optional<int32_t> targetE8;
};
// Source24-slot order; zero targets are empty. This preflights EVERY entry
// before any draw/mutation, then preserves interleaving of random draws and
// target callbacks. Returns only after all entries are reconciled. The caller
// may then clear actor slots (not their retained sourceValue words).
// External RNG/host exceptions cannot undo earlier host effects.
std::vector<CombatContactExitResult> reconcileCombatContactHistory(uint32_t attacker,
    std::span<const CombatContactExitEntry>,CombatContactExitHost&,CombatDamageRandom&);
}
