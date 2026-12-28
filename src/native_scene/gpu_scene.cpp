#include "gpu_scene.h"
#include "camera.h"
#include "overlay_camera.h"
#include "terrain_apron.h"
#include "world_materials.h"
#include "particles.h"
#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <DirectXMath.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace radiata::scene {
using Microsoft::WRL::ComPtr;
using namespace DirectX;
namespace {
void hr(HRESULT value,const char *operation){if(FAILED(value))throw std::runtime_error(std::string(operation)+": "+std::to_string(uint32_t(value)));}
ComPtr<ID3DBlob> compile(const std::filesystem::path &file,const char *entry,const char *profile){
    // All scene owners use the same self-contained HLSL. Share bytecode, not
    // device resources. Compare the actual source so a changed shader with
    // the same name, length and timestamp can never reuse stale instructions.
    std::ifstream in(file,std::ios::binary|std::ios::ate);
    const auto bytes=in.tellg();
    if(bytes<=0||bytes>2*1024*1024)throw std::runtime_error("Invalid scene shader size");
    std::string source(size_t(bytes),'\0');
    if(!in.seekg(0).read(source.data(),std::streamsize(source.size())))throw std::runtime_error("Cannot read scene shader");
    static std::mutex mutex;
    static std::string previous;
    static std::map<std::pair<std::string,std::string>,ComPtr<ID3DBlob>> cache;
    std::lock_guard lock(mutex);
    if(source!=previous){cache.clear();previous=std::move(source);}
    const auto key=std::make_pair(std::string(entry),std::string(profile));
    if(auto it=cache.find(key);it!=cache.end())return it->second;
    ComPtr<ID3DBlob> code,error;const auto result=D3DCompile(previous.data(),previous.size(),"scene.hlsl",nullptr,nullptr,entry,profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);
    if(FAILED(result))throw std::runtime_error(error?std::string(static_cast<const char*>(error->GetBufferPointer()),error->GetBufferSize()):"Scene shader compilation failed");
    cache.emplace(key,code);
    return code;
}
struct Constants {XMFLOAT4X4 wvp;Vec4 tint;Vec4 textureSize;Vec4 uvOffsetPrecision;};
struct ParticleConstants {XMFLOAT4X4 vp;Vec4 right,up,clock;};
struct MorphConstants {std::array<uint32_t,4> info{};std::array<Vec4,16> weights{};};
}
struct GpuScene::Impl {
    struct DrawGpu {ComPtr<ID3D11ShaderResourceView> texture;uint32_t firstIndex,indices,w,h;float alphaScale;std::optional<Blend> blend;std::optional<bool> uvOffsetEnabled;
        bool solid=false,cutout=false;SurfaceSides sides=SurfaceSides::Inherit;ComPtr<ID3D11ShaderResourceView> filtered;};
    struct MeshGpu {ComPtr<ID3D11Buffer> vertex,index,influences,morphs;ComPtr<ID3D11ShaderResourceView> morphView;std::vector<DrawGpu> groups;
        size_t firstGroup=0;};
    const Scene &scene;uint32_t width,height;bool authoredLens=false;Statistics stats;std::string adapterName;
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> color,depth,staging;
    ComPtr<ID3D11RenderTargetView> target;ComPtr<ID3D11DepthStencilView> depthView;
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> constants;ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11SamplerState> remasterSampler;
    bool remastered=false;
    ComPtr<ID3D11VertexShader> skinVs;ComPtr<ID3D11InputLayout> skinLayout;ComPtr<ID3D11Buffer> skinConstants;
    ComPtr<ID3D11VertexShader> morphVs,skinMorphVs;ComPtr<ID3D11Buffer> morphConstants;
    ComPtr<ID3D11BlendState> blend;ComPtr<ID3D11RasterizerState> raster;ComPtr<ID3D11DepthStencilState> depthState;
    std::array<ComPtr<ID3D11BlendState>,5> materialBlends;
    ComPtr<ID3D11VertexShader> screenVs;ComPtr<ID3D11PixelShader> screenPs,radialPs;
    ComPtr<ID3D11VertexShader> cardVs;ComPtr<ID3D11SamplerState> cardSampler;
    struct CardGpu {gpu::TextureHandle asset;ComPtr<ID3D11ShaderResourceView> texture;};
    std::vector<CardGpu> cards;
    ComPtr<ID3D11DepthStencilState> screenDepth;
    ComPtr<ID3D11DepthStencilState> writeDepth;
    ComPtr<ID3D11DepthStencilState> shadowDepth;
    ComPtr<ID3D11RasterizerState> shadowRaster;
    ComPtr<ID3D11RasterizerState> nearLightRaster;
    ComPtr<ID3D11RasterizerState> backRaster,mirroredBackRaster;
    ComPtr<ID3D11Texture2D> snapshot;ComPtr<ID3D11ShaderResourceView> snapshotView;
    ComPtr<ID3D11ShaderResourceView> outgoing;
    ComPtr<ID3D11Texture2D> backdrop;
    ComPtr<ID3D11ShaderResourceView> backdropView;
    ComPtr<ID3D11PixelShader> backdropPs;
    ComPtr<ID3D11Texture2D> insetBackground;
    ComPtr<ID3D11ShaderResourceView> insetBackgroundView;
    ComPtr<ID3D11Texture2D> history;ComPtr<ID3D11ShaderResourceView> historyView;
    uint64_t blendSequence=0;
    float historyTick=0;
    ComPtr<ID3D11Texture2D> lensColor;
    ComPtr<ID3D11ShaderResourceView> lensColorView,depthResource;
    ComPtr<ID3D11PixelShader> lensPs;
    struct GlowBuffer {ComPtr<ID3D11ShaderResourceView> view;ComPtr<ID3D11RenderTargetView> target;};
    std::array<GlowBuffer,2> glowBuffers;
    ComPtr<ID3D11PixelShader> emissivePs,glowPs;
    float glowGain=0,glowRadius=0;
    bool sourceOpticalLens=false;
    std::filesystem::path shaderPath;
    ComPtr<ID3D11PixelShader> opticalLensPs,remasteredLensPs;
    ComPtr<ID3D11Texture2D> opticalLensTemp;
    ComPtr<ID3D11ShaderResourceView> opticalLensTempView;
    ComPtr<ID3D11RenderTargetView> opticalLensTempTarget;
    uint64_t snapshotId=0;
    std::vector<MeshGpu> meshes;
    struct Guest {
        ComPtr<ID3D11Buffer> vertices,indices,weights;
        ComPtr<ID3D11ShaderResourceView> atlas;
        UINT count,joints,width,height;
        Blend blend;
    };
    std::vector<Guest> guests;
    std::vector<GuestPose> poses;
    struct Surface {ComPtr<ID3D11ShaderResourceView> texture;uint32_t w,h;float alpha;};
    std::map<std::string,Surface> alternates;
    std::map<size_t,std::vector<const Surface*>> activePalettes;
    struct ParticleGpu {ComPtr<ID3D11ShaderResourceView> texture;uint32_t node;float alphaScale=1;bool trail=false;Vec3 emission{};Blend blend=Blend::Alpha;bool unlit=false;};
    std::vector<ParticleGpu> particleGroups;
    std::unique_ptr<ParticleSystem> particles;
    ComPtr<ID3D11Buffer> particleBuffer,particleConstants,spriteBuffer,trailBuffer;
    ComPtr<ID3D11ShaderResourceView> particleView,spriteView,trailView;
    ComPtr<ID3D11VertexShader> particleShader,trailShader;
    std::vector<TerrainApron> aprons;
    ComPtr<ID3D11PixelShader> groundPs;
    std::shared_ptr<gpu::PresentationMailbox> mailbox;
    Impl(const Scene &s,uint32_t w,uint32_t h):scene(s),width(w),height(h){}
};
namespace { thread_local bool probeSoftware=false; }
void GpuScene::useSoftwareForProbes(){probeSoftware=true;}
GpuScene::GpuScene(const Scene &scene,const gpu::TextureAssets &textures,const std::filesystem::path &shader,uint32_t w,uint32_t h,
                   std::shared_ptr<gpu::PresentationMailbox> presentation):impl(std::make_unique<Impl>(scene,w,h)){
    if(!w||!h||w>4096||h>4096)throw std::runtime_error("Invalid scene target dimensions");
    auto &p=*impl;p.mailbox=std::move(presentation);p.shaderPath=shader;D3D_FEATURE_LEVEL level;const D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_0};
    for(const auto& node:scene.nodes)if(node.cameraSpace>1)throw std::runtime_error("Unknown native drawable camera space");
    const auto driver=probeSoftware&&!p.mailbox?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE;
    hr(D3D11CreateDevice(nullptr,driver,nullptr,0,levels,1,D3D11_SDK_VERSION,&p.device,&level,&p.context),"Create native scene GPU");
    ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;hr(p.device.As(&dxgi),"DXGI device");hr(dxgi->GetAdapter(&adapter),"DXGI adapter");
    DXGI_ADAPTER_DESC desc{};hr(adapter->GetDesc(&desc),"Adapter name");for(const auto *c=desc.Description;*c;++c)p.adapterName+=*c<128?char(*c):'?';
    resize(w,h);p.stats.targetResizes=0;
    D3D11_TEXTURE2D_DESC td{};
    auto vc=compile(shader,"vsMain","vs_5_0"),pc=compile(shader,"psMain","ps_5_0");
    hr(p.device->CreateVertexShader(vc->GetBufferPointer(),vc->GetBufferSize(),nullptr,&p.vs),"Scene VS");
    hr(p.device->CreatePixelShader(pc->GetBufferPointer(),pc->GetBufferSize(),nullptr,&p.ps),"Scene PS");
    D3D11_INPUT_ELEMENT_DESC elements[]={{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},{"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,32,D3D11_INPUT_PER_VERTEX_DATA,0}};
    static_assert(sizeof(Vertex)==48);
    hr(p.device->CreateInputLayout(elements,4,vc->GetBufferPointer(),vc->GetBufferSize(),&p.layout),"Scene layout");
    D3D11_BUFFER_DESC bd{};bd.ByteWidth=sizeof(Constants);bd.Usage=D3D11_USAGE_DYNAMIC;bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    hr(p.device->CreateBuffer(&bd,nullptr,&p.constants),"Scene constants");
    D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;sd.MaxLOD=D3D11_FLOAT32_MAX;
    hr(p.device->CreateSamplerState(&sd,&p.sampler),"Scene sampler");
    sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    hr(p.device->CreateSamplerState(&sd,&p.cardSampler),"Startup-card sampler");
    const auto cardCode=compile(shader,"vsCard","vs_5_0");
    hr(p.device->CreateVertexShader(cardCode->GetBufferPointer(),cardCode->GetBufferSize(),nullptr,&p.cardVs),"Startup-card shader");
    D3D11_BLEND_DESC blend{};auto &b=blend.RenderTarget[0];b.BlendEnable=TRUE;b.SrcBlend=D3D11_BLEND_SRC_ALPHA;b.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;b.BlendOp=D3D11_BLEND_OP_ADD;
    b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;b.BlendOpAlpha=D3D11_BLEND_OP_ADD;b.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    hr(p.device->CreateBlendState(&blend,&p.blend),"Scene blending");
    p.materialBlends[size_t(Blend::Alpha)]=p.blend;
    b.BlendEnable=FALSE;hr(p.device->CreateBlendState(&blend,&p.materialBlends[size_t(Blend::Opaque)]),"Native opaque material");
    b.BlendEnable=TRUE;b.DestBlend=D3D11_BLEND_ONE;
    hr(p.device->CreateBlendState(&blend,&p.materialBlends[size_t(Blend::Add)]),"Native additive material");
    b.BlendOp=D3D11_BLEND_OP_REV_SUBTRACT;
    hr(p.device->CreateBlendState(&blend,&p.materialBlends[size_t(Blend::Subtract)]),"Native subtractive material");
    b.BlendOp=D3D11_BLEND_OP_ADD;b.SrcBlend=D3D11_BLEND_DEST_COLOR;
    hr(p.device->CreateBlendState(&blend,&p.materialBlends[size_t(Blend::Brighten)]),"Native destination brightening material");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    hr(p.device->CreateRasterizerState(&rd,&p.raster),"Scene rasterizer");
    // Additive map billboards are planar. In a reverse shot their centers
    // can be in front of the geometry near plane. Clamp just those quads,
    // retaining the same projection and read-only world depth test.
    rd.DepthClipEnable=FALSE;
    hr(p.device->CreateRasterizerState(&rd,&p.nearLightRaster),"Near light rasterizer");
    rd.DepthClipEnable=TRUE;
    rd.CullMode=D3D11_CULL_BACK;rd.FrontCounterClockwise=TRUE;
    hr(p.device->CreateRasterizerState(&rd,&p.backRaster),"Native one-sided material");
    rd.FrontCounterClockwise=FALSE;
    hr(p.device->CreateRasterizerState(&rd,&p.mirroredBackRaster),"Native mirrored one-sided material");
    rd.CullMode=D3D11_CULL_NONE;rd.FrontCounterClockwise=FALSE;
    D3D11_DEPTH_STENCIL_DESC dd{};dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;dd.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
    hr(p.device->CreateDepthStencilState(&dd,&p.depthState),"Scene depth state");
    dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;hr(p.device->CreateDepthStencilState(&dd,&p.writeDepth),"Native solid depth state");
    dd.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;dd.StencilEnable=TRUE;dd.StencilReadMask=dd.StencilWriteMask=0xff;
    dd.FrontFace.StencilFunc=D3D11_COMPARISON_EQUAL;dd.FrontFace.StencilPassOp=D3D11_STENCIL_OP_INCR_SAT;
    dd.FrontFace.StencilFailOp=dd.FrontFace.StencilDepthFailOp=D3D11_STENCIL_OP_KEEP;dd.BackFace=dd.FrontFace;
    hr(p.device->CreateDepthStencilState(&dd,&p.shadowDepth),"Native projected-shadow mask");
    rd.DepthBias=-2;rd.SlopeScaledDepthBias=-1;hr(p.device->CreateRasterizerState(&rd,&p.shadowRaster),"Native shadow bias");
    dd.StencilEnable=FALSE;
    dd.DepthEnable=FALSE;hr(p.device->CreateDepthStencilState(&dd,&p.screenDepth),"Native screen-effect depth state");
    const auto screenVc=compile(shader,"vsScreen","vs_5_0"),screenPc=compile(shader,"psScreen","ps_5_0");
    hr(p.device->CreateVertexShader(screenVc->GetBufferPointer(),screenVc->GetBufferSize(),nullptr,&p.screenVs),"Native screen-effect VS");
    hr(p.device->CreatePixelShader(screenPc->GetBufferPointer(),screenPc->GetBufferSize(),nullptr,&p.screenPs),"Native screen-effect PS");
    p.aprons=terrainAprons(scene);
    if(!p.aprons.empty()){
        const auto code=compile(shader,"psGround","ps_5_0");
        hr(p.device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&p.groundPs),"Wide terrain material");
    }
    const auto lensCode=compile(shader,"psLens","ps_5_0");
    hr(p.device->CreatePixelShader(lensCode->GetBufferPointer(),lensCode->GetBufferSize(),nullptr,&p.lensPs),"Native depth-of-field PS");
    struct Resident {std::string name;ComPtr<ID3D11ShaderResourceView> texture;uint32_t w,h;float alpha;bool solid=false,cutout=false;};
    std::vector<Resident> resident;
    uint64_t totalMorphDeltas=0;std::vector<bool> morphOwners(scene.nodes.size());
    for(const auto &m:scene.meshes){Impl::MeshGpu mesh{};
        if(m.vertices.empty()||m.indices.empty())throw std::runtime_error("Empty native mesh");
        bd={};bd.ByteWidth=UINT(m.vertices.size()*sizeof(Vertex));bd.Usage=D3D11_USAGE_IMMUTABLE;bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA init{};init.pSysMem=m.vertices.data();hr(p.device->CreateBuffer(&bd,&init,&mesh.vertex),"Upload native vertices");
        bd.ByteWidth=UINT(m.indices.size()*sizeof(uint32_t));bd.BindFlags=D3D11_BIND_INDEX_BUFFER;init.pSysMem=m.indices.data();hr(p.device->CreateBuffer(&bd,&init,&mesh.index),"Upload native indices");++p.stats.meshUploads;
        if(!m.bones.empty()){
            if(m.bones.size()>256||m.influences.size()!=m.vertices.size())throw std::runtime_error("Invalid native GPU skin");
            for(const auto &influence:m.influences){float total=0;
                for(size_t i=0;i<4;++i){const auto weight=influence.weights[i];
                    if(influence.joints[i]>=m.bones.size()||!std::isfinite(weight)||weight<0||weight>1)throw std::runtime_error("Invalid GPU skin influence");total+=weight;}
                if(std::abs(total-1)>1e-5f)throw std::runtime_error("Invalid GPU skin weight sum");}
            if(!p.skinVs){
                const auto code=compile(shader,"vsSkin","vs_5_0");
                hr(p.device->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&p.skinVs),"Native skeletal VS");
                std::vector<D3D11_INPUT_ELEMENT_DESC> skinElements(std::begin(elements),std::end(elements));
                skinElements.push_back({"BLENDINDICES",0,DXGI_FORMAT_R32G32B32A32_UINT,1,0,D3D11_INPUT_PER_VERTEX_DATA,0});
                skinElements.push_back({"BLENDWEIGHT",0,DXGI_FORMAT_R32G32B32A32_FLOAT,1,16,D3D11_INPUT_PER_VERTEX_DATA,0});
                hr(p.device->CreateInputLayout(skinElements.data(),UINT(skinElements.size()),code->GetBufferPointer(),code->GetBufferSize(),&p.skinLayout),"Native skeletal layout");
                D3D11_BUFFER_DESC palette{};palette.ByteWidth=256*sizeof(Matrix);palette.Usage=D3D11_USAGE_DYNAMIC;
                palette.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;palette.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
                hr(p.device->CreateBuffer(&palette,nullptr,&p.skinConstants),"Native joint palette");
            }
            bd.ByteWidth=UINT(m.influences.size()*sizeof(Influence));bd.BindFlags=D3D11_BIND_VERTEX_BUFFER;init.pSysMem=m.influences.data();
            hr(p.device->CreateBuffer(&bd,&init,&mesh.influences),"Upload native skin weights");++p.stats.skinUploads;
        }
        if(!m.morphs.empty()){
            if(m.morphs.size()>64)throw std::runtime_error("GPU morph count exceeds budget");
            totalMorphDeltas+=m.vertices.size()*m.morphs.size();
            if(totalMorphDeltas>1000000)throw std::runtime_error("GPU morph geometry exceeds budget");
            std::vector<MorphDelta> deltas;deltas.reserve(m.vertices.size()*m.morphs.size());
            for(const auto& shape:m.morphs){
                if(shape.node>=scene.nodes.size()||morphOwners[shape.node]||shape.deltas.size()!=m.vertices.size()||
                   !std::isfinite(shape.initial)||!std::isfinite(shape.minimum)||!std::isfinite(shape.maximum)||
                   shape.minimum>shape.initial||shape.initial>shape.maximum)throw std::runtime_error("Invalid GPU morph binding");
                morphOwners[shape.node]=true;
                for(const auto& delta:shape.deltas)for(const auto& vector:{delta.position,delta.normal})for(float v:vector)
                    if(!std::isfinite(v))throw std::runtime_error("Nonfinite GPU morph delta");
                deltas.insert(deltas.end(),shape.deltas.begin(),shape.deltas.end());
            }
            static_assert(sizeof(MorphDelta)==24);
            bd={};bd.ByteWidth=UINT(deltas.size()*sizeof(MorphDelta));bd.Usage=D3D11_USAGE_IMMUTABLE;
            bd.BindFlags=D3D11_BIND_SHADER_RESOURCE;bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;bd.StructureByteStride=sizeof(MorphDelta);
            init={};init.pSysMem=deltas.data();hr(p.device->CreateBuffer(&bd,&init,&mesh.morphs),"Upload native morph deltas");
            hr(p.device->CreateShaderResourceView(mesh.morphs.Get(),nullptr,&mesh.morphView),"Native morph SRV");++p.stats.morphUploads;
            if(!p.morphVs){const auto rigid=compile(shader,"vsMorph","vs_5_0"),skin=compile(shader,"vsSkinMorph","vs_5_0");
                hr(p.device->CreateVertexShader(rigid->GetBufferPointer(),rigid->GetBufferSize(),nullptr,&p.morphVs),"Native morph VS");
                hr(p.device->CreateVertexShader(skin->GetBufferPointer(),skin->GetBufferSize(),nullptr,&p.skinMorphVs),"Native skinned morph VS");
                bd={};bd.ByteWidth=sizeof(MorphConstants);bd.Usage=D3D11_USAGE_DYNAMIC;bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
                hr(p.device->CreateBuffer(&bd,nullptr,&p.morphConstants),"Native morph weights");
            }
        }
        auto groups=m.submeshes;if(groups.empty())groups.push_back({0,uint32_t(m.indices.size()),m.texture});uint32_t cursor=0;
        for(const auto &group:groups){
        if(group.firstIndex!=cursor||!group.indexCount||group.indexCount%3||group.indexCount>m.indices.size()-cursor)throw std::runtime_error("Invalid GPU submesh range");
        cursor+=group.indexCount;Impl::DrawGpu draw{};draw.firstIndex=group.firstIndex;draw.indices=group.indexCount;draw.blend=group.blend;draw.uvOffsetEnabled=group.uvOffsetEnabled;
        if(group.blend&&uint32_t(*group.blend)>uint32_t(Blend::Brighten))throw std::runtime_error("Invalid GPU submesh material");
        auto found=std::find_if(resident.begin(),resident.end(),[&](const auto &entry){return entry.name==group.texture;});
        draw.sides=group.sides;
        if(found!=resident.end()){draw.texture=found->texture;draw.w=found->w;draw.h=found->h;draw.alphaScale=found->alpha;draw.solid=found->solid;draw.cutout=found->cutout;}
        else {
            auto texture=group.texture.empty()?gpu::TextureHandle{}:textures.find(group.texture);
            if(!group.texture.empty()&&!texture)throw std::runtime_error("Missing native texture: "+group.texture);
            const gpu::Image white{1,1,{0xffffffff}};const auto &image=texture?texture->image:white;
            draw.w=image.width;draw.h=image.height;draw.alphaScale=texture?texture->alphaScale:1.0f;
            td={};td.Width=image.width;td.Height=image.height;td.MipLevels=td.ArraySize=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_IMMUTABLE;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            init={};init.pSysMem=image.pixels.data();init.SysMemPitch=image.width*4;ComPtr<ID3D11Texture2D> t;
            hr(p.device->CreateTexture2D(&td,&init,&t),"Upload native texture");hr(p.device->CreateShaderResourceView(t.Get(),nullptr,&draw.texture),"Native texture SRV");
            // Even an opaque draw can contain alpha-tested holes. Never
            // average transparent texels across atlas/foliage boundaries.
            // Don't promote large custom replacements to another GPU copy.
            const unsigned opaque=draw.alphaScale>1.f?128u:255u;
            draw.solid=draw.w>=16&&draw.h>=16&&draw.w<=2048&&draw.h<=2048&&
                std::all_of(image.pixels.begin(),image.pixels.end(),[opaque](uint32_t pixel){return (pixel>>24)>=opaque;});
            // The filtering budget is not a sidedness signal: a solid 8K
            // replacement can be ineligible for mips without being a cutout.
            draw.cutout=!draw.solid&&std::any_of(image.pixels.begin(),image.pixels.end(),[](uint32_t pixel){return (pixel>>24)==0;});
            resident.push_back({group.texture,draw.texture,draw.w,draw.h,draw.alphaScale,draw.solid,draw.cutout});++p.stats.textureUploads;
        }
        mesh.groups.push_back(std::move(draw));}
        if(cursor!=m.indices.size())throw std::runtime_error("Incomplete GPU submesh coverage");
        // A morph head can put the moving iris layer before the fixed
        // opaque skin. Blended draws do not write depth, so the back of the
        // eye socket would then paint over the iris. Resolve the skin first
        // and depth-test the eyes against it (including the eyelids). Keep
        // the stored group order for per-instance palette/texture overrides.
        if(!m.morphs.empty()&&m.material.depthWrite&&m.material.uvOffsetEnabled){
            const auto skin=std::find_if_not(groups.begin(),groups.end(),[](const Submesh& part){
                return part.blend==Blend::Alpha&&part.uvOffsetEnabled.value_or(true);
            });
            if(skin!=groups.begin()&&skin!=groups.end()&&
               std::all_of(skin,groups.end(),[](const Submesh& part){
                   return part.blend==Blend::Opaque&&part.uvOffsetEnabled==false;
               }))mesh.firstGroup=size_t(skin-groups.begin());
        }
        p.meshes.push_back(std::move(mesh));
    }
    p.particles=std::make_unique<ParticleSystem>(scene);
    for(const auto &e:scene.emitters){
        Impl::ParticleGpu group{};group.node=e.node;group.trail=e.trailPoints!=0;
        // Local impact lights take their spectral response from the emitter
        // material. Motion keys still supply the changing surface color.
        if(scene.nodes.at(e.node).effectSurface&&!group.trail){
            const auto& c=e.color.mean;
            const float peak=std::max({1.f,c[0],c[1],c[2]});
            group.emission={c[0]/peak,c[1]/peak,c[2]/peak};
        }
        auto found=std::find_if(resident.begin(),resident.end(),[&](const auto &entry){return entry.name==e.texture;});
        if(found!=resident.end()){group.texture=found->texture;group.alphaScale=found->alpha;}
        else {
            const auto texture=textures.find(e.texture);if(!texture)throw std::runtime_error("Missing particle texture: "+e.texture);
            group.alphaScale=texture->alphaScale;
            const auto &image=texture->image;
            td={};td.Width=image.width;td.Height=image.height;td.MipLevels=td.ArraySize=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.SampleDesc.Count=1;
            td.Usage=D3D11_USAGE_IMMUTABLE;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA init{};init.pSysMem=image.pixels.data();init.SysMemPitch=image.width*4;ComPtr<ID3D11Texture2D> textureGpu;
            hr(p.device->CreateTexture2D(&td,&init,&textureGpu),"Upload native particle atlas");
            hr(p.device->CreateShaderResourceView(textureGpu.Get(),nullptr,&group.texture),"Native particle atlas SRV");
            resident.push_back({e.texture,group.texture,image.width,image.height,group.alphaScale});++p.stats.textureUploads;
        }
        p.particleGroups.push_back(std::move(group));
    }
    const auto &births=p.particles->births();
    if(!births.empty()){
        bd={};bd.ByteWidth=UINT(births.size()*sizeof(ParticleBirth));bd.Usage=D3D11_USAGE_DEFAULT;
        bd.BindFlags=D3D11_BIND_SHADER_RESOURCE;bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;bd.StructureByteStride=sizeof(ParticleBirth);
        D3D11_SUBRESOURCE_DATA init{};init.pSysMem=births.data();hr(p.device->CreateBuffer(&bd,&init,&p.particleBuffer),"Allocate native particle birth pool");
        hr(p.device->CreateShaderResourceView(p.particleBuffer.Get(),nullptr,&p.particleView),"Particle birth SRV");
        const auto &trails=p.particles->trails();
        if(!trails.empty()){
            bd.ByteWidth=UINT(trails.size()*sizeof(ParticleTrailBirth));bd.StructureByteStride=sizeof(ParticleTrailBirth);
            init.pSysMem=trails.data();hr(p.device->CreateBuffer(&bd,&init,&p.trailBuffer),"Allocate native trail birth metadata");
            hr(p.device->CreateShaderResourceView(p.trailBuffer.Get(),nullptr,&p.trailView),"Trail birth SRV");
            const auto code=compile(shader,"vsTrail","vs_5_0");
            hr(p.device->CreateVertexShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&p.trailShader),"Native trail vertex shader");
        }
        const auto &sprites=p.particles->sprites();bd.ByteWidth=UINT(sprites.size()*sizeof(ParticleSprite));bd.Usage=D3D11_USAGE_IMMUTABLE;bd.StructureByteStride=sizeof(ParticleSprite);
        init.pSysMem=sprites.data();hr(p.device->CreateBuffer(&bd,&init,&p.spriteBuffer),"Upload native sprite table");
        hr(p.device->CreateShaderResourceView(p.spriteBuffer.Get(),nullptr,&p.spriteView),"Native sprite table SRV");
        bd={};bd.ByteWidth=sizeof(ParticleConstants);bd.Usage=D3D11_USAGE_DYNAMIC;bd.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        hr(p.device->CreateBuffer(&bd,nullptr,&p.particleConstants),"Particle camera/clock constants");
        const auto shaderCode=compile(shader,"vsParticle","vs_5_0");
        hr(p.device->CreateVertexShader(shaderCode->GetBufferPointer(),shaderCode->GetBufferSize(),nullptr,&p.particleShader),"Native particle vertex shader");
        ++p.stats.particleUploads;p.stats.particleSlots=births.size();
    }
}
GpuScene::~GpuScene()=default;
void GpuScene::setRemastered(bool enabled){
    auto& p=*impl;
    if(enabled==p.remastered)return;
    if(enabled&&p.sourceOpticalLens&&!p.remasteredLensPs){
        const auto code=compile(p.shaderPath,"psRemasteredLens","ps_5_0");
        hr(p.device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&p.remasteredLensPs),"Native remastered optical lens PS");
    }
    if(enabled&&!p.remasterSampler){
        D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_ANISOTROPIC;sd.MaxAnisotropy=4;
        sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
        sd.MaxLOD=D3D11_FLOAT32_MAX;
        ComPtr<ID3D11SamplerState> sampler;
        hr(p.device->CreateSamplerState(&sd,&sampler),"Remastered material sampler");
        // Keep only one copy of level zero after GPU promotion. All submeshes
        // sharing a source reuse both views, including non-remastered draws.
        struct Views {ComPtr<ID3D11ShaderResourceView> base,chain;};
        std::map<ID3D11ShaderResourceView*,Views> views;
        for(const auto& mesh:p.meshes)for(const auto& group:mesh.groups){
            if(!group.solid||views.contains(group.texture.Get()))continue;
            D3D11_TEXTURE2D_DESC d{};d.Width=group.w;d.Height=group.h;d.ArraySize=1;
            d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.SampleDesc.Count=1;
            d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
            d.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
            // Bound atlas bleed: at most three reductions, never below 8x8.
            d.MipLevels=1;
            while(d.MipLevels<4&&(std::min(d.Width,d.Height)>>d.MipLevels)>=8)++d.MipLevels;
            ComPtr<ID3D11Texture2D> image;Views v;
            hr(p.device->CreateTexture2D(&d,nullptr,&image),"Remastered material levels");
            hr(p.device->CreateShaderResourceView(image.Get(),nullptr,&v.chain),"Remastered texture SRV");
            D3D11_SHADER_RESOURCE_VIEW_DESC single{};v.chain->GetDesc(&single);single.Texture2D.MipLevels=1;
            hr(p.device->CreateShaderResourceView(image.Get(),&single,&v.base),"Base texture SRV");
            ComPtr<ID3D11Resource> source;group.texture->GetResource(&source);
            p.context->CopySubresourceRegion(image.Get(),0,0,0,0,source.Get(),0,nullptr);
            p.context->GenerateMips(v.chain.Get());
            views.emplace(group.texture.Get(),std::move(v));
        }
        for(auto& mesh:p.meshes)for(auto& group:mesh.groups)if(group.solid){
            const auto& v=views.at(group.texture.Get());group.texture=v.base;group.filtered=v.chain;
        }
        p.stats.remasteredMipChains+=views.size();p.remasterSampler=std::move(sampler);
    }
    p.remastered=enabled;
}
void GpuScene::setSourceOpticalLens(bool enabled){
    auto& p=*impl;
    if(enabled&&!p.opticalLensPs){const auto code=compile(p.shaderPath,"psOpticalLens","ps_5_0");
        hr(p.device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&p.opticalLensPs),"Native source optical lens PS");}
    if(enabled&&p.remastered&&!p.remasteredLensPs){
        const auto code=compile(p.shaderPath,"psRemasteredLens","ps_5_0");
        hr(p.device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&p.remasteredLensPs),"Native remastered optical lens PS");
    }
    p.sourceOpticalLens=enabled;
}
void GpuScene::guestMeshes(std::span<const GuestMesh> meshes){
    auto& p=*impl;
    if(!meshes.empty()&&!p.skinVs)throw std::runtime_error("Guest requires field skinning");
    std::vector<Impl::Guest> pending;
    auto upload=[&](const auto& data,UINT flags,auto& dst){
        D3D11_BUFFER_DESC desc{};desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=flags;
        desc.ByteWidth=UINT(data.size()*sizeof(data.front()));
        D3D11_SUBRESOURCE_DATA init{};init.pSysMem=data.data();
        hr(p.device->CreateBuffer(&desc,&init,&dst),"Upload guest mesh");
    };
    for(const auto& input:meshes){
        const auto* m=input.mesh;
        if(!m||m->vertices.empty()||m->vertices.size()>150000||m->indices.empty()||m->indices.size()>450000||
           m->indices.size()%3||m->influences.size()!=m->vertices.size()||m->bones.empty()||m->bones.size()>128)
            throw std::runtime_error("Invalid guest mesh");
        auto& g=pending.emplace_back();
        upload(m->vertices,D3D11_BIND_VERTEX_BUFFER,g.vertices);
        upload(m->influences,D3D11_BIND_VERTEX_BUFFER,g.weights);
        upload(m->indices,D3D11_BIND_INDEX_BUFFER,g.indices);
        g.count=UINT(m->indices.size());g.joints=UINT(m->bones.size());
        if(input.width>2048||input.height>2048||input.width*input.height!=input.pixels.size())
            throw std::runtime_error("Invalid guest surface");
        const uint32_t white=0xffffffff;
        g.blend=m->material.blend;
        g.width=input.pixels.empty()?1:input.width;
        g.height=input.pixels.empty()?1:input.height;
        D3D11_TEXTURE2D_DESC desc{};desc.Width=g.width;desc.Height=g.height;
        desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if(p.remastered&&std::min(g.width,g.height)>=16){
            desc.BindFlags|=D3D11_BIND_RENDER_TARGET;desc.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
            while(desc.MipLevels<4&&(std::min(g.width,g.height)>>desc.MipLevels)>=8)++desc.MipLevels;
        }
        ComPtr<ID3D11Texture2D> tex;
        hr(p.device->CreateTexture2D(&desc,nullptr,&tex),"Guest surface");
        hr(p.device->CreateShaderResourceView(tex.Get(),nullptr,&g.atlas),"Guest SRV");
        p.context->UpdateSubresource(tex.Get(),0,nullptr,input.pixels.empty()?&white:input.pixels.data(),g.width*4,0);
        if(desc.MipLevels>1){p.context->GenerateMips(g.atlas.Get());++p.stats.remasteredMipChains;}
        ++p.stats.textureUploads;
    }
    p.stats.meshUploads+=pending.size();p.stats.skinUploads+=pending.size();
    p.guests.swap(pending);p.poses.clear();
}
void GpuScene::guestPoses(std::vector<GuestPose> poses){
    for(auto& pose:poses)if(pose.mesh>=impl->guests.size()||pose.joints.size()!=impl->guests[pose.mesh].joints)
        throw std::runtime_error("Invalid guest pose");
    impl->poses=std::move(poses);
}
void GpuScene::selectPalette(std::string_view prefix,uint32_t index,const gpu::TextureAssets& assets){
    if(prefix.empty()||index>255)throw std::runtime_error("Invalid palette selector");
    auto& p=*impl;
    const auto suffix="/palette-"+std::to_string(10000+index).substr(1);
    bool matched=false;
    for(size_t i=0;i<p.scene.nodes.size();++i){
        const auto& n=p.scene.nodes[i];
        if(n.mesh<0||!n.name.starts_with(prefix))continue;
        p.activePalettes.erase(i);
        if(!index)continue;
        const auto& m=p.scene.meshes[n.mesh];
        std::vector<const Impl::Surface*> variants(p.meshes[n.mesh].groups.size());
        for(size_t j=0;j<variants.size();++j){
            const auto& id=m.submeshes.empty()?m.texture:m.submeshes.at(j).texture;
            const auto key=id.substr(0,id.find("/palette-"))+suffix;
            if(!p.alternates.contains(key)){
                auto art=assets.find(key);if(!art)continue;
                const auto& img=art->image;
                D3D11_TEXTURE2D_DESC td{};
                td.Width=img.width;td.Height=img.height;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
                td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.Usage=D3D11_USAGE_IMMUTABLE;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA data{img.pixels.data(),img.width*4,0};
                ComPtr<ID3D11Texture2D> gpu;
                hr(p.device->CreateTexture2D(&td,&data,&gpu),"Palette texture upload");
                Impl::Surface surface{{},img.width,img.height,art->alphaScale};
                hr(p.device->CreateShaderResourceView(gpu.Get(),nullptr,&surface.texture),"Palette texture view");
                p.alternates.emplace(key,std::move(surface));++p.stats.textureUploads;
            }
            variants[j]=&p.alternates.at(key);matched=true;
        }
        p.activePalettes.emplace(i,std::move(variants));
    }
    if(index&&!matched)throw std::runtime_error("Palette unavailable for "+std::string(prefix));
}
void GpuScene::setParticleMaterial(std::string_view prefix,Blend blend,bool unlit){
    if(prefix.empty()||blend>Blend::Subtract)throw std::invalid_argument("Invalid particle material");
    for(auto& group:impl->particleGroups)if(impl->scene.nodes[group.node].name.starts_with(prefix)){
        group.blend=blend;group.unlit=unlit;
    }
}
void GpuScene::setEffectGlow(float gain,float radius){
    if(!std::isfinite(gain)||gain<0||gain>2||!std::isfinite(radius)||radius<0||radius>24||(gain>0&&radius==0))
        throw std::runtime_error("Invalid native effect glow");
    auto& p=*impl;
    if(gain>0&&!p.glowPs){
        const auto emit=compile(p.shaderPath,"psEmissive","ps_5_0"),blur=compile(p.shaderPath,"psGlow","ps_5_0");
        hr(p.device->CreatePixelShader(emit->GetBufferPointer(),emit->GetBufferSize(),nullptr,&p.emissivePs),"Effect emission PS");
        hr(p.device->CreatePixelShader(blur->GetBufferPointer(),blur->GetBufferSize(),nullptr,&p.glowPs),"Effect diffusion PS");
    }
    p.glowGain=gain;p.glowRadius=radius;
}
void GpuScene::resize(uint32_t width,uint32_t height,float displayAspect){
    if(!width||!height||width>4096||height>4096)throw std::runtime_error("Invalid scene target dimensions");
    const ViewLayout layout(displayAspect==0?ViewLayout::original:displayAspect);
    auto& p=*impl;
    const auto applyLayout=[&]{layout_=layout;p.authoredLens=displayAspect!=0;};
    if(p.color&&p.width==width&&p.height==height){applyLayout();return;}
    ComPtr<ID3D11Texture2D> color,depth;
    ComPtr<ID3D11RenderTargetView> target;ComPtr<ID3D11DepthStencilView> depthView;
    ComPtr<ID3D11ShaderResourceView> depthResource;
    D3D11_TEXTURE2D_DESC td{};td.Width=width;td.Height=height;td.MipLevels=td.ArraySize=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.SampleDesc.Count=1;td.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    hr(p.device->CreateTexture2D(&td,nullptr,&color),"Create scene color");
    hr(p.device->CreateRenderTargetView(color.Get(),nullptr,&target),"Scene RTV");
    td.Format=DXGI_FORMAT_R24G8_TYPELESS;td.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
    hr(p.device->CreateTexture2D(&td,nullptr,&depth),"Create scene depth");
    D3D11_DEPTH_STENCIL_VIEW_DESC dv{};dv.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;dv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    hr(p.device->CreateDepthStencilView(depth.Get(),&dv,&depthView),"Scene DSV");
    D3D11_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS;srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=1;
    hr(p.device->CreateShaderResourceView(depth.Get(),&srv,&depthResource),"Native lens depth SRV");
    p.context->OMSetRenderTargets(0,nullptr,nullptr);
    p.color=std::move(color);p.target=std::move(target);p.depth=std::move(depth);p.depthView=std::move(depthView);p.depthResource=std::move(depthResource);
    p.staging.Reset();p.lensColor.Reset();p.lensColorView.Reset();
    p.backdrop.Reset();p.backdropView.Reset();
    p.historyView.Reset();p.history.Reset();p.blendSequence=0;
    p.glowBuffers={};
    p.insetBackground.Reset();p.insetBackgroundView.Reset();
    p.opticalLensTemp.Reset();p.opticalLensTempView.Reset();p.opticalLensTempTarget.Reset();
    p.width=width;p.height=height;applyLayout();++p.stats.targetResizes;
    // Keep an outgoing transition snapshot at its original resolution until
    // it expires. The compositor resamples it, without recapturing a new scene.
}
void GpuScene::renderCard(gpu::TextureHandle texture,Vec4 bounds,float opacity){
    if(!texture||!std::isfinite(opacity)||opacity<0||opacity>1)throw std::runtime_error("Invalid native card");
    for(auto v:bounds)if(!std::isfinite(v)||v<0||v>1)throw std::runtime_error("Invalid card bounds");
    if(bounds[0]>=bounds[2]||bounds[1]>=bounds[3])throw std::runtime_error("Empty card bounds");
    const CanvasSprite sprite{texture,bounds,{0,0,1,1},{1,1,1,opacity}};
    renderCanvas(std::span<const CanvasSprite>(&sprite,1));
}
void GpuScene::renderCanvas(std::span<const CanvasSprite> sprites,bool clearTarget){
    drawCanvas(sprites,clearTarget);
    auto& p=*impl;
    ++p.stats.frames;
    if(p.mailbox)p.mailbox->publish(p.device.Get(),p.context.Get(),p.color.Get());
}
void GpuScene::drawCanvas(std::span<const CanvasSprite> sprites,bool clearTarget){
    if(sprites.size()>1024)throw std::runtime_error("Native canvas sprite budget exceeded");
    for(const auto& sprite:sprites){
        if(!sprite.texture)throw std::runtime_error("Missing native canvas texture");
        for(auto v:sprite.bounds)if(!std::isfinite(v)||std::abs(v)>16)throw std::runtime_error("Invalid canvas bounds");
        for(auto v:sprite.uv)if(!std::isfinite(v)||v<0||v>1)throw std::runtime_error("Invalid canvas UV bounds");
        // Authored color modulation is /128, with saturation after texture
        // sampling. Alpha stays in the usual straight 0..1 interval.
        const auto validate=[](const Vec4& color){
            for(size_t i=0;i<4;++i)if(!std::isfinite(color[i])||color[i]<0||color[i]>(i==3?1.f:2.f))
                throw std::runtime_error("Invalid canvas tint");
        };
        validate(sprite.tint);if(sprite.rightTint)validate(*sprite.rightTint);if(sprite.bottomLeftTint)validate(*sprite.bottomLeftTint);
        if(sprite.bottomRightTint)validate(*sprite.bottomRightTint);
        for(auto v:sprite.edgeAlpha)if(!std::isfinite(v)||v<0||v>1)throw std::runtime_error("Invalid canvas alpha ramp");
        if(sprite.bounds[0]>=sprite.bounds[2]||sprite.bounds[1]>=sprite.bounds[3]||sprite.uv[0]>=sprite.uv[2]||sprite.uv[1]>=sprite.uv[3])throw std::runtime_error("Empty canvas sprite");
    }
    auto& p=*impl;auto* c=p.context.Get();
    const float clear[]{0,0,0,1};if(clearTarget)c->ClearRenderTargetView(p.target.Get(),clear);
    ID3D11RenderTargetView* target=p.target.Get();c->OMSetRenderTargets(1,&target,nullptr);
    c->OMSetBlendState(p.blend.Get(),nullptr,0xffffffff);c->OMSetDepthStencilState(p.screenDepth.Get(),0);c->RSSetState(p.raster.Get());
    D3D11_VIEWPORT viewport{0,0,float(p.width),float(p.height),0,1};c->RSSetViewports(1,&viewport);
    ID3D11Buffer* buffer=p.constants.Get();c->VSSetConstantBuffers(0,1,&buffer);c->PSSetConstantBuffers(0,1,&buffer);
    ID3D11SamplerState* sampler=p.cardSampler.Get();c->PSSetSamplers(0,1,&sampler);
    c->PSSetSamplers(1,1,&sampler);
    c->IASetInputLayout(nullptr);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(p.cardVs.Get(),nullptr,0);c->PSSetShader(p.ps.Get(),nullptr,0);
    for(const auto& sprite:sprites){const auto& texture=sprite.texture;const auto& bounds=sprite.bounds;
    auto found=std::find_if(p.cards.begin(),p.cards.end(),[&](const auto& entry){return entry.asset==texture;});
    if(found==p.cards.end()){
        const auto& image=texture->image;D3D11_TEXTURE2D_DESC td{};td.Width=image.width;td.Height=image.height;
        td.MipLevels=td.ArraySize=1;td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.SampleDesc.Count=1;
        td.Usage=D3D11_USAGE_IMMUTABLE;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{};init.pSysMem=image.pixels.data();init.SysMemPitch=image.width*4;
        ComPtr<ID3D11Texture2D> resource;hr(p.device->CreateTexture2D(&td,&init,&resource),"Upload native startup card");
        Impl::CardGpu card{texture,{}};hr(p.device->CreateShaderResourceView(resource.Get(),nullptr,&card.texture),"Startup-card SRV");
        p.cards.push_back(std::move(card));found=p.cards.end()-1;++p.stats.textureUploads;
    }
    Constants data{};data.wvp._11=bounds[0];data.wvp._12=bounds[1];data.wvp._13=bounds[2];data.wvp._14=bounds[3];
    data.wvp._21=sprite.edgeAlpha[0];data.wvp._22=sprite.edgeAlpha[1];
    const auto& right=sprite.rightTint?*sprite.rightTint:sprite.tint;
    data.wvp._31=right[0];data.wvp._32=right[1];data.wvp._33=right[2];data.wvp._34=right[3];
    const auto& bottom=sprite.bottomLeftTint?*sprite.bottomLeftTint:sprite.tint;
    data.wvp._41=bottom[0];data.wvp._42=bottom[1];data.wvp._43=bottom[2];data.wvp._44=bottom[3];
    const auto& lowerRight=sprite.bottomRightTint?*sprite.bottomRightTint:right;
    // Cards always have textureSize.x=0 (no 3D mip filter). Use the four
    // free card constants rather than growing the per-draw world buffer.
    data.wvp._23=lowerRight[0];data.wvp._24=lowerRight[1];data.textureSize[1]=lowerRight[2];data.textureSize[3]=lowerRight[3];
    data.tint=sprite.tint;data.textureSize[2]=texture->alphaScale;data.uvOffsetPrecision=sprite.uv;
    if(sprite.reverseDiagonal)data.textureSize[0]=-1.f;
    D3D11_MAPPED_SUBRESOURCE mapped{};hr(c->Map(p.constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Update startup fade");
    std::memcpy(mapped.pData,&data,sizeof(data));c->Unmap(p.constants.Get(),0);
    ID3D11ShaderResourceView* view=found->texture.Get();c->PSSetShaderResources(0,1,&view);
    c->Draw(6,0);++p.stats.cardDraws;
    }
}
void GpuScene::render(const Frame &frame,size_t camera,const ParticleSystem::PoseProvider &poses,ScreenEffects *effects,const ShadowFrame* shadows,uint32_t lensEffects,bool deferPresentation,const ActorInset* inset,std::optional<double> effectClock){
    if(inset){
        const auto& b=inset->bounds;
        if(!(inset->opacity>=0&&inset->opacity<=1)||inset->selected.size()!=frame.nodes.size()||!(b[0]>=0&&b[0]<b[2]&&b[2]<=1&&b[1]>=0&&b[1]<b[3]&&b[3]<=1)||
            !std::all_of(inset->viewProjection.begin(),inset->viewProjection.end(),[](float v){return std::isfinite(v);}))
            throw std::runtime_error("Invalid native inset view");
    }
    if(lensEffects>7)throw std::runtime_error("Invalid native lens effects");
    if(!frame.geometryOpacity.empty()&&(frame.geometryOpacity.size()!=frame.nodes.size()||
        std::any_of(frame.geometryOpacity.begin(),frame.geometryOpacity.end(),[](float a){return !std::isfinite(a)||a<0||a>1;})))
        throw std::runtime_error("Invalid native camera-dependent geometry opacity");
    const auto geometryOpacity=[&](size_t node){return frame.geometryOpacity.empty()?1.f:frame.geometryOpacity.at(node);};
    auto &p=*impl;auto *c=p.context.Get();
    const auto matrices=cameraMatrices(p.scene,frame,camera,p.authoredLens?640.f:float(p.width),p.authoredLens?448.f:float(p.height),layout_);
    const auto view=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(matrices.view.data()));
    const auto projection=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(matrices.projection.data()));
    const auto vp=view*projection;
    const auto overlayMatrices=sourceOverlayCameraMatrices(float(p.width),float(p.height),layout_);
    const auto overlayView=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(overlayMatrices.view.data()));
    const auto overlayVp=overlayView*XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(overlayMatrices.projection.data()));
    const bool usesOverlayCamera=std::any_of(p.scene.nodes.begin(),p.scene.nodes.end(),[](const Node& node){return node.cameraSpace!=0;});
    const float worldDepthMin=usesOverlayCamera?SourceWorldMinDepth:0.f;
    const float seconds=frame.ticks/p.scene.ticksPerSecond;
    if(!frame.animationTicks.empty()&&!poses&&!p.scene.emitters.empty())throw std::runtime_error("Actor-driven particles require animation history");
    p.particles->advance(frame.ticks,poses);const auto &births=p.particles->births();
    if(!births.empty()){
        // Only newly born/reused slots change. Existing particle coefficients,
        // sprite tables, textures and geometry remain resident across frames.
        ID3D11ShaderResourceView *unbound=nullptr;c->VSSetShaderResources(1,1,&unbound);c->VSSetShaderResources(4,1,&unbound);
        for(auto slot:p.particles->changed()){
            D3D11_BOX region{UINT(slot*sizeof(ParticleBirth)),0,0,UINT((slot+1)*sizeof(ParticleBirth)),1,1};
            c->UpdateSubresource(p.particleBuffer.Get(),0,&region,&births[slot],0,0);p.stats.particleSpawnBytes+=sizeof(ParticleBirth);
            if(p.trailBuffer){region.left=UINT(slot*sizeof(ParticleTrailBirth));region.right=UINT((slot+1)*sizeof(ParticleTrailBirth));
                c->UpdateSubresource(p.trailBuffer.Get(),0,&region,&p.particles->trails()[slot],0,0);p.stats.particleSpawnBytes+=sizeof(ParticleTrailBirth);}
        }
        p.stats.particleBirths=p.particles->emitted();
        ID3D11Buffer *buffer=p.particleConstants.Get();c->VSSetConstantBuffers(1,1,&buffer);
        ID3D11ShaderResourceView *resources[]={p.particleView.Get(),p.spriteView.Get()};c->VSSetShaderResources(1,2,resources);
        ID3D11ShaderResourceView *trail=p.trailView.Get();c->VSSetShaderResources(4,1,&trail);
    }
    const auto insetVp=inset?XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(inset->viewProjection.data())):XMMatrixIdentity();
    constexpr uint32_t portraitCamera=2;
    uint32_t particleCamera=UINT32_MAX;
    const auto bindParticleCamera=[&](uint32_t space){
        if(space==particleCamera)return;
        const bool portrait=space==portraitCamera;
        ParticleConstants data{};XMStoreFloat4x4(&data.vp,portrait?insetVp:space?overlayVp:vp);
        // The first two rows of inverse VP point along the inset's screen
        // axes even for its asymmetric frustum. Remove the projection scale
        // so the same world-size smoke particle can face either camera.
        auto basis=XMMatrixInverse(nullptr,portrait?insetVp:space?overlayView:view);
        if(portrait){
            basis.r[0]=XMVector3Normalize(basis.r[0]);
            basis.r[1]=XMVector3Normalize(basis.r[1]);
        }
        XMFLOAT4X4 inverse;XMStoreFloat4x4(&inverse,basis);
        data.right={inverse._11,inverse._12,inverse._13,0};data.up={inverse._21,inverse._22,inverse._23,0};data.clock={seconds,0,0,0};
        D3D11_MAPPED_SUBRESOURCE mapped{};hr(c->Map(p.particleConstants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Update native particle camera/clock");
        std::memcpy(mapped.pData,&data,sizeof(data));c->Unmap(p.particleConstants.Get(),0);particleCamera=space;
    };
    const auto& bg=frame.environmentColour;
    const float clear[4]={bg[0],bg[1],bg[2],1};c->ClearRenderTargetView(p.target.Get(),clear);c->ClearDepthStencilView(p.depthView.Get(),D3D11_CLEAR_DEPTH,1,0);
    ID3D11RenderTargetView *target=p.target.Get();c->OMSetRenderTargets(1,&target,p.depthView.Get());
    c->OMSetBlendState(p.blend.Get(),nullptr,0xffffffff);c->OMSetDepthStencilState(p.depthState.Get(),0);c->RSSetState(p.raster.Get());
    D3D11_VIEWPORT viewport{0,0,float(p.width),float(p.height),0,1};c->RSSetViewports(1,&viewport);
    c->IASetInputLayout(p.layout.Get());c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(p.vs.Get(),nullptr,0);c->PSSetShader(p.ps.Get(),nullptr,0);
    ID3D11Buffer *cb=p.constants.Get();c->VSSetConstantBuffers(0,1,&cb);c->PSSetConstantBuffers(0,1,&cb);
    ID3D11SamplerState *sampler=p.sampler.Get();c->PSSetSamplers(0,1,&sampler);
    auto* filteredSampler=p.remastered?p.remasterSampler.Get():sampler;
    c->PSSetSamplers(1,1,&filteredSampler);
    std::vector<std::pair<float,size_t>> order,portraitOrder;
    const auto submit=[&](size_t entry,size_t owner,FXMVECTOR position){
        const bool overlay=p.scene.nodes[owner].cameraSpace!=0;
        const auto center=XMVector3TransformCoord(position,overlay?overlayView:view);
        order.emplace_back(-XMVectorGetZ(center),entry);
        // Selection is by scene node, not by particle birth slot. A
        // borrowed actor can be behind the main camera while speaking.
        if(inset&&!overlay&&inset->selected[owner])
            portraitOrder.emplace_back(XMVectorGetW(XMVector4Transform(position,insetVp)),entry);
    };
    for(size_t i=0;i<frame.nodes.size();++i){const auto &n=p.scene.nodes[i];const auto &pose=frame.nodes[i];
        if(n.mesh<0||!pose.visible||pose.color[3]<=0||geometryOpacity(i)<=0)continue;
        if(shadows&&std::find(shadows->owners.begin(),shadows->owners.end(),i)!=shadows->owners.end())continue;
        submit(i,i,XMVectorSet(pose.world[12],pose.world[13],pose.world[14],1));
    }
    for(size_t i=0;i<births.size();++i){const auto &birth=births[i];const auto &group=p.particleGroups[p.particles->owners()[i]];const auto &pose=frame.nodes[group.node];
        if(!pose.visible||pose.color[3]<=0||seconds<birth.positionTime[3]||seconds>=birth.positionTime[3]+birth.velocityLife[3])continue;
        // CPU uses only a representative center for native translucent depth
        // ordering, not source packet order. A trail uses its strip midpoint;
        // all actual vertices, UVs, spin, scale and fading stay on the GPU.
        const auto state=evaluateParticle(birth,seconds);
        auto position=state.position;
        if(group.trail){const auto strip=evaluateParticleTrail(birth,p.particles->trails()[i],seconds);
            for(size_t k=0;k<3;++k)position[k]=(strip.head[k]+strip.tail[k])*.5f;}
        submit(frame.nodes.size()+i,group.node,XMVectorSet(position[0],position[1],position[2],1));
    }
    const size_t shadowBase=frame.nodes.size()+births.size();
    if(shadows)for(size_t i=0;i<shadows->draws.size();++i)order.emplace_back(shadows->draws[i].opacity,shadowBase+i);
    const auto drawableOwner=[&](size_t entry)->size_t{
        return entry<frame.nodes.size()?entry:p.particleGroups[p.particles->owners()[entry-frame.nodes.size()]].node;
    };
    const auto cameraSpace=[&](size_t entry)->uint32_t{
        return entry>=shadowBase?0:p.scene.nodes[drawableOwner(entry)].cameraSpace;
    };
    const auto rank=[&](size_t node){if(node>=shadowBase)return 1;
        if(p.scene.nodes[drawableOwner(node)].lateTranslucent)return 3;
        if(node>=frame.nodes.size())return 2;
        const auto& mesh=p.scene.meshes[p.scene.nodes[node].mesh];
        return geometryOpacity(node)>=1&&mesh.material.depthWrite&&mesh.material.blend==Blend::Opaque&&
            std::all_of(mesh.submeshes.begin(),mesh.submeshes.end(),[](const auto& group){return !group.blend||*group.blend==Blend::Opaque;})?0:2;};
    const auto depthOrder=[&](auto a,auto b){
        const auto ca=cameraSpace(a.second),cb=cameraSpace(b.second);
        if(ca!=cb)return ca<cb;
        // Class 12 admits meshes and emitters in node order. Stable sorting
        // preserves the birth-slot order of particles within each owner.
        if(ca)return drawableOwner(a.second)<drawableOwner(b.second);
        const auto x=rank(a.second),y=rank(b.second);return x!=y?x<y:a.first>b.first;};
    std::stable_sort(order.begin(),order.end(),depthOrder);
    if(inset)std::stable_sort(portraitOrder.begin(),portraitOrder.end(),depthOrder);
    // Use the same depth test, draw order, texture alpha and blend factors as
    // the surface. An opaque foreground polygon also erases the light behind it.
    const bool glow=p.glowGain>0&&std::any_of(order.begin(),order.end(),[&](const auto& item){
        const auto i=item.second;
        return i<shadowBase&&cameraSpace(i)==0&&(i>=frame.nodes.size()||p.scene.nodes[i].effectSurface);
    });
    if(glow){
        for(auto& slot:p.glowBuffers)if(!slot.target){
            D3D11_TEXTURE2D_DESC desc{};p.color->GetDesc(&desc);
            desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
            ComPtr<ID3D11Texture2D> texture;
            hr(p.device->CreateTexture2D(&desc,nullptr,&texture),"Effect light buffer");
            hr(p.device->CreateShaderResourceView(texture.Get(),nullptr,&slot.view),"Effect light SRV");
            hr(p.device->CreateRenderTargetView(texture.Get(),nullptr,&slot.target),"Effect light RTV");
        }
        const float dark[4]{};c->ClearRenderTargetView(p.glowBuffers[0].target.Get(),dark);
    }
    bool shadowMaskStarted=false;
    const auto drawGuests=[&](bool shade){
        for(const auto& pose:p.poses){
            if(shade&&pose.shadows.empty())continue;
            const auto& g=p.guests[pose.mesh];
            c->IASetInputLayout(p.skinLayout.Get());c->VSSetShader(p.skinVs.Get(),nullptr,0);
            ID3D11Buffer* vb[]={g.vertices.Get(),g.weights.Get()};
            const UINT stride[]={sizeof(Vertex),sizeof(Influence)},offsets[]={0,0};
            c->IASetVertexBuffers(0,2,vb,stride,offsets);c->IASetIndexBuffer(g.indices.Get(),DXGI_FORMAT_R32_UINT,0);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            hr(c->Map(p.skinConstants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Update guest skin");
            const auto bytes=pose.joints.size()*sizeof(Matrix);
            std::memcpy(mapped.pData,pose.joints.data(),bytes);c->Unmap(p.skinConstants.Get(),0);
            ID3D11Buffer* buffer=p.skinConstants.Get();c->VSSetConstantBuffers(2,1,&buffer);
            ID3D11ShaderResourceView* atlas=g.atlas.Get();c->PSSetShaderResources(0,1,&atlas);
            p.stats.skinPaletteBytes+=bytes;
            c->RSSetState(shade?p.shadowRaster.Get():p.raster.Get());
            c->OMSetBlendState(shade?p.blend.Get():p.materialBlends.at(size_t(g.blend)).Get(),nullptr,0xffffffff);
            c->OMSetDepthStencilState(shade?p.shadowDepth.Get():p.writeDepth.Get(),0);
            if(shade&&!shadowMaskStarted){
                c->ClearDepthStencilView(p.depthView.Get(),D3D11_CLEAR_STENCIL,1,0);shadowMaskStarted=true;
            }
            for(size_t j=0;j<(shade?pose.shadows.size():1);++j){
                Constants data{};data.textureSize={float(g.width),float(g.height),1,shade?-1.f:p.remastered?1.f:0.f};
                data.tint={frame.ambient[0],frame.ambient[1],frame.ambient[2],1};
                if(shade){
                    const auto& shadow=pose.shadows[j];
                    XMStoreFloat4x4(&data.wvp,XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(shadow.projection.data()))*vp);
                    data.tint={0,0,0,shadow.opacity};
                }else XMStoreFloat4x4(&data.wvp,vp);
                hr(c->Map(p.constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Guest field transform");
                std::memcpy(mapped.pData,&data,sizeof(data));c->Unmap(p.constants.Get(),0);
                c->DrawIndexed(g.count,0,0);++p.stats.draws;++p.stats.skinDraws;p.stats.triangles+=g.count/3;
            }
        }
    };
    const auto drawLayer=[&](uint32_t layer,bool insetPass=false){
    // Original cameras occupy disjoint depth bands. Keep their ordinary
    // homogeneous near/far clipping and material depth tests/writes intact.
    viewport.MinDepth=insetPass?0.f:layer?SourceOverlayMinDepth:worldDepthMin;
    viewport.MaxDepth=layer?SourceOverlayMaxDepth:1.f;c->RSSetViewports(1,&viewport);
    const bool emit=glow&&!layer&&!insetPass;
    ID3D11RenderTargetView* outputs[]{target,p.glowBuffers[0].target.Get()};
    c->OMSetRenderTargets(emit?2:1,outputs,p.depthView.Get());
    c->PSSetShader(emit?p.emissivePs.Get():p.ps.Get(),nullptr,0);c->PSSetSamplers(0,1,&sampler);
    bool guestShadows=!layer&&!insetPass&&!p.poses.empty();
    if(guestShadows)drawGuests(false);
    for(const auto &[distance,entry]:insetPass?portraitOrder:order){
        if(cameraSpace(entry)!=layer)continue;
        if(guestShadows&&rank(entry)>0){drawGuests(true);guestShadows=false;}
        const auto* shadow=shadows&&entry>=shadowBase?&shadows->draws.at(entry-shadowBase):nullptr;
        const size_t i=shadow?shadow->node:entry;
        if(!insetPass&&inset&&inset->portraitOnly&&inset->selected[shadow?i:drawableOwner(entry)])continue;
        c->RSSetState(shadow?p.shadowRaster.Get():p.raster.Get());
        if(!shadow&&i>=frame.nodes.size()){
            const size_t index=i-frame.nodes.size();const auto &group=p.particleGroups[p.particles->owners()[index]];
            // A trail can cross the eye plane while its center/head is behind
            // it. Preserve source per-vertex clipping instead of dropping the
            // entire strip. Existing planar billboard rejection is unchanged.
            if(!group.trail&&distance<=0)continue;
            if(!layer&&!insetPass&&!group.trail&&group.blend==Blend::Add&&group.unlit&&
                distance<matrices.nearPlane&&p.scene.nodes[group.node].name.starts_with("Map/")){
                if(distance<1)continue;
                c->RSSetState(p.nearLightRaster.Get());
            }
            bindParticleCamera(insetPass?portraitCamera:layer);
            Constants data{};data.tint=frame.nodes[group.node].color;
            if(!group.unlit)for(size_t k=0;k<3;++k)data.tint[k]*=frame.ambient[k];
            data.textureSize={0,0,group.alphaScale,float(index)};
            data.uvOffsetPrecision={group.emission[0],group.emission[1],group.emission[2],1};
            D3D11_MAPPED_SUBRESOURCE mapped{};hr(c->Map(p.constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Update particle tint");
            std::memcpy(mapped.pData,&data,sizeof(data));c->Unmap(p.constants.Get(),0);
            c->IASetInputLayout(nullptr);c->VSSetShader(group.trail?p.trailShader.Get():p.particleShader.Get(),nullptr,0);
            c->OMSetBlendState(group.blend==Blend::Alpha?p.blend.Get():p.materialBlends[size_t(group.blend)].Get(),nullptr,0xffffffff);
            c->OMSetDepthStencilState(p.depthState.Get(),0);
            ID3D11ShaderResourceView *texture=group.texture.Get();c->PSSetShaderResources(0,1,&texture);
            c->DrawInstanced(6,1,0,0);++p.stats.draws;p.stats.triangles+=2;++p.stats.particleDraws;if(layer)++p.stats.cameraOverlayDraws;continue;
        }
        const auto &n=p.scene.nodes[i];const auto &pose=frame.nodes[i];const auto &mesh=p.meshes[n.mesh];
        const auto &source=p.scene.meshes[n.mesh];const bool skinned=!source.bones.empty();
        const bool morphed=!source.morphs.empty();
        c->IASetInputLayout(skinned?p.skinLayout.Get():p.layout.Get());
        c->VSSetShader(morphed?(skinned?p.skinMorphVs.Get():p.morphVs.Get()):(skinned?p.skinVs.Get():p.vs.Get()),nullptr,0);
        if(morphed){
            if(frame.morphWeights.size()!=p.scene.nodes.size())throw std::runtime_error("Missing GPU morph weights");
            MorphConstants weights;weights.info={uint32_t(source.morphs.size()),uint32_t(source.vertices.size()),0,0};
            for(size_t j=0;j<source.morphs.size();++j){const auto& shape=source.morphs[j];const auto weight=frame.morphWeights[shape.node];
                if(!std::isfinite(weight))throw std::runtime_error("Nonfinite GPU morph weight");
                weights.weights[j/4][j%4]=std::clamp(weight,shape.minimum,shape.maximum);}
            D3D11_MAPPED_SUBRESOURCE mapped{};hr(c->Map(p.morphConstants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Update native morph weights");
            std::memcpy(mapped.pData,&weights,sizeof(weights));c->Unmap(p.morphConstants.Get(),0);
            ID3D11Buffer* buffer=p.morphConstants.Get();c->VSSetConstantBuffers(3,1,&buffer);
            ID3D11ShaderResourceView* resource=mesh.morphView.Get();c->VSSetShaderResources(3,1,&resource);
            p.stats.morphWeightBytes+=sizeof(weights);++p.stats.morphDraws;
        }
        const auto selectedVp=insetPass?insetVp:layer?overlayVp:vp;
        const auto transform=shadow?XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(shadow->projection.data()))*selectedVp:selectedVp;
        Constants data{};XMStoreFloat4x4(&data.wvp,skinned?transform:XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(pose.world.data()))*transform);
        if(skinned){const auto palette=skinPalette(source,frame,n.meshSource,i);D3D11_MAPPED_SUBRESOURCE mapped{};
            hr(c->Map(p.skinConstants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Update native joint palette");
            const size_t bytes=palette.size()*sizeof(Matrix);std::memcpy(mapped.pData,palette.data(),bytes);c->Unmap(p.skinConstants.Get(),0);
            ID3D11Buffer *buffer=p.skinConstants.Get();c->VSSetConstantBuffers(2,1,&buffer);p.stats.skinPaletteBytes+=bytes;++p.stats.skinDraws;}
        const auto &material=p.scene.meshes[n.mesh].material;
        auto* faceRaster=p.raster.Get();
        if(!shadow&&material.cullBack){
            const auto world=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(pose.world.data()));
            const bool mirrored=(XMVectorGetX(XMMatrixDeterminant(world))<0)!=material.reverseWinding;
            faceRaster=mirrored?p.mirroredBackRaster.Get():p.backRaster.Get();
        }
        c->OMSetBlendState(p.materialBlends.at(size_t(material.blend)).Get(),nullptr,0xffffffff);
        c->OMSetDepthStencilState(material.depthWrite?p.writeDepth.Get():p.depthState.Get(),0);
        data.tint=pose.color;data.tint[3]*=geometryOpacity(i);
        if(material.lighting==Lighting::Ambient)for(size_t k=0;k<3;++k)data.tint[k]*=frame.ambient[k];
        if(material.uvOffsetEnabled)data.uvOffsetPrecision={pose.uvOffset[0],pose.uvOffset[1],material.uvFractionBits?4096.0f:0.0f,0};
        if(shadow){data.tint={0,0,0,shadow->opacity};data.uvOffsetPrecision={0,0,0,1};
            // Strongest coverage first: overlapping lights/casters must not
            // repeatedly darken the same receiver into solid black.
            if(!shadowMaskStarted){c->ClearDepthStencilView(p.depthView.Get(),D3D11_CLEAR_STENCIL,1,0);shadowMaskStarted=true;}}
        UINT stride=sizeof(Vertex),offset=0;ID3D11Buffer *vertex=mesh.vertex.Get();c->IASetVertexBuffers(0,1,&vertex,&stride,&offset);
        if(skinned){stride=sizeof(Influence);vertex=mesh.influences.Get();c->IASetVertexBuffers(1,1,&vertex,&stride,&offset);}
        c->IASetIndexBuffer(mesh.index.Get(),DXGI_FORMAT_R32_UINT,0);
        size_t groupIndex=mesh.firstGroup;
        for(size_t draw=0;draw<mesh.groups.size();++draw){
            const auto& group=mesh.groups[groupIndex];
            if(!shadow&&material.cullBack)c->RSSetState(cullSurface(material,group.sides,group.cutout)?faceRaster:p.raster.Get());
            if(++groupIndex==mesh.groups.size())groupIndex=0;
            if(!shadow)data.uvOffsetPrecision=material.uvOffsetEnabled&&group.uvOffsetEnabled.value_or(true)?Vec4{pose.uvOffset[0],pose.uvOffset[1],material.uvFractionBits?4096.f:0.f,0}:Vec4{};
            const auto authoredBlend=group.blend.value_or(material.blend);
            data.uvOffsetPrecision[3]=!shadow&&n.effectSurface&&authoredBlend!=Blend::Subtract?1.f:0.f;
            if(!shadow&&authoredBlend==Blend::Brighten)data.uvOffsetPrecision[3]=-1.f;
            // FSS layer opacity (307dd0 -> mode2 -> 20b980) promotes an
            // originally opaque template to source-alpha blending. It does
            // not disable the authored Z write; restoring1 restores Opaque.
            const auto blend=geometryOpacity(i)<1&&authoredBlend==Blend::Opaque?Blend::Alpha:authoredBlend;
            c->OMSetBlendState(p.materialBlends.at(size_t(blend)).Get(),nullptr,0xffffffff);
            c->OMSetDepthStencilState(material.depthWrite&&(!group.blend||authoredBlend==Blend::Opaque)?p.writeDepth.Get():p.depthState.Get(),0);
            if(shadow){c->OMSetBlendState(p.blend.Get(),nullptr,0xffffffff);c->OMSetDepthStencilState(p.shadowDepth.Get(),0);}
            const auto alternate=p.activePalettes.find(i);
            const auto* variant=alternate==p.activePalettes.end()?nullptr:alternate->second[&group-mesh.groups.data()];
            const bool filtered=!variant&&p.remastered&&group.filtered&&!layer&&!shadow&&!n.effectSurface&&
                (authoredBlend==Blend::Opaque||authoredBlend==Blend::Alpha);
            data.textureSize={float(variant?variant->w:group.w),float(variant?variant->h:group.h),
                variant?variant->alpha:group.alphaScale,shadow?-1.f:filtered?1.f:0.f};
            D3D11_MAPPED_SUBRESOURCE mapped{};hr(c->Map(p.constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Update native transform/material");
            std::memcpy(mapped.pData,&data,sizeof(data));c->Unmap(p.constants.Get(),0);
            ID3D11ShaderResourceView *texture=variant?variant->texture.Get():filtered?group.filtered.Get():group.texture.Get();c->PSSetShaderResources(0,1,&texture);
            if(filtered)++p.stats.remasteredDraws;
            c->DrawIndexed(group.indices,group.firstIndex,0);++p.stats.draws;p.stats.triangles+=group.indices/3;if(layer)++p.stats.cameraOverlayDraws;
        }
    }
    if(guestShadows)drawGuests(true);
    };
    // Paint only the exposed wings behind the world. Draw first so even
    // smoke, glass and foliage that don't write depth composite over it.
    if(layout_.logicalWidth()>640.f)for(const auto& a:p.aprons){
        if(!frame.nodes[a.root].visible)continue;
        const auto& group=p.meshes[p.scene.nodes[a.node].mesh].groups.at(a.group);
        const auto& eye=frame.nodes[camera].world;
        Constants data{};
        auto axes=view;axes.r[3]=XMVectorSet(0,0,0,1);
        XMStoreFloat4x4(&data.wvp,XMMatrixInverse(nullptr,axes*projection));
        data.tint={frame.ambient[0],frame.ambient[1],frame.ambient[2],layout_.scaleX()};
        data.textureSize={float(p.width),float(p.height),a.u,a.v};
        data.uvOffsetPrecision=a.wall?Vec4{0,0,0,1}:
            Vec4{eye[12]/a.units,eye[14]/a.units,std::max(a.height-eye[13],a.units)/a.units,0};
        D3D11_MAPPED_SUBRESOURCE mapped{};
        hr(c->Map(p.constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Terrain parameters");
        std::memcpy(mapped.pData,&data,sizeof(data));c->Unmap(p.constants.Get(),0);
        c->OMSetRenderTargets(1,&target,p.depthView.Get());
        c->OMSetDepthStencilState(p.screenDepth.Get(),0);
        c->OMSetBlendState(p.materialBlends[size_t(Blend::Opaque)].Get(),nullptr,0xffffffff);
        c->RSSetState(p.raster.Get());c->IASetInputLayout(nullptr);
        c->VSSetShader(p.screenVs.Get(),nullptr,0);c->PSSetShader(p.groundPs.Get(),nullptr,0);
        auto* input=group.texture.Get();c->PSSetShaderResources(0,1,&input);
        c->Draw(3,0);++p.stats.draws;
        break;
    }
    drawLayer(0);
    if(glow){
        c->IASetInputLayout(nullptr);c->VSSetShader(p.screenVs.Get(),nullptr,0);c->PSSetShader(p.glowPs.Get(),nullptr,0);
        c->OMSetDepthStencilState(p.screenDepth.Get(),0);c->RSSetState(p.raster.Get());
        auto* clamp=p.cardSampler.Get();c->PSSetSamplers(0,1,&clamp);
        for(unsigned axis=0;axis<2;++axis){
            auto* output=axis?target:p.glowBuffers[1].target.Get();c->OMSetRenderTargets(1,&output,nullptr);
            c->OMSetBlendState(p.materialBlends[size_t(axis?Blend::Add:Blend::Opaque)].Get(),nullptr,0xffffffff);
            Constants data{};data.textureSize={float(p.width),float(p.height),p.glowRadius/layout_.logicalWidth(),axis?p.glowGain:1.f};
            data.uvOffsetPrecision[0]=float(axis);
            D3D11_MAPPED_SUBRESOURCE mapped{};hr(c->Map(p.constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Effect diffusion parameters");
            std::memcpy(mapped.pData,&data,sizeof(data));c->Unmap(p.constants.Get(),0);
            auto* input=p.glowBuffers[axis].view.Get();c->PSSetShaderResources(0,1,&input);c->Draw(3,0);
            ID3D11ShaderResourceView* empty=nullptr;c->PSSetShaderResources(0,1,&empty);
        }
        c->PSSetSamplers(0,1,&sampler);
    }
    if(lensEffects&1){
        float focus=frame.cameraFocus.empty()?0:frame.cameraFocus.at(camera);
        if(lensEffects&4){const auto& a=frame.nodes[camera].world;const auto& b=frame.nodes.at(p.scene.nodes[camera].cameraTarget).world;
            focus=std::sqrt((a[12]-b[12])*(a[12]-b[12])+(a[13]-b[13])*(a[13]-b[13])+(a[14]-b[14])*(a[14]-b[14]));}
        if(focus>0){
            if(!p.lensColor){D3D11_TEXTURE2D_DESC d{};p.color->GetDesc(&d);d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                hr(p.device->CreateTexture2D(&d,nullptr,&p.lensColor),"Native lens color");
                hr(p.device->CreateShaderResourceView(p.lensColor.Get(),nullptr,&p.lensColorView),"Native lens color SRV");}
            c->OMSetRenderTargets(0,nullptr,nullptr);c->CopyResource(p.lensColor.Get(),p.color.Get());
            c->OMSetRenderTargets(1,&target,nullptr);
            Constants data{};const auto& lens=p.scene.nodes[camera];
            data.tint={matrices.nearPlane,lens.farPlane,focus,frame.cameraAperture.empty()?1:frame.cameraAperture.at(camera)};
            data.textureSize={float(p.width),float(p.height),(lensEffects&2)?1.f:0.f,float(p.width)/layout_.logicalWidth()};
            data.uvOffsetPrecision={p.remastered?1.f:0.f,0,worldDepthMin,1.f-worldDepthMin};
            D3D11_MAPPED_SUBRESOURCE mapped{};hr(c->Map(p.constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Native lens parameters");
            std::memcpy(mapped.pData,&data,sizeof(data));c->Unmap(p.constants.Get(),0);
            ID3D11ShaderResourceView* resources[]{p.lensColorView.Get(),p.depthResource.Get()};c->PSSetShaderResources(0,2,resources);
            c->IASetInputLayout(nullptr);c->VSSetShader(p.screenVs.Get(),nullptr,0);c->PSSetShader(p.lensPs.Get(),nullptr,0);
            c->OMSetDepthStencilState(p.screenDepth.Get(),0);c->OMSetBlendState(p.materialBlends[size_t(Blend::Opaque)].Get(),nullptr,0xffffffff);
            c->RSSetState(p.raster.Get());ID3D11SamplerState* clamp=p.cardSampler.Get();c->PSSetSamplers(0,1,&clamp);
            if(p.sourceOpticalLens){
                const float fov=frame.cameraFov.empty()?lens.fov:frame.cameraFov.at(camera);
                const float focal=1.75f/std::tan(fov*.5f);
                if(!std::isfinite(focal)||focal<=0||!std::isfinite(data.tint[3])||data.tint[3]<=0||focus<=focal)
                    throw std::runtime_error("Unsupported source optical lens parameters");
                if(!p.opticalLensTemp){D3D11_TEXTURE2D_DESC d{};p.color->GetDesc(&d);d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
                    hr(p.device->CreateTexture2D(&d,nullptr,&p.opticalLensTemp),"Native optical lens intermediate");
                    hr(p.device->CreateShaderResourceView(p.opticalLensTemp.Get(),nullptr,&p.opticalLensTempView),"Native optical lens intermediate SRV");
                    hr(p.device->CreateRenderTargetView(p.opticalLensTemp.Get(),nullptr,&p.opticalLensTempTarget),"Native optical lens intermediate RTV");}
                c->PSSetShader(p.remastered?p.remasteredLensPs.Get():p.opticalLensPs.Get(),nullptr,0);
                ID3D11ShaderResourceView* original=p.lensColorView.Get();c->PSSetShaderResources(4,1,&original);
                for(unsigned axis=0;axis<2;++axis){
                    ID3D11ShaderResourceView* empty=nullptr;c->PSSetShaderResources(0,1,&empty);
                    auto* output=axis?p.target.Get():p.opticalLensTempTarget.Get();c->OMSetRenderTargets(1,&output,nullptr);
                    auto* input=axis?p.opticalLensTempView.Get():p.lensColorView.Get();c->PSSetShaderResources(0,1,&input);
                    data.uvOffsetPrecision={focal,float(axis),worldDepthMin,1.f-worldDepthMin};
                    hr(c->Map(p.constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Native optical lens parameters");
                    std::memcpy(mapped.pData,&data,sizeof(data));c->Unmap(p.constants.Get(),0);c->Draw(3,0);++p.stats.sourceLensPasses;
                }
                ID3D11ShaderResourceView* empty=nullptr;c->PSSetShaderResources(4,1,&empty);
            }else c->Draw(3,0);
            ID3D11ShaderResourceView* empty[2]{};c->PSSetShaderResources(0,2,empty);c->PSSetSamplers(0,1,&sampler);
        }
    }
    if(std::any_of(order.begin(),order.end(),[&](const auto& entry){return cameraSpace(entry.second)!=0;}))drawLayer(1);
    if(inset){
        // This is not a presentation boundary. Publish once all UI is complete.
        if(!inset->backdrop.empty())drawCanvas(inset->backdrop,false);
        // The main pass and all consumers of its depth have finished. Only
        // redraw the speaker's skinned meshes and equipped props, clipped by
        // the small viewport. Preserve scene color behind the silhouette.
        const auto b=inset->bounds;
        viewport={b[0]*p.width,b[1]*p.height,(b[2]-b[0])*p.width,(b[3]-b[1])*p.height,0,1};
        // Blend the completed silhouette, never the individual layers of
        // hair, eyes and armor. Only save the inset rectangle during a fade.
        D3D11_BOX box{};
        if(inset->opacity<1){
            box={UINT(b[0]*p.width),UINT(b[1]*p.height),0,UINT(std::ceil(b[2]*p.width)),UINT(std::ceil(b[3]*p.height)),1};
            D3D11_TEXTURE2D_DESC d{};
            if(p.insetBackground)p.insetBackground->GetDesc(&d);
            if(d.Width<box.right-box.left||d.Height<box.bottom-box.top){
                p.color->GetDesc(&d);d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                d.Width=box.right-box.left;d.Height=box.bottom-box.top;
                hr(p.device->CreateTexture2D(&d,nullptr,p.insetBackground.ReleaseAndGetAddressOf()),"Inset fade background");
                hr(p.device->CreateShaderResourceView(p.insetBackground.Get(),nullptr,p.insetBackgroundView.ReleaseAndGetAddressOf()),"Inset fade view");
            }
            c->OMSetRenderTargets(0,nullptr,nullptr);
            c->CopySubresourceRegion(p.insetBackground.Get(),0,0,0,0,p.color.Get(),0,&box);++p.stats.screenCopies;
        }
        c->ClearDepthStencilView(p.depthView.Get(),D3D11_CLEAR_DEPTH,1,0);
        drawLayer(0,true);
        if(inset->opacity<1){
            Constants data{};data.tint={1,1,1,1-inset->opacity};
            data.textureSize={-1,0,float(box.left),float(box.top)};
            D3D11_MAPPED_SUBRESOURCE mapped{};hr(c->Map(p.constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Inset fade weight");
            std::memcpy(mapped.pData,&data,sizeof(data));c->Unmap(p.constants.Get(),0);
            c->IASetInputLayout(nullptr);c->VSSetShader(p.screenVs.Get(),nullptr,0);c->PSSetShader(p.screenPs.Get(),nullptr,0);
            c->RSSetState(p.raster.Get());c->OMSetDepthStencilState(p.screenDepth.Get(),0);
            c->OMSetBlendState(p.blend.Get(),nullptr,0xffffffff);
            auto* view=p.insetBackgroundView.Get();c->PSSetShaderResources(0,1,&view);
            c->Draw(3,0);++p.stats.screenDraws;
            view=nullptr;c->PSSetShaderResources(0,1,&view);
        }
        viewport={0,0,float(p.width),float(p.height),0,1};
    }
    viewport.MinDepth=0;viewport.MaxDepth=1;c->RSSetViewports(1,&viewport);
    const double screenTime=effectClock.value_or(frame.ticks);
    auto screen=effects?effects->frame(screenTime):ScreenEffectFrame{};
    if(screen.frameWeight==1)p.blendSequence=0;
    if(effects){
        const auto drawScreen=[&](Vec4 tint,ID3D11ShaderResourceView *texture){
            Constants data{};data.tint=tint;data.textureSize={texture?float(p.width):0.f,float(p.height),0,0};
            D3D11_MAPPED_SUBRESOURCE mapped{};hr(c->Map(p.constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Update native screen effect");
            std::memcpy(mapped.pData,&data,sizeof(data));c->Unmap(p.constants.Get(),0);
            c->IASetInputLayout(nullptr);c->VSSetShader(p.screenVs.Get(),nullptr,0);c->PSSetShader(p.screenPs.Get(),nullptr,0);
            c->RSSetState(p.raster.Get());c->OMSetDepthStencilState(p.screenDepth.Get(),0);c->PSSetShaderResources(0,1,&texture);
            c->OMSetBlendState(p.blend.Get(),nullptr,0xffffffff);
            ID3D11SamplerState* clamp=p.cardSampler.Get();c->PSSetSamplers(0,1,&clamp);
            c->Draw(3,0);++p.stats.screenDraws;
            ID3D11ShaderResourceView *unbound=nullptr;c->PSSetShaderResources(0,1,&unbound);c->PSSetSamplers(0,1,&sampler);
        };
        const auto saveScreen=[&](ComPtr<ID3D11Texture2D>& image,ComPtr<ID3D11ShaderResourceView>& view){
            if(image){D3D11_TEXTURE2D_DESC d{};image->GetDesc(&d);
                if(d.Width!=p.width||d.Height!=p.height){view.Reset();image.Reset();}}
            if(!image){D3D11_TEXTURE2D_DESC d{};p.color->GetDesc(&d);d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                hr(p.device->CreateTexture2D(&d,nullptr,&image),"Native screen history");
                hr(p.device->CreateShaderResourceView(image.Get(),nullptr,&view),"Native screen history SRV");}
            ID3D11ShaderResourceView *unbound=nullptr;c->PSSetShaderResources(0,1,&unbound);c->OMSetRenderTargets(0,nullptr,nullptr);
            c->CopyResource(image.Get(),p.color.Get());++p.stats.screenCopies;
            c->OMSetRenderTargets(1,&target,nullptr);
        };
        // Rolling scene composite. Keep dialogue, fades and transition images
        // out of history. 127b78..127b98 and 128610..12863c convert the
        // authored current-frame coefficient to an integer alpha (128 = 1).
        // Integrate in source ticks, not monitor refreshes; a repeated frame
        // must present the same result, not accumulate a second time.
        if(screen.frameWeight<1){
            const bool continuing=p.blendSequence==screen.blendSequence&&frame.ticks>=p.historyTick;
            if(continuing){
                const float current=std::floor(screen.frameWeight*128.f)/128.f;
                const float retained=std::pow(1.f-current,frame.ticks-p.historyTick);
                drawScreen({1,1,1,retained},p.historyView.Get());
            }
            if(!continuing||frame.ticks>p.historyTick){
                saveScreen(p.history,p.historyView);
                p.blendSequence=screen.blendSequence;p.historyTick=frame.ticks;
            }
        }
        if(screen.capture){
            // Snapshot the outgoing native scene including any fade. This is
            // independent of the live blend history, also wholly GPU-resident.
            if(screen.overlay[3]>0)drawScreen(screen.overlay,nullptr);
            saveScreen(p.snapshot,p.snapshotView);p.snapshotId=screen.transition;
            effects->captured(screen.transition,screenTime);screen=effects->frame(screenTime);
        }
        if(screen.snapshotOpacity>0){
            if(!p.snapshotView||p.snapshotId!=screen.transition)throw std::runtime_error("Native transition has no matching GPU snapshot");
            drawScreen({1,1,1,screen.snapshotOpacity},p.snapshotView.Get());
        }
        if(screen.overlay[3]>0)drawScreen(screen.overlay,nullptr);
    }
    ++p.stats.frames;
    if(!deferPresentation&&p.mailbox)p.mailbox->publish(p.device.Get(),c,p.color.Get());
}
void GpuScene::retainScene(GpuScene& source){
    auto& src=*source.impl;auto& dst=*impl;
    src.context->OMSetRenderTargets(0,nullptr,nullptr);
    // While the battle device is preparing, animate from the field's
    // immutable snapshot. Transfer its original pixels, never the zoom
    // already composited into the presentation buffer.
    ComPtr<ID3D11Resource> original;
    if(&src!=&dst&&src.outgoing)src.outgoing->GetResource(&original);
    D3D11_TEXTURE2D_DESC desc{};src.color->GetDesc(&desc);
    if(original){
        ComPtr<ID3D11Texture2D> saved;
        hr(original.As(&saved),"Read transition dimensions");
        saved->GetDesc(&desc);desc.MipLevels=1;
    }
    ComPtr<ID3D11Texture2D> local;
    if(&src==&dst)local=src.color;
    else{
        auto* surface=original?original.Get():src.color.Get();
        desc.MiscFlags=D3D11_RESOURCE_MISC_SHARED;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> image;
        ComPtr<IDXGIResource> shared;
        HANDLE handle=nullptr;
        if(SUCCEEDED(src.device->CreateTexture2D(&desc,nullptr,&image))&&
           SUCCEEDED(image.As(&shared))&&SUCCEEDED(shared->GetSharedHandle(&handle))&&handle&&
           SUCCEEDED(dst.device->OpenSharedResource(handle,IID_PPV_ARGS(&local)))){
            src.context->CopySubresourceRegion(image.Get(),0,0,0,0,surface,0,nullptr);
            ++src.stats.screenCopies;
            source.wait();
        }else{
            // Some device pairs (notably independent software adapters)
            // cannot exchange shared surfaces. Bridge mip zero once at
            // handoff, never per frame, retaining the original dimensions.
            auto stage=desc;
            stage.MiscFlags=stage.BindFlags=0;
            stage.Usage=D3D11_USAGE_STAGING;stage.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> bridge;
            hr(src.device->CreateTexture2D(&stage,nullptr,&bridge),"Create transition bridge");
            src.context->CopySubresourceRegion(bridge.Get(),0,0,0,0,surface,0,nullptr);
            D3D11_MAPPED_SUBRESOURCE read{};
            hr(src.context->Map(bridge.Get(),0,D3D11_MAP_READ,0,&read),"Read transition bridge");
            ++src.stats.readbacks;
            D3D11_SUBRESOURCE_DATA upload{read.pData,read.RowPitch,0};
            desc.MiscFlags=0;
            const auto result=dst.device->CreateTexture2D(&desc,&upload,&local);
            src.context->Unmap(bridge.Get(),0);
            hr(result,"Upload transition bridge");
        }
        src.outgoing.Reset();
    }
    dst.outgoing.Reset();
    // The sweep integrates a long line in the source image. Build a local
    // pyramid once so the spacing between taps doesn't create repeated edges.
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
    desc.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;desc.MipLevels=0;
    ComPtr<ID3D11Texture2D> pyramid;
    hr(dst.device->CreateTexture2D(&desc,nullptr,&pyramid),"Create transition pyramid");
    dst.context->CopySubresourceRegion(pyramid.Get(),0,0,0,0,local.Get(),0,nullptr);
    hr(dst.device->CreateShaderResourceView(pyramid.Get(),nullptr,&dst.outgoing),"Bind outgoing scene");
    dst.context->GenerateMips(dst.outgoing.Get());
    if(!dst.radialPs){
        const auto code=compile(dst.shaderPath,"psSceneZoom","ps_5_0");
        hr(dst.device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&dst.radialPs),"Scene zoom shader");
    }
}
void GpuScene::radialTransition(float tick,float build,float hold,float dissolve,float angle,float closeTick){
    auto& p=*impl;
    if(!p.outgoing)return;
    const float close=std::max(build,closeTick);
    if(tick>=close){p.outgoing.Reset();return;}
    const float phase=std::clamp((tick-15.f)/(build-15.f),0.f,1.f);
    // Keep the final still legible before the incoming rail. The reveal
    // precedes the second cue by ~8 ticks; the rail is clear by that cue.
    // Only exposure waits on the close latch, not the outgoing zoom.
    const float reveal=std::max(build,close-dissolve*.5f);
    const float release=std::clamp((tick-(build-hold*.25f))/hold,0.f,1.f);
    const float fade=std::clamp((tick-reveal)/std::max(1.f,dissolve*.5f),0.f,1.f);
    const float residual=tick<reveal?1.f:std::lerp(56.f,0.f,fade)/128.f;
    compositeBackdrop({float(p.width),float(p.height),phase,release},
                      {std::cos(angle),std::sin(angle),std::clamp(tick/15.f,0.f,1.f),residual},true);
}
void GpuScene::softenBackdrop(float amount){
    if(amount<=0)return;
    auto& p=*impl;
    if(!p.backdropPs){
        const auto code=compile(p.shaderPath,"psBackdrop","ps_5_0");
        hr(p.device->CreatePixelShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&p.backdropPs),"Backdrop shader");
    }
    if(!p.backdrop){
        D3D11_TEXTURE2D_DESC d{};p.color->GetDesc(&d);
        d.MipLevels=0;d.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        hr(p.device->CreateTexture2D(&d,nullptr,&p.backdrop),"Backdrop pyramid");
        hr(p.device->CreateShaderResourceView(p.backdrop.Get(),nullptr,&p.backdropView),"Backdrop SRV");
    }
    p.context->OMSetRenderTargets(0,nullptr,nullptr);
    p.context->CopySubresourceRegion(p.backdrop.Get(),0,0,0,0,p.color.Get(),0,nullptr);
    p.context->GenerateMips(p.backdropView.Get());
    compositeBackdrop({float(p.width),float(p.height),std::clamp(amount,0.f,1.f),0},{},false);
}
void GpuScene::compositeBackdrop(Vec4 size,Vec4 tint,bool transition){
    auto& p=*impl;
    Constants data{};data.textureSize=size;data.tint=tint;
    auto* c=p.context.Get();
    D3D11_MAPPED_SUBRESOURCE mapped{};hr(c->Map(p.constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Scene zoom constants");
    std::memcpy(mapped.pData,&data,sizeof(data));c->Unmap(p.constants.Get(),0);
    auto* buffer=p.constants.Get();c->PSSetConstantBuffers(0,1,&buffer);
    auto* target=p.target.Get();c->OMSetRenderTargets(1,&target,nullptr);
    auto* sampler=transition?p.sampler.Get():p.cardSampler.Get();c->PSSetSamplers(0,1,&sampler);
    auto* view=transition?p.outgoing.Get():p.backdropView.Get();c->PSSetShaderResources(0,1,&view);
    c->OMSetDepthStencilState(p.screenDepth.Get(),0);c->OMSetBlendState(p.blend.Get(),nullptr,0xffffffff);
    c->RSSetState(p.raster.Get());D3D11_VIEWPORT vp{0,0,float(p.width),float(p.height),0,1};c->RSSetViewports(1,&vp);
    c->IASetInputLayout(nullptr);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(p.screenVs.Get(),nullptr,0);c->PSSetShader(transition?p.radialPs.Get():p.backdropPs.Get(),nullptr,0);c->Draw(3,0);
    view=nullptr;c->PSSetShaderResources(0,1,&view);++p.stats.screenDraws;
}
void GpuScene::wait(){
    auto &p=*impl;D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};ComPtr<ID3D11Query> done;hr(p.device->CreateQuery(&q,&done),"Scene completion query");
    p.context->End(done.Get());p.context->Flush();const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(true){auto result=p.context->GetData(done.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH);hr(result,"Wait scene GPU");if(result==S_OK)break;
        if(std::chrono::steady_clock::now()>deadline)throw std::runtime_error("Native scene GPU completion timeout");std::this_thread::sleep_for(std::chrono::milliseconds(1));}
}
gpu::Image GpuScene::capture(){
    auto &p=*impl;if(!p.staging){D3D11_TEXTURE2D_DESC d{};p.color->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;hr(p.device->CreateTexture2D(&d,nullptr,&p.staging),"Diagnostic scene staging");}
    p.context->CopyResource(p.staging.Get(),p.color.Get());wait();D3D11_MAPPED_SUBRESOURCE mapped{};hr(p.context->Map(p.staging.Get(),0,D3D11_MAP_READ,0,&mapped),"Read diagnostic scene");
    gpu::Image image{p.width,p.height,std::vector<uint32_t>(size_t(p.width)*p.height)};
    for(uint32_t y=0;y<p.height;++y)std::memcpy(image.pixels.data()+size_t(y)*p.width,static_cast<const char*>(mapped.pData)+size_t(y)*mapped.RowPitch,p.width*4);
    p.context->Unmap(p.staging.Get(),0);++p.stats.readbacks;return image;
}
const Statistics &GpuScene::statistics()const{return impl->stats;}
const std::string &GpuScene::adapter()const{return impl->adapterName;}
}
