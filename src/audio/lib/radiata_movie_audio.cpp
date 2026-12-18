#include "runtime/radiata_movie_audio.h"
#include "radiata_csi_coefficients.h"
#include <algorithm>
#include <stdexcept>
#include <vector>

namespace radiata::audio {
struct CsiStream::Impl {
    Sink sink;
    CsiCoefficients codec;
    CsiFormat format;
    CsiStatistics stats;
    std::vector<uint8_t> buffer;
    uint64_t offset = 0;
    size_t skip = 0;
    uint16_t previous = 0;
    bool header = false, ended = false, finished = false, failed = false, cancelled = false;
    uint16_t word(size_t at) const { return CsiCoefficients::word(buffer,at); }
    uint32_t dword(size_t at) const { return uint32_t(word(at)) | (uint32_t(word(at+2))<<16); }
    void discard(size_t bytes) {
        offset+=bytes; buffer.erase(buffer.begin(),buffer.begin()+bytes);
    }
    void process(std::stop_token stop) {
        if(!header) {
            if(buffer.size()<32) return;
            const auto table=dword(0);
            if(table<32 || table>0x9c000) throw std::runtime_error("Invalid CSI table offset");
            size_t cursor=table;
            for(unsigned i=0;i<256;++i) {
                if(cursor>=buffer.size())return;
                if(buffer[cursor++]>=128){if(cursor>=buffer.size())return;++cursor;}
            }
            size_t used=0;
            if(!codec.configure(std::span(buffer).subspan(table,cursor-table),used) || used!=cursor-table)
                throw std::runtime_error("Invalid CSI frequency table");
            format.rateField=dword(4); format.startTrim=word(10); format.loopStartFrame=word(8);
            format.endFrame=word(12); format.endTrim=word(14); format.midSide=buffer[24];
            if(format.startTrim>1023 || format.endTrim>1023 || format.midSide>1)
                throw std::runtime_error("Unsupported CSI trim/channel format");
            header=true;discard(cursor);
        }
        while(!ended && !stop.stop_requested()) {
            if(skip) { const auto n=std::min(skip,buffer.size());discard(n);skip-=n;if(skip)return; }
            if(buffer.size()<4)return;
            if(word(0)==0xffff && word(2)==0xffff){skip=0x4e000-offset%0x4e000;continue;}
            if(buffer.size()<8)return;
            const size_t count=(word(2)&0x7fff)+8;
            if(count<12 || count>0x4e000-offset%0x4e000)
                throw std::runtime_error("Invalid CSI frame extent");
            if(buffer.size()<count)return;
            CoefficientFrame frame;
            frame.sequence=word(4);frame.first=stats.frames==0;frame.terminal=frame.sequence==format.endFrame;
            if(frame.first && frame.terminal && format.startTrim>format.endTrim+1)
                throw std::runtime_error("Invalid single-frame CSI trim interval");
            if(!frame.first && frame.sequence!=uint16_t(previous+1))
                throw std::runtime_error("Discontinuous CSI frame sequence");
            if(!codec.decode(std::span(buffer).first(count),frame.values,frame.counts))
                throw std::runtime_error("CSI coefficient decode/checksum failed");
            // Keep gain/terminal controls separate from coefficient data. The
            // native PCM transformer will receive explicit session parameters.
            sink(format,frame,stop);
            if(stop.stop_requested())return;
            previous=frame.sequence;++stats.frames;discard(count);
            if(frame.terminal){ended=true;buffer.clear();}
        }
    }
};
CsiStream::CsiStream(Sink sink):impl_(std::make_unique<Impl>()) {
    if(!sink)throw std::invalid_argument("CSI coefficient sink is required");
    impl_->sink=std::move(sink);
}
CsiStream::~CsiStream()=default;
void CsiStream::feed(std::span<const uint8_t> bytes,std::stop_token stop) {
    auto& p=*impl_;
    if(p.failed || p.cancelled || p.finished)throw std::logic_error("CSI stream is no longer accepting data");
    if(stop.stop_requested()){p.cancelled=true;p.buffer.clear();return;}
    try {
        while(!bytes.empty() && !stop.stop_requested()) {
            const auto n=std::min<size_t>(bytes.size(),4096);
            p.stats.inputBytes+=n;
            if(!p.ended) {
                if(p.buffer.size()+n>0xa0000)throw std::runtime_error("CSI source buffer limit exceeded");
                p.buffer.insert(p.buffer.end(),bytes.begin(),bytes.begin()+n);
                p.stats.peakBufferedBytes=std::max(p.stats.peakBufferedBytes,p.buffer.size());
                p.process(stop);
            }
            bytes=bytes.subspan(n);
        }
        if(stop.stop_requested()){p.cancelled=true;p.buffer.clear();}
    } catch(...) {p.failed=true;p.buffer.clear();throw;}
}
void CsiStream::finish() {
    auto& p=*impl_;
    if(p.failed || p.cancelled || !p.ended){p.failed=true;throw std::runtime_error("Movie ended before complete CSI audio");}
    p.finished=true;
}
bool CsiStream::terminal() const {return impl_->ended&&!impl_->failed&&!impl_->cancelled;}
bool CsiStream::complete() const {return terminal()&&impl_->finished;}
CsiStatistics CsiStream::statistics() const {return impl_->stats;}
}
