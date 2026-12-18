#pragma once
#include "texture_assets.h"
#include <array>
#include <optional>

namespace radiata::gpu {
// Shared normalized sprite data for scene canvases AND presentation overlays.
// Images are immutable resident assets, not screenshots of the scene behind UI.
struct CanvasSprite {
    TextureHandle texture;
    std::array<float,4> bounds{0,0,1,1},uv{0,0,1,1},tint{1,1,1,1};
    // Presentation-only backdrop. Ordinary controls keep their centered
    // logical canvas; modal dimming must also cover wide movie side regions.
    bool coverViewport=false;
    // Horizontal vertex-alpha ramp, independent of texture alpha/tint.
    // Defaults preserve existing menus, cards and movie confirmations.
    std::array<float,2> edgeAlpha{1,1};
    // Scene-canvas vertex color at the right edge of a two-color sprite.
    // Unset keeps existing cards and UI flat-tinted.
    std::optional<std::array<float,4>> rightTint;
    // Optional independent lower-left vertex on painted effects.
    std::optional<std::array<float,4>> bottomLeftTint;
    std::optional<std::array<float,4>> bottomRightTint;
    bool reverseDiagonal=false; // Use TR-BL instead of TL-BR for four-corner fades.
};
}
