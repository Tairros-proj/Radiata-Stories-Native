#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <limits>
#include <vector>

namespace ps2_radiata_mpeg {
inline constexpr int64_t noTimestamp = std::numeric_limits<int64_t>::min();
struct Frame {
    unsigned width = 0, height = 0;
    std::vector<uint8_t> rgba;
    int64_t pts90k = noTimestamp;
    unsigned rateNumerator = 0, rateDenominator = 0;
    unsigned repeatFields = 0;
};
// Native MPEG-2 elementary-stream decoder. No guest execution or IPU emulation.
// End-of-input is explicit; an empty queue is never treated as end-of-movie.
class Decoder {
public:
    Decoder();
    ~Decoder();
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;
    void feed(const uint8_t* data, size_t size,
              int64_t pts90k = noTimestamp, int64_t dts90k = noTimestamp);
    void finish();
    bool take(Frame& frame);
    bool finished() const;
    size_t queuedFrames() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
void registerFunctions();
}
