#pragma once
#include "combat_random.h"
#include "combat_techniques.h"
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace radiata::scene {
using CombatTargetId=int32_t;
inline constexpr CombatTargetId noCombatTarget=-1;
struct CombatTargetPosition { float x=0,y=0,z=0; };
// Values supplied by the owning actor/action/stat components, not inferred from
// HP, an actor name, a guessed collision capsule, or the rendered mesh bounds.
struct CombatTargetFighter {
    CombatTargetId id=noCombatTarget,currentTarget=noCombatTarget;
    uint16_t actor=0,instance=0;
    uint32_t orderFlags=0;
    uint8_t lifecycle=0,statsCa=0,status5c=0,status60=0,actionState=0;
    bool effect5d=false,actionF8=false;
    std::optional<CombatTargetPosition> position; // Missing source transform is zero.
    std::optional<float> geometryRadius; // Caller resolves geometry+104; absent is NOT guessed zero.
    std::optional<float> priority28_54; // Opaque original component28 getter54.
    std::optional<bool> activePlayer;
};
// Roster order is original registration order. Native IDs are stable handles;
// they are deliberately separate from source actor|(instance<<16) identities.
struct CombatTargetQuery {
    bool initialized=false;
    std::vector<CombatTargetId> candidates;
};
struct CombatTargetQueryResult {
    CombatTargetQuery query;
    std::array<CombatTargetId,16> targets;
    std::array<uint32_t,16> sourceIdentities;
};
// Supported source201f modes: 0/6 XYZ distance ordering,3 shuffle,8/9/12 no-op,
// 11 targets-origin,13/14 same team,15 different team,16 least-targeted.
// Bit16 retains candidates;bit17 inverts;bit18 uses resolvedSharedOrigin when
// present;bit19 relaxes action exclusions. Unsupported modes fail closed.
// All state is returned by value. A failed call cannot mutate prior query or
// actors, but random-provider draws cannot be rolled back by this interface.
CombatTargetQueryResult queryCombatTargets(std::span<const CombatTargetFighter>,
    CombatTargetId self,const CombatTargetQuery&,uint32_t selector,
    std::optional<CombatTargetId> resolvedSharedOrigin={},CombatRandom* random=nullptr,uint32_t statusMask=0);
bool combatTargetInBasePool(const CombatTargetFighter&,bool excludeActionStates);
bool combatTargetAssignmentEligible(const CombatTargetFighter&);
// Condition2026 kind4: different-team candidates through the relaxed action
// pool, then opaque component28 getter54>=0. This is not proximity/aggro.
bool hasCombatPriorityTarget(std::span<const CombatTargetFighter>,CombatTargetId self);
struct CombatTargetAssignment {
    bool accepted=false,changed=false,partyTargetChanged=false;
    CombatTargetId target=noCombatTarget;
    // partyTargetChanged tells the owner to evaluate the separate manager4
    // clock/crowding notification at3afbec..3afc9c; it is not that UI event.
};
CombatTargetAssignment assignCombatTarget(std::span<const CombatTargetFighter>,
    CombatTargetId self,CombatTargetId requested,uint8_t behaviorFlagsA5,CombatRandom* random=nullptr);
// Source201b. Throws on null/self target (original diagnostics1/17 preserve
// result0), or unresolved radius. Overlapping geometry produces negative gaps.
float combatTargetSurfaceGap(const CombatTargetFighter& self,const CombatTargetFighter& target);

struct CombatActionProfileEntry {
    int16_t action=0;uint8_t category=0,variant=0;
    bool restrictedTarget=false; // Source profile entry4: action-header byte0b==1.
    uint16_t supportMask=0; // Source entry6, built from expanded parameter effects.
};
struct CombatActionProfile { std::vector<CombatActionProfileEntry> entries; };
// Source3aec70: loaded model's preceding odd variant and equipped weapon
// field18 bits7..10. No weapon is explicit null; never actor-specific policy.
std::array<uint32_t,3> combatTechniqueSelectionKey(uint8_t loadedModel,
    std::optional<uint16_t> equippedWeaponField18);
// Source386770 entry eligibility/classification from the selected native
// technique table AND resolved equipped/default command slots. Slot0 is not
// part of the normal-attack eligibility scan; slots1..4 stop at255. Catalogs
// requiring progress defaults cannot be built without those resolved values.
// Ancillary effect-mask fields used by selectors102/105 are outside this DTO.
CombatActionProfile buildCombatActionProfile(const CombatTechniqueCatalog::Selection&);
int32_t combatTargetProperty6(const std::optional<CombatActionProfile>&);
int32_t combatTargetProperty7(const std::optional<CombatActionProfile>&);
// Profile properties12..15, indexed by actual Action10c (0/1). The active
// player override affects14/15 only; it is not inferred from actor identity.
int32_t combatTargetSupportProperty(const std::optional<CombatActionProfile>&,
    uint32_t property,uint8_t action10c,bool activePlayer);
enum class CombatIntegerRounding { NearestEven,TowardZero,TowardPositive,TowardNegative };
int32_t combatTargetProperty17(bool hasProfile,float actionField2b4,CombatIntegerRounding);
struct CombatResolvedAction { int32_t action=INT32_MAX;uint8_t variant=0; };
// Source3d5a80 selector103/category3 and108/categories0+1. Action44(0) gate
// applies to108 but not103. Non-resolving op13 returns the original selector.
CombatResolvedAction resolveCombatProfileAction(const std::optional<CombatActionProfile>&,
    int32_t selector,bool resolve,bool action44,CombatRandom* random=nullptr);

struct CombatMovementRequest {
    CombatTargetId target=noCombatTarget;
    int32_t mode=-1;
    uint32_t flags=0;
    float scalar=0,angleRadians=0;
    bool cancelPriorController=false;
    // Before invoking locomotion+5c, owner invokes Action+11c. This is an
    // authored request, NOT a movement integrator or permission to teleport.
    bool invokeAction11c=true;
};
CombatMovementRequest makeCombatMovementRequest(int32_t sourceMode,float scalar,
    float angleDegrees,CombatTargetId resolvedTarget,uint32_t flags,
    bool action94,bool hasPriorController);
}
