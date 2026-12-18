#include "texture_assets.h"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <set>
#include <stdexcept>
#ifdef _WIN32
#include <Windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#endif

namespace radiata::gpu {
namespace {
constexpr uint64_t TextureBudget=512ull*1024*1024;
// Keep the apartment and WIC factory alive for one catalog, not one image.
// No COM objects escape to callers or cross a scene-preparation thread.
struct PngReader {
#ifdef _WIN32
    struct Com {HRESULT result=CoInitializeEx(nullptr,COINIT_MULTITHREADED);~Com(){if(SUCCEEDED(result))CoUninitialize();}} com;
    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
#endif
    Image operator()(const std::filesystem::path& path,uint64_t& bytes,bool metadataOnly=false){
#ifdef _WIN32
    using Microsoft::WRL::ComPtr;
    const auto check=[&](HRESULT code){if(FAILED(code))throw std::runtime_error("Cannot decode PNG: "+path.string());};
    if(FAILED(com.result)&&com.result!=RPC_E_CHANGED_MODE)check(com.result);
    if(!factory)check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    ComPtr<IWICBitmapDecoder> decoder;check(factory->CreateDecoderFromFilename(path.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder));
    GUID format{};check(decoder->GetContainerFormat(&format));if(format!=GUID_ContainerFormatPng)throw std::runtime_error("Texture must be a PNG: "+path.string());
    UINT frames=0;check(decoder->GetFrameCount(&frames));if(frames!=1)throw std::runtime_error("Texture must be a single image");
    ComPtr<IWICBitmapFrameDecode> frame;check(decoder->GetFrame(0,&frame));UINT w=0,h=0;check(frame->GetSize(&w,&h));
    const uint64_t size=uint64_t(w)*h*4;
    if(!w||!h||w>8192||h>8192||size>TextureBudget-bytes)throw std::runtime_error("PNG exceeds 8192px/512MiB texture budget: "+path.string());
    if(metadataOnly)return {w,h,{}};
    bytes+=size;ComPtr<IWICFormatConverter> converter;check(factory->CreateFormatConverter(&converter));
    // Straight alpha, no premultiplication, gamma adjustment, or color grading.
    check(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
    Image image{w,h,std::vector<uint32_t>(size_t(w)*h)};check(converter->CopyPixels(nullptr,w*4,UINT(size),reinterpret_cast<BYTE*>(image.pixels.data())));return image;
#else
    (void)bytes;throw std::runtime_error("PNG loading requires Windows Imaging Component: "+path.string());
#endif
    }
};
}
TextureAssets::TextureAssets(const std::filesystem::path &catalog,const Resolver& resolve,Storage storage){
    PngReader png;
    std::ifstream input(catalog);std::string magic;size_t count=0;
    if(!(input>>magic>>count)||(magic!="RADIATA_TEXTURES_V1"&&magic!="RADIATA_TEXTURES_V2")||count>2048)throw std::runtime_error("Invalid native texture catalog");
    count_=count;
    const bool images=magic=="RADIATA_TEXTURES_V2";
    const auto root=std::filesystem::canonical(catalog.parent_path());
    uint64_t bytes=0;std::set<std::string> ids;
    for(size_t i=0;i<count;++i){
        std::string id,file,originalAlpha;uint32_t w=0,h=0;
        // Ordinary GPU assets need not be powers of two (e.g. authored UI
        // crops). Legacy bitmask-wrap restrictions belong to batch validation.
        if(!(input>>id)||!ids.insert(id).second)throw std::runtime_error("Invalid native texture identifier");
        if(images){if(!(input>>std::quoted(file)>>originalAlpha)||(originalAlpha!="authored128"&&originalAlpha!="straight"))throw std::runtime_error("Invalid PNG texture record/alpha encoding");}
        else if(!(input>>w>>h>>file)||!w||!h||w>2048||h>2048)throw std::runtime_error("Invalid native texture record");
        const auto relative=std::filesystem::path(file);
        if(relative.empty()||relative.is_absolute()||relative.has_root_path())throw std::runtime_error("Absolute/empty native texture path");
        for(const auto &part:relative)if(part==".."||part==".")throw std::runtime_error("Unsafe native texture path");
        const auto source=resolve?resolve(relative):File{std::filesystem::canonical(root/relative),false};
        const auto& resolved=source.path;
        if(!resolve){auto rootIt=root.begin(),fileIt=resolved.begin();
            for(;rootIt!=root.end();++rootIt,++fileIt)if(fileIt==resolved.end()||*fileIt!=*rootIt)throw std::runtime_error("Native texture escapes asset root");}
        if(images){
            if(storage==Storage::Streamed){
                uint64_t probe=0;png(resolved,probe,true); // Validate before publishing a catalog, without decoding all overrides.
                sources.push_back({std::move(id),originalAlpha,source,{}});continue;
            }
            auto image=png(resolved,bytes);float alpha=1;
            if(source.restoreAuthoredAlpha&&originalAlpha=="authored128"){
                // Packaging expands the 129 authored alpha levels for normal
                // image editors. Invert exactly for Original/fallback assets,
                // keeping the accepted GPU blend results bit-for-bit intact.
                for(auto& pixel:image.pixels)pixel=(pixel&0xffffff)|((((pixel>>24)*128+127)/255)<<24);
                alpha=255.0f/128.0f;
            }
            assets.push_back({std::move(id),std::make_shared<const Texture>(std::move(image),alpha)});continue;
        }
        const uint64_t size=uint64_t(w)*h*4;bytes+=size;
        if(bytes>TextureBudget||std::filesystem::file_size(resolved)!=size)throw std::runtime_error("Native texture size/budget mismatch");
        Image image{w,h,std::vector<uint32_t>(size_t(w)*h)};
        std::ifstream pixels(resolved,std::ios::binary);
        if(!pixels.read(reinterpret_cast<char*>(image.pixels.data()),size))throw std::runtime_error("Cannot read native RGBA texture");
        assets.push_back({std::move(id),std::make_shared<const Texture>(std::move(image))});
    }
    std::string trailing;if(input>>trailing)throw std::runtime_error("Trailing native texture records");
}
void TextureAssets::append(TextureAssets part){
    if(!sources.empty()||!part.sources.empty()||count_+part.count_>4096)
        throw std::runtime_error("Invalid scene texture group");
    std::set<std::string> ids;
    for(const auto& a:assets)ids.insert(a.id);
    for(auto& a:part.assets){
        if(!ids.insert(a.id).second)throw std::runtime_error("Duplicate party texture "+a.id);
        assets.push_back(std::move(a));
    }
    count_=assets.size();
}
TextureHandle TextureAssets::match(const Image &image)const{
    for(const auto &asset:entries()){const auto &candidate=asset.texture->image;
        if(candidate.width==image.width&&candidate.height==image.height&&candidate.pixels==image.pixels)return asset.texture;}
    return {};
}
TextureHandle TextureAssets::find(std::string_view assetId)const{
    for(const auto &asset:assets)if(asset.id==assetId)return asset.texture;
    for(const auto& source:sources)if(source.id==assetId){
        if(auto cached=source.cached.lock())return cached;
        PngReader png;
        uint64_t bytes=0;const auto header=png(source.file.path,bytes,true);
        const uint64_t size=uint64_t(header.width)*header.height*4;
        // This is a live CPU working-set limit, not the sum of every texture
        // in a scene. Mesh/particle pixels are released after their GPU upload.
        if(size>4ull*1024*1024*1024-stats->liveBytes)throw std::runtime_error("Live texture pixels exceed 4 GiB; reduce simultaneously retained UI overrides");
#ifdef _WIN32
        MEMORYSTATUSEX memory{sizeof(memory)};
        if(GlobalMemoryStatusEx(&memory)&&memory.ullAvailPhys<size+512ull*1024*1024)
            throw std::runtime_error("Not enough available memory for texture: "+source.file.path.string());
#endif
        auto image=PngReader{}(source.file.path,bytes);float alpha=1;
        if(source.file.restoreAuthoredAlpha&&source.alpha=="authored128"){
            for(auto& pixel:image.pixels)pixel=(pixel&0xffffff)|((((pixel>>24)*128+127)/255)<<24);
            alpha=255.0f/128.0f;
        }
        auto state=stats;auto value=std::unique_ptr<const Texture>(new Texture(std::move(image),alpha));
        stats->liveBytes+=size;stats->peakBytes=std::max(stats->peakBytes,stats->liveBytes);++stats->decodes;
        TextureHandle result(value.release(),[state,size](const Texture* texture){delete texture;state->liveBytes-=size;});
        source.cached=result;return result;
    }
    return {};
}
const std::vector<TextureAssets::Asset>& TextureAssets::entries()const{
    // Explicit enumeration is used by offline verification, not the native
    // renderer. Preserve its strong-reference contract for legacy callers.
    for(const auto& source:sources)if(std::none_of(assets.begin(),assets.end(),[&](const auto& item){return item.id==source.id;}))
        assets.push_back({source.id,find(source.id)});
    return assets;
}
TextureHandle TextureVersions::acquire(Key key,std::span<const uint8_t> source,std::span<const uint32_t> palette,
    const std::function<Image()> &decode,const TextureAssets *assets){
    // Safe bounded bypass for unsupported large/dynamic resources.
    if(source.empty()||source.size()>524288||palette.size()>256){++builds;return std::make_shared<const Texture>(decode());}
    Entry *entry=nullptr;
    for(auto &candidate:entries)if(candidate.texture&&candidate.key==key){entry=&candidate;break;}
    if(entry&&std::equal(source.begin(),source.end(),entry->source.begin(),entry->source.end())&&
        std::equal(palette.begin(),palette.end(),entry->palette.begin(),entry->palette.end())){
        ++hits;entry->age=++age;return entry->texture;
    }
    auto image=decode();++builds;
    auto handle=assets?assets->match(image):TextureHandle{};
    if(handle)++assetMatches;else handle=std::make_shared<const Texture>(std::move(image));
    if(handle->image.pixels.size()>262144)return handle;
    if(!entry)entry=&*std::min_element(entries.begin(),entries.end(),[](const Entry &a,const Entry &b){return a.age<b.age;});
    // Build separately so allocation failure cannot poison the current entry.
    Entry replacement;replacement.key=key;replacement.source.assign(source.begin(),source.end());
    replacement.palette.assign(palette.begin(),palette.end());replacement.texture=handle;replacement.age=++age;
    *entry=std::move(replacement);return handle;
}
}
