#pragma once
#include "radiata_movie_audio.h"
#include <memory>
#include <vector>

namespace radiata::audio {
// Stateful native CSI coefficient -> signed 16-bit stereo PCM synthesis.
// All tables/operations are native; no ELF, ISO, PS2 runtime, or recording is
// needed. One instance per stream; never share channel history across streams.
class CsiSynthesis {
public:
    CsiSynthesis();
    ~CsiSynthesis();
    CsiSynthesis(const CsiSynthesis&) = delete;
    CsiSynthesis& operator=(const CsiSynthesis&) = delete;
    std::vector<int16_t> decode(const CsiFormat&, const CoefficientFrame&, int16_t gain = 12402);
    void reset();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
