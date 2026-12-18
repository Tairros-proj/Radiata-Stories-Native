#include "runtime/radiata_mpeg.h"
#include <algorithm>
#include <cstring>
#include <deque>
#include <stdexcept>
#if PS2X_HAS_FFMPEG
extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}
#endif

namespace ps2_radiata_mpeg {
struct Decoder::Impl {
    std::deque<Frame> frames;
    size_t queuedBytes = 0;
    bool ended = false;
#if PS2X_HAS_FFMPEG
    AVCodecContext* codec = nullptr;
    AVCodecParserContext* parser = nullptr;
    AVFrame* frame = nullptr;
    SwsContext* sws = nullptr;
    ~Impl() {
        sws_freeContext(sws);
        av_frame_free(&frame);
        avcodec_free_context(&codec);
        if (parser) av_parser_close(parser);
    }
    void receive() {
        for (;;) {
            const int result = avcodec_receive_frame(codec, frame);
            if (result == AVERROR(EAGAIN) || result == AVERROR_EOF) return;
            if (result < 0) throw std::runtime_error("Radiata MPEG decode failed");
            if (frame->width <= 0 || frame->height <= 0 || frame->width > 2048 || frame->height > 2048)
                throw std::runtime_error("Radiata MPEG invalid frame dimensions");
            if (frames.size() >= 120) throw std::runtime_error("Radiata MPEG frame queue full (consumer stalled)");
            Frame output;
            output.width = frame->width; output.height = frame->height;
            output.pts90k = frame->best_effort_timestamp;
            output.rateNumerator = codec->framerate.num > 0 ? unsigned(codec->framerate.num) : 0;
            output.rateDenominator = codec->framerate.den > 0 ? unsigned(codec->framerate.den) : 0;
            output.repeatFields = unsigned(std::max(0, frame->repeat_pict));
            const size_t bytes = size_t(output.width) * output.height * 4;
            if (queuedBytes + bytes > 64u*1024u*1024u)
                throw std::runtime_error("Radiata MPEG decoded-picture memory limit");
            output.rgba.resize(bytes);
            sws = sws_getCachedContext(sws, frame->width, frame->height, AVPixelFormat(frame->format),
                frame->width, frame->height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!sws) throw std::runtime_error("Radiata MPEG color conversion initialization failed");
            uint8_t* dst[4] = {output.rgba.data(), nullptr, nullptr, nullptr};
            int stride[4] = {int(output.width * 4), 0, 0, 0};
            if (sws_scale(sws, frame->data, frame->linesize, 0, frame->height, dst, stride) != frame->height)
                throw std::runtime_error("Radiata MPEG incomplete color conversion");
            frames.push_back(std::move(output));
            queuedBytes += bytes;
            av_frame_unref(frame);
        }
    }
    void packet(const uint8_t* bytes, int count) {
        AVPacket* packet = av_packet_alloc();
        if (!packet) throw std::bad_alloc();
        // FFmpeg requires padding after the packet; never read beyond guest RAM.
        if (av_new_packet(packet, count) < 0) { av_packet_free(&packet); throw std::bad_alloc(); }
        std::memcpy(packet->data, bytes, count);
        packet->pts = parser->pts;
        packet->dts = parser->dts;
        int result = avcodec_send_packet(codec, packet);
        if (result == AVERROR(EAGAIN)) {
            receive(); result = avcodec_send_packet(codec, packet);
        }
        av_packet_free(&packet);
        if (result < 0) throw std::runtime_error("Radiata MPEG packet rejected");
        receive();
    }
#endif
};
Decoder::Decoder() : impl(std::make_unique<Impl>()) {
#if PS2X_HAS_FFMPEG
    const AVCodec* decoder = avcodec_find_decoder(AV_CODEC_ID_MPEG2VIDEO);
    if (!decoder) throw std::runtime_error("Native MPEG-2 decoder unavailable");
    impl->codec = avcodec_alloc_context3(decoder);
    impl->parser = av_parser_init(AV_CODEC_ID_MPEG2VIDEO);
    impl->frame = av_frame_alloc();
    if (!impl->codec || !impl->parser || !impl->frame) throw std::bad_alloc();
    impl->codec->thread_count = 1;
    impl->codec->pkt_timebase = AVRational{1, 90000};
    impl->codec->err_recognition = AV_EF_CAREFUL | AV_EF_EXPLODE;
    if (avcodec_open2(impl->codec, decoder, nullptr) < 0)
        throw std::runtime_error("Native MPEG-2 decoder initialization failed");
#else
    throw std::runtime_error("Radiata movie requires the native FFmpeg build");
#endif
}
Decoder::~Decoder() = default;
void Decoder::feed(const uint8_t* data, size_t size, int64_t pts90k, int64_t dts90k) {
    if (impl->ended) throw std::runtime_error("MPEG input after explicit end");
    if (!size) return;
    if (!data || size > 16 * 1024 * 1024) throw std::runtime_error("Invalid MPEG input extent");
#if PS2X_HAS_FFMPEG
    std::vector<uint8_t> padded(size + AV_INPUT_BUFFER_PADDING_SIZE, 0);
    std::memcpy(padded.data(), data, size);
    size_t offset = 0;
    while (offset < size) {
        uint8_t* bytes = nullptr; int count = 0;
        int used = av_parser_parse2(impl->parser, impl->codec, &bytes, &count,
            padded.data() + offset, int(size - offset), pts90k, dts90k, -1);
        if (used < 0 || (!used && !count)) throw std::runtime_error("MPEG parser made no progress");
        offset += used;
        // A PES timestamp belongs to its first byte, not every parser iteration.
        pts90k = dts90k = noTimestamp;
        if (count) impl->packet(bytes, count);
    }
#endif
}
void Decoder::finish() {
    if (impl->ended) return;
#if PS2X_HAS_FFMPEG
    uint8_t* bytes = nullptr; int count = 0;
    if (av_parser_parse2(impl->parser, impl->codec, &bytes, &count, nullptr, 0,
                        AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0) < 0)
        throw std::runtime_error("MPEG parser flush failed");
    if (count) impl->packet(bytes, count);
    int result = avcodec_send_packet(impl->codec, nullptr);
    if (result == AVERROR(EAGAIN)) { impl->receive(); result = avcodec_send_packet(impl->codec, nullptr); }
    if (result < 0 && result != AVERROR_EOF) throw std::runtime_error("MPEG decoder flush failed");
    impl->receive();
#endif
    impl->ended = true;
}
bool Decoder::take(Frame& frame) {
    if (impl->frames.empty()) return false;
    impl->queuedBytes -= impl->frames.front().rgba.size();
    frame = std::move(impl->frames.front()); impl->frames.pop_front(); return true;
}
bool Decoder::finished() const { return impl->ended && impl->frames.empty(); }
size_t Decoder::queuedFrames() const { return impl->frames.size(); }

}

