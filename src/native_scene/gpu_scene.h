#pragma once
#include "scene.h"
#include "view_layout.h"
#include "particles.h"
#include "screen_effects.h"
#include "shadows.h"
#include "../native_renderer/texture_assets.h"
#include "../native_renderer/presentation.h"
#include "../native_renderer/canvas.h"
#include <memory>
namespace radiata::scene {
struct Statistics {uint64_t frames=0,draws=0,triangles=0,meshUploads=0,textureUploads=0,readbacks=0,particleUploads=0,particleBirths=0,particleDraws=0,particleSpawnBytes=0,particleSlots=0,screenDraws=0,screenCopies=0,cardDraws=0,skinUploads=0,skinPaletteBytes=0,skinDraws=0,morphUploads=0,morphWeightBytes=0,morphDraws=0,targetResizes=0,sourceLensPasses=0,cameraOverlayDraws=0,remasteredMipChains=0,remasteredDraws=0;};
// Shared native 2D canvas: persistent textures, normalized destination/atlas
// coordinates, straight-alpha tint. Used by startup cards and illustrated UI.
using CanvasSprite=gpu::CanvasSprite;
// Conventional hardware triangles. Geometry/textures stay on the GPU; a frame
// updates matrices, colors, clock and newly born particle slots. This renderer
// has no GS/VIF/VU dependency.
// Re-project selected resident meshes after the world pass. The inset has
// its own camera and depth, never a second animation clock or CPU surface.
struct ActorInset {
    Matrix viewProjection;
    Vec4 bounds; // normalized left, top, right, bottom
    std::span<const uint8_t> selected;
    float opacity=1;
    std::span<const CanvasSprite> backdrop{}; // over the world, behind the speaker
    bool portraitOnly=false; // Offstage speaker: omit selected geometry and its shadows from the world.
};
// Meshes are resident until the mod selection changes. Only the palettes
// and shared field shadow transforms change on a draw.
struct GuestMesh {
    const Mesh* mesh;
    uint32_t width,height;
    std::span<const uint32_t> pixels;
};
struct GuestPose {
    size_t mesh;
    std::vector<Matrix> joints;
    std::vector<ShadowDraw> shadows;
};
class GpuScene {
public:
    // Test process only. A windowed presenter must always use its real adapter.
    static void useSoftwareForProbes();
    GpuScene(const Scene &scene,const gpu::TextureAssets &textures,const std::filesystem::path &shader,uint32_t width=640,uint32_t height=448,
             std::shared_ptr<gpu::PresentationMailbox> presentation={});
    ~GpuScene();
    // Nonzero displayAspect uses the authored lens regardless of raster size.
    // Zero retains the raw raster projection for offscreen tools and fixtures.
    void resize(uint32_t width,uint32_t height,float displayAspect=0);
    const ViewLayout& layout()const{return layout_;}
    // Idempotent. Promotes solid source surfaces to persistent GPU mip chains;
    // canvas art, cutouts, effects and projected shadows keep their own filters.
    void setRemastered(bool enabled);
    // Opt-in native optical reconstruction. Uses original optics/Gaussian
    // policy, not yet the original five-layer GS mask/composite pipeline.
    void setSourceOpticalLens(bool enabled);
    // World-space effect surfaces and particles only. Radius is in source
    // pixels at 640 wide. Gain zero keeps the original single-target pass.
    void setEffectGlow(float gain,float radius);
    void setParticleMaterial(std::string_view nodePrefix,Blend blend,bool unlit);
    void selectPalette(std::string_view actorModel,uint32_t index,const gpu::TextureAssets&);
    void guestMeshes(std::span<const GuestMesh> meshes);
    void guestPoses(std::vector<GuestPose> poses);
    // Defer only when renderCanvas will publish the composited frame. Never
    // expose the bare scene between the world pass and an animated HUD.
    void render(const Frame &frame,size_t camera,const ParticleSystem::PoseProvider &poses={},ScreenEffects *effects=nullptr,const ShadowFrame* shadows=nullptr,uint32_t lensEffects=0,bool deferPresentation=false,const ActorInset* inset=nullptr,std::optional<double> effectClock={});
    void renderCard(gpu::TextureHandle texture,Vec4 normalizedBounds,float opacity);
    // Freeze an outgoing scene across independent D3D devices. The source
    // may be released as soon as the copy completes; pixels stay on the GPU.
    void retainScene(GpuScene& source);
    void radialTransition(float tick,float buildTicks,float releaseTicks,float dissolveTicks,float angle,float closeTick);
    void softenBackdrop(float amount);
    // clear=false overlays text/UI on the resident scene target, without a
    // scene readback/copy. Existing standalone menu/card calls still clear.
    void renderCanvas(std::span<const CanvasSprite> sprites,bool clear=true);
    gpu::Image capture(); // Diagnostics only, not the frame/presentation path.
    void wait(); // Bounded benchmark/teardown synchronization, not per-frame use.
    const Statistics &statistics() const;
    const std::string &adapter() const;
private:
    ViewLayout layout_;
    void drawCanvas(std::span<const CanvasSprite>,bool clear);
    void compositeBackdrop(Vec4 size,Vec4 tint,bool transition);
    struct Impl;std::unique_ptr<Impl> impl;
};
}
