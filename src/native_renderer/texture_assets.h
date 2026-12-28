#pragma once
#include "renderer.h"
#include <span>
#include <functional>
#include <stdexcept>
#include <string_view>

namespace radiata::gpu {
// Offline-extracted images only. No archive reader, guest memory, GS addressing
// or game execution. Stable source IDs survive changes to preview filenames.
class TextureAssets {
public:
    enum class Storage { Retained, Streamed };
    struct Statistics {uint64_t decodes=0,liveBytes=0,peakBytes=0;};
    struct Asset {std::string id;TextureHandle texture;};
    struct File {std::filesystem::path path;bool restoreAuthoredAlpha=false;};
    using Resolver=std::function<File(const std::filesystem::path&)>;
    explicit TextureAssets(const std::filesystem::path &catalog,const Resolver& resolve={},Storage storage=Storage::Retained);
    TextureHandle match(const Image &image) const;
    TextureHandle find(std::string_view assetId) const;
    // A scene may share an already-loaded UI atlas without pinning its
    // entire streamed catalog or creating another on-disk asset.
    void bindShared(std::string id,TextureHandle handle){
        if(id.empty()||!handle||count_>=4096||find(id))
            throw std::runtime_error("Invalid shared scene texture: "+id);
        assets.push_back({std::move(id),std::move(handle)});
        ++count_;
    }
    void append(TextureAssets part);
    const std::vector<Asset> &entries() const;
    size_t size()const{return count_;} // Metadata-only; does not pin CPU pixels.
    Statistics statistics()const{return *stats;}
private:
    struct Source {std::string id,alpha;File file;mutable std::weak_ptr<const Texture> cached;};
    mutable std::vector<Asset> assets;
    std::vector<Source> sources;
    std::shared_ptr<Statistics> stats=std::make_shared<Statistics>();
    size_t count_=0;
};

// Transitional source validator. Any byte/palette edit creates a new immutable
// texture; existing queued draws cannot observe changes to that version.
// The source is opaque here, not interpreted as console memory.
class TextureVersions {
public:
    using Key=std::array<uint32_t,16>;
    static constexpr size_t Slots=64;
    uint64_t hits=0,builds=0,assetMatches=0;
    TextureHandle acquire(Key key,std::span<const uint8_t> source,std::span<const uint32_t> palette,
        const std::function<Image()> &decode,const TextureAssets *assets=nullptr);
private:
    struct Entry {Key key{};uint64_t age=0;std::vector<uint8_t> source;std::vector<uint32_t> palette;TextureHandle texture;};
    std::array<Entry,Slots> entries;
    uint64_t age=0;
};
}
