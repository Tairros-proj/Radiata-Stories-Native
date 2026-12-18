#include "runtime/radiata_audio_synthesis.h"
#include "radiata_synthesis_channel.h"

namespace radiata::audio {
struct CsiSynthesis::Impl {
    std::array<detail::ChannelHistory,2> history{};
    bool began=false,ended=false,failed=false;
    uint16_t previous=0;
};
CsiSynthesis::CsiSynthesis():impl_(std::make_unique<Impl>()){}
CsiSynthesis::~CsiSynthesis()=default;
void CsiSynthesis::reset(){impl_=std::make_unique<Impl>();}
std::vector<int16_t> CsiSynthesis::decode(const CsiFormat& format,const CoefficientFrame& frame,int16_t gain){
    auto& s=*impl_;
    if(s.failed)throw std::runtime_error("Native CSI synthesis session failed; reset required");
    try {
        if(s.ended || frame.first==s.began || (s.began&&frame.sequence!=uint16_t(s.previous+1)) ||
           format.startTrim>1023 || format.endTrim>1023 || format.midSide>1 ||
           frame.counts[0]>924 || frame.counts[1]>924)
            throw std::runtime_error("Invalid native CSI synthesis sequence/format");
        const unsigned first=frame.first?format.startTrim:0;
        const unsigned end=frame.terminal?unsigned(format.endTrim)+1:1024;
        if(first>end)throw std::runtime_error("Invalid native CSI sample interval");
        const auto left=detail::synthesizeChannel(std::span<const int16_t,1024>(frame.values.data(),1024),s.history[0],gain);
        const auto right=detail::synthesizeChannel(std::span<const int16_t,1024>(frame.values.data()+1024,1024),s.history[1],gain);
        std::vector<int16_t> pcm((end-first)*2);
        for(unsigned n=first;n<end;++n){
            const int a=left[n],b=right[n];
            pcm[(n-first)*2]=format.midSide?int16_t(std::clamp(a+b,-32768,32767)):left[n];
            pcm[(n-first)*2+1]=format.midSide?int16_t(std::clamp(a-b,-32768,32767)):right[n];
        }
        s.began=true;s.ended=frame.terminal;s.previous=frame.sequence;
        return pcm;
    }catch(...){s.failed=true;throw;}
}
}
