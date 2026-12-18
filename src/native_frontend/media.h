#pragma once
#include "audio.h"
#include "movie_clock.h"
#include "cutscene_skip.h"
#include "file_movie.h"
#include "runtime/radiata_movie_audio_track.h"
#include "runtime/radiata_movie_player.h"
#include "../native_renderer/presentation.h"

namespace radiata::frontend {
// Exclusive host of the already-working native MPEG/CSI player. Scene and
// script clocks are suspended by the caller until this host releases ownership.
class Movie {
public:
    Movie(const std::filesystem::path& path,AudioDevice& device,gpu::DirectPresenter& display);
    ~Movie();
    bool pump(); // true at explicit EOF after the sound device drains
    void afterPresent();
    void pause(bool value);
    void report(const char* reason)const;
    uint64_t picture()const{return pictureNumber;}
private:
    AudioDevice& device;gpu::DirectPresenter& display;
    std::unique_ptr<audio::MovieAudioTrack> sound;
    std::unique_ptr<movie::VideoPlayer> video;
    std::unique_ptr<FileMovie> replacement;
    std::unique_ptr<MovieClock> clock;
    bool shown=false,playing=false;
    PauseClock pauseClock;
    uint64_t pictureNumber=0;int64_t media=0,maxLate=0;
};
}
