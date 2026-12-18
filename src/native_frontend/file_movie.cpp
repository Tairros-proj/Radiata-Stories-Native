#include "file_movie.h"
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}

namespace radiata::frontend {
namespace {
struct Cancelled {};
void check(int result,const char* operation){if(result<0){char error[256]{};av_strerror(result,error,sizeof(error));throw std::runtime_error(std::string(operation)+": "+error);}}
constexpr AVRational ns{1,1000000000};
constexpr uint64_t PictureBudget=384ull*1024*1024;
// Custom local-file I/O: a mod cannot redirect a codec to an HTTP URL or an
// external playlist. Each worker has its own seekable handle and codec state.
struct Input {
    std::ifstream file;uint64_t size;std::stop_token stop;
    AVIOContext* io=nullptr;AVFormatContext* format=nullptr;
    Input(const std::filesystem::path& path,std::stop_token token):file(path,std::ios::binary),size(std::filesystem::file_size(path)),stop(token){
        if(!file||!size||size>64ull*1024*1024*1024)throw std::runtime_error("Invalid replacement movie file");
        try{
            auto* buffer=static_cast<unsigned char*>(av_malloc(65536));if(!buffer)throw std::bad_alloc();
            io=avio_alloc_context(buffer,65536,0,this,read,nullptr,seek);if(!io){av_free(buffer);throw std::bad_alloc();}
            format=avformat_alloc_context();if(!format)throw std::bad_alloc();
            format->pb=io;format->flags|=AVFMT_FLAG_CUSTOM_IO;format->interrupt_callback={interrupt,this};
            format->probesize=8*1024*1024;format->max_analyze_duration=5*AV_TIME_BASE;
            AVDictionary* options=nullptr;av_dict_set(&options,"format_whitelist","mov,matroska,webm",0);
            av_dict_set(&options,"protocol_whitelist","",0);
            const int opened=avformat_open_input(&format,nullptr,nullptr,&options);av_dict_free(&options);check(opened,"Open local replacement movie");
            check(avformat_find_stream_info(format,nullptr),"Read replacement movie tracks");
            if(format->nb_streams>32)throw std::runtime_error("Replacement movie has too many tracks");
        }catch(...){close();throw;}
    }
    ~Input(){close();}
    void close(){if(format)avformat_close_input(&format);if(io){av_freep(&io->buffer);avio_context_free(&io);}}
    static int interrupt(void* opaque){return static_cast<Input*>(opaque)->stop.stop_requested()?1:0;}
    static int read(void* opaque,uint8_t* out,int bytes){auto& in=*static_cast<Input*>(opaque);
        if(in.stop.stop_requested())return AVERROR_EXIT;
        in.file.read(reinterpret_cast<char*>(out),bytes);if(in.file.bad())return AVERROR(EIO);
        const auto count=in.file.gcount();return count?int(count):AVERROR_EOF;
    }
    static int64_t seek(void* opaque,int64_t offset,int whence){auto& in=*static_cast<Input*>(opaque);
        if(in.stop.stop_requested())return AVERROR_EXIT;
        if(whence==AVSEEK_SIZE)return int64_t(in.size);
        whence&=~AVSEEK_FORCE;
        if(whence!=SEEK_SET&&whence!=SEEK_CUR&&whence!=SEEK_END)return AVERROR(EINVAL);
        in.file.clear();in.file.seekg(offset,whence==SEEK_SET?std::ios::beg:whence==SEEK_CUR?std::ios::cur:std::ios::end);
        if(!in.file)return AVERROR(EIO);return int64_t(in.file.tellg());
    }
};
struct Decoder {
    AVCodecContext* codec=nullptr;AVFrame* frame=nullptr;AVPacket* packet=nullptr;
    explicit Decoder(const AVStream* stream){try{
        const auto* kind=avcodec_find_decoder(stream->codecpar->codec_id);if(!kind)throw std::runtime_error("Replacement movie codec unavailable");
        codec=avcodec_alloc_context3(kind);frame=av_frame_alloc();packet=av_packet_alloc();if(!codec||!frame||!packet)throw std::bad_alloc();
        check(avcodec_parameters_to_context(codec,stream->codecpar),"Configure replacement codec");
        codec->max_pixels=8192ll*8192;codec->thread_count=int(std::clamp(std::thread::hardware_concurrency(),1u,8u));
        codec->pkt_timebase=stream->time_base;codec->err_recognition=AV_EF_CAREFUL|AV_EF_EXPLODE;
        check(avcodec_open2(codec,kind,nullptr),"Start replacement codec");
    }catch(...){close();throw;}}
    ~Decoder(){close();}
    void close(){av_packet_free(&packet);av_frame_free(&frame);avcodec_free_context(&codec);}
    void run(Input& input,int stream,const std::function<void(AVFrame&)>& output){
        auto drain=[&]{for(;;){if(input.stop.stop_requested())throw Cancelled{};const int result=avcodec_receive_frame(codec,frame);
            if(result==AVERROR(EAGAIN)||result==AVERROR_EOF)return;check(result,"Decode replacement frame");output(*frame);av_frame_unref(frame);}};
        auto submit=[&](AVPacket* value){int result=avcodec_send_packet(codec,value);
            if(result==AVERROR(EAGAIN)){drain();result=avcodec_send_packet(codec,value);}check(result,"Submit replacement packet");drain();};
        for(;;){if(input.stop.stop_requested())throw Cancelled{};const int result=av_read_frame(input.format,packet);
            if(result==AVERROR_EOF)break;check(result,"Read replacement packet");
            if(packet->stream_index==stream)submit(packet);av_packet_unref(packet);}
        submit(nullptr);
    }
};
int videoTrack(Input& input){const int result=av_find_best_stream(input.format,AVMEDIA_TYPE_VIDEO,-1,-1,nullptr,0);check(result,"Find replacement video");return result;}
int64_t origin(Input& input){const auto* stream=input.format->streams[videoTrack(input)];
    return stream->start_time==AV_NOPTS_VALUE?0:av_rescale_q(stream->start_time,stream->time_base,ns);}
void dimensions(int width,int height){if(width<=0||height<=0||width>8192||height>8192)throw std::runtime_error("Replacement video exceeds 8192 x 8192");}
}
struct FileMovie::Impl {
    mutable std::mutex mutex;std::condition_variable_any ready;std::deque<movie::Picture> frames;
    movie::Statistics stats;std::exception_ptr error;
    std::shared_ptr<audio::PcmQueue> pcm=std::make_shared<audio::PcmQueue>(96000);
    bool cancelled=false;int64_t end=0,lastClock=-1;
    float aspect=0;
    std::jthread video,audio;
    explicit Impl(const std::filesystem::path& path){
        // Inspect metadata before starting either worker. Audio is required so
        // silent replacements cannot accidentally discard the working score.
        {Input input(path,{});const int vi=videoTrack(input);
            check(av_find_best_stream(input.format,AVMEDIA_TYPE_AUDIO,-1,-1,nullptr,0),"Replacement movie requires an audio track");
            auto* stream=input.format->streams[vi];
            const auto* p=stream->codecpar;dimensions(p->width,p->height);
            const auto sar=av_guess_sample_aspect_ratio(input.format,stream,nullptr);
            const double pixel=sar.num>0&&sar.den>0?av_q2d(sar):1.;
            aspect=float(std::clamp(pixel*p->width/p->height,.1,10.));}
        video=std::jthread([this,path](std::stop_token stop){try{
            Input input(path,stop);const int id=videoTrack(input);auto* stream=input.format->streams[id];Decoder decoder(stream);
            const auto rate=av_guess_frame_rate(input.format,stream,nullptr);if(rate.num<=0||rate.den<=0||av_q2d(rate)>240)throw std::runtime_error("Invalid replacement movie frame rate");
            const int64_t nominal=av_rescale_q(1,av_inv_q(rate),ns),epoch=origin(input);int64_t previous=-1;uint64_t count=0;
            struct Scale {SwsContext* value=nullptr;~Scale(){sws_freeContext(value);}} scale;
            decoder.run(input,id,[&](AVFrame& frame){
                dimensions(frame.width,frame.height);const int64_t start=frame.best_effort_timestamp==AV_NOPTS_VALUE?int64_t(count)*nominal:
                    av_rescale_q(frame.best_effort_timestamp,stream->time_base,ns)-epoch;
                if(start<0||start<=previous||start>12ll*60*60*1000000000)throw std::runtime_error("Invalid replacement video timestamp");
                if(!count&&start!=0)throw std::runtime_error("Replacement first video timestamp does not match its track start; remux with timestamps starting at zero");
                if(frame.color_trc==AVCOL_TRC_SMPTE2084||frame.color_trc==AVCOL_TRC_ARIB_STD_B67)
                    throw std::runtime_error("HDR replacement video requires SDR conversion; HDR tone mapping is not implemented");
                const auto bytes=size_t(frame.width)*frame.height*4;
                {std::unique_lock lock(mutex);if(!ready.wait(lock,stop,[&]{return frames.size()<6&&stats.queuedBytes+bytes<=PictureBudget;}))throw Cancelled{};}
                movie::Picture picture;picture.number=++count;picture.startNs=start;
                picture.durationNs=frame.duration>0?av_rescale_q(frame.duration,stream->time_base,ns):nominal;
                if(picture.durationNs<=0||picture.durationNs>10000000000ll)throw std::runtime_error("Invalid replacement picture duration");
                picture.image.width=frame.width;picture.image.height=frame.height;picture.image.rgba.resize(bytes);
                scale.value=sws_getCachedContext(scale.value,frame.width,frame.height,AVPixelFormat(frame.format),frame.width,frame.height,AV_PIX_FMT_RGBA,SWS_BILINEAR,nullptr,nullptr,nullptr);
                if(!scale.value)throw std::runtime_error("Replacement color conversion failed");
                const int colors=frame.colorspace==AVCOL_SPC_BT709?SWS_CS_ITU709:
                    frame.colorspace==AVCOL_SPC_BT2020_NCL?SWS_CS_BT2020:SWS_CS_ITU601;
                check(sws_setColorspaceDetails(scale.value,sws_getCoefficients(colors),frame.color_range==AVCOL_RANGE_JPEG,
                    sws_getCoefficients(colors),1,0,1<<16,1<<16),"Configure replacement video color range");
                uint8_t* output[4]={picture.image.rgba.data()};int strides[4]={frame.width*4};
                if(sws_scale(scale.value,frame.data,frame.linesize,0,frame.height,output,strides)!=frame.height)throw std::runtime_error("Incomplete replacement picture");
                previous=start;std::lock_guard lock(mutex);end=start+picture.durationNs;frames.push_back(std::move(picture));
                ++stats.decoded;stats.queuedBytes+=bytes;stats.peakQueuedBytes=std::max(stats.peakQueuedBytes,stats.queuedBytes);stats.peakQueued=std::max(stats.peakQueued,frames.size());ready.notify_all();
            });
            std::lock_guard lock(mutex);if(!stats.decoded)throw std::runtime_error("Replacement movie has no pictures");stats.inputEnded=true;ready.notify_all();
        }catch(const Cancelled&){}catch(...){fail();}});
        audio=std::jthread([this,path](std::stop_token stop){try{
            Input input(path,stop);const int id=av_find_best_stream(input.format,AVMEDIA_TYPE_AUDIO,-1,-1,nullptr,0);check(id,"Find replacement audio");
            auto* stream=input.format->streams[id];Decoder decoder(stream);const auto epoch=origin(input);
            struct Resample {SwrContext* value=nullptr;~Resample(){swr_free(&value);}} resample;
            // A decoder may update its context when the bitstream changes.
            // Compare frames against the layout actually used by this resampler,
            // not against that mutable context (which would miss the change).
            const int sampleRate=decoder.codec->sample_rate;const auto sampleFormat=decoder.codec->sample_fmt;
            struct Channels {AVChannelLayout value{};~Channels(){av_channel_layout_uninit(&value);}} channels;
            check(av_channel_layout_copy(&channels.value,&decoder.codec->ch_layout),"Copy replacement channel layout");
            if(sampleRate<=0||sampleRate>384000||sampleFormat==AV_SAMPLE_FMT_NONE||!av_channel_layout_check(&channels.value))
                throw std::runtime_error("Invalid replacement audio format");
            AVChannelLayout stereo=AV_CHANNEL_LAYOUT_STEREO;
            check(swr_alloc_set_opts2(&resample.value,&stereo,AV_SAMPLE_FMT_S16,48000,&channels.value,sampleFormat,sampleRate,0,nullptr),"Configure replacement PCM");
            check(swr_init(resample.value),"Initialize replacement PCM");
            uint64_t submitted=0,trimRemaining=0;int64_t firstPts=0,inputSamples=0;bool first=true;std::vector<int16_t> samples;
            auto send=[&](std::span<const int16_t> block){while(!block.empty()){const auto part=block.first(std::min<size_t>(block.size(),16384));if(!pcm->submit(part,stop))throw Cancelled{};submitted+=part.size()/2;block=block.subspan(part.size());}};
            auto converted=[&](size_t count){const auto trim=std::min<uint64_t>(trimRemaining,count);trimRemaining-=trim;
                send(std::span<const int16_t>(samples).subspan(size_t(trim)*2,(count-size_t(trim))*2));};
            decoder.run(input,id,[&](AVFrame& frame){
                if(frame.sample_rate!=sampleRate||frame.format!=sampleFormat||
                    av_channel_layout_compare(&frame.ch_layout,&channels.value)!=0)
                    throw std::runtime_error("Replacement audio format changed midstream");
                if(frame.nb_samples<=0||frame.nb_samples>480000)throw std::runtime_error("Replacement input audio block exceeds budget");
                const auto stamp=frame.best_effort_timestamp==AV_NOPTS_VALUE?AV_NOPTS_VALUE:
                    av_rescale_q(frame.best_effort_timestamp,stream->time_base,ns)-epoch;
                if(first){first=false;firstPts=stamp==AV_NOPTS_VALUE?0:stamp;
                    const auto at=av_rescale_q(firstPts,ns,AVRational{1,48000});
                    if(at>480000||at< -480000)throw std::runtime_error("Replacement audio start offset exceeds ten seconds");
                    if(at>0){std::vector<int16_t> silence(size_t(at)*2);send(silence);}else trimRemaining=uint64_t(-at);
                }else if(stamp!=AV_NOPTS_VALUE){
                    const auto expected=firstPts+av_rescale_q(inputSamples,AVRational{1,frame.sample_rate},ns);
                    const auto tolerance=std::max<int64_t>(1000000000/frame.sample_rate+1,av_rescale_q(2,stream->time_base,ns));
                    if(std::abs(stamp-expected)>tolerance)throw std::runtime_error("Discontinuous replacement audio timestamps; remux to a continuous audio track");
                }
                inputSamples+=frame.nb_samples;
                if(inputSamples>int64_t(frame.sample_rate)*12*60*60)throw std::runtime_error("Replacement audio exceeds twelve hours");
                const int capacity=int(av_rescale_rnd(swr_get_delay(resample.value,frame.sample_rate)+frame.nb_samples,48000,frame.sample_rate,AV_ROUND_UP));
                if(capacity<0||capacity>480000)throw std::runtime_error("Replacement PCM block exceeds budget");
                samples.resize(size_t(capacity)*2);uint8_t* out=reinterpret_cast<uint8_t*>(samples.data());
                const int count=swr_convert(resample.value,&out,capacity,const_cast<const uint8_t**>(frame.extended_data),frame.nb_samples);check(count,"Convert replacement PCM");
                converted(size_t(count));
            });
            for(;;){samples.resize(16384);uint8_t* out=reinterpret_cast<uint8_t*>(samples.data());const int count=swr_convert(resample.value,&out,8192,nullptr,0);check(count,"Drain replacement PCM");if(!count)break;converted(size_t(count));}
            if(!submitted)throw std::runtime_error("Replacement movie has no audio samples");pcm->finish();
        }catch(const Cancelled&){}catch(...){fail();}});
    }
    void fail(){std::lock_guard lock(mutex);error=std::current_exception();ready.notify_all();}
    void checked()const{if(error)std::rethrow_exception(error);}
};
FileMovie::FileMovie(const std::filesystem::path& path):impl(std::make_unique<Impl>(path)){}
FileMovie::~FileMovie(){cancel();}
void FileMovie::cancel(){impl->video.request_stop();impl->audio.request_stop();impl->ready.notify_all();
    if(impl->video.joinable())impl->video.join();if(impl->audio.joinable())impl->audio.join();
    std::lock_guard lock(impl->mutex);impl->cancelled=true;impl->frames.clear();impl->stats.queuedBytes=0;}
float FileMovie::displayAspect()const{return impl->aspect;}
bool FileMovie::firstTimestamp(int64_t& time)const{std::lock_guard lock(impl->mutex);impl->checked();if(!impl->stats.decoded)return false;time=0;return true;}
bool FileMovie::present(int64_t time,movie::Picture& picture){std::lock_guard lock(impl->mutex);impl->checked();
    if(time<0||time<impl->lastClock)throw std::runtime_error("Replacement clock moved backwards");impl->lastClock=time;size_t count=0;
    while(!impl->frames.empty()&&impl->frames.front().startNs<=time){impl->stats.queuedBytes-=impl->frames.front().image.rgba.size();picture=std::move(impl->frames.front());impl->frames.pop_front();++count;}
    if(count){++impl->stats.presented;impl->stats.dropped+=count-1;impl->ready.notify_all();}return count!=0;}
bool FileMovie::complete(int64_t time)const{std::lock_guard lock(impl->mutex);impl->checked();return impl->stats.inputEnded&&impl->frames.empty()&&time>=impl->end&&impl->pcm->statistics().drained();}
movie::Statistics FileMovie::statistics()const{std::lock_guard lock(impl->mutex);impl->checked();auto result=impl->stats;result.queued=impl->frames.size();return result;}
std::shared_ptr<audio::PcmQueue> FileMovie::output()const{return impl->pcm;}
}
