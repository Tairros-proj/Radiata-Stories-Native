#pragma once
#include "dialogue.h"
#include <optional>
#include <string_view>

namespace radiata::scene {
struct DialogueAction {
    enum class Kind:uint32_t { Progress, Expression, Pause, Interval, ExitExpression };
    uint32_t at=0; // Byte boundary in the linked UTF-8 text.
    Kind kind=Kind::Progress;
    std::array<uint32_t,3> arguments{};
};
struct DialogueTiming {
    uint32_t id=0,intervalQ8=0,initialCreditQ8=0,waitTicks=0,policy=0;
    std::string text;
    std::vector<std::pair<uint32_t,uint32_t>> progressMarkers; // UTF-8 boundary, authored progress value.
    uint32_t follow=UINT32_MAX; // Next speaker/window in the same request.
    std::vector<DialogueAction> actions;
};
class DialogueTimings {
public:
    DialogueTimings()=default;
    explicit DialogueTimings(const std::filesystem::path& path);
    void validate(const DialogueCatalog& catalog)const;
    std::map<uint32_t,DialogueTiming> pages;
};
// Semantic choices, not console config bits or UI menu indices.
enum class DialogueMode {VoiceAndText,VoiceOnly,TextOnly};
// Owns logical text/speech/wait sequencing. Presentation and audio callbacks
// remain separate. No wall clock, console bytecode, device input or file I/O
// during update. Only the owner supplies integer 60-Hz scene ticks/actions.
class DialogueTimeline {
public:
    DialogueTimeline(const DialogueCatalog& catalog,const DialogueTimings& timing,DialogueHost& host);
    void begin(uint32_t id,uint64_t tick);
    void update(uint64_t tick,bool confirm=false);
    void cancel();
    void setMode(DialogueMode mode); // Between pages; cannot orphan active PCM.
    const DialoguePage* page()const{return page_;}
    std::string_view visibleText()const;
    // The page-fold belongs to an interactive wait, not to glyph completion.
    std::optional<uint64_t> promptAge()const;
    bool busy()const{return page_!=nullptr;}
    bool revealing()const{return page_&&!waiting_&&!pauseTicks_;}
    uint32_t remainingWait()const{return pauseTicks_?pauseTicks_:remaining_;}
    uint64_t completedPages()const{return completed_;}
    uint32_t progress()const{return progress_;}
private:
    const DialogueCatalog& catalog_;const DialogueTimings& timing_;DialogueHost& host_;
    const DialoguePage* page_=nullptr;const DialogueTiming* timingPage_=nullptr;
    DialogueMode mode_=DialogueMode::VoiceAndText;
    uint64_t startedAt_=0,lastTick_=0,completed_=0,waitStartedAt_=0;
    bool clockStarted_=false,cuesStarted_=false,waiting_=false,voicePending_=false,fast_=false,hideText_=false;
    size_t visible_=0,marker_=0;uint64_t credit_=0;uint32_t remaining_=0,progress_=0;
    size_t action_=0;
    uint32_t interval_=0,pauseTicks_=0;
    bool pauseAllowsConfirm_=false;
    void expression(const DialogueAction& action);
    void enterWait();
    void stepWait(bool confirm);
};
// A source-converted event uses the same service names as the old explicit
// page-request adapter; there is no per-line timing logic in SceneScript.
class TimedStoryServices : public ScriptHost {
public:
    TimedStoryServices(ScriptHost& other,DialogueTimeline& dialogue):other_(other),dialogue_(dialogue){}
    void request(const std::string&,std::span<const int32_t>,double)override;
    bool busy(const std::string&,uint32_t,double)override;
    int32_t query(const std::string& service,uint32_t selector,double tick)override;
private:ScriptHost& other_;DialogueTimeline& dialogue_;
};
}
