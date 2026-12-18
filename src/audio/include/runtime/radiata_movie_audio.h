#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <stop_token>

namespace radiata::audio {
struct CsiFormat {
    // Compressed-buffer time estimate metadata, NOT an output sample rate.
    // Original Csd stores +4 at state+0x495c; its only consumer (0x3c70)
    // combines it with compressed bytes queued. It never sets PCM pitch.
    uint32_t rateField = 0;
    uint16_t startTrim = 0, endTrim = 0, loopStartFrame = 0, endFrame = 0;
    uint8_t midSide = 0;
};
struct CoefficientFrame {
    std::array<int16_t,2048> values{};
    std::array<uint32_t,2> counts{};
    uint16_t sequence = 0;
    bool first = false, terminal = false;
};
struct CsiStatistics {
    uint64_t inputBytes = 0, frames = 0;
    size_t peakBufferedBytes = 0;
};

// Native CSI framing + the same arithmetic coefficient decoder used by the
// retained adapter. NO PCM transform/device output is implied by this class.
// Call on one worker, passing private-stream payload AFTER its 4-byte PES
// subheader. Sink is synchronous/backpressured, must honor stop and must copy
// a frame if retaining it. Finish only at explicit MPEG EOF, never starvation.
class CsiStream {
public:
    using Sink = std::function<void(const CsiFormat&,const CoefficientFrame&,std::stop_token)>;
    explicit CsiStream(Sink sink);
    ~CsiStream();
    CsiStream(const CsiStream&) = delete;
    CsiStream& operator=(const CsiStream&) = delete;
    void feed(std::span<const uint8_t> bytes,std::stop_token stop = {});
    void finish();
    bool terminal() const;
    bool complete() const;
    CsiStatistics statistics() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
