#pragma once
#include "scene.h"

namespace radiata::scene {
// Tangents are normalized-segment displacements, like the scene's other
// Hermite channels. Key times control traversal, not the geometric tangent.
enum class PathTangents : uint32_t { Stationary, WeightedChord, Linear };
void validatePath(std::span<const Key> keys,bool captureStart);
void solvePathTangents(std::vector<Key>& keys,PathTangents policy);
}
