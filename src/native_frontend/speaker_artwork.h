#pragma once
#include "native_menu.h"
#include "dialogue_window.h"
#include <optional>
namespace radiata::frontend {
class SpeakerArtwork {
public:
    enum class Frame { Full, Cinematic };
    SpeakerArtwork(const BitmapFont& font,const gpu::TextureAssets& textures,Frame frame=Frame::Full);
    void append(std::vector<scene::CanvasSprite>& out,const scene::SpeakerWindows& windows,const scene::SpeakerNames& names)const;
    void appendLine(std::vector<scene::CanvasSprite>& out,const scene::DialogueLayout& page,std::string_view visible,
                    std::optional<uint64_t> promptAge)const;
private:
    const BitmapFont& font_;
    gpu::TextureHandle strip_,outline_,corner_,symbols_;
    float safeInset_;
    void ink(std::vector<scene::CanvasSprite>& out,size_t start)const;
};
}
