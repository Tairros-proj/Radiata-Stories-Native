#pragma once
#include "menu_input.h"
#include "cutscene_skip.h"
#include "gpu_scene.h"
#include "dialogue_layout.h"
#include <array>
#include <filesystem>
#include <map>
#include <set>
#include <string>

namespace radiata::frontend {
// Portable user preferences, separate from the asset profiles.
struct GameSettings {
    std::array<int,9> values{0,1,1,1,0,0,0,1,0};
    // Exact UTF-8 basenames, never paths. These are preferences, not load requests.
    std::set<std::string> enabledMods;
    static size_t field(const std::string& name);
    static GameSettings load(const std::filesystem::path& path);
    void save(const std::filesystem::path& path)const;
    int get(const std::string& name)const{return values.at(field(name));}
    bool set(const std::string& name,int value);
};
struct NativeMenuRow {
    std::string label,description,action,target;
    MenuRect bounds;int value=0;
};
struct NativeMenuPage {std::string id,title;std::vector<NativeMenuRow> rows;};
enum class MenuExit {None,Title};
struct MenuResult {bool move=false,confirm=false,changed=false;MenuExit exit=MenuExit::None;};
// The same page/stack/input handler is usable for settings and later menus.
// Screen content and actions are data, not one bespoke input loop per page.
class NativeMenu {
public:
    NativeMenu(const std::filesystem::path& definition,GameSettings settings,std::filesystem::path modsFolder={});
    void open(const std::string& id);
    void openSetting(const std::string& id);
    MenuResult input(uint32_t pressed,const MenuActions& pointer);
    void layout(MenuPointer& pointer)const;
    const NativeMenuPage& page()const{return pages.at(current);}
    uint32_t focused()const{return focus;}
    const GameSettings& settings()const{return preferences;}
    bool selected(const NativeMenuRow& row)const;
    bool isSettings()const;
    unsigned tab()const;
    std::string valueLabel(const NativeMenuRow& row)const;
    static constexpr unsigned tabCount=3;
    static MenuRect tabBounds(unsigned i){return {52+180.f*i,74,228+180.f*i,109};}
    static MenuRect arrowBounds(const NativeMenuRow& row,bool next){
        const float x=next?549.f:333.f;
        return {x,row.bounds.top,x+34,row.bounds.bottom};
    }
    uint64_t context()const{return generation;}
private:
    std::map<std::string,NativeMenuPage> pages;
    std::vector<std::pair<std::string,uint32_t>> stack;
    std::string current;uint32_t focus=0;uint64_t generation=10000;
    GameSettings preferences;
    std::filesystem::path modsFolder_;
    std::vector<std::string> archives_;
    size_t archivePage_=0;
    void addPcSettings();
    void refreshMods();
    void showMods(size_t index);
    void switchTab(unsigned index);
    void enter(const std::string& id);
    MenuResult back();
};
class BitmapFont {
public:
    BitmapFont(const std::filesystem::path& definition,const gpu::TextureAssets& textures);
    static void outline(std::vector<scene::CanvasSprite>& out,size_t first,const gpu::TextureHandle& atlas,
                        const gpu::TextureHandle& symbols={});
    void append(std::vector<scene::CanvasSprite>& out,const std::string& text,float x,float y,float scale,float width,scene::Vec4 tint)const;
    std::string archiveLabel(const std::string& text,float width,float scale)const;
    // Authored subtitles have independent glyph rectangles and byte reveal
    // endpoints. They must not inherit menu wrapping or approximate scaling.
    void appendLayout(std::vector<scene::CanvasSprite>& out,const scene::DialogueLayout& page,std::string_view visible,
                      const gpu::TextureHandle& symbols={})const;
    std::vector<scene::DialogueGlyph> typeset(const std::string& text,uint32_t widthQ12,uint32_t heightQ12)const;
    void appendPositioned(std::vector<scene::CanvasSprite>& out,std::span<const scene::DialogueGlyph> glyphs,float x,float y,scene::Vec4 color)const;
private:
    struct Glyph {float advance;scene::Vec4 uv;};
    std::map<unsigned,Glyph> glyphs;
    gpu::TextureHandle texture;
};
class NativeMenuArtwork {
    friend class DebugMenu;
    friend class FormationMenu;
public:
    NativeMenuArtwork(const std::filesystem::path& font,const gpu::TextureAssets& textures);
    std::vector<scene::CanvasSprite> sprites(const NativeMenu& menu,bool inField=false)const;
    std::vector<scene::CanvasSprite> confirmation(const CutsceneSkip& menu,std::string_view update={})const;
    std::vector<scene::CanvasSprite> choice(const std::array<std::string,2>&,unsigned selected)const;
    std::vector<scene::CanvasSprite> installation(unsigned verifiedPercent)const;
    static MenuRect choiceBounds(unsigned i){return {184,175+46.f*i,456,221+46.f*i};}
private:
    BitmapFont font;
    gpu::TextureHandle paper,feather,solid,settingsPaper,settingsShadow;
};
}
