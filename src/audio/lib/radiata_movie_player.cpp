#include "runtime/radiata_movie_player.h"
#include <algorithm>
#include <array>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace radiata::movie {
namespace {
struct Cancelled {};
int64_t pts(const uint8_t* p, unsigned prefix) {
    if ((p[0] >> 4) != prefix || !(p[0]&1) || !(p[2]&1) || !(p[4]&1))
        throw std::runtime_error("Invalid movie PES timestamp markers");
    return (int64_t((p[0]>>1)&7)<<30) | (int64_t(p[1])<<22) |
        (int64_t(p[2]>>1)<<15) | (int64_t(p[3])<<7) | (p[4]>>1);
}
// Divide first so long-running sessions cannot overflow the multiplication.
int64_t scaled(uint64_t value, uint64_t numerator, uint64_t denominator) {
    if (!denominator || numerator > uint64_t(INT64_MAX) ||
        value / denominator > uint64_t(INT64_MAX) / numerator ||
        value % denominator > uint64_t(INT64_MAX) / numerator)
        throw std::runtime_error("Movie timestamp overflow");
    const uint64_t whole = (value / denominator) * numerator;
    const uint64_t fraction = (value % denominator) * numerator / denominator;
    if (whole > uint64_t(INT64_MAX) - fraction) throw std::runtime_error("Movie timestamp overflow");
    return int64_t(whole + fraction);
}
}
ProgramStream::ProgramStream(Reader reader) : reader_(std::move(reader)) {
    if (!reader_) throw std::invalid_argument("Movie requires a byte source");
}
void ProgramStream::exact(std::span<uint8_t> bytes, std::stop_token stop) {
    while (!bytes.empty()) {
        if (stop.stop_requested()) throw Cancelled{};
        const size_t count = reader_(bytes, stop);
        if (stop.stop_requested()) throw Cancelled{};
        if (!count || count > bytes.size()) throw std::runtime_error("Truncated movie program stream");
        bytes = bytes.subspan(count);
    }
}
bool ProgramStream::next(Packet& packet, std::stop_token stop) {
    if (ended_) return false;
    for (;;) {
        std::array<uint8_t, 4> code{};
        exact(code, stop);
        if (code[0] || code[1] || code[2] != 1)
            throw std::runtime_error("Invalid movie program-stream start code");
        if (code[3] == 0xb9) { ended_ = true; return false; }
        if (code[3] == 0xba) {
            std::array<uint8_t, 10> pack{};
            exact(pack, stop);
            if ((pack[0]&0xc0) != 0x40) throw std::runtime_error("Expected MPEG-2 pack header");
            std::array<uint8_t, 7> stuffing{};
            exact(std::span(stuffing).first(pack[9]&7), stop);
            continue;
        }
        std::array<uint8_t, 2> length{};
        exact(length, stop);
        const size_t count = (size_t(length[0])<<8) | length[1];
        if (!count) throw std::runtime_error("Unbounded movie PES packet unsupported");
        std::vector<uint8_t> bytes(count);
        exact(bytes, stop);
        if (code[3] == 0xbb || code[3] == 0xbe || code[3] == 0xbf) continue;
        if (count < 3 || (bytes[0]&0xc0) != 0x80 || size_t(bytes[2])+3 > count)
            throw std::runtime_error("Invalid movie MPEG-2 PES header");
        Packet result;
        result.stream = code[3];
        const unsigned flags = bytes[1] >> 6;
        if (flags == 1) throw std::runtime_error("Movie DTS without PTS");
        if (flags >= 2) {
            if (bytes[2] < (flags == 3 ? 10 : 5)) throw std::runtime_error("Truncated movie timestamp");
            result.pts90k = pts(bytes.data()+3, flags);
            if (flags == 3) result.dts90k = pts(bytes.data()+8, 1);
        }
        result.payload.assign(bytes.begin()+3+bytes[2], bytes.end());
        packet = std::move(result);
        return true;
    }
}
Picture Timeline::stamp(ps2_radiata_mpeg::Frame frame) {
    if (!frame.rateNumerator || !frame.rateDenominator || frame.repeatFields > 16)
        throw std::runtime_error("Missing or invalid encoded movie frame rate");
    if (rateNum_ && (rateNum_ != frame.rateNumerator || rateDen_ != frame.rateDenominator))
        throw std::runtime_error("Mid-movie frame-rate change requires a new timeline");
    rateNum_ = frame.rateNumerator; rateDen_ = frame.rateDenominator;
    const uint64_t increment = 2 + frame.repeatFields;
    const uint64_t numerator = uint64_t(1000000000) * rateDen_;
    const uint64_t denominator = uint64_t(2) * rateNum_;
    const auto before = scaled(fields_, numerator, denominator);
    const auto after = scaled(fields_ + increment, numerator, denominator);
    int64_t start = anchorNs_ + before;
    if (frame.pts90k != ps2_radiata_mpeg::noTimestamp) {
        const int64_t raw = frame.pts90k;
        if (raw < 0 || raw >= (int64_t(1)<<33)) throw std::runtime_error("Movie PTS outside 33-bit range");
        if (lastPts_ >= 0 && raw < lastPts_ - (int64_t(1)<<32)) ptsWrap_ += int64_t(1)<<33;
        lastPts_ = raw;
        start = scaled(uint64_t(raw + ptsWrap_), 1000000000, 90000);
        anchorNs_ = start; fields_ = 0;
    }
    if (number_ && start <= lastNs_) throw std::runtime_error("Non-monotonic movie presentation timestamps");
    lastNs_ = start; fields_ += increment;
    return {std::move(frame), ++number_, start, after-before};
}
AudioClock::AudioClock(unsigned sampleRate, int64_t firstSampleNs) : rate_(sampleRate), epoch_(firstSampleNs) {
    if (!rate_ || rate_ > 384000 || epoch_ < 0) throw std::invalid_argument("Invalid movie audio clock");
}
int64_t AudioClock::advance(uint64_t consumedFrames) {
    if (consumedFrames < consumed_) throw std::invalid_argument("Movie consumed-sample clock moved backwards");
    const auto offset = scaled(consumedFrames, 1000000000, rate_);
    if (epoch_ > INT64_MAX-offset) throw std::overflow_error("Movie audio clock overflow");
    consumed_ = consumedFrames;
    return epoch_+offset;
}
struct VideoPlayer::Impl {
    mutable std::mutex mutex;
    std::condition_variable_any ready;
    std::deque<Picture> pictures;
    Statistics stats;
    std::exception_ptr error;
    size_t capacity;
    bool cancelled = false;
    int64_t endNs = -1, firstNs = -1, lastMediaNs = -1;
    std::jthread worker; // Last member: joined before the state it accesses dies.

    Impl(Reader reader, AudioSink audio, size_t limit, AudioEnd audioEnd) : capacity(limit) {
        if (!reader || !limit || limit > 30) throw std::invalid_argument("Invalid native movie buffering");
        worker = std::jthread([this, source=std::move(reader), sink=std::move(audio), finishAudio=std::move(audioEnd)](std::stop_token stop) mutable {
            try {
                ProgramStream stream(std::move(source));
                ps2_radiata_mpeg::Decoder decoder;
                Timeline timeline;
                auto drain = [&] {
                    ps2_radiata_mpeg::Frame frame;
                    while (decoder.take(frame)) {
                        Picture picture = timeline.stamp(std::move(frame));
                        std::unique_lock lock(mutex);
                        const size_t bytes = picture.image.rgba.size();
                        if (!ready.wait(lock, stop, [&] { return pictures.size() < capacity &&
                            stats.queuedBytes + bytes <= 32u*1024u*1024u; })) throw Cancelled{};
                        if (firstNs < 0) firstNs = picture.startNs;
                        endNs = picture.startNs + picture.durationNs;
                        pictures.push_back(std::move(picture));
                        ++stats.decoded;
                        stats.queuedBytes += bytes;
                        stats.peakQueuedBytes = std::max(stats.peakQueuedBytes, stats.queuedBytes);
                        stats.peakQueued = std::max(stats.peakQueued, pictures.size());
                        ready.notify_all();
                    }
                };
                int videoId = -1;
                Packet packet;
                while (stream.next(packet, stop)) {
                    if (packet.stream >= 0xe0 && packet.stream <= 0xef) {
                        if (videoId >= 0 && videoId != packet.stream)
                            throw std::runtime_error("Multiple video tracks require explicit selection");
                        videoId = packet.stream;
                        decoder.feed(packet.payload.data(), packet.payload.size(), packet.pts90k, packet.dts90k);
                        drain();
                    } else if (packet.stream == 0xbd || (packet.stream >= 0xc0 && packet.stream <= 0xdf)) {
                        if (!sink) throw std::runtime_error("Movie audio sink not connected");
                        sink(packet, stop);
                    } else throw std::runtime_error("Unsupported movie PES stream");
                }
                if(stop.stop_requested())throw Cancelled{};
                if(finishAudio)finishAudio();
                decoder.finish(); drain();
                std::lock_guard lock(mutex);
                if (!stats.decoded) throw std::runtime_error("Movie contains no video pictures");
                stats.inputEnded = true;
            } catch (const Cancelled&) {
                std::lock_guard lock(mutex); cancelled = true;
            } catch (...) {
                std::lock_guard lock(mutex); error = std::current_exception();
            }
            ready.notify_all();
        });
    }
};
VideoPlayer::VideoPlayer(Reader reader, AudioSink audio, size_t bufferedPictures, AudioEnd audioEnd)
    : impl_(std::make_unique<Impl>(std::move(reader), std::move(audio), bufferedPictures, std::move(audioEnd))) {}
VideoPlayer::~VideoPlayer() { cancel(); }
void VideoPlayer::cancel() {
    impl_->worker.request_stop(); impl_->ready.notify_all();
    if (impl_->worker.joinable()) impl_->worker.join();
    std::lock_guard lock(impl_->mutex);
    impl_->cancelled = true; impl_->pictures.clear(); impl_->stats.queuedBytes = 0;
}
bool VideoPlayer::present(int64_t mediaTimeNs, Picture& output) {
    std::lock_guard lock(impl_->mutex);
    if (impl_->error) std::rethrow_exception(impl_->error);
    if (mediaTimeNs < 0 || mediaTimeNs < impl_->lastMediaNs)
        throw std::invalid_argument("Movie presentation clock moved backwards");
    impl_->lastMediaNs = mediaTimeNs;
    size_t count = 0;
    while (!impl_->pictures.empty() && impl_->pictures.front().startNs <= mediaTimeNs) {
        impl_->stats.queuedBytes -= impl_->pictures.front().image.rgba.size();
        output = std::move(impl_->pictures.front()); impl_->pictures.pop_front(); ++count;
    }
    if (count) {
        ++impl_->stats.presented; impl_->stats.dropped += count-1;
        impl_->ready.notify_all();
    }
    return count != 0;
}
bool VideoPlayer::firstTimestamp(int64_t& timestampNs) const {
    std::lock_guard lock(impl_->mutex);
    if (impl_->error) std::rethrow_exception(impl_->error);
    if (impl_->firstNs < 0) return false;
    timestampNs = impl_->firstNs; return true;
}
bool VideoPlayer::nextTimestamp(int64_t& timestampNs) const {
    std::lock_guard lock(impl_->mutex);
    if (impl_->error) std::rethrow_exception(impl_->error);
    if (impl_->pictures.empty()) return false;
    timestampNs = impl_->pictures.front().startNs; return true;
}
bool VideoPlayer::waitForPicture(std::chrono::milliseconds timeout) const {
    std::unique_lock lock(impl_->mutex);
    impl_->ready.wait_for(lock, timeout, [&] { return !impl_->pictures.empty() ||
        impl_->error || impl_->cancelled || impl_->stats.inputEnded; });
    if (impl_->error) std::rethrow_exception(impl_->error);
    return !impl_->pictures.empty();
}
State VideoPlayer::state(int64_t mediaTimeNs, bool audioDrained) const {
    std::lock_guard lock(impl_->mutex);
    if (impl_->error) return State::Failed;
    if (impl_->cancelled) return State::Cancelled;
    if (impl_->stats.inputEnded)
        return impl_->pictures.empty() && mediaTimeNs >= impl_->endNs && audioDrained ? State::Complete : State::Draining;
    return impl_->pictures.empty() ? State::Buffering : State::Ready;
}
Statistics VideoPlayer::statistics() const {
    std::lock_guard lock(impl_->mutex);
    auto result = impl_->stats; result.queued = impl_->pictures.size(); return result;
}
} // namespace radiata::movie
