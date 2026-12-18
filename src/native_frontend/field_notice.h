#pragma once
#include "native_menu.h"
#include <iosfwd>
#include <string_view>

namespace radiata::frontend {
class AssetProfiles;
// A help window contains whole lines of independently colored text and
// controller glyphs. Layout is fixed at load time on the 640x480 UI plane.
class FieldHelp {
public:
    void load(std::istream&,unsigned lineCount,const BitmapFont&,
              const gpu::TextureAssets& paper,const gpu::TextureAssets& icons);
    void append(std::vector<scene::CanvasSprite>&,double age)const;
private:
    std::vector<scene::CanvasSprite> sprites_;
};
// Resident notification skin. Events own inventory and the scene clock;
// opening/closing this layer never changes the player's bag or balance.
class FieldNotice {
public:
    void load(const AssetProfiles&);
    static constexpr uint32_t timeout(uint32_t){return 170;}
    static constexpr uint32_t closing(uint32_t){return 10;}
    void append(std::vector<scene::CanvasSprite>&,const BitmapFont&,std::string_view text,
                uint32_t item,double age)const;
    // 0..8: opening, 8..999: holding, 1000..1008: closing.
    void wallet(std::vector<scene::CanvasSprite>&,const BitmapFont&,uint32_t balance,double age)const;
private:
    struct Pose {float x,alpha;};
    struct Icon {uint32_t tile,palette;};
    struct Sheet {
        gpu::TextureHandle paper,shadow,coin,digits;
        std::vector<Pose> poses;
    };
    Sheet banner_,wallet_;
    std::array<gpu::TextureHandle,5> icons_;
    std::array<Icon,1024> items_{};
    void amount(std::vector<scene::CanvasSprite>&,std::string_view,float crestX,float centerY,float alpha)const;
    static Pose sample(const Sheet&,double age);
};
}
