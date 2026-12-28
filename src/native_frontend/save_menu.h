#pragma once
#include "field_save.h"
#include "field_labels.h"
#include "native_menu.h"
#include <chrono>

namespace radiata::frontend {
class AssetProfiles;
class SaveMenu {
public:
    enum Page { Closed,Flag,Sleep,Save,Load,Overwrite,Done,Error,Pause,Quit };
    enum Result { None,Resume,Rest,Restore,Title };
    SaveMenu(std::filesystem::path directory,const std::filesystem::path& font,const gpu::TextureAssets&,
             const AssetProfiles&);
    void open(Page page,FieldSave snapshot={});
    Result input(uint32_t pressed,const MenuActions&);
    void layout(MenuPointer&)const;
    std::vector<scene::CanvasSprite> sprites()const;
    bool active()const{return page_!=Closed;}
    bool fullPage()const{return page_==Load||page_==Save||page_==Done||page_==Overwrite||page_==Error;}
    Page page()const{return page_;}
    int selection()const{return cursor_;}
    MenuScroll::Lane scrolling(uint32_t held)const{
        if(page_==Save||page_==Load)return MenuScroll::list(held,cursor_,rows());
        return page_==Flag||page_==Pause?MenuScroll::Row:MenuScroll::Off;
    }
    const FieldSave& saved()const{return slots_.at(slot_).data;}
    const std::string& savedComponent()const{return locations_.component(saved().map);}
    const std::string& fieldComponent(uint32_t map)const{return locations_.component(map);}
    std::string highlightedComponent()const{
        if(page_!=Load||size_t(cursor_)>=slots_.size()||slots_[cursor_].status!=SaveSlot::Valid)return {};
        const auto it=locations_.components.find(slots_[cursor_].data.map);
        return it==locations_.components.end()?std::string{}:it->second;
    }
    void failed(){change(Error);}
private:
    FieldStorage storage_;
    FieldLabels locations_;
    BitmapFont font_;
    gpu::TextureHandle paper_,feather_;
    gpu::TextureHandle flagPaper_,flagShadow_,flagMark_,flagCursor_;
    std::chrono::steady_clock::time_point flagOpened_{};
    Page page_=Closed,mode_=Closed;
    int cursor_=0,slot_=0;
    FieldSave snapshot_;
    std::array<SaveSlot,FieldStorage::count> slots_{};
    void change(Page page,int cursor=0){page_=page;cursor_=cursor;}
    void write();
    int rows()const;
    std::vector<MenuItem> items()const;
};
}
