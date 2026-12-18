#pragma once
#include "runtime/radiata_movie_player.h"
#include <stdexcept>

namespace radiata::frontend {
// Audio owns time while it can produce samples. A verified terminal PCM drain
// hands the remaining video tail to monotonic wall time. Starvation does NOT.
// This handles differing audio/video end times without truncating either track.
class MovieClock {
public:
    MovieClock(unsigned rate,int64_t epoch):audio(rate,epoch){}
    int64_t advance(uint64_t samples,bool terminalDrained,int64_t now){
        if(now<lastNow)throw std::runtime_error("Movie wall clock moved backward");lastNow=now;
        const auto sampleTime=audio.advance(samples);
        if(tailStart<0&&terminalDrained){tailStart=now;tailEpoch=sampleTime;tailSamples=samples;}
        if(tailStart>=0){
            if(!terminalDrained||samples!=tailSamples)throw std::runtime_error("PCM resumed after terminal drain");
            if(now-tailStart>INT64_MAX-tailEpoch)throw std::runtime_error("Movie tail clock overflow");
            return tailEpoch+(now-tailStart);
        }
        return sampleTime;
    }
private:
    movie::AudioClock audio;
    int64_t lastNow=-1,tailStart=-1,tailEpoch=0;
    uint64_t tailSamples=0;
};
}
