#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

// Native rendering boundary: linear images, screen-space vertices and explicit
// pipeline state. No guest CPU, ISO, GS registers, VRAM addresses or audio.
namespace radiata::gpu {
class PresentationMailbox;
struct Image { uint32_t width=0, height=0; std::vector<uint32_t> pixels; };
// Immutable content identity outlives batches and is independent of the device.
// Editing an asset creates a new handle; queued draws keep their old version.
struct Texture {
    const Image image;
    // Source-extracted images use authored 0..128 alpha. Artist PNG overrides
    // use ordinary straight 0..255 alpha; geometry/UVs do not change.
    const float alphaScale;
    explicit Texture(Image value,float alpha=255.0f/128.0f):image(std::move(value)),alphaScale(alpha){}
};
using TextureHandle = std::shared_ptr<const Texture>;
struct Vertex {
    float x=0, y=0;
    double z=0;
    float s=0, t=0, q=1;
    uint32_t color=0x80808080;
};
enum class Primitive : uint32_t { Triangle, Rectangle };
enum class Wrap : uint32_t { Repeat, Clamp, RegionClamp, RegionRepeat };
enum class Operand : uint32_t { Source, Destination, Zero };
enum class Factor : uint32_t { SourceAlpha, DestinationAlpha, Fixed };
enum class Depth : uint32_t { Never, Always, GreaterEqual, Greater };
enum class AlphaCompare : uint32_t { Never, Always, Less, LessEqual, Equal, GreaterEqual, Greater, NotEqual };
struct Draw {
    Primitive primitive=Primitive::Triangle;
    std::array<Vertex,3> vertices{};
    int32_t left=0, top=0, right=0, bottom=0; // Inclusive clipped pixel bounds.
    int32_t texture=-1;
    bool gouraud=false, projective=false, quantizeUv=false, linear=false;
    uint32_t textureEffect=0;
    bool textureAlpha=true;
    Wrap wrapU=Wrap::Repeat, wrapV=Wrap::Repeat;
    uint32_t minU=0,maxU=0,minV=0,maxV=0;
    bool blend=false;
    Operand a=Operand::Source,b=Operand::Destination,d=Operand::Destination;
    Factor factor=Factor::SourceAlpha;
    uint32_t fixedAlpha=128;
    Depth depth=Depth::Always;
    bool depthWrite=false, forceAlpha=false, rejectZeroAlpha=false;
    uint32_t depthMask=0xffffffff;
    uint32_t colorMask=0;
    bool destinationAlphaTest=false,destinationAlphaOne=false;
};
struct Batch {
    Image color, depth;
    std::vector<Image> textures;
    std::vector<Draw> draws;
    std::vector<TextureHandle> residentTextures; // Alternative to transient textures.
    size_t textureCount() const { return residentTextures.empty()?textures.size():residentTextures.size(); }
    const Image &textureAt(size_t i) const { return residentTextures.empty()?textures.at(i):residentTextures.at(i)->image; }
};
struct Result { Image color,depth; double gpuMilliseconds=0; uint64_t dispatches=0;
    uint64_t textureUploads=0,textureReuse=0,textureUploadBytes=0,residentBytes=0;
    uint64_t gpuTimingSamples=0; };
void validate(const Batch &batch, bool hostTargets=true);
class RenderTarget {
public:
    ~RenderTarget();
    uint32_t width() const;
    uint32_t height() const;
private:
    friend class Renderer;
    RenderTarget();
    struct Impl;
    std::unique_ptr<Impl> impl;
};
using TargetHandle=std::shared_ptr<RenderTarget>;
class GpuImage {
public:
    ~GpuImage();
private:
    friend class Renderer;
    GpuImage();
    struct Impl;
    std::unique_ptr<Impl> impl;
};
using GpuImageHandle=std::shared_ptr<GpuImage>;
struct CompositionStats {uint64_t snapshots=0,strips=0,published=0,presented=0,diagnosticReads=0;};
struct TargetTransfers {uint64_t creations=0,colorUploadBytes=0,depthUploadBytes=0,colorReadBytes=0,depthReadBytes=0,colorReads=0,depthReads=0;};
Result renderReference(const Batch &batch);
void writeCapture(const std::filesystem::path &path,const Batch &batch,const Result &expected);
struct Capture { Batch batch; Result expected; };
Capture readCapture(const std::filesystem::path &path);
void writePpm(const std::filesystem::path &path,const Image &image);
class Renderer {
public:
    explicit Renderer(const std::filesystem::path &shader,std::shared_ptr<PresentationMailbox> presentation={});
    ~Renderer();
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    // Hardware device only: never silently select a software/WARP adapter.
    const std::string &adapter() const;
    // Upload initial resources once, retain targets across all commands, then
    // read back once per batch. Each draw has an ordered GPU dispatch.
    Result render(const Batch &batch);
    // Explicit ownership: upload once, submit without CPU target images or
    // GPU waits, read only requested planes when an external consumer needs it.
    TargetHandle createTarget(const Image &color,const Image &depth);
    // Color-only effects/display resources are initialized on the GPU. CPU
    // consumers/producers transfer only an explicitly bounded linear region.
    TargetHandle createColorTarget(uint32_t width,uint32_t height);
    void updateColorRegion(const TargetHandle &target,uint32_t x,uint32_t y,const Image &image);
    Image readColorRegion(const TargetHandle &target,uint32_t x,uint32_t y,uint32_t width,uint32_t height);
    Result submit(const TargetHandle &target,const Batch &commands);
    Result readTarget(const TargetHandle &target,bool color=true,bool depth=true);
    TargetTransfers targetTransfers() const;
    // Immutable device-side source, rectangle composition and two-field weave.
    // None of these operations transfers image pixels through CPU memory.
    GpuImageHandle snapshotColor(const TargetHandle &source);
    // A null source is a solid-color rectangle; alpha failures keep destination.
    void compose(const GpuImageHandle &source,const TargetHandle &destination,const Draw &rectangle,
                 AlphaCompare alpha=AlphaCompare::Always,uint32_t reference=0);
    void publishFields(const TargetHandle &first,const TargetHandle &second,bool firstIsEven);
    Image readPresentation(); // Explicit diagnostic readback only.
    // Called on the current OpenGL context's thread. Acquire/release bracket
    // all GL use; drawing submits may proceed against separate D3D resources.
    uint32_t acquirePresentation();
    void releasePresentation();
    void closePresentation(); // Before destroying the GL context.
    CompositionStats compositionStats() const;
private:
    Result execute(const Batch &batch,const TargetHandle &target,bool readback,bool timed);
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
