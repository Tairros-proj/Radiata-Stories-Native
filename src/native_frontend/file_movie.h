#pragma once
#include "runtime/radiata_movie_player.h"
#include "runtime/radiata_audio_output.h"
#include <filesystem>

namespace radiata::frontend {
// Local standard-media backend for replacement movies. Original PSS/CSI stays
// on its accepted decoder. The frontend keeps the same audio clock and skips.
class FileMovie {
public:
    explicit FileMovie(const std::filesystem::path& path);
    ~FileMovie();
    float displayAspect()const;
    bool firstTimestamp(int64_t& time)const;
    bool present(int64_t time,movie::Picture& picture);
    bool complete(int64_t time)const;
    movie::Statistics statistics()const;
    std::shared_ptr<audio::PcmQueue> output()const;
    void cancel();
private:
    struct Impl;std::unique_ptr<Impl> impl;
};
}
