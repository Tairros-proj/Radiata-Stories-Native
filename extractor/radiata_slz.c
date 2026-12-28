/* Optional Windows accelerator for the bounded token loop in
 * extract_radiata_assets.py. Header validation, STORE, SLE preprocessing,
 * chain handling and output verification remain with the caller.
 * Build from a VS x64 prompt: cl /nologo /O2 /MT /LD radiata_slz.c
 */
#include <stddef.h>
#include <stdint.h>

/* 0 success, 1 truncated token, 2 premature end, 3 invalid request. */
__declspec(dllexport) int __cdecl radiata_slz_v1(
        unsigned mode, const uint8_t *source, size_t packed,
        uint8_t *out, size_t size) {
    const unsigned unit = mode == 3 ? 2u : 1u;
    size_t pos = 0, written = 0;
    if (mode < 1 || mode > 3 || !source || !out || size > 64u * 1024u * 1024u)
        return 3;
    while (written < size) {
        unsigned flags, bit;
        if (packed - pos < unit) return 1;
        flags = source[pos++];
        if (unit == 2) flags |= (unsigned)source[pos++] << 8;
        for (bit = 0; bit < 8 * unit && written < size; ++bit) {
            size_t count;
            unsigned lo, hi;
            if (flags & (1u << bit)) {
                count = size - written < unit ? size - written : unit;
                if (packed - pos < count) return 1;
                while (count--) out[written++] = source[pos++];
                continue;
            }
            if (packed - pos < 2) return 1;
            lo = source[pos++];
            hi = source[pos++];
            if (mode == 2 && hi >= 0xf0) {
                uint8_t value = (uint8_t)lo;
                count = (hi & 15) + 3;
                if (hi == 0xf0) {
                    if (pos == packed) return 1;
                    count = lo + 19;
                    value = source[pos++];
                }
                if (count > size - written) count = size - written;
                while (count--) out[written++] = value;
            } else {
                const unsigned distance = (((hi & 15) << 8) | lo) * unit;
                if (!distance) return 2;
                count = ((hi >> 4) + (unit == 2 ? 2 : 3)) * unit;
                if (count > size - written) count = size - written;
                /* Copies may overlap, including reads from the virtual
                 * zero-filled prefix before the beginning of the output. */
                while (count--) {
                    out[written] = distance <= written ? out[written - distance] : 0;
                    ++written;
                }
            }
        }
    }
    return 0;
}

/* Conversion of existing disc samples only. C arithmetic mirrors the Python
 * reference, including saturation, loop markers, and signed floor shifts.
 * Return 0 on success, 1 on bad input and 2 if the sample buffer filled. */
__declspec(dllexport) int __cdecl radiata_adpcm_v1(
        const uint8_t *src, size_t bytes, double *out, size_t cap,
        size_t *written, size_t *loop) {
    static const int f[5][2] = {{0,0},{60,0},{115,-52},{98,-55},{122,-60}};
    int a=0, b=0;
    size_t pos=0, start=SIZE_MAX;
    if(!src || !out || !written || !loop) return 1;
    while(bytes>=16) {
        unsigned shift=src[0]&15, filter=src[0]>>4, flags=src[1];
        if(shift>12 || filter>=5 || flags>7) return 1;
        if(flags&4) start=pos;
        if(cap-pos<28) return 2;
        for(unsigned i=0;i<28;++i) {
            int n=(src[2+i/2] >> ((i&1)*4)) & 15;
            if(n>=8) n-=16;
            int sum=a*f[filter][0]+b*f[filter][1]+32;
            int v=n*(1<<(12-shift))+(sum>>6);
            if(v>32767) v=32767;
            if(v< -32768) v= -32768;
            b=a; a=v; out[pos++]=v;
        }
        if(flags&1) {
            if((flags&2) && start==SIZE_MAX) return 1;
            *written=pos; *loop=(flags&2)?start:SIZE_MAX;
            return 0;
        }
        src+=16;
        bytes-=16;
    }
    return 1;
}

/* Process precomputed phase parameters. The envelope is an exact binary
 * fraction; leave pitch, pan, mixing and final rounding in the reference path. */
__declspec(dllexport) int __cdecl radiata_envelope_v1(
        const int32_t *phases, int hold, int limit, double *out) {
    if(!phases || !out || limit<1 || limit>1440000) return 0;
    int phase=0, level=0, counter=0;
    for(int i=0;i<limit;++i) {
        if(i==hold) {phase=3; counter=0;}
        const int32_t *p=phases+phase*5;
        int count=p[0], delta=p[1], down=p[3];
        if(p[2]) {
            if(down) delta=(delta*level)>>15;
            else if(level>24576) count=count>=4 ? count/4 : 1;
        }
        counter+=count;
        if(counter>=32768) {
            counter=0;
            level+=delta;
            if(level<0) level=0;
            if(level>32767) level=32767;
        }
        out[i]=(double)level/32768;
        if(phase!=2 && (down ? level<=p[4] : level>=p[4])) {
            if(phase==3) return i+1;
            ++phase;
        }
    }
    return level==0 ? limit : 0;
}

/* Constant-pitch one-shot interpolation and stereo accumulation. Values
 * here are the same doubles used by the array path. Keep the operations
 * separate: the manifest includes the final rounded PCM, not a tolerance.
 * Stop before the last sample, exactly as the non-looping reader does. */
__declspec(dllexport) int __cdecl radiata_mix_once_v1(
        const double *pcm, size_t samples, const double *env, size_t frames,
        int step, double left, double right, double *out, size_t room) {
    if (!pcm || !env || !out || samples > 1440000 || frames > 1440000 ||
        room > 48000u * 160 || step < 1 || step > 65535) return -1;
    size_t i;
    for (i = 0; i < frames; ++i) {
        uint64_t pos = (uint64_t)i * (unsigned)step;
        size_t lo = (size_t)(pos >> 12);
        if (lo+1 >= samples) break;
        if (i >= room) return -1;
        double t = (double)(pos & 4095) / 4096.0;
        double mono = (pcm[lo]*(1.0-t) + pcm[lo+1]*t) * env[i];
        out[2*i] += mono*left;
        out[2*i+1] += mono*right;
    }
    return (int)i;
}
