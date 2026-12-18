#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace radiata::scene {
// Finish conditions observe completed action/reaction state, NOT HP alone.
// A lethal hit must finish its authored death transition before phase4 is
// supplied here (Action.ec/39ecd0). The event continuation stays host-owned.
struct CombatFinishActor {
    uint32_t identity=0,orderFlags=0;
    bool activePlayer=false;
    uint8_t deathPhase=0;
    std::optional<uint8_t> specialStatus;
};
struct CombatFinishRule {uint32_t slot=0,preset=0,parameter=0;};
class CombatCompletion {
public:
    explicit CombatCompletion(std::vector<CombatFinishRule>);
    // Original list order is significant. Returns the first satisfied group,
    // not a guessed win/loss or immediate continuation based on current HP.
    std::optional<uint32_t> evaluate(std::span<const CombatFinishActor>)const;
private:
    std::vector<CombatFinishRule> rules_;
};
struct CombatBattleOutcome {
    uint32_t finishSlot=0,eventFile=0,eventScript=0;
    bool operator==(const CombatBattleOutcome&)const=default;
};
// Transition ownership around the source condition evaluator. Event routing
// comes from extracted command16, not an inferred title/menu destination.
class CombatCompletionFlow {
public:
    CombatCompletionFlow(std::vector<CombatFinishRule>,uint32_t eventFile,uint32_t eventScript);
    // One edge only. In particular target special-status bit5 is set at the
    // START of the cinematic, but must not interrupt its authored playback.
    std::optional<CombatBattleOutcome> advance(std::span<const CombatFinishActor>,bool cinematicActive);
    const std::optional<CombatBattleOutcome>& outcome()const noexcept{return outcome_;}
private:
    CombatCompletion conditions_;
    uint32_t file_,script_;
    std::optional<CombatBattleOutcome> outcome_;
};
}
