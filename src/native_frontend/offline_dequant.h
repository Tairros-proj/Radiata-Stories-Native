#pragma once

// L6e0..Lc88, for the installer only. The caller supplies the ordinary
// synthesis input and tables in k.data and holds a CodecRounding guard.
static float offlineDequant(SynthesisKernel& k) {
    auto& data = k.data;
    const auto header = [&](unsigned n) {
        return std::bit_cast<int32_t>(data[257 + n / 4][n % 4]);
    };
    const auto scale = [&](unsigned at, int32_t index) {
        return data[(at + unsigned(index)) & 1023][1];
    };
    const float master = scale(512, header(0));
    unsigned source = 264;
    const auto signBit = _mm_set1_ps(-0.0f);
    const auto one = _mm_set1_ps(1.0f);
    const auto zero = _mm_setzero_ps();
    for (unsigned band = 0; band < 27; ++band) {
        const int32_t level = header(1 + band);
        Quad* const dest = data.data() + band * 8;
        if (!level) {
            std::fill_n(dest, 8, Quad{});
            continue;
        }
        const auto gain = _mm_set1_ps(scale(640, level) * master);
        for (unsigned group = 0; group < 8; ++group) {
            const auto samples = _mm_cvtepi32_ps(_mm_castps_si128(_mm_loadu_ps(data[source++].data())));
            const auto magnitude = _mm_mul_ps(_mm_andnot_ps(signBit, samples), gain);
            const auto scaled = _mm_mul_ps(magnitude, _mm_set1_ps(512.0f));
            const auto index = _mm_cvttps_epi32(scaled);
            const auto lo = _mm_mul_ps(_mm_cvtepi32_ps(index), _mm_set1_ps(1.0f / 512.0f));
            const auto hi = _mm_mul_ps(_mm_cvtepi32_ps(_mm_cvttps_epi32(_mm_add_ps(scaled, one))),
                                       _mm_set1_ps(1.0f / 512.0f));
            // Only nonzero coefficients use the 1/512-spaced curve.
            // Mask the synthetic 0/0 input before division.
            const auto empty = _mm_cmpeq_ps(samples, zero);
            const auto width = _mm_sub_ps(hi, lo);
            const auto divisor = _mm_or_ps(_mm_and_ps(empty, one), _mm_andnot_ps(empty, width));
            const auto fraction = _mm_div_ps(_mm_sub_ps(magnitude, lo), divisor);
            alignas(16) int32_t bins[4];
            _mm_store_si128(reinterpret_cast<__m128i*>(bins), index);
            const auto curve = [&](unsigned base) {
                return _mm_setr_ps(data[(base + bins[0]) & 1023][0], data[(base + bins[1]) & 1023][0],
                                   data[(base + bins[2]) & 1023][0], data[(base + bins[3]) & 1023][0]);
            };
            const auto left = _mm_andnot_ps(empty, curve(512));
            const auto right = _mm_andnot_ps(empty, curve(513));
            const auto offset = _mm_mul_ps(_mm_sub_ps(right, left), fraction);
            const auto value = _mm_add_ps(offset, left);
            _mm_storeu_ps(dest[group].data(), _mm_xor_ps(value, _mm_and_ps(samples, signBit)));
        }
    }
    std::fill_n(data.begin() + 216, 40, Quad{});

    // Four mirrored pairs at each band boundary. In each pair compute
    // both outputs from the original inputs before replacing either.
    const auto reverse = [](__m128 v) { return _mm_shuffle_ps(v, v, _MM_SHUFFLE(0, 1, 2, 3)); };
    const auto weight = [&](unsigned i) { return _mm_loadu_ps(data[496 + i].data()); };
    for (unsigned base = 4; base < 220; base += 8) {
        for (unsigned j = 0; j < 4; ++j) {
            auto& a = data[base + 3 - j];
            auto& b = data[base + 4 + j];
            const auto l = _mm_loadu_ps(a.data());
            const auto r = _mm_loadu_ps(b.data());
            const auto left = _mm_sub_ps(_mm_mul_ps(l, reverse(weight(j))), _mm_mul_ps(reverse(r), weight(15 - j)));
            const auto right = _mm_add_ps(_mm_mul_ps(r, reverse(weight(7 - j))), _mm_mul_ps(reverse(l), weight(8 + j)));
            _mm_storeu_ps(a.data(), left);
            _mm_storeu_ps(b.data(), right);
        }
    }
    return float(std::bit_cast<int32_t>(data[256][0]));
}
