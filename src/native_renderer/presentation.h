#pragma once
#include "renderer.h"
#include "canvas.h"
#include <span>
#include <stdexcept>

namespace radiata::scene { class GpuScene; }

namespace radiata::gpu {
// The authored 640x448 image has non-square pixels on a 4:3 display.
// Authored menus and cutscenes use that canvas, even when a 3D camera
// projects a wider world. Invert the menu's fitted rect for pointer input.
struct DisplayRect {
    float left,top,width,height;
    static void validateAspect(float ratio){
        if(!(ratio==0||(ratio>=1&&ratio<=4)))throw std::invalid_argument("Invalid display aspect ratio");
    }
    static DisplayRect fit(float clientWidth,float clientHeight,float ratio,float sourceWidth=640,float sourceHeight=448){
        if(ratio>0){sourceWidth=ratio;sourceHeight=1;}
        const float sx=clientWidth/sourceWidth,sy=clientHeight/sourceHeight;
        const float scale=sx<sy?sx:sy,w=sourceWidth*scale,h=sourceHeight*scale;
        return {(clientWidth-w)*.5f,(clientHeight-h)*.5f,w,h};
    }
};
struct MailboxStats {uint64_t published=0,skipped=0,acquired=0,invalidations=0;};
// Bounded, nonblocking GPU handoff between independent render/presentation
// devices. Uses standard DXGI keyed resources, never OpenGL or CPU pixels.
class PresentationMailbox {
public:
    PresentationMailbox();
    ~PresentationMailbox();
    void invalidate();
    MailboxStats statistics() const;
private:
    friend class Renderer;
    friend class DirectPresenter;
    friend class radiata::scene::GpuScene;
    void publish(void *device,void *context,void *texture);
    struct Impl;
    std::unique_ptr<Impl> impl;
};
struct PresenterStats {
    uint64_t presents=0,scenePresents=0,moviePresents=0,cpuPresents=0;
    uint64_t cpuUploadBytes=0,diagnosticReads=0,resizes=0;
    uint64_t overlayTextureUploads=0,overlayDraws=0;
};
class DirectPresenter {
public:
    // parentWindow is a Windows HWND. The child owns the entire rendered game
    // surface; the existing parent retains input/window/audio ownership.
    DirectPresenter(void *parentWindow,std::shared_ptr<PresentationMailbox> mailbox);
    ~DirectPresenter();
    DirectPresenter(const DirectPresenter&)=delete;
    DirectPresenter& operator=(const DirectPresenter&)=delete;
    const std::string &adapter() const;
    uint64_t dedicatedBytes()const;
    bool selectScene(); // Valid GPU publication, even if a new frame is pending.
    void selectCpu(bool movie=false);
    void beginMovie();
    void gameAspect(float ratio); // Zero preserves square-pixel source dimensions.
    void movieAspect(float ratio); // Zero inherits the game aspect; explicit FMV overrides win.
    void overlayAspect(float ratio); // Zero inherits gameAspect; coverViewport always fills the window.
    void vsync(bool enabled);
    void antialiasing(bool enabled); // FXAA on GPU scene publications, before presentation overlays.
    void uploadCpu(uint32_t width,uint32_t height,std::span<const uint8_t> rgba,bool movie=false);
    // Full-page menus own the whole frame, including the margins outside
    // their design canvas. Popups still show the live picture behind them.
    void overlay(std::span<const CanvasSprite> sprites,bool fullPage=false);
    void present();
    Image capture(); // Explicit readback of the actual letterboxed output.
    PresenterStats statistics() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
