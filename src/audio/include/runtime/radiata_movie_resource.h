#pragma once

#include "runtime/radiata_movie_player.h"
#include <array>
#include <filesystem>

namespace radiata::movie {
using ResourceKey = std::array<uint64_t, 2>;
// Exact bounded read, or throw. Offsets belong to the resource store, not RAM.
using ResourceRead = std::function<void(uint64_t, std::span<uint8_t>)>;

// Native translation of Radiata's 0x1aea50 resource transform. Offset is
// relative to the start of the encoded resource; each 2048-byte sector resets
// the 32-block counter. No alignment is required of the host pointer.
void decodeResourceBlocks(std::span<uint8_t> bytes, uint64_t resourceOffset,
                          const ResourceKey& key);

// Profile for the characterized US release ONLY. These are the initialized
// key words written by 0x124d74..0x124da8, not bytes from a movie recording.
// The generic transform/reader accepts other keys explicitly; do not assume
// other releases/resources use this profile.
inline constexpr ResourceKey slus21262MovieKey{
    0xc7f079b342546666ULL, 0x7d1ca47b4b1ed5e7ULL};

// Owns a bounded 64 KiB decode buffer. Supports arbitrary consumer chunk sizes,
// short final reads, independent restarts and cooperative cancellation. The
// resource extent must include complete sectors. ProgramStream, not this byte
// reader, recognizes explicit EOF; sector padding is never synthesized.
Reader movieResourceReader(ResourceRead read, uint64_t offset, uint64_t bytes,
                           ResourceKey key);
Reader extractedMovieReader(const std::filesystem::path& root, uint64_t offset,
                            uint64_t bytes, ResourceKey key);
}
