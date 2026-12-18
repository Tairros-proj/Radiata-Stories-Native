#pragma once
#include "radiata_audio_output.h"
#include "radiata_movie_audio.h"
#include <memory>

namespace radiata::audio {
struct MovieAudioProfile {
    unsigned sampleRate;
    uint32_t csiDescriptor; // Optional exact-header audit; zero accepts stream metadata.
    int16_t gain;
};
// All supported game CSI movies use the same 48 kHz output profile. Header
// word +4 varies with compressed buffering, not sample rate (Csd 0x3c70).
inline constexpr MovieAudioProfile slus21262MovieAudio{48000,0,32511};
struct AudioTrackStatistics {
    uint64_t packets=0,inputBytes=0,coefficientFrames=0,pcmFrames=0;
    size_t queuedBytes=0,peakQueuedBytes=0;
    bool complete=false,cancelled=false;
    OutputStatistics output;
};
// Native audio track with a separate bounded worker. Demux may read ahead of
// video without blocking on the sound device's PCM budget. No game scheduler,
// guest RAM, DMA, ELF, ISO or saved audio is part of this interface.
class MovieAudioTrack {
public:
    using Observe = std::function<void(std::span<const int16_t>)>;
    explicit MovieAudioTrack(MovieAudioProfile profile,Observe observe={},
                             size_t compressedBudget=512*1024,size_t pcmFrames=96000);
    ~MovieAudioTrack();
    MovieAudioTrack(const MovieAudioTrack&)=delete;
    MovieAudioTrack& operator=(const MovieAudioTrack&)=delete;
    // Payload after the private-stream subheader. Copied before returning.
    // False means cancelled; worker errors latch and rethrow on inspection.
    bool input(std::span<const uint8_t> bytes,int64_t pts90k,std::stop_token stop={});
    void endInput(); // Explicit MPEG end only, not temporary starvation.
    void cancel();
    bool firstTimestamp(int64_t& ns) const;
    AudioTrackStatistics statistics() const;
    std::shared_ptr<PcmQueue> output() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
