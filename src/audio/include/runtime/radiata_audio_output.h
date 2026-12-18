#pragma once
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <vector>

namespace radiata::audio {
struct OutputStatistics {
    uint64_t submitted=0,consumed=0,underruns=0;
    size_t queued=0,peakQueued=0;
    bool finished=false;
    bool drained() const{return finished&&!queued;}
};
// Bounded, stop-aware native stereo PCM ring. Only samples handed to the
// device callback earn media time. Silence from starvation does not. A final
// partial callback is a normal drain, not an underrun or extra movie samples.
class PcmQueue {
public:
    explicit PcmQueue(size_t capacityFrames=24000):samples_(checkedSize(capacityFrames)){}
    bool submit(std::span<const int16_t> pcm,std::stop_token stop={}){
        if(pcm.size()%2 || pcm.size()>samples_.size())throw std::invalid_argument("Invalid native PCM block");
        if(pcm.empty())return !stop.stop_requested();
        std::unique_lock lock(mutex_);
        if(!space_.wait(lock,stop,[&]{return stats_.finished||pcm.size()<=samples_.size()-used_;}))return false;
        if(stop.stop_requested())return false;
        if(stats_.finished)throw std::runtime_error("PCM submitted after terminal block");
        const auto first=std::min(pcm.size(),samples_.size()-write_);
        std::copy_n(pcm.data(),first,samples_.data()+write_);
        std::copy_n(pcm.data()+first,pcm.size()-first,samples_.data());
        write_=(write_+pcm.size())%samples_.size();used_+=pcm.size();
        stats_.submitted+=pcm.size()/2;stats_.queued=used_/2;
        stats_.peakQueued=std::max(stats_.peakQueued,stats_.queued);
        return true;
    }
    void finish(){std::lock_guard lock(mutex_);stats_.finished=true;space_.notify_all();}
    void render(std::span<int16_t> out){
        std::fill(out.begin(),out.end(),int16_t(0));
        if(out.empty()||out.size()%2)return;
        {
            std::lock_guard lock(mutex_);
            const auto count=std::min(out.size(),used_);
            const auto first=std::min(count,samples_.size()-read_);
            std::copy_n(samples_.data()+read_,first,out.data());
            std::copy_n(samples_.data(),count-first,out.data()+first);
            read_=(read_+count)%samples_.size();used_-=count;
            stats_.consumed+=count/2;stats_.queued=used_/2;
            if(count<out.size()&&!stats_.finished&&!starved_)++stats_.underruns;
            starved_=count<out.size();
        }
        space_.notify_all();
    }
    OutputStatistics statistics()const{std::lock_guard lock(mutex_);return stats_;}
private:
    static size_t checkedSize(size_t frames){
        if(!frames||frames>48000*10)throw std::invalid_argument("Invalid native PCM capacity");
        return frames*2;
    }
    mutable std::mutex mutex_;
    std::condition_variable_any space_;
    std::vector<int16_t> samples_;
    size_t read_=0,write_=0,used_=0;
    bool starved_=false;
    OutputStatistics stats_;
};
}
