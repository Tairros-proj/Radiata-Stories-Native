#pragma once
#include "dialogue_audio.h"
namespace radiata::frontend {
// Authored, voice-relative intervals. Main scene thread only; the working PCM
// callback is neither changed nor used to derive guessed volume envelopes.
class SpeechMarkers {
public:
    struct Interval {uint32_t end,value;};
    SpeechMarkers()=default;
    explicit SpeechMarkers(const std::filesystem::path& file);
    void define(VoiceKey key,std::vector<Interval> values);
    bool contains(VoiceKey key)const{return clips_.contains(key);}
    uint32_t sample(VoiceKey key,uint64_t pcmFrames)const;
private:std::map<VoiceKey,std::vector<Interval>> clips_;
};
}
