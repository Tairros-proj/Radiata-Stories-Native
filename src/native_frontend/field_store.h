#pragma once
#include "asset_profiles.h"
#include "field_save.h"
#include "field_gear.h"
#include "field_panel.h"
#include "native_menu.h"
#include <chrono>
#include <span>

namespace radiata::frontend {
// CTalk 0x240f: standalone original two-, three- and four-answer layouts.
// The calling script owns the response index and branching policy.
class FieldChoices {
public:
    FieldChoices(const AssetProfiles&,const gpu::TextureAssets&);
    std::vector<MenuItem> targets(unsigned count,bool mirrored=false)const;
    void append(std::vector<scene::CanvasSprite>& out,const BitmapFont& font,
                std::span<const std::string> labels,unsigned selected,float frame,bool mirrored=false)const;
private:
    struct Point {float x,y;};
    struct Track {
        int duration,px,py,w,h;
        struct Key {int time,u,v;};
        std::array<Key,4> keys;
    };
    std::array<std::array<std::array<Point,4>,3>,3> anchors_;
    std::array<Track,2> tracks_;
    gpu::TextureHandle sheet_;
};

// Field trades operate directly on the same bag used for loot and saves.
// 'open' borrows the current field until the customer leaves the shop.
class FieldStore {
public:
    FieldStore(const AssetProfiles&,const gpu::TextureAssets&);
    static void initialize(const AssetProfiles&,FieldProgress&);
    void open(FieldProgress&,uint32_t cue=29902,const FieldSave* snapshot=nullptr);
    bool active()const{return progress_!=nullptr;}
    bool showPortrait()const{return active()&&page_==Choice;}
    MenuScroll::Lane scrolling(uint32_t held)const{
        if(page_==List)return MenuScroll::list(held,selection_,rows_.size(),first_,visible);
        if(page_==Quantity){
            // 31af74/31b08c: Up adds, Down removes. Only fresh taps wrap.
            const bool up=held&PadButton::Up;
            if((up&&quantity_>=available(rows_.at(selection_)))||(!up&&quantity_<=1))return MenuScroll::Limit;
            return MenuScroll::Scroll;
        }
        return page_==Choice?MenuScroll::Row:MenuScroll::Off;
    }
    // 203:8 /364 and 203:5 /524 share all visible slots and motion.
    const paf::Panel& itemPanel()const{return panels_.at(364);}
    void layout(MenuPointer&)const;
    void input(uint32_t pressed,const MenuActions&);
    std::vector<scene::CanvasSprite> sprites()const;
private:
    struct Product {
        uint32_t buy,sell;
        std::string name,description;
        gpu::TextureHandle icons,picture;
        std::string pictureKey;
        unsigned tile=0;
    };
    struct Catalog {
        std::array<std::string,3> labels;
        std::map<uint32_t,uint32_t> grants;
        std::map<uint32_t,Product> items;
        std::map<uint32_t,std::vector<uint32_t>> stocks;
    };
    using Slot=paf::Slot;
    using Panel=paf::Panel;
    using Clock=std::chrono::steady_clock;
    enum Page {Choice,List,Quantity,Verify,Message,Inspect};
    static Catalog load(const AssetProfiles&);
    Catalog catalog_;
    const AssetProfiles& assets_;
    struct Rule {unsigned flags;};
    std::map<unsigned,Rule> rules_;
    std::map<unsigned,unsigned> stock_;
    std::unique_ptr<gpu::TextureAssets> detailArt_;
    gpu::TextureHandle inspected_;
    FieldGear gear_;
    BitmapFont font_;
    FieldChoices choices_;
    std::array<std::string,11> labels_;
    std::map<unsigned,Panel> panels_;
    Clock::time_point started_{},quantityStarted_{},promptStarted_{};
    FieldProgress* progress_=nullptr;
    uint32_t merchant_=0;
    std::vector<uint32_t> rows_;
    Page page_=Choice;
    int mode_=0,selection_=0,quantity_=1,answer_=0,first_=0;
    static constexpr int visible=8;
    void loadUI(const AssetProfiles&,const gpu::TextureAssets&);
    const Panel& list()const{return panels_.at(mode_==0?70:106);}
    float quantityOffset()const;
    void scroll();
    void refresh();
    uint32_t count(uint32_t id)const;
    uint32_t price(uint32_t id)const;
    int available(uint32_t id)const;
    void trade();
    std::vector<MenuItem> hitBoxes()const;
};
}
