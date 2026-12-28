#pragma once
// Export-only filter bank. The transport, trimming, stereo mixing, coefficient
// layout and channel histories are shared with the real-time decoder.
#include "radiata_synthesis_kernel.h"
#include <emmintrin.h>
namespace radiata::audio::detail {
#include "offline_dequant.h"
#include "offline_butterfly.h"

struct OfflineKernel : SynthesisKernel {
    float gain = 0;
    static __m128 read(const Quad& q) { return _mm_loadu_ps(q.data()); }

    // 1410..1688: each row consumes eight weights and the same 32 bands.
    // Transpose four dot products for the alternating horizontal reductions.
    void transform() {
        const auto odd = _mm_castsi128_ps(_mm_set_epi32(-1,0,-1,0));
        for (int r=0; r<32; ++r) {
            Quad weights[8];
            std::copy_n(data.data()+768+r*8, 8, weights);
            for (int g=0; g<8; ++g) {
                __m128 p[4];
                for (int j=0; j<4; ++j) {
                    const Quad* band = data.data() + 32*g + 8*j;
                    auto dot = _mm_mul_ps(read(band[0]), read(weights[0]));
                    for (int k=1; k<8; ++k)
                        dot = _mm_add_ps(dot, _mm_mul_ps(read(band[k]), read(weights[k])));
                    p[j] = dot;
                }
                _MM_TRANSPOSE4_PS(p[0],p[1],p[2],p[3]);
                auto a = _mm_add_ps(_mm_add_ps(p[1],p[0]), _mm_add_ps(p[3],p[2]));
                auto b = _mm_add_ps(_mm_add_ps(p[2],p[1]), _mm_add_ps(p[0],p[3]));
                auto sum = _mm_or_ps(_mm_andnot_ps(odd,a), _mm_and_ps(odd,b));
                _mm_storeu_ps(data[768+r*8+g].data(), _mm_mul_ps(sum, _mm_set1_ps(0.25f)));
            }
        }
    }
    void window() {
        const auto scale = _mm_set1_ps(gain);
        const auto signs = _mm_castsi128_ps(_mm_set1_epi32(INT32_MIN));
        for (int batch=0; batch<32; batch+=4) {
            __m128 in[32], out[64];
            for (int g=0; g<8; ++g) {
                auto p = in + 4*g;
                for (int j=0; j<4; ++j) p[j] = read(data[768+(batch+j)*8+g]);
                _MM_TRANSPOSE4_PS(p[0],p[1],p[2],p[3]);
            }
            offlineButterfly(in, out, data.data()+384);
            for (int i=0; i<64; i+=4)
                _MM_TRANSPOSE4_PS(out[i],out[i+1],out[i+2],out[i+3]);
            // Commit each row before the next one observes it in the history
            // ring. The odd phases take their second half, not the first.
            for (int j=0; j<4; ++j) {
                const int r = batch+j, ring = (512-16*r)&255;
                for (int i=0; i<16; ++i)
                    _mm_storeu_ps(data[512+ring+i].data(), out[4*i+j]);
                for (int g=0; g<8; ++g) {
                    auto sum = _mm_mul_ps(read(data[512+ring+g]), read(data[256+g]));
                    for (int k=1; k<16; ++k) {
                        int at = (ring+g+16*k+8*(k&1))&255;
                        sum = _mm_add_ps(sum, _mm_mul_ps(read(data[512+at]),read(data[256+g+8*k])));
                    }
                    auto half = _mm_or_ps(_mm_set1_ps(0.5f),_mm_and_ps(sum,signs));
                    auto pcm = _mm_add_ps(_mm_mul_ps(sum,scale),half);
                    pcm = _mm_min_ps(_mm_max_ps(pcm,_mm_set1_ps(-32768.f)),_mm_set1_ps(32767.f));
                    _mm_storeu_ps(data[768+8*r+g].data(),_mm_castsi128_ps(_mm_cvttps_epi32(pcm)));
                }
            }
        }
    }
    void run(unsigned entry) {
        CodecRounding rounding;
        switch (entry) {
            case 0x6e0: gain=offlineDequant(*this); break;
            case 0x1410: transform(); break;
            case 0x1690: window(); break;
            default: throw std::invalid_argument("Unsupported export synthesis entry");
        }
    }
};
}
#define SynthesisKernel OfflineKernel
#include "radiata_audio_synthesis.cpp"
#undef SynthesisKernel
