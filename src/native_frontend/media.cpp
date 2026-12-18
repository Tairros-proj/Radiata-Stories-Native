#include "media.h"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <cctype>

namespace radiata::frontend {
namespace {
struct QueueSource final : AudioSource {
    std::shared_ptr<audio::PcmQueue> queue;
    explicit QueueSource(std::shared_ptr<audio::PcmQueue> value):queue(std::move(value)){}
    void render(std::span<int16_t> out)override{queue->render(out);}
};
movie::Reader fileReader(const std::filesystem::path& path){
    auto file=std::make_shared<std::ifstream>(path,std::ios::binary);
    if(!*file)throw std::runtime_error("Cannot open extracted native movie");
    return [file](std::span<uint8_t> out,std::stop_token stop){
        if(stop.stop_requested())return size_t(0);
        file->read(reinterpret_cast<char*>(out.data()),std::streamsize(out.size()));
        if(file->bad())throw std::runtime_error("Native movie read failed");
        return size_t(file->gcount());
    };
}
}
Movie::Movie(const std::filesystem::path& path,AudioDevice& d,gpu::DirectPresenter& p):device(d),display(p){
    device.clear();display.beginMovie();auto extension=path.extension().string();
    std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c){return char(std::tolower(c));});
    if(extension==".mp4"||extension==".mkv"||extension==".webm"){
        replacement=std::make_unique<FileMovie>(path);display.movieAspect(replacement->displayAspect());
        device.source(std::make_shared<QueueSource>(replacement->output()),false);return;
    }
    if(extension!=".pss")throw std::runtime_error("Unsupported movie extension; use PSS, MP4, MKV or WebM");
    // The two original MPEG streams are 640x448 with 14:15 sample aspect.
    display.movieAspect(4.f/3);
    sound=std::make_unique<audio::MovieAudioTrack>(audio::slus21262MovieAudio);
    video=std::make_unique<movie::VideoPlayer>(fileReader(path),[this](const movie::Packet& packet,std::stop_token stop){
        if(packet.stream!=0xbd||packet.payload.size()<4)throw std::runtime_error("Unsupported native movie sound packet");
        sound->input(std::span(packet.payload).subspan(4),packet.pts90k,stop);
    },6,[this]{sound->endInput();});
    device.source(std::make_shared<QueueSource>(sound->output()),false);
}
Movie::~Movie(){device.clear();if(replacement)replacement->cancel();if(video)video->cancel();if(sound)sound->cancel();}
bool Movie::pump(){
    if(pauseClock.paused())return false;
    if(replacement){
        const auto audio=replacement->output()->statistics();int64_t epoch=0;
        if(replacement->firstTimestamp(epoch)){
            const auto now=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            media=playing?clock->advance(audio.consumed,audio.drained(),pauseClock.sample(now)):epoch;movie::Picture picture;
            if(replacement->present(media,picture)){display.uploadCpu(picture.image.width,picture.image.height,picture.image.rgba,true);
                shown=true;pictureNumber=picture.number;maxLate=std::max(maxLate,media-picture.startNs);}
        }
        return replacement->complete(media);
    }
    const auto a=sound->statistics();int64_t epoch=0;
    if(video->firstTimestamp(epoch)){
        const auto now=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        media=playing?clock->advance(a.output.consumed,a.output.drained(),pauseClock.sample(now)):epoch;movie::Picture p;
        if(video->present(media,p)){display.uploadCpu(p.image.width,p.image.height,p.image.rgba,true);shown=true;pictureNumber=p.number;maxLate=std::max(maxLate,media-p.startNs);}
    }
    return video->state(media,a.complete&&a.output.drained())==movie::State::Complete;
}
void Movie::afterPresent(){
    if(pauseClock.paused())return;
    if(replacement){
        const auto audio=replacement->output()->statistics();
        if(!playing&&shown&&(audio.queued>=2048||audio.finished)){clock=std::make_unique<MovieClock>(48000,0);device.start();playing=true;}
        return;
    }
    if(!playing&&shown){const auto a=sound->statistics();int64_t epoch=0;
        if((a.output.queued>=2048||a.output.finished)&&sound->firstTimestamp(epoch)){
            clock=std::make_unique<MovieClock>(48000,epoch);device.start();playing=true;
        }
    }
}
void Movie::pause(bool value){
    if(value==pauseClock.paused())return;
    const auto now=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    pauseClock.pause(value,now);if(playing)device.pause(value);
}
void Movie::report(const char* reason)const{
    if(replacement){const auto a=replacement->output()->statistics();const auto v=replacement->statistics();
        std::cout<<"movie_end reason="<<reason<<" decoded="<<v.decoded<<" presented="<<v.presented<<" dropped="<<v.dropped
            <<" samples="<<a.consumed<<" underruns="<<a.underruns<<" max_late_ms="<<double(maxLate)/1e6<<" backend=standard_media peak_rgba_bytes="<<v.peakQueuedBytes<<'\n';return;}
    const auto a=sound->statistics();const auto v=video->statistics();
    std::cout<<"movie_end reason="<<reason<<" decoded="<<v.decoded<<" presented="<<v.presented<<" dropped="<<v.dropped
        <<" samples="<<a.output.consumed<<" underruns="<<a.output.underruns<<" max_late_ms="<<double(maxLate)/1e6<<'\n';
}
}
