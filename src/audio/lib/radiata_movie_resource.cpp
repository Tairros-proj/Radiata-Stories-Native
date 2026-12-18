#include "runtime/radiata_movie_resource.h"
#include "runtime/radiata_asset_store.h"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace radiata::movie {
void decodeResourceBlocks(std::span<uint8_t> bytes, uint64_t resourceOffset,
                          const ResourceKey& key) {
    if ((resourceOffset & 63) || (bytes.size() & 63) ||
        bytes.size() > std::numeric_limits<uint64_t>::max() - resourceOffset)
        throw std::invalid_argument("Movie transform requires whole 64-byte blocks");
    constexpr std::array<uint64_t, 8> constants{
        0x432f96439f773428ULL, 0x7726fdc15439f654ULL,
        0x35f437939fff7ccdULL, 0x64327fccdf7ef358ULL,
        0x5432678932464312ULL, 0xccdefacd32432146ULL,
        0x43299f7658321943ULL, 0x7739fd014df73254ULL};
    std::array<uint64_t, 8> lanes;
    for (size_t i = 0; i < lanes.size(); ++i) lanes[i] = key[i & 1] ^ constants[i];
    for (size_t block = 0; block < bytes.size(); block += 64) {
        const uint64_t counter = ((resourceOffset + block) / 64) & 31;
        for (size_t lane = 0; lane < 8; ++lane) {
            uint64_t value = 0;
            auto word = bytes.subspan(block + lane * 8, 8);
            for (unsigned b = 0; b < 8; ++b) value |= uint64_t(word[b]) << (b * 8);
            value = (value ^ lanes[lane]) - 57 - counter;
            for (unsigned b = 0; b < 8; ++b) word[b] = uint8_t(value >> (b * 8));
        }
    }
}

Reader movieResourceReader(ResourceRead read, uint64_t offset, uint64_t bytes,
                           ResourceKey key) {
    if (!read || !bytes || (offset & 2047) || (bytes & 2047) ||
        bytes > std::numeric_limits<uint64_t>::max() - offset)
        throw std::invalid_argument("Movie resource needs a valid whole-sector extent");
    struct Source {
        ResourceRead read;
        uint64_t base, size, fetched = 0;
        ResourceKey key;
        std::array<uint8_t, 65536> buffer{};
        size_t cursor = 0, available = 0;
        bool failed = false;
        void fill() {
            available = size_t(std::min<uint64_t>(buffer.size(), size - fetched));
            cursor = 0;
            auto block = std::span(buffer).first(available);
            read(base + fetched, block);
            decodeResourceBlocks(block, fetched, key);
            if (!fetched && (buffer[0] || buffer[1] || buffer[2] != 1 || buffer[3] != 0xba))
                throw std::runtime_error("Decoded movie is not a program stream (wrong resource/key/profile)");
            fetched += available;
        }
    };
    auto source = std::make_shared<Source>();
    source->read = std::move(read); source->base = offset; source->size = bytes; source->key = key;
    return [source](std::span<uint8_t> out, std::stop_token stop) {
        if (source->failed) throw std::logic_error("Movie resource read previously failed");
        size_t copied = 0;
        try {
        while (!out.empty() && !stop.stop_requested()) {
            if (source->cursor == source->available) {
                if (source->fetched == source->size) break;
                source->fill();
                if (stop.stop_requested()) break;
            }
            const auto count = std::min(out.size(), source->available - source->cursor);
            std::copy_n(source->buffer.data() + source->cursor, count, out.data());
            source->cursor += count; copied += count; out = out.subspan(count);
        }
        } catch (...) { source->failed = true; throw; }
        return copied;
    };
}

Reader extractedMovieReader(const std::filesystem::path& root, uint64_t offset,
                            uint64_t bytes, ResourceKey key) {
    auto store = std::make_shared<assets::RangeStore>(root);
    if (!store->contains(offset, bytes))
        throw std::runtime_error("Movie resource extent is not extracted (no ISO fallback)");
    return movieResourceReader([store](uint64_t at, std::span<uint8_t> out) {
        store->read(at, out);
    }, offset, bytes, key);
}
}
