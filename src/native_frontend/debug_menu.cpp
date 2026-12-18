#include "debug_menu.h"
#include "field_menu.h"
#include "field_store.h"
#include "story_scene.h"
#include "gamepad.h"
#include <algorithm>
#include <format>

namespace radiata::frontend {
namespace {
constexpr unsigned prevButton=10000,nextButton=10001,backButton=10002,batchButton=10003;
constexpr MenuRect prevRect{307,323,388,352},nextRect{404,323,491,352},backRect{509,323,594,352},batchRect{59,323,243,352};
constexpr unsigned quantities[]={1,5,10,50,99};
unsigned wallet(const FieldSave& s){
    const auto it=s.progress.inventory.find(0);
    return it==s.progress.inventory.end()?0:it->second;
}
}
DebugMenu::DebugMenu(const AssetProfiles& assets,const StoryRoutes& routes):assets_(assets),formation_(assets){
    fights_.load(assets);
    for(auto& [id,name]:FieldMenu::picturedItems(assets)){
        for(auto pos=name.find("\xe2\x80\x99");pos!=std::string::npos;pos=name.find("\xe2\x80\x99"))
            name.replace(pos,3,"'");
        items_.push_back({id,name});
    }
    std::sort(items_.begin(),items_.end(),[](auto& a,auto& b){return std::tie(a.name,a.id)<std::tie(b.name,b.id);});
    for(size_t i=0;i<items_.size();){
        size_t end=i+1;
        while(end<items_.size()&&items_[i].name==items_[end].name)++end;
        if(end>i+1)for(auto j=i;j<end;++j)items_[j].name+=" #"+std::to_string(items_[j].id);
        i=end;
    }
    // Names are interface labels. Playback uses only verified route bindings.
    const std::map<std::string,std::string> names{
        {"precombat","Selection trials"},{"postcombat","After the duel"},
        {"trainee","Trainee quarters"},{"meeting","Meeting with Ganz"},
        {"departure","Leaving the castle"},{"escort","Lupus Gate"},
        {"arrival","Road arrival"},{"gate","At the gate"}};
    scenes_.emplace_back("Jack and Adele","opening");
    for(auto& [event,component]:routes.entries())
        if(auto it=names.find(component);it!=names.end())scenes_.emplace_back(it->second,component);
}
void DebugMenu::open(const FieldSave* field){
    field_=field!=nullptr;
    draft_=field?*field:FieldSave{};
    if(!field)draft_.companions={2,3,68};
    if(!fights_.ensureMember(draft_,1))throw std::runtime_error("Invalid debug leader");
    for(auto id:draft_.companions)if(!fights_.ensureMember(draft_,id))throw std::runtime_error("Unknown party member");
    counts_.clear();
    if(field_)counts_=FieldMenu::itemCounts(assets_,draft_);
    dirty_=walletChanged_=false;parent_=0;batch_=1;lastGranted_=0;
    show(Page::Home);
}
scene::CombatSetupState DebugMenu::replayCast()const{
    // Event commands can refer to former party members even when the
    // current roster is solo. Start from the extracted base records, not
    // the live save or an earlier replay's end state.
    FieldSave cast;
    if(!fights_.ensureMember(cast,1))throw std::runtime_error("Missing replay leader");
    for(const auto id:{2u,3u,68u})
        if(!fights_.ensureMember(cast,id))throw std::runtime_error("Missing replay participant");
    return std::move(cast.campaign);
}
void DebugMenu::show(Page page,unsigned cursor){
    page_=page;cursor_=cursor;notice_.clear();++context_;
    if(page==Page::Party){formation_.open(fights_,draft_);cursor_=formation_.cursor();}
}
unsigned DebugMenu::count()const{
    switch(page_){
        case Page::Home:return field_?7:6;
        case Page::Party:return unsigned(fights_.party().size());
        case Page::Fights:return unsigned(fights_.entries().size());
        case Page::Scenes:return unsigned(scenes_.size());
        case Page::Items:return unsigned(items_.size());
        case Page::Tools:return field_?8:4;
        case Page::Confirm:return 2;
    }
    return 0;
}
DebugMenu::Row DebugMenu::row(unsigned i)const{
    switch(page_){
    case Page::Home:
        switch(i){
        case 0:return {"Practice battle",std::to_string(fights_.entries().size())};
        case 1:return {"Party",std::to_string(1+draft_.companions.size())+" / 4"};
        case 2:return {"Give items",std::to_string(items_.size())};
        case 3:return {"Replay scene",std::to_string(scenes_.size())};
        case 4:return {"Tools",{}};
        case 5:if(field_)return {"Apply to field",dirty_?"Pending":"-"};
        }
        return {dirty_&&field_?"Discard pending edits":"Close",{}};
    case Page::Fights:return {fights_.entries()[i].label,{}};
    case Page::Scenes:return {scenes_[i].first,{}};
    case Page::Party:{
        const auto& [id,name]=*std::next(fights_.party().begin(),i);
        const auto& p=draft_.companions;
        return {name,std::find(p.begin(),p.end(),id)==p.end()?"Out":"In"};
    }
    case Page::Items:{
        const auto& it=items_[i];
        return {it.name,std::to_string(counts_.contains(it.id)?counts_.at(it.id):0)};
    }
    case Page::Tools:
        switch(i){
        case 0:return {"Restore party HP",{}};
        case 1:return {"Fill Volty",{}};
        case 2:return {"Add 1000 Dagol",{}};
        case 3:return {"Next battle seed",std::to_string(seed_)};
        case 4:return {"Advance one hour",{}};
        case 5:return {"Rewind one hour",{}};
        case 6:return {"Advance ten minutes",{}};
        default:return {"Unlock Jack's armor",FieldGear::armorOverride(draft_.progress)?"On":"Off"};
        }
    case Page::Confirm:return {i?"Apply changes":"Keep editing",{}};
    }
    return {};
}
std::string DebugMenu::summary()const{
    auto& c=draft_.progress.clock;
    return field_?std::format("Map {}   Day {}   {:02}:{:02}:{:02}   {}",draft_.map,c[0]+1,c[1],c[2],c[3],
                               draft_.progress.clockRunning()?"Running":"Stopped"):"Title practice   No save data";
}
void DebugMenu::applyTool(unsigned i){
    if(i==3){
        seed_=(seed_%99999)+1;
        notify("Seed changed for practice only.");
        return;
    }
    if(i==7&&field_){
        const bool enabled=!FieldGear::armorOverride(draft_.progress);
        FieldGear::setArmorOverride(draft_.progress,enabled);
        notify(enabled?"Armor unlock on. Choose Apply to field.":"Story armor rules on. Choose Apply to field.");
    }else if(i<2){
        for(auto& [id,s]:draft_.campaign.actors){
            if(id!=1&&std::find(draft_.companions.begin(),draft_.companions.end(),id)==draft_.companions.end())continue;
            if(i)s.volty=100;else s.hp=s.maxHp;
        }
        notify(i?"Party Volty filled.":"Party HP restored.");
    }else if(i==2){
        auto& money=draft_.progress.inventory[0];
        if(money>=99999999){notify("Wallet full.");return;}
        money=std::min(99999999u,money+1000);
        walletChanged_=true;
        notify("Wallet: "+std::to_string(money)+" Dagol");
    }else{
        // Keep the day and sub-minute counters. Never set completion flags
        // or force an event when editing the time of day.
        auto& c=draft_.progress.clock;
        const int minutes=(c[1]*60+c[2]+(i==4?60:i==5?-60:10)+1440)%1440;
        c[1]=minutes/60;c[2]=minutes%60;
        notify("Time of day changed. Day unchanged.");
    }
    dirty_=true;
}
DebugMenu::Action DebugMenu::back(){
    if(page_==Page::Home)return Action::Close;
    show(Page::Home,parent_);return Action::None;
}
DebugMenu::Action DebugMenu::input(uint32_t pressed,const MenuActions& m,StoryScene* live){
    using namespace PadButton;
    if(page_==Page::Party){
        if(formation_.input(pressed,m,fights_,draft_))dirty_=true;
        cursor_=formation_.cursor();
        if(formation_.end())return back();
        return Action::None;
    }
    if(m.back||(pressed&(Circle|EscapeKey)))return back();
    const auto hit=m.activate;
    if(hit==backButton)return back();
    const auto total=count(),old=cursor_,perPage=pageSize();
    if(!total)return Action::None;
    const bool editing=page_==Page::Items;
    if(editing&&(pressed&(Left|Right))){
        const int delta=int(bool(pressed&Right))-int(bool(pressed&Left));
        return delta?adjust(live,delta):Action::None;
    }
    const int dir=(pressed&(editing?(L1|L2):Left))||hit==prevButton?-1:
                  (pressed&(editing?(R1|R2):Right))||hit==nextButton?1:0;
    const int step=pressed&Up?-1:pressed&Down?1:m.steps;
    if(dir&&total>perPage){
        const auto pages=int((total+perPage-1)/perPage);
        cursor_=unsigned((int(cursor_/perPage)+dir+pages)%pages)*perPage;
    }else if(step||dir){
        const int by=step?step:dir;
        cursor_=unsigned((int(cursor_)+int(total)+by%int(total))%int(total));
    }else if(auto target=hit?hit:m.focus;target&&*target<total&&*target/perPage==cursor_/perPage)cursor_=*target;
    if(old!=cursor_)notice_.clear();
    if(old/perPage!=cursor_/perPage)++context_;
    if(page_==Page::Items&&((pressed&Square)||hit==batchButton)){
        const auto it=std::find(std::begin(quantities),std::end(quantities),batch_);
        batch_=it+1==std::end(quantities)?quantities[0]:*(it+1);notice_.clear();
        return Action::None;
    }
    if(!(pressed&Cross)&&hit!=cursor_)return Action::None;
    switch(page_){
    case Page::Home:
        parent_=cursor_;
        switch(cursor_){
        case 0:show(Page::Fights);break;
        case 1:show(Page::Party);break;
        case 2:show(Page::Items);break;
        case 3:show(Page::Scenes);break;
        case 4:show(Page::Tools);break;
        case 5:if(field_){if(dirty_)show(Page::Confirm);else notify("No pending changes.");break;}
        default:return Action::Close;
        }
        break;
    case Page::Confirm:
        if(cursor_)return Action::Apply;
        return back();
    case Page::Fights:return Action::Fight;
    case Page::Scenes:return Action::Replay;
    case Page::Party:break; // handled by the two-panel formation screen
    case Page::Items:return adjust(live,int(batch_));
    case Page::Tools:applyTool(cursor_);break;
    }
    return Action::None;
}
bool DebugMenu::canEdit(const StoryScene& live)const{
    return field_&&live.field_&&live.services_.campaign&&live.field_->map()==draft_.map&&
           live.field_->menuAvailable()&&!live.field_->encounter();
}
DebugMenu::Action DebugMenu::adjust(StoryScene* live,int delta){
    const auto& item=items_.at(cursor_);
    const auto id=item.id;
    auto& bag=draft_.progress.inventory;
    const auto loose=bag.contains(id)?bag.at(id):0u;
    auto& count=counts_[id];
    if(delta<0){
        if(!count){notify("Stack empty.");return Action::None;}
        if(field_&&count<=FieldMenu::equippedCount(assets_,draft_,id)){
            notify("Unequip this item first.");return Action::None;
        }
        if(!loose&&!draft_.itemChanges.contains({1,id})){
            notify("No loose copies.");return Action::None;
        }
        if(!loose&&draft_.itemChanges.at({1,id})<=0){
            notify("No loose copies.");return Action::None;
        }
    }else{
        delta=std::min(delta,99-int(std::min(99u,std::max(loose,count))));
        if(!delta){notify("Stack full.");return Action::None;}
    }
    const bool fromGrant=delta<0&&!loose;
    const auto next=fromGrant?0u:unsigned(int(loose)+delta);
    if(field_){
        if(!live||!canEdit(*live)){notify("Cannot give items here.");return Action::None;}
        auto& inventory=live->field_->progress().inventory;
        if((inventory.contains(id)?inventory.at(id):0u)!=loose){
            notify("Inventory changed. Reopen F8.");return Action::None;
        }
        // Publish just this stack. The draft may also contain a different
        // party, clock or wallet; none of those should leak out on Back.
        if(fromGrant){
            auto& changes=live->services_.itemChanges;
            auto grant=changes.find({1,id});
            if(grant==changes.end()||grant->second!=draft_.itemChanges.at({1,id})){
                notify("Inventory changed. Reopen F8.");return Action::None;
            }
            --grant->second;
            --draft_.itemChanges.at({1,id});
        }
        inventory.insert_or_assign(id,next);
        lastGranted_=id;
    }
    bag.insert_or_assign(id,next);count=unsigned(int(count)+delta);
    notify(std::format("{} {:+}  {}",field_?"Inventory":"Practice only",delta,item.name));
    return field_?Action::Granted:Action::None;
}
bool DebugMenu::commit(StoryScene& live){
    if(page_!=Page::Confirm||!cursor_||!dirty_||!canEdit(live))return false;
    // Commit only values exposed by the debug page. In particular a test
    // victory must never complete a mission, change a spawn, or grant XP.
    auto& progress=live.field_->progress();
    if(walletChanged_)progress.inventory[0]=wallet(draft_);
    FieldGear::setArmorOverride(progress,FieldGear::armorOverride(draft_.progress));
    progress.clock=live.services_.clock=draft_.progress.clock;
    live.services_.companions.swap(draft_.companions);
    live.services_.campaign->actors.swap(draft_.campaign.actors);
    live.syncFieldGear();
    dirty_=false;return true;
}
MenuRect DebugMenu::bounds(unsigned i)const{
    const float height=page_==Page::Tools?28.f:32.f;
    float top=94.f+i*height;
    return {62,top,587,top+height-1};
}
void DebugMenu::layout(MenuPointer& p)const{
    if(page_==Page::Party){formation_.layout(p,context_);return;}
    std::vector<MenuItem> buttons;
    const auto perPage=pageSize();
    unsigned offset=cursor_/perPage*perPage;
    for(unsigned i=0;i<perPage&&offset+i<count();++i)buttons.push_back({offset+i,bounds(i)});
    if(count()>perPage){buttons.push_back({prevButton,prevRect});buttons.push_back({nextButton,nextRect});}
    if(page_==Page::Items)buttons.push_back({batchButton,batchRect});
    if(page_!=Page::Home)buttons.push_back({backButton,backRect});
    p.layout(context_,std::move(buttons),true,true);
}
std::vector<scene::CanvasSprite> DebugMenu::sprites(const NativeMenuArtwork& art)const{
    if(page_==Page::Party)return formation_.sprites(art,draft_);
    using V=scene::Vec4;
    const V ink{.19f,.105f,.045f,1},rust{.41f,.095f,.035f,1},green{.10f,.26f,.12f,1};
    auto rect=[](MenuRect b)->V{return {b.left/640,b.top/448,b.right/640,b.bottom/448};};
    std::vector<scene::CanvasSprite> out{
        {art.solid,{0,0,1,1},{0,0,1,1},{0,0,0,.57f},true},
        {art.solid,rect({44,29,610,430}),{0,0,1,1},{0,0,0,.55f}},
        {art.paper,rect({36,22,604,423}),{0,0,1,1},{1,.99f,.95f,1}}};
    auto fill=[&](MenuRect r,V tint){out.push_back({art.solid,rect(r),{0,0,1,1},tint});};
    auto label=[&](std::string s,float x,float y,float size,float width,V tint){
        art.font.append(out,art.font.archiveLabel(s,width-2,size),x,y,size,width,tint);
    };
    constexpr const char* titles[]{"Debug menu","Practice battle","Party","Give items","Replay scene","Tools","Apply to field?"};
    const auto perPage=pageSize();
    label(titles[int(page_)],63,36,.79f,380,ink);
    if(count()>perPage)label(std::format("{} / {}",1+cursor_/perPage,(count()+perPage-1)/perPage),492,40,.55f,94,rust);
    else label(field_?"Field":"Practice",474,40,.52f,113,rust);
    label(summary(),65,67,.47f,521,ink);
    fill({61,87,580,88},{.31f,.13f,.04f,.55f});
    const auto offset=cursor_/perPage*perPage;
    for(unsigned n=0;n<perPage&&offset+n<count();++n){
        auto b=bounds(n);auto current=row(offset+n);
        const bool on=cursor_==offset+n;
        if(on){
            fill(b,{.47f,.18f,.01f,.16f});
            out.push_back({art.feather,rect({64,b.top+3,90,b.top+29}),{0,0,.5f,.91f},{1,1,1,1}});
        }
        label(current.label,97,b.top+5,.62f,current.value.empty()?480:372,on?rust:ink);
        if(!current.value.empty())label(current.value,475,b.top+6,.55f,110,current.value=="In"?green:ink);
    }
    if(count()>perPage){label("< Prev",310,328,.49f,75,rust);label("Next >",407,328,.49f,80,rust);}
    if(page_==Page::Items)label("Z  Amount +"+std::to_string(batch_),64,328,.50f,179,rust);
    if(page_!=Page::Home)label("Back",516,328,.5f,80,rust);
    else label("F8  Exit debug menu",64,328,.5f,254,rust);
    fill({61,355,580,356},{.31f,.13f,.04f,.55f});
    std::string hint;
    switch(page_){
    case Page::Home:hint=field_?"Items are immediate. Apply party and tool edits.":"Practice only. Your saves are not used.";break;
    case Page::Fights:hint="F8 returns. No rewards or progress carry over.";break;
    case Page::Party:hint="Confirm to add or remove. Jack stays in front.";break;
    case Page::Items:hint="Left -1   Right +1   Q/E or L1/R1: pages";break;
    case Page::Scenes:hint="F8 returns. The story will not advance.";break;
    case Page::Tools:hint=field_?"Use Apply to field to keep tool edits.":"Changes affect the selected party only.";break;
    case Page::Confirm:hint="Applies to this session. Save manually to keep.";break;
    }
    label(notice_.empty()?hint:notice_,65,365,.48f,516,notice_.empty()?ink:green);
    label(std::format("Jack    HP {} / {}    Volty {}    Dagol {}",draft_.campaign.actors.at(1).hp,
          draft_.campaign.actors.at(1).maxHp,draft_.campaign.actors.at(1).volty,wallet(draft_)),65,388,.48f,517,ink);
    return out;
}
}
