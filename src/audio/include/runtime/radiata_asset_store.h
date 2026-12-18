#pragma once

#include <algorithm>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace radiata::assets {

// Extracted, independently stored resource ranges for the characterized preview.
// Offsets remain a temporary legacy address mapping, NOT decoded asset identities.
// This format is intentionally sparse: an unextracted request is an error, never
// synthesized zero data and never an implicit fallback to the source disc.
class RangeStore {
    struct Entry { uint64_t offset, size; std::filesystem::path path; };
    std::vector<Entry> entries;
    uint64_t logicalSize = 0;
public:
    explicit RangeStore(const std::filesystem::path &root) {
        const auto directory = std::filesystem::canonical(root);
        std::ifstream manifest(directory / "ranges.txt");
        std::string magic;
        size_t count = 0;
        if (!std::getline(manifest, magic) || magic != "RADIATA_ASSET_RANGES_V1" ||
            !(manifest >> logicalSize >> count) || !count || count > 100000 ||
            !logicalSize || logicalSize > uint64_t(std::numeric_limits<int64_t>::max()))
            throw std::runtime_error("Invalid extracted-asset manifest");
        uint64_t previousEnd = 0;
        std::unordered_set<std::string> names;
        for (size_t i = 0; i < count; ++i) {
            Entry entry{};
            std::string name;
            if (!(manifest >> entry.offset >> entry.size >> name) || !entry.size ||
                entry.offset < previousEnd || entry.offset > logicalSize || entry.size > logicalSize - entry.offset)
                throw std::runtime_error("Invalid or overlapping extracted-asset range");
            if (name.empty() || name.find_first_not_of("0123456789abcdef.bin") != std::string::npos ||
                name == "." || name == ".." || !names.insert(name).second)
                throw std::runtime_error("Invalid extracted-asset filename");
            entry.path = std::filesystem::canonical(directory / name);
            if (entry.path.parent_path() != directory || !std::filesystem::is_regular_file(entry.path) ||
                std::filesystem::file_size(entry.path) != entry.size)
                throw std::runtime_error("Missing, redirected, or wrong-size extracted asset: " + name);
            previousEnd = entry.offset + entry.size;
            entries.push_back(std::move(entry));
        }
        std::string extra;
        if (manifest >> extra) throw std::runtime_error("Unexpected extracted-asset manifest fields");
    }

    uint64_t size() const { return logicalSize; }
    bool contains(uint64_t offset, uint64_t bytes) const {
        if (offset > logicalSize || bytes > logicalSize - offset) return false;
        if (!bytes) return true;
        auto it = std::upper_bound(entries.begin(), entries.end(), offset,
            [](uint64_t value, const Entry &entry) { return value < entry.offset; });
        if (it != entries.begin()) --it;
        while (bytes && it != entries.end()) {
            if (offset < it->offset || offset >= it->offset + it->size) return false;
            const uint64_t take = std::min(bytes, it->offset + it->size - offset);
            offset += take; bytes -= take; ++it;
        }
        return bytes == 0;
    }

    void read(uint64_t offset, std::span<uint8_t> destination) const {
        if (!contains(offset, destination.size()))
            throw std::runtime_error("[assets:missing-range] offset=" + std::to_string(offset) +
                " bytes=" + std::to_string(destination.size()) + " (preview data not extracted; no ISO fallback)");
        if (destination.empty()) return;
        auto it = std::upper_bound(entries.begin(), entries.end(), offset,
            [](uint64_t value, const Entry &entry) { return value < entry.offset; });
        if (it != entries.begin()) --it;
        while (!destination.empty()) {
            const size_t count = size_t(std::min<uint64_t>(destination.size(), it->offset + it->size - offset));
            std::ifstream input(it->path, std::ios::binary);
            input.seekg(std::streamoff(offset - it->offset));
            input.read(reinterpret_cast<char *>(destination.data()), std::streamsize(count));
            if (!input || size_t(input.gcount()) != count)
                throw std::runtime_error("Extracted asset read failed: " + it->path.filename().string());
            offset += count; destination = destination.subspan(count); ++it;
        }
    }
};

inline std::filesystem::path assetRoot() {
#ifdef _WIN32
    const wchar_t *value = _wgetenv(L"PS2X_ASSET_ROOT");
#else
    const char *value = std::getenv("PS2X_ASSET_ROOT");
#endif
    return value && *value ? std::filesystem::path(value) : std::filesystem::path{};
}

inline const RangeStore *configuredStore() {
    static const std::unique_ptr<RangeStore> store = [] {
        const auto root = assetRoot();
        return root.empty() ? std::unique_ptr<RangeStore>{} : std::make_unique<RangeStore>(root);
    }();
    return store.get();
}

// A virtual host-file token used only by the temporary IOP adapter.
inline constexpr const char *hostToken = "radiata-extracted-assets:";

// Optional source-read capture, shared by the sector and audio host adapters.
// Records successful byte ranges only, not game content, and is off normally.
inline void recordSourceRead(uint64_t offset, size_t bytes) {
    struct Recorder {
        std::mutex mutex;
        std::ofstream output;
        Recorder() {
#ifdef _WIN32
            const wchar_t *path = _wgetenv(L"PS2X_CAPTURE_ASSET_READS");
#else
            const char *path = std::getenv("PS2X_CAPTURE_ASSET_READS");
#endif
            if (path && *path) {
                output.open(std::filesystem::path(path), std::ios::out | std::ios::trunc);
                if (!output) throw std::runtime_error("Cannot open asset-read capture");
                output << "offset,bytes\n";
            }
        }
    };
    static Recorder recorder;
    if (!recorder.output.is_open() || !bytes) return;
    std::lock_guard lock(recorder.mutex);
    recorder.output << offset << ',' << bytes << '\n';
    recorder.output.flush();
    if (!recorder.output) throw std::runtime_error("Asset-read capture failed");
}
} // namespace radiata::assets
