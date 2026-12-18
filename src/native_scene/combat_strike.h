#pragma once
#include "combat_techniques.h"
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace radiata::scene {
enum class CombatStrikeKind { SetParameter, ClearGeometry, Control3 };
struct CombatStrikeEvent {
    int32_t frame=0;
    CombatStrikeKind kind=CombatStrikeKind::ClearGeometry;
    uint32_t parameter=255,sourceOffset=0;
};
struct CombatStrikeSchedule {
    std::string motion;
    std::vector<CombatStrikeEvent> events,cleanup;
};
class CombatStrikeCatalog {
public:
    explicit CombatStrikeCatalog(const std::filesystem::path&);
    explicit CombatStrikeCatalog(std::vector<CombatStrikeSchedule>);
    const CombatStrikeSchedule& schedule(const std::string&)const;
    size_t size()const{return schedules_.size();}
private:
    std::map<std::string,CombatStrikeSchedule> schedules_;
};
// An explicitly started, forward-only motion instance. Frames are native
// animation frames, including negative pre-roll, never wall-clock ticks.
// Caller must finish() on replacement/cancel/end and begin a new instance on
// a loop/rewind. No inferred looping, damage, or collision sampling is hidden.
class CombatStrikeTimeline {
public:
    explicit CombatStrikeTimeline(const CombatStrikeSchedule&);
    std::vector<CombatStrikeEvent> begin(float initialFrame);
    std::vector<CombatStrikeEvent> advance(float frame);
    std::vector<CombatStrikeEvent> finish();
    bool active()const{return active_;}
private:
    CombatStrikeSchedule schedule_;
    float frame_=0;
    bool active_=false;
};
struct CombatStrikeState {
    int32_t activeParameter=-1; // Stats+a0; CLEAR255 deliberately retains it.
    uint32_t handleFlags=0;
};
// Geometry component601 activation3a08d0 ->3a08a0 ->38c6e0 replaces
// the complete RCAD handle policy. Not a per-character stat or zero default.
constexpr uint32_t combatActivatedGeometry601Flags(){return 0x003f018fu;}
struct CombatStrikeEffect {
    CombatStrikeState state;
    std::optional<float> envelopeRadius,envelopeAngle;
    bool setAction6e=false; // Action+a4: request1, not an invented hit result.
    bool clearTargetCooldowns=false; // CLEAR255: each target Action+54(self).
};
// Full horizontal sweep in radians, not the half-angle used for contacts.
float combatStrikeEnvelopeAngle(const CombatTechniqueParameter&);
// Source2da164..244 plus expansion385f30. Does not mutate hosts. The caller
// applies envelope, flags, then action marker in this order before contacts.
CombatStrikeEffect combatSetStrikeParameter(const CombatStrikeState&,
    const CombatTechniqueParameter&,float weaponFloatC4);
// Source2da250..318. Does not reset activeParameter or envelope radius.
CombatStrikeEffect combatClearStrikeGeometry(const CombatStrikeState&);
// State4 entry396c90 ->Stats+13c(-1). Separate from the sidecar clear command.
CombatStrikeState combatResetStrikeParameter(const CombatStrikeState&);
}
