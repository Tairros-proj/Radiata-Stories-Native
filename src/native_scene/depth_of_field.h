#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace radiata::scene::dof {
// Source optical quantities, not an ad-hoc screen-space blur strength.
// The source camera converts its pixel focal length by 3.5/viewportWidth;
// inverseFilmScale is the reciprocal conversion. renderWidth is the
// original optical reference width, not a native supersampling multiplier.
struct Optics {
    float focalLength{}, focusDistance{}, aperture{}, inverseFilmScale{};
    uint32_t renderWidth{};
};
float radius(const Optics&, float distance);

// 1cd350: choice of reduced image, Gaussian radius and final GS opacity.
struct LayerSampling {
    uint16_t width{};
    uint8_t opacity128{};
    float kernelRadius{};
};
LayerSampling sampling(float requestedRadius, bool forceMedium = false);

// 1c7130: paired bilinear taps in the ORIGINAL sequential blend order.
// Begin with the unshifted input; each tap then performs lerp(accum, sample,
// opacity128/128). Do not treat these compensated alphas as linear weights.
struct GaussianTap {
    uint16_t opacity128{};
    int16_t offsetSixteenths{};
};
std::vector<GaussianTap> gaussian(float kernelRadius);

// Five depth knots are decreasing for background, increasing for foreground.
// The source LUT is supplied explicitly: mapping a native depth texture into
// these source indices belongs to the renderer, not to this scalar handler.
// radiusAtInner contains source optical radii at knots1 and2 respectively.
struct MaskInput {
    std::array<float,5> knots{};
    std::array<float,256> radii{};
    std::array<float,2> radiusAtInner{};
};
struct MaskEntry { uint8_t amount128{}, coverage128{}; };
std::array<MaskEntry,256> mask(const MaskInput&, bool foreground);
}
