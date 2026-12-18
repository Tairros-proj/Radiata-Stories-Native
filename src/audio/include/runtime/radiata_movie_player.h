#pragma once

// Native movie interfaces: ordinary bytes, pictures and media time. No guest
// addresses, register contexts, GS strips, DMA, ISO or game scheduler dependency.
#include "runtime/radiata_mpeg.h"
#include <functional>
#include <chrono>
#include <span>
#include <stop_token>

namespace radiata::movie {
using Reader = std::function<size_t(std::span<uint8_t>, std::stop_token)>;
struct Packet {
    uint8_t stream = 0;
    int64_t pts90k = ps2_radiata_mpeg::noTimestamp;
    int64_t dts90k = ps2_radiata_mpeg::noTimestamp;
    std::vector<uint8_t> payload;
};

// Pull-based MPEG-2 program-stream reader. An exhausted file is NOT movie EOF:
// a program-end marker is required. A packet is bounded by its PES length.
class ProgramStream {
public:
    explicit ProgramStream(Reader reader);
    bool next(Packet& packet, std::stop_token stop = {});
    bool ended() const { return ended_; }
private:
    void exact(std::span<uint8_t> bytes, std::stop_token stop);
    Reader reader_;
    bool ended_ = false;
};

struct Picture {
    ps2_radiata_mpeg::Frame image;
    uint64_t number = 0;
    int64_t startNs = 0, durationNs = 0;
};

// Presentation timestamps remain absolute until the caller's media clock
// chooses its epoch. Missing timestamps advance by the encoded rational rate.
class Timeline {
public:
    Picture stamp(ps2_radiata_mpeg::Frame frame);
private:
    uint64_t number_ = 0, fields_ = 0;
    unsigned rateNum_ = 0, rateDen_ = 0;
    int64_t anchorNs_ = 0, lastNs_ = -1, ptsWrap_ = 0, lastPts_ = -1;
};

// Audio-master clock: counts actual movie samples consumed, never decoded or
// merely submitted samples. Starvation/pausing holds this clock stationary.
class AudioClock {
public:
    AudioClock(unsigned sampleRate, int64_t firstSampleNs);
    int64_t advance(uint64_t consumedFrames);
private:
    unsigned rate_;
    int64_t epoch_;
    uint64_t consumed_ = 0;
};

enum class State { Buffering, Ready, Draining, Complete, Cancelled, Failed };
struct Statistics {
    uint64_t decoded = 0, presented = 0, dropped = 0;
    size_t queued = 0, peakQueued = 0;
    size_t queuedBytes = 0, peakQueuedBytes = 0;
    bool inputEnded = false;
};

// The host owns drawing/input and the audio sink. Compressed private-stream
// packets (including their substream header and PTS) go to the supplied sink;
// absent audio support is an error, not an implicit silent movie. The sink and
// reader must honor stop requests and must not call back into this player.
// Packet references live only for the callback; asynchronous audio sinks must
// retain their own bytes. Game-state updates belong on the game's owning thread.
class VideoPlayer {
public:
    using AudioSink = std::function<void(const Packet&, std::stop_token)>;
    // Invoked on the producer only after explicit program EOF, never cancel
    // or physical truncation. Allows the audio parser to validate its tail.
    using AudioEnd = std::function<void()>;
    VideoPlayer(Reader reader, AudioSink audio, size_t bufferedPictures = 6, AudioEnd audioEnd = {});
    ~VideoPlayer();
    VideoPlayer(const VideoPlayer&) = delete;
    VideoPlayer& operator=(const VideoPlayer&) = delete;
    // Nonblocking; leaves output unchanged if nothing is due. Late pictures
    // may be retired, but the newest due picture is always delivered.
    bool present(int64_t mediaTimeNs, Picture& output);
    bool firstTimestamp(int64_t& timestampNs) const;
    bool nextTimestamp(int64_t& timestampNs) const;
    // For headless/offline consumers. Window hosts normally poll at display
    // cadence instead; neither path busy-spins while waiting for input.
    bool waitForPicture(std::chrono::milliseconds timeout) const;
    State state(int64_t mediaTimeNs, bool audioDrained) const;
    Statistics statistics() const;
    void cancel();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace radiata::movie
