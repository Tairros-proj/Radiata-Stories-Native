#pragma once
#include "dialogue_layout.h"
#include <array>
#include <optional>

namespace radiata::scene {
struct SpeakerName {std::string text;std::vector<DialogueGlyph> glyphs;float width=0;};
class SpeakerNames {
public:
    SpeakerNames()=default;
    explicit SpeakerNames(const std::filesystem::path& path);
    const SpeakerName& at(const std::string& key)const{return names.at(key);}
    std::map<std::string,SpeakerName> names;
};
enum class WindowSide {Left,Right};
struct SpeakerRequest {
    std::string key;
    WindowSide side=WindowSide::Left;
    float x=-300,y=92;
    uint32_t character=0,variant=0;
    bool operator==(const SpeakerRequest&)const=default;
};
struct SpeakerPanel {
    SpeakerRequest request;
    float reveal=0,leftAlpha=0,rightAlpha=0,nameAlpha=0,shadowAlpha=0;
};
// Source class-6 speaker windows: two overlapping slots, 12-tick strip,
// 8-tick name delay + 24-tick fade, 4-tick close delay + 3-tick fade.
// The event supplies identity/side/position. No actor-specific UI branches.
class SpeakerWindows {
public:
    void update(uint64_t tick);
    void open(uint64_t tick,const SpeakerRequest& request);
    void close(uint64_t tick);
    void cancel();
    std::array<std::optional<SpeakerPanel>,2> panels()const;
private:
    enum class State {Opening,Open,Closing};
    struct Slot {SpeakerRequest request;State state=State::Opening;uint64_t since=0,heldAge=0;SpeakerPanel held;};
    std::array<std::optional<Slot>,2> slots_;
    size_t current_=1;
    uint64_t tick_=0;
    SpeakerPanel sample(const Slot& slot)const;
    void closeSlot(Slot& slot);
};
}
