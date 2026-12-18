#pragma once
#include "radiata_synthesis_kernel.h"
#include "radiata_synthesis_tables.h"

namespace radiata::audio::detail {
using ChannelHistory = std::array<Quad,256>;
template<size_t N>
void loadTable(SynthesisKernel& kernel,unsigned at,const std::array<std::array<uint32_t,4>,N>& table){
    static_assert(sizeof(Quad)==16);
    std::memcpy(kernel.data.data()+at,table.data(),N*16);
}
inline std::array<int16_t,1024> synthesizeChannel(std::span<const int16_t,1024> coefficients,
                                               ChannelHistory& history,int16_t gain) {
    SynthesisKernel kernel;
    // Original signed input layout: gain + three controls, then band headers
    // and coefficients. The transport's first four bytes are not audio data.
    for(unsigned n=0;n<928;++n)
        kernel.data[256+n/4][n%4]=std::bit_cast<float>(int32_t(n?coefficients[n+2]:gain));
    loadTable(kernel,496,rotationTable);
    loadTable(kernel,512,dequantTable);
    kernel.run(0x6e0);
    loadTable(kernel,768,transformTable);
    kernel.run(0x1410);
    std::copy(history.begin(),history.end(),kernel.data.begin()+512);
    loadTable(kernel,256,windowTable);
    kernel.run(0x1690);
    std::copy_n(kernel.data.begin()+512,256,history.begin());
    std::array<int16_t,1024> pcm;
    for(unsigned n=0;n<1024;++n)
        pcm[n]=int16_t(std::bit_cast<int32_t>(kernel.data[768+n/4][n%4]));
    return pcm;
}
}
