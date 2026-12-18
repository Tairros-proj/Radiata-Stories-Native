#include "presentation.h"
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_5.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <unordered_map>

namespace radiata::gpu {
using Microsoft::WRL::ComPtr;
namespace {
void check(HRESULT hr,const char *what){if(FAILED(hr))throw std::runtime_error(std::string(what)+" HRESULT="+std::to_string(uint32_t(hr)));}
bool acquire(IDXGIKeyedMutex *mutex,uint64_t key){
    const HRESULT hr=mutex->AcquireSync(key,0);
    if(hr==WAIT_TIMEOUT)return false;
    if(hr!=S_OK)throw std::runtime_error("DXGI shared frame ownership lost, HRESULT="+std::to_string(uint32_t(hr)));
    return true;
}
void validate(ID3D11Device *device){
    ComPtr<ID3D11InfoQueue> debug;if(FAILED(device->QueryInterface(IID_PPV_ARGS(&debug))))return;
    const auto count=debug->GetNumStoredMessagesAllowedByRetrievalFilter();
    for(UINT64 i=0;i<count;++i){SIZE_T size=0;check(debug->GetMessage(i,nullptr,&size),"Read presentation validation size");
        std::vector<uint8_t> storage(size);auto *message=reinterpret_cast<D3D11_MESSAGE*>(storage.data());
        check(debug->GetMessage(i,message,&size),"Read presentation validation");
        if(message->Severity<=D3D11_MESSAGE_SEVERITY_WARNING)throw std::runtime_error(std::string("D3D presentation validation: ")+message->pDescription);}
    debug->ClearStoredMessages();
}
struct TextureView {ComPtr<ID3D11Texture2D> texture;ComPtr<ID3D11ShaderResourceView> view;uint32_t width=0,height=0;};
void allocate(ID3D11Device *device,TextureView &out,uint32_t width,uint32_t height){
    if(out.width==width&&out.height==height)return;
    out={};D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.MipLevels=d.ArraySize=1;d.SampleDesc.Count=1;
    d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    check(device->CreateTexture2D(&d,nullptr,&out.texture),"Create direct presentation input");
    check(device->CreateShaderResourceView(out.texture.Get(),nullptr,&out.view),"Create direct presentation input view");
    out.width=width;out.height=height;
}
constexpr char displayShader[]=R"(
Texture2D<float4> image:register(t0); SamplerState filtering:register(s0);
struct Vertex {float4 p:SV_Position;float2 uv:TEXCOORD0;};
Vertex vertex(uint id:SV_VertexID){Vertex v;float2 uv=float2((id<<1)&2,id&2);v.uv=uv;v.p=float4(uv*float2(2,-2)+float2(-1,1),0,1);return v;}
// A single bilinear lookup ignores most of a supersampled pixel's area.
// Resolve a regular grid of two-texel footprints in the final display pass.
// At 6:1 all 36 samples contribute. 1:1, magnification and 2:1 stay one tap.
float3 rgb(float2 uv){return image.SampleLevel(filtering,uv,0).rgb;}
float3 resolveColor(float2 uv,float2 footprint,float ratio){
    if(ratio<=2.001)return rgb(uv);
    int n=ratio<=4.001?2:3;
    float3 color=0;
    [loop]for(int y=0;y<n;++y)[loop]for(int x=0;x<n;++x){
        color+=rgb(uv+((float2(x,y)+.5)/n-.5)*footprint);
    }
    return color/(n*n);
}
float4 pixel(Vertex v):SV_Target{
    uint w,h;image.GetDimensions(w,h);
    float2 footprint=float2(ddx(v.uv.x),ddy(v.uv.y));
    return float4(resolveColor(v.uv,footprint,max(footprint.x*w,footprint.y*h)),1);
}
float luma(float3 c){return dot(c,float3(.299,.587,.114));}
float4 fxaaPixel(Vertex v):SV_Target{
    uint w,h;image.GetDimensions(w,h);
    float2 footprint=float2(ddx(v.uv.x),ddy(v.uv.y));
    float ratio=max(footprint.x*w,footprint.y*h);
    float3 center=resolveColor(v.uv,footprint,ratio);
    // Preserve the existing area resolve for heavily supersampled sources.
    if(ratio>2.001)return float4(center,1);
    float2 stepUV=1.0/float2(w,h);
    float nw=luma(rgb(v.uv-stepUV)),ne=luma(rgb(v.uv+float2(stepUV.x,-stepUV.y)));
    float sw=luma(rgb(v.uv+float2(-stepUV.x,stepUV.y))),se=luma(rgb(v.uv+stepUV));
    float low=min(luma(center),min(min(nw,ne),min(sw,se)));
    float high=max(luma(center),max(max(nw,ne),max(sw,se)));
    if(high-low<max(.03125,high*.125))return float4(center,1);
    // Sample along the edge, reducing the span for ambiguous gradients.
    // Reject the wider blend when it would bleed an unrelated color into it.
    float2 direction=float2(sw+se-nw-ne,nw+sw-ne-se);
    float bias=max((nw+ne+sw+se)*.03125,.0078125);
    float2 span=clamp(direction/(min(abs(direction.x),abs(direction.y))+bias),-8,8)*stepUV;
    float3 inner=.5*(rgb(v.uv-span/6)+rgb(v.uv+span/6));
    float3 outer=.5*inner+.25*(rgb(v.uv-span*.5)+rgb(v.uv+span*.5));
    float y=luma(outer);
    return float4((y<low||y>high)?inner:outer,1);
}
cbuffer Overlay:register(b0){float4 crop;float4 tint;float4 alpha;};
float4 overlayPixel(Vertex v):SV_Target{float4 c=image.Sample(filtering,lerp(crop.xy,crop.zw,v.uv));return float4(c.rgb*tint.rgb,saturate(c.a*alpha.x*tint.a)*lerp(alpha.y,alpha.z,v.uv.x));}
)";
}
struct PresentationMailbox::Impl {
    mutable std::mutex mutex;
    struct Slot {ComPtr<ID3D11Texture2D> texture;ComPtr<IDXGIKeyedMutex> ownership;HANDLE handle=nullptr;bool ready=false;uint64_t sequence=0;};
    std::array<Slot,3> slots;
    ComPtr<ID3D11Device> producer;
    uint32_t width=0,height=0,next=0;
    uint64_t epoch=1,generation=0,sequence=0;
    bool valid=false;
    MailboxStats stats;
};
PresentationMailbox::PresentationMailbox():impl(std::make_unique<Impl>()){}
PresentationMailbox::~PresentationMailbox()=default;
void PresentationMailbox::invalidate(){std::lock_guard lock(impl->mutex);if(impl->valid){impl->valid=false;++impl->epoch;++impl->stats.invalidations;}}
MailboxStats PresentationMailbox::statistics()const{std::lock_guard lock(impl->mutex);return impl->stats;}
void PresentationMailbox::publish(void *rawDevice,void *rawContext,void *rawTexture){
    auto *device=static_cast<ID3D11Device*>(rawDevice);auto *context=static_cast<ID3D11DeviceContext*>(rawContext);
    auto *texture=static_cast<ID3D11Texture2D*>(rawTexture);D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
    std::lock_guard lock(impl->mutex);auto &m=*impl;
    if(m.producer.Get()!=device||m.width!=d.Width||m.height!=d.Height){
        m.slots={};m.producer=device;m.width=d.Width;m.height=d.Height;m.valid=false;++m.epoch;++m.generation;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;d.MiscFlags=D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        for(auto &s:m.slots){check(device->CreateTexture2D(&d,nullptr,&s.texture),"Create standard DXGI shared frame");
            check(s.texture.As(&s.ownership),"Get shared frame keyed ownership");ComPtr<IDXGIResource> resource;
            check(s.texture.As(&resource),"Get shared frame resource");check(resource->GetSharedHandle(&s.handle),"Get shared frame handle");}
    }
    for(unsigned n=0;n<m.slots.size();++n){const unsigned index=(m.next+n)%unsigned(m.slots.size());auto &s=m.slots[index];
        // Reclaim unconsumed old publications too, so hidden scene work during
        // a movie never fills the queue and blocks either thread.
        if(!acquire(s.ownership.Get(),s.ready?1:0))continue;
        context->CopyResource(s.texture.Get(),texture);
        check(s.ownership->ReleaseSync(1),"Publish shared frame ownership");context->Flush();
        s.ready=true;s.sequence=++m.sequence;m.next=(index+1)%unsigned(m.slots.size());m.valid=true;++m.stats.published;return;
    }
    ++m.stats.skipped; // Keep the previous valid complete frame; never wait.
}
struct DirectPresenter::Impl {
    HWND parent=nullptr,window=nullptr;
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain1> swap;
    ComPtr<ID3D11Texture2D> back,output;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11VertexShader> vertex;ComPtr<ID3D11PixelShader> pixel,fxaaPixel;
    ComPtr<ID3D11SamplerState> sampler;ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11PixelShader> overlayPixel;ComPtr<ID3D11Buffer> overlayConstants;ComPtr<ID3D11BlendState> overlayBlend;
    std::vector<CanvasSprite> overlay;
    std::unordered_map<TextureHandle,TextureView> overlayTextures;
    std::shared_ptr<PresentationMailbox> mailbox;
    struct Opened {ComPtr<ID3D11Texture2D> texture;ComPtr<IDXGIKeyedMutex> ownership;};
    std::unordered_map<HANDLE,Opened> opened;
    TextureView scene,cpu,movie;
    enum class Source {Scene,Cpu,Movie} source=Source::Cpu;
    uint64_t sceneEpoch=0,generation=0,sequence=0;
    bool sceneReady=false;
    uint32_t width=0,height=0;float gameAspect=0,movieAspect=0,overlayAspect=0;
    bool vsync=false,antialiasing=false,allowTearing=false,fullPage=false;
    PresenterStats stats;std::string name;uint64_t dedicated=0;
    ~Impl(){
        if(context){context->ClearState();context->Flush();}
        target.Reset();output.Reset();back.Reset();swap.Reset();
        if(window)DestroyWindow(window);
    }
    void resize(){
        RECT r{};if(!GetClientRect(parent,&r))throw std::runtime_error("Read game window client size");
        const uint32_t w=std::max<LONG>(1,r.right-r.left),h=std::max<LONG>(1,r.bottom-r.top);
        if(w==width&&h==height)return;
        if(w>16384||h>16384)throw std::runtime_error("Direct presentation window too large");
        context->OMSetRenderTargets(0,nullptr,nullptr);target.Reset();output.Reset();back.Reset();
        check(swap->ResizeBuffers(0,w,h,DXGI_FORMAT_UNKNOWN,allowTearing?DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING:0),"Resize direct swap chain");
        check(swap->GetBuffer(0,IID_PPV_ARGS(&back)),"Get direct back buffer");
        D3D11_TEXTURE2D_DESC d{};back->GetDesc(&d);d.BindFlags=D3D11_BIND_RENDER_TARGET;d.MiscFlags=0;
        check(device->CreateTexture2D(&d,nullptr,&output),"Create retained direct output");
        check(device->CreateRenderTargetView(output.Get(),nullptr,&target),"Create direct output view");
        if(!SetWindowPos(window,nullptr,0,0,int(w),int(h),SWP_NOACTIVATE|SWP_NOZORDER))throw std::runtime_error("Resize direct child surface");
        width=w;height=h;++stats.resizes;
    }
};
DirectPresenter::DirectPresenter(void *parentWindow,std::shared_ptr<PresentationMailbox> mailbox):impl(std::make_unique<Impl>()){
    auto &p=*impl;p.parent=static_cast<HWND>(parentWindow);p.mailbox=std::move(mailbox);
    if(!IsWindow(p.parent)||!p.mailbox)throw std::invalid_argument("Direct presenter requires a window and mailbox");
    const char *debug=std::getenv("RADIATA_GPU_DEBUG");D3D_FEATURE_LEVEL selected,requested=D3D_FEATURE_LEVEL_11_0;
    check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,debug&&*debug=='1'?D3D11_CREATE_DEVICE_DEBUG:0,
        &requested,1,D3D11_SDK_VERSION,&p.device,&selected,&p.context),"Create hardware presentation device");
    ComPtr<IDXGIDevice1> dxgi;check(p.device.As(&dxgi),"Get presentation DXGI device");check(dxgi->SetMaximumFrameLatency(1),"Set direct presentation latency");
    ComPtr<IDXGIAdapter> adapter;check(dxgi->GetAdapter(&adapter),"Get presentation adapter");DXGI_ADAPTER_DESC description{};check(adapter->GetDesc(&description),"Describe presentation adapter");
    for(wchar_t c:description.Description){if(!c)break;p.name+=c<128?char(c):'?';}
    p.dedicated=description.DedicatedVideoMemory;
    ComPtr<IDXGIFactory2> factory;check(adapter->GetParent(IID_PPV_ARGS(&factory)),"Get DXGI flip factory");
    static std::once_flag windowClass;std::call_once(windowClass,[]{WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"RadiataDirectSurface";
        if(!RegisterClassW(&wc)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)throw std::runtime_error("Register direct surface class");});
    p.window=CreateWindowW(L"RadiataDirectSurface",L"",WS_CHILD|WS_VISIBLE|WS_DISABLED,0,0,1,1,p.parent,nullptr,GetModuleHandleW(nullptr),nullptr);
    if(!p.window)throw std::runtime_error("Create direct presentation child");
    DXGI_SWAP_CHAIN_DESC1 desc{};desc.Width=desc.Height=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;
    desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;desc.BufferCount=2;desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;desc.Scaling=DXGI_SCALING_STRETCH;
    // Borderless keeps the same windowed child surface. The tearing flag is
    // fixed at creation, but can be used per present when VSync is disabled.
    ComPtr<IDXGIFactory5> modern;BOOL tearing=FALSE;
    if(SUCCEEDED(factory.As(&modern))&&SUCCEEDED(modern->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,&tearing,sizeof(tearing)))&&tearing){
        desc.Flags=DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;p.allowTearing=true;
    }
    check(factory->CreateSwapChainForHwnd(p.device.Get(),p.window,&desc,nullptr,nullptr,&p.swap),"Create direct flip swap chain");
    check(factory->MakeWindowAssociation(p.window,DXGI_MWA_NO_ALT_ENTER),"Configure direct window association");
    ComPtr<ID3DBlob> vs,ps,errors;
    check(D3DCompile(displayShader,sizeof(displayShader),"direct-presentation",nullptr,nullptr,"vertex","vs_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&vs,&errors),"Compile direct display vertex shader");
    errors.Reset();check(D3DCompile(displayShader,sizeof(displayShader),"direct-presentation",nullptr,nullptr,"pixel","ps_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&ps,&errors),"Compile direct display pixel shader");
    check(p.device->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&p.vertex),"Create direct vertex shader");
    check(p.device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&p.pixel),"Create direct pixel shader");
    ps.Reset();errors.Reset();check(D3DCompile(displayShader,sizeof(displayShader),"direct-fxaa",nullptr,nullptr,"fxaaPixel","ps_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&ps,&errors),"Compile FXAA shader");
    check(p.device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&p.fxaaPixel),"Create FXAA shader");
    ps.Reset();errors.Reset();check(D3DCompile(displayShader,sizeof(displayShader),"direct-overlay",nullptr,nullptr,"overlayPixel","ps_5_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&ps,&errors),"Compile overlay shader");
    check(p.device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&p.overlayPixel),"Create overlay shader");
    D3D11_BUFFER_DESC constants{};constants.ByteWidth=48;constants.Usage=D3D11_USAGE_DEFAULT;constants.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    check(p.device->CreateBuffer(&constants,nullptr,&p.overlayConstants),"Create overlay constants");
    D3D11_BLEND_DESC blend{};auto& rt=blend.RenderTarget[0];rt.BlendEnable=TRUE;rt.SrcBlend=D3D11_BLEND_SRC_ALPHA;rt.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOp=rt.BlendOpAlpha=D3D11_BLEND_OP_ADD;rt.SrcBlendAlpha=D3D11_BLEND_ONE;rt.DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;rt.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    check(p.device->CreateBlendState(&blend,&p.overlayBlend),"Create overlay blending");
    D3D11_SAMPLER_DESC filter{};filter.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;filter.AddressU=filter.AddressV=filter.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;filter.MaxLOD=D3D11_FLOAT32_MAX;
    check(p.device->CreateSamplerState(&filter,&p.sampler),"Create direct sampler");
    D3D11_RASTERIZER_DESC raster{};raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_NONE;raster.DepthClipEnable=TRUE;
    check(p.device->CreateRasterizerState(&raster,&p.raster),"Create direct raster state");p.resize();validate(p.device.Get());
}
DirectPresenter::~DirectPresenter()=default;
const std::string &DirectPresenter::adapter()const{return impl->name;}
bool DirectPresenter::selectScene(){
    auto &p=*impl;auto &m=*p.mailbox->impl;std::lock_guard lock(m.mutex);
    if(!m.valid)return false;
    if(p.generation!=m.generation){p.opened.clear();p.generation=m.generation;}
    if(p.sceneEpoch!=m.epoch){p.scene={};p.sceneEpoch=m.epoch;p.sequence=0;p.sceneReady=false;}
    p.source=Impl::Source::Scene;
    PresentationMailbox::Impl::Slot *newest=nullptr;
    for(auto &s:m.slots)if(s.ready&&s.sequence>p.sequence&&(!newest||s.sequence>newest->sequence))newest=&s;
    if(!newest)return true;
    auto &opened=p.opened[newest->handle];
    if(!opened.texture){check(p.device->OpenSharedResource(newest->handle,IID_PPV_ARGS(&opened.texture)),"Open standard shared frame (same adapter required)");
        check(opened.texture.As(&opened.ownership),"Get consumer frame ownership");}
    allocate(p.device.Get(),p.scene,m.width,m.height);
    if(!acquire(opened.ownership.Get(),1))return true;
    p.context->CopyResource(p.scene.texture.Get(),opened.texture.Get());
    check(opened.ownership->ReleaseSync(0),"Return shared frame ownership");p.context->Flush();
    p.sequence=newest->sequence;p.sceneReady=true;newest->ready=false;++m.stats.acquired;return true;
}
void DirectPresenter::selectCpu(bool movie){impl->source=movie?Impl::Source::Movie:Impl::Source::Cpu;}
void DirectPresenter::beginMovie(){impl->movie={};selectCpu(true);}
void DirectPresenter::gameAspect(float ratio){DisplayRect::validateAspect(ratio);impl->gameAspect=ratio;}
void DirectPresenter::movieAspect(float ratio){
    if(!(ratio==0||(ratio>=.1f&&ratio<=10)))throw std::invalid_argument("Invalid movie aspect ratio");
    impl->movieAspect=ratio;
}
void DirectPresenter::overlayAspect(float ratio){DisplayRect::validateAspect(ratio);impl->overlayAspect=ratio;}
void DirectPresenter::vsync(bool enabled){impl->vsync=enabled;}
void DirectPresenter::antialiasing(bool enabled){impl->antialiasing=enabled;}
void DirectPresenter::uploadCpu(uint32_t width,uint32_t height,std::span<const uint8_t> rgba,bool movie){
    if(!width||!height||width>8192||height>8192||rgba.size()!=uint64_t(width)*height*4)throw std::invalid_argument("Invalid direct image (maximum 8192 x 8192 RGBA)");
    auto &p=*impl;auto &image=movie?p.movie:p.cpu;allocate(p.device.Get(),image,width,height);
    p.context->UpdateSubresource(image.texture.Get(),0,nullptr,rgba.data(),width*4,0);p.stats.cpuUploadBytes+=rgba.size();selectCpu(movie);
}
void DirectPresenter::overlay(std::span<const CanvasSprite> sprites,bool fullPage){
    if(sprites.size()>1024)throw std::invalid_argument("Overlay sprite budget exceeded");
    for(const auto& sprite:sprites){
        if(!sprite.texture)throw std::invalid_argument("Missing overlay texture");
        for(float v:sprite.bounds)if(!std::isfinite(v)||v<0||v>1)throw std::invalid_argument("Invalid overlay bounds");
        for(float v:sprite.uv)if(!std::isfinite(v)||v<0||v>1)throw std::invalid_argument("Invalid overlay UV");
        for(float v:sprite.tint)if(!std::isfinite(v)||v<0||v>1)throw std::invalid_argument("Invalid overlay tint");
        for(float v:sprite.edgeAlpha)if(!std::isfinite(v)||v<0||v>1)throw std::invalid_argument("Invalid overlay alpha ramp");
        if(sprite.bounds[0]>=sprite.bounds[2]||sprite.bounds[1]>=sprite.bounds[3]||sprite.uv[0]>=sprite.uv[2]||sprite.uv[1]>=sprite.uv[3])throw std::invalid_argument("Empty overlay sprite");
    }
    impl->overlay.assign(sprites.begin(),sprites.end());
    impl->fullPage=fullPage&&!sprites.empty();
}
uint64_t DirectPresenter::dedicatedBytes()const{return impl->dedicated;}
void DirectPresenter::present(){
    auto &p=*impl;p.resize();auto &image=p.source==Impl::Source::Scene?p.scene:p.source==Impl::Source::Movie?p.movie:p.cpu;
    const float black[4]{0,0,0,1};p.context->ClearRenderTargetView(p.target.Get(),black);
    auto *target=p.target.Get();p.context->OMSetRenderTargets(1,&target,nullptr);
    p.context->OMSetBlendState(nullptr,nullptr,0xffffffff);
    if(!p.fullPage&&image.view&&(p.source!=Impl::Source::Scene||p.sceneReady)){
        const float ratio=p.source==Impl::Source::Movie&&p.movieAspect>0?p.movieAspect:p.gameAspect;
        const auto rect=DisplayRect::fit(float(p.width),float(p.height),ratio,float(image.width),float(image.height));
        D3D11_VIEWPORT viewport{rect.left,rect.top,rect.width,rect.height,0,1};
        p.context->RSSetViewports(1,&viewport);p.context->RSSetState(p.raster.Get());p.context->IASetInputLayout(nullptr);
        const bool smooth=p.antialiasing&&p.source==Impl::Source::Scene;
        p.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);p.context->VSSetShader(p.vertex.Get(),nullptr,0);p.context->PSSetShader(smooth?p.fxaaPixel.Get():p.pixel.Get(),nullptr,0);
        auto *view=image.view.Get();auto *sampler=p.sampler.Get();p.context->PSSetShaderResources(0,1,&view);p.context->PSSetSamplers(0,1,&sampler);p.context->Draw(3,0);
        view=nullptr;p.context->PSSetShaderResources(0,1,&view);
    }
    if(!p.overlay.empty()){
        p.context->RSSetState(p.raster.Get());p.context->IASetInputLayout(nullptr);p.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        p.context->VSSetShader(p.vertex.Get(),nullptr,0);p.context->PSSetShader(p.overlayPixel.Get(),nullptr,0);
        p.context->OMSetBlendState(p.overlayBlend.Get(),nullptr,0xffffffff);
        auto* sampler=p.sampler.Get();p.context->PSSetSamplers(0,1,&sampler);
        auto* constants=p.overlayConstants.Get();p.context->PSSetConstantBuffers(0,1,&constants);
        const auto canvas=DisplayRect::fit(float(p.width),float(p.height),p.overlayAspect>0?p.overlayAspect:p.gameAspect);
        for(const auto& sprite:p.overlay){
            auto [entry,created]=p.overlayTextures.try_emplace(sprite.texture);
            if(created){const auto& source=sprite.texture->image;allocate(p.device.Get(),entry->second,source.width,source.height);
                p.context->UpdateSubresource(entry->second.texture.Get(),0,nullptr,source.pixels.data(),source.width*4,0);++p.stats.overlayTextureUploads;}
            struct {std::array<float,4> uv,tint,alpha;} data{sprite.uv,sprite.tint,{sprite.texture->alphaScale,sprite.edgeAlpha[0],sprite.edgeAlpha[1],0}};
            p.context->UpdateSubresource(constants,0,nullptr,&data,0,0);
            const float sw=sprite.coverViewport?float(p.width):canvas.width,sh=sprite.coverViewport?float(p.height):canvas.height;
            const auto& b=sprite.bounds;D3D11_VIEWPORT viewport{(p.width-sw)*.5f+b[0]*sw,(p.height-sh)*.5f+b[1]*sh,(b[2]-b[0])*sw,(b[3]-b[1])*sh,0,1};
            p.context->RSSetViewports(1,&viewport);auto* view=entry->second.view.Get();p.context->PSSetShaderResources(0,1,&view);p.context->Draw(3,0);++p.stats.overlayDraws;
        }
        ID3D11ShaderResourceView* none=nullptr;p.context->PSSetShaderResources(0,1,&none);
    }
    p.context->OMSetRenderTargets(0,nullptr,nullptr);p.context->CopyResource(p.back.Get(),p.output.Get());
    const HRESULT hr=p.swap->Present(p.vsync?1:0,!p.vsync&&p.allowTearing?DXGI_PRESENT_ALLOW_TEARING:0);
    if(hr!=DXGI_STATUS_OCCLUDED)check(hr,"Present direct game surface");
    ++p.stats.presents;if(p.source==Impl::Source::Scene)++p.stats.scenePresents;else if(p.source==Impl::Source::Movie)++p.stats.moviePresents;else ++p.stats.cpuPresents;
    validate(p.device.Get());
}
Image DirectPresenter::capture(){
    auto &p=*impl;if(!p.output)return {};
    D3D11_TEXTURE2D_DESC d{};p.output->GetDesc(&d);d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;check(p.device->CreateTexture2D(&d,nullptr,&staging),"Create direct diagnostic staging");
    p.context->CopyResource(staging.Get(),p.output.Get());D3D11_MAPPED_SUBRESOURCE mapped{};
    check(p.context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped),"Read direct diagnostic output");
    Image result{d.Width,d.Height,std::vector<uint32_t>(size_t(d.Width)*d.Height)};
    for(unsigned y=0;y<d.Height;++y)std::memcpy(result.pixels.data()+size_t(y)*d.Width,static_cast<const uint8_t*>(mapped.pData)+size_t(y)*mapped.RowPitch,d.Width*4);
    p.context->Unmap(staging.Get(),0);++p.stats.diagnosticReads;validate(p.device.Get());return result;
}
PresenterStats DirectPresenter::statistics()const{return impl->stats;}
}
