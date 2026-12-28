#pragma once
#include "asset_profiles.h"
#include "field_save.h"
#include "field_bag.h"
#include "field_panel.h"
#include "field_gear.h"
#include "healing.h"
#include "road_conditions.h"
#include "native_menu.h"
#include <chrono>
#include <memory>

namespace radiata::frontend {
// Stats and inventory are read from a suspended field snapshot. Explicit
// changes (e.g. reading a new contact) are sent back as individual events.
class FieldMenu {
    friend class FieldStore;
public:
    enum Page {Closed,Root,MemberSelect,Status,Items,Settings,Friends,Biography,Detail,
               GearList,GearSlot,ComboList,ItemAction,ItemTarget,ItemConfirm,ItemRecovery,DiscardCount,DiscardConfirm};
    struct Result {
        int sound=-1;
        bool load=false,changed=false;
        unsigned readContact=0,item=0,actor=0;
        unsigned gearSlot=0,gearItem=0; // One-based slot, zero item unequips.
        FieldGear::Chain combo;
        BagRemoval discard;
    };
    FieldMenu(const AssetProfiles&,const gpu::TextureAssets&,NativeMenu&,const NativeMenuArtwork&,const paf::Panel&);
    static void seedItems(const AssetProfiles&,FieldProgress&);
    static std::map<unsigned,std::string> picturedItems(const AssetProfiles&);
    static std::map<unsigned,unsigned> itemCounts(const AssetProfiles&,const FieldSave&);
    static unsigned equippedCount(const AssetProfiles&,const FieldSave&,unsigned id);
    // Only the next non-battle Items page consumes the request.
    void highlightItem(unsigned id){highlight_=id;}
    void open(FieldSave state,bool battle=false);
    void close();
    bool active()const{return page_!=Closed;}
    Page page()const{return page_;}
    MenuScroll::Lane scrolling(uint32_t held)const{
        switch(page_){
        case Items:case GearList:return MenuScroll::list(held,index_,rows_.size(),first_,8);
        case ComboList:return MenuScroll::list(held,index_,rows_.size());
        case Friends:return MenuScroll::list(held,contact_,book_.size());
        case Closed:case Detail:case Biography:case ItemRecovery:return MenuScroll::Off;
        default:return MenuScroll::Row;
        }
    }
    const std::string& command()const{return commands_.at(focus_).label;}
    const HealingCatalog& medicine()const{return medicine_;}
    const FieldGear& gear()const{return gear_;}
    unsigned selectedItem()const{return index_<rows_.size()?rows_[index_]:0;}
    void layout(MenuPointer&)const;
    Result input(uint32_t pressed,const MenuActions&);
    std::vector<scene::CanvasSprite> sprites()const;
private:
    using Clock=std::chrono::steady_clock;
    using Slot=paf::Slot;
    using Canvas=std::vector<scene::CanvasSprite>;
    struct Command {
        std::string label;
        unsigned enabled=0;
        std::array<Slot,5> layers;
        float weight=0;
    };
    FieldGear::Chain moves_;
    struct Member;
    void refreshCombo(Member& r);
    FieldGear::Chain candidate(unsigned row)const;
    bool permitted(unsigned row)const;
    Result editCombo(uint32_t pressed,const MenuActions&);
    void comboList(Canvas&,float age)const;
    gpu::TextureHandle swingAtlas_;
    struct Member {
        unsigned actor,level,hp,maxHp,volty,xpLeft,skill,rank,xp=0;
        std::string name,ability;
        std::array<unsigned,4> stats;
        std::array<unsigned,4> gear{};
        unsigned capacity=0;
        bool voltyTab=true;
        gpu::TextureHandle portrait;
        std::vector<std::pair<unsigned,std::string>> combo;
        std::array<unsigned,5> swingGlyphs{};
        unsigned oldHp=0;
    };
    struct Item {
        unsigned category,tile,palette,heal,flags;
        std::string name,brief,description,pictureKey;
        gpu::TextureHandle icons;
    };
    // Only pin the active party and the currently open detail/biography.
    // Custom may replace each individual texture with an 8192px image.
    std::unique_ptr<gpu::TextureAssets> pictures_,portraits_,friendsArt_;
    gpu::TextureHandle picture_,biography_;
    std::map<unsigned,Item> database_;
    static std::map<unsigned,Item> readItems(const AssetProfiles&);
    std::map<unsigned,std::string> labels_;
    std::map<unsigned,unsigned> bag_;
    std::vector<std::pair<unsigned,unsigned>> starterItems_;
    std::set<unsigned> worn_;
    std::vector<unsigned> rows_;
    unsigned index_=0,first_=0,tab_=0,highlight_=0;
    bool important_=false;
    bool sorted_=false;
    bool inBattle_=false;
    unsigned heldItem_=0,answer_=0;
    unsigned action_=0,discardCount_=0,discardLimit_=0;
    bool canUse_=false;
    bool equippedRow(unsigned row)const;
    BagRemoval removal()const;
    void refreshRows();
    HealingCatalog medicine_;
    FieldGear gear_;
    unsigned gearSlot_=0;
    Result changeGear(unsigned slot,unsigned item);
    Result equip(uint32_t pressed,const MenuActions&);
    std::array<unsigned,1024> order_{};
    void readPanels(const std::string& prefix);
    void initItems();
    void filter();
    Result browse(uint32_t pressed,const MenuActions&);
    Result useItem(uint32_t pressed,const MenuActions&);
    void itemPrompt(Canvas&,float age)const;
    void refreshHealing();
    void icon(Canvas&,Slot,const Item&)const;
    struct Contact {
        unsigned actor=0,initial=0,status=0,alphabetical=0,racial=0;
        std::string name,race,gender,description,masked;
    };
    std::vector<Contact> book_;
    std::set<unsigned> biographies_;
    bool byRace_=true;
    unsigned contact_=0;
    void initFriends();
    void sortContacts();
    Result contacts(uint32_t pressed,const MenuActions&);
    void friends(Canvas&,float age)const;
    const AssetProfiles& assets_;
    BitmapFont font_;
    NativeMenu& settings_;
    const NativeMenuArtwork& artwork_;
    const paf::Panel& detail_;
    std::array<Slot,4> backdrop_;
    std::array<Command,6> commands_;
    std::array<std::array<float,3>,6> motion_;
    std::map<unsigned,paf::Panel> panels_;
    std::array<gpu::TextureHandle,12> hands_;
    gpu::TextureHandle digits_,slash_;
    std::vector<Member> base_,roster_;
    std::map<unsigned,RoadConditions> conditions_;
    FieldSave save_;
    Page page_=Closed;
    unsigned focus_=0,member_=0;
    Clock::time_point opened_,last_;
    void init();
    void select(int steps);
    bool available(const Command&)const;
    void enter(Page page);
    static void draw(Canvas&,Slot,float fill=1);
    void label(Canvas&,Slot,const std::string&,float width,float leading=28)const;
    void number(Canvas&,Slot,const std::string&)const;
    void root(Canvas&,float age)const;
    void hud(Canvas&,float age)const;
    void status(Canvas&,float age)const;
    void items(Canvas&,float age)const;
};
}
