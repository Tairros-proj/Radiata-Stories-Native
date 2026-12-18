#include "runtime/radiata_movie_audio_track.h"
#include "runtime/radiata_audio_synthesis.h"
#include <deque>
#include <thread>

namespace radiata::audio {
struct MovieAudioTrack::Impl {
    MovieAudioProfile profile;
    std::shared_ptr<PcmQueue> pcm;
    mutable std::mutex mutex;
    std::condition_variable_any ready;
    std::deque<std::vector<uint8_t>> packets;
    AudioTrackStatistics stats;
    size_t budget;
    int64_t firstNs=-1;
    bool ended=false;
    std::exception_ptr error;
    std::jthread worker; // Join before destroying all state used by worker.
    Impl(MovieAudioProfile config,Observe observe,size_t bytes,size_t frames):
        profile(config),pcm(std::make_shared<PcmQueue>(frames)),budget(bytes){
        if(!profile.sampleRate || profile.sampleRate>384000 || bytes<65536 || bytes>4*1024*1024)
            throw std::invalid_argument("Invalid native movie audio profile/budget");
        worker=std::jthread([this,observe=std::move(observe)](std::stop_token stop){
            try {
                CsiSynthesis synthesis;
                CsiStream stream([&](const CsiFormat& format,const CoefficientFrame& frame,std::stop_token token){
                    if(profile.csiDescriptor&&format.rateField!=profile.csiDescriptor)throw std::runtime_error("Movie CSI exact-header audit failed");
                    const auto samples=synthesis.decode(format,frame,profile.gain);
                    if(observe)observe(samples);
                    if(!pcm->submit(samples,token))return;
                    if(frame.terminal)pcm->finish();
                    std::lock_guard lock(mutex);
                    ++stats.coefficientFrames;stats.pcmFrames+=samples.size()/2;
                });
                for(;;){
                    std::vector<uint8_t> bytes;
                    {
                        std::unique_lock lock(mutex);
                        if(!ready.wait(lock,stop,[&]{return !packets.empty()||ended;}))return;
                        if(stop.stop_requested())return;
                        if(packets.empty())break;
                        bytes=std::move(packets.front());packets.pop_front();
                        stats.queuedBytes-=bytes.size();ready.notify_all();
                    }
                    stream.feed(bytes,stop);
                    if(stop.stop_requested())return;
                }
                stream.finish();
                std::lock_guard lock(mutex);stats.complete=true;
            }catch(...){
                std::lock_guard lock(mutex);error=std::current_exception();
            }
            ready.notify_all();
        });
    }
    void check()const{if(error)std::rethrow_exception(error);}
};
MovieAudioTrack::MovieAudioTrack(MovieAudioProfile profile,Observe observe,size_t compressedBudget,size_t pcmFrames)
    :impl_(std::make_unique<Impl>(profile,std::move(observe),compressedBudget,pcmFrames)){}
MovieAudioTrack::~MovieAudioTrack(){cancel();}
bool MovieAudioTrack::input(std::span<const uint8_t> bytes,int64_t pts90k,std::stop_token stop){
    auto& s=*impl_;
    if(bytes.empty()||bytes.size()>65536)throw std::invalid_argument("Invalid movie audio packet extent");
    std::unique_lock lock(s.mutex);s.check();
    if(s.ended)throw std::runtime_error("Movie audio packet after MPEG EOF");
    if(!s.ready.wait(lock,stop,[&]{return s.stats.cancelled||s.error||s.stats.queuedBytes+bytes.size()<=s.budget;}))return false;
    s.check();if(stop.stop_requested()||s.stats.cancelled)return false;
    if(!s.stats.packets){
        if(pts90k<0||pts90k>INT64_MAX/1000000000LL)throw std::runtime_error("Missing/invalid movie audio PTS");
        s.firstNs=pts90k*1000000000LL/90000;
    }
    s.packets.emplace_back(bytes.begin(),bytes.end());
    ++s.stats.packets;s.stats.inputBytes+=bytes.size();s.stats.queuedBytes+=bytes.size();
    s.stats.peakQueuedBytes=std::max(s.stats.peakQueuedBytes,s.stats.queuedBytes);
    s.ready.notify_all();return true;
}
void MovieAudioTrack::endInput(){
    auto& s=*impl_;std::lock_guard lock(s.mutex);s.check();
    if(s.stats.cancelled)throw std::runtime_error("Audio EOF after cancellation");
    s.ended=true;s.ready.notify_all();
}
void MovieAudioTrack::cancel(){
    auto& s=*impl_;
    {std::lock_guard lock(s.mutex);s.stats.cancelled=true;s.ready.notify_all();}
    s.worker.request_stop();s.ready.notify_all();if(s.worker.joinable())s.worker.join();
    std::lock_guard lock(s.mutex);s.packets.clear();s.stats.queuedBytes=0;
}
bool MovieAudioTrack::firstTimestamp(int64_t& ns)const{
    auto& s=*impl_;std::lock_guard lock(s.mutex);s.check();if(s.firstNs<0)return false;ns=s.firstNs;return true;
}
AudioTrackStatistics MovieAudioTrack::statistics()const{
    auto& s=*impl_;std::lock_guard lock(s.mutex);s.check();auto result=s.stats;result.output=s.pcm->statistics();return result;
}
std::shared_ptr<PcmQueue> MovieAudioTrack::output()const{return impl_->pcm;}
}
