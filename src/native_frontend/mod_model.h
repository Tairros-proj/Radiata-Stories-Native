#pragma once
#include "scene.h"
#include <cstdint>
#include <span>

namespace radiata::frontend {
// V1 uses vertex colors only. V2 adds a straight-alpha RGBA8 atlas, weighted
// skinning and sampled local poses. Placement and visibility belong to the host.
struct CharacterAtlas {
    uint32_t width=0,height=0;
    std::vector<uint32_t> pixels;
};
scene::Scene readCharacterModel(std::span<const uint8_t> bytes,CharacterAtlas* atlas=nullptr);
}
