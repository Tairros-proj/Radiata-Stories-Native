#pragma once
#include "debug_encounters.h"
#include "native_menu.h"
#include "story_routes.h"
#include "formation_menu.h"

namespace radiata::frontend {
class StoryScene;
// Party and tool edits are staged. Give Items updates the live field bag
// immediately. Practice battles and title drafts never write to a field.
class DebugMenu {
public:
    enum class Action {None,Close,Apply,Fight,Replay,Granted};
    enum class Page {Home,Fights,Party,Items,Scenes,Tools,Confirm};
    explicit DebugMenu(const AssetProfiles&,const StoryRoutes&);
    void open(const FieldSave* field);
    Action input(uint32_t pressed,const MenuActions&,StoryScene* live=nullptr);
    void layout(MenuPointer&)const;
    std::vector<scene::CanvasSprite> sprites(const NativeMenuArtwork&)const;
    const RoadEncounter& encounter()const{return fights_.entries().at(cursor_).encounter;}
    std::optional<FieldSave> battle()const{return fights_.prepare(cursor_,draft_);}
    const std::string& component()const{return scenes_.at(cursor_).second;}
    scene::CombatSetupState replayCast()const;
    void notify(std::string message){notice_=std::move(message);}
    bool commit(StoryScene&);
    const FieldSave& draft()const{return draft_;}
    Page page()const{return page_;}
    bool dirty()const{return dirty_;}
    unsigned cursor()const{return cursor_;}
    MenuScroll::Lane scrolling(uint32_t held)const{
        if(page_==Page::Party)return formation_.scrolling(held);
        return count()>pageSize()?MenuScroll::list(held,cursor_,count()):MenuScroll::Row;
    }
    unsigned seed()const{return seed_;}
    bool field()const{return field_;}
    unsigned lastGranted()const{return lastGranted_;}
private:
    struct Item {unsigned id;std::string name;};
    struct Row {std::string label,value;};
    unsigned pageSize()const{return page_==Page::Tools?8:7;}
    MenuRect bounds(unsigned row)const;
    unsigned count()const;
    Row row(unsigned)const;
    void show(Page,unsigned cursor=0);
    Action back();
    void applyTool(unsigned);
    Action adjust(StoryScene*,int delta);
    bool canEdit(const StoryScene&)const;
    std::string summary()const;
    const AssetProfiles& assets_;
    DebugEncounters fights_;
    FormationMenu formation_;
    std::vector<std::pair<std::string,std::string>> scenes_;
    std::vector<Item> items_;
    FieldSave draft_;
    std::map<unsigned,unsigned> counts_;
    unsigned lastGranted_=0;
    bool walletChanged_=false;
    bool field_=false,dirty_=false;
    Page page_=Page::Home;
    unsigned cursor_=0,parent_=0,batch_=1,seed_=31415;
    uint64_t context_=1ull<<54;
    std::string notice_;
};
}
