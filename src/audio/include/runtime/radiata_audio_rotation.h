#pragma once

// Native paired-band rotation. No guest addresses, instruction decoding,
// device registers, DMA or graphics state belong in this interface.
#include <array>
#include <bit>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <xmmintrin.h>

namespace radiata::audio {
using Quad = std::array<float, 4>;
using RotationWeights = std::array<Quad, 16>;

struct RotationTail {
    std::array<Quad, 4> leftInput{}, rightInput{}, leftOutput{}, rightOutput{};
};

// The original codec deliberately rounds toward zero. Keep that numerical
// contract locally, without changing the calling application's FP settings.
class CodecRounding {
    uint32_t saved = _mm_getcsr();
public:
    CodecRounding() {
        _mm_setcsr((saved & ~uint32_t(_MM_ROUND_MASK)) |
                   _MM_ROUND_TOWARD_ZERO | _MM_FLUSH_ZERO_ON | 0x40u);
    }
    ~CodecRounding() { _mm_setcsr(saved); }
    CodecRounding(const CodecRounding&) = delete;
    CodecRounding& operator=(const CodecRounding&) = delete;
};

inline float codecFinite(float value) {
    uint32_t bits = std::bit_cast<uint32_t>(value);
    const uint32_t exponent = (bits >> 23u) & 255u;
    if (!exponent) bits &= 0x80000000u;
    else if (exponent == 255u) bits = (bits & 0x80000000u) | 0x7f7fffffu;
    return std::bit_cast<float>(bits);
}

// Explicit intermediate rounding forbids contraction into host FMA, which
// changes the codec's output bits even for ordinary finite input samples.
inline float roundedProduct(float a, float b) {
    volatile float value = a * b;
    return value;
}
inline float roundedSum(float a, float b) {
    volatile float value = a + b;
    return value;
}
inline float roundedDifference(float a, float b) {
    volatile float value = a - b;
    return value;
}

// Each eight-quad group contains four mirrored input pairs. The 16 weight
// vectors rotate those pairs in place. Groups are independent; this is not
// an instruction interpreter or a recording of a particular audio passage.
// observe is optional numeric instrumentation for the temporary legacy bridge.
template<class Observe>
RotationTail rotateBands(std::span<Quad> bands, const RotationWeights& weights, Observe observe) {
    if (bands.empty() || bands.size() % 8u)
        throw std::invalid_argument("band rotation requires complete eight-quad groups");
    CodecRounding rounding;
    RotationTail tail;
    auto finish = [&](float value, unsigned lane, bool product) {
        observe(value, lane, product);
        return codecFinite(value);
    };
    for (size_t group = 0; group < bands.size(); group += 8u) {
        for (unsigned pair = 0; pair < 4u; ++pair) {
            const Quad left = bands[group + 3u - pair];
            const Quad right = bands[group + 4u + pair];
            Quad a{}, b{};
            for (unsigned step = 0; step < 4u; ++step) {
                const unsigned lane = 3u - step;
                const float lp = finish(roundedProduct(left[lane], weights[pair][step]), lane, true);
                a[lane] = finish(roundedDifference(lp,
                    roundedProduct(right[step], weights[15u - pair][lane])), lane, false);
                const float rp = finish(roundedProduct(right[step], weights[7u - pair][lane]), step, true);
                b[step] = finish(roundedSum(rp,
                    roundedProduct(left[lane], weights[8u + pair][step])), step, false);
            }
            bands[group + 3u - pair] = a;
            bands[group + 4u + pair] = b;
            tail.leftInput[pair] = left;
            tail.rightInput[pair] = right;
            tail.leftOutput[pair] = a;
            tail.rightOutput[pair] = b;
        }
    }
    return tail;
}

inline RotationTail rotateBands(std::span<Quad> bands, const RotationWeights& weights) {
    return rotateBands(bands, weights, [](float, unsigned, bool) {});
}
} // namespace radiata::audio
