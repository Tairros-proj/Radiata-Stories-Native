#include "field_menu.h"
#include "gamepad.h"
#include "party_growth.h"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>

namespace radiata::frontend {
namespace {
void require(bool ok){if(!ok)throw std::runtime_error("Invalid field menu data");}
paf::Slot star(paf::Slot slot,unsigned i,unsigned rank){
    if(i<rank)slot.tint=rank==5?scene::Vec4{100/128.f,50/128.f,5/128.f,1}:scene::Vec4{1,100/128.f,0,1};
    return slot;
}
constexpr float yScale=448.f/480;
}
FieldMenu::FieldMenu(const AssetProfiles& assets,const gpu::TextureAssets& font,NativeMenu& settings,const NativeMenuArtwork& artwork,const paf::Panel& detail)
    :medicine_(assets),gear_(assets),assets_(assets),font_(assets.resolve("Config/dialogue-font.txt").path,font),settings_(settings),artwork_(artwork),detail_(detail){}

void FieldMenu::readPanels(const std::string& prefix){
    auto art=std::make_unique<gpu::TextureAssets>(assets_.resolve("Config/"+prefix+"-textures.txt").path,[this](const auto& path){
        auto f=assets_.resolve(path);return gpu::TextureAssets::File{f.path,f.original};
    },gpu::TextureAssets::Storage::Streamed);
    std::ifstream layout(assets_.resolve("Config/"+prefix+".txt").path);
    std::string key;unsigned n;
    require(bool(layout>>key>>n)&&key=="RADIATA_FIELD_MENU_HUD_V1"&&n<=64);
    for(unsigned i=0;i<n;++i){
        unsigned id,count,samples;
        require(bool(layout>>id>>count>>samples)&&!panels_.contains(id));
        panels_[id].read(layout,count,samples,*art);
        if(id==190)for(unsigned j=0;j<5;++j)panels_[id].slots.at(22+j).texture=art->find("status/swing-"+std::to_string(j));
    }
    require(!(layout>>key));
    if(prefix=="field-friends"){
        for(const auto& member:roster_)biographies_.insert(member.actor);
        friendsArt_=std::move(art);
    }
}

namespace {
std::vector<std::pair<unsigned,unsigned>> starterItems(const AssetProfiles& assets){
    std::ifstream in(assets.resolve("Config/field-item-order.txt").path);
    std::string key;unsigned n;
    require(bool(in>>key>>n)&&key=="RADIATA_FIELD_ITEM_ORDER_V1"&&n<=1024);
    std::vector<std::pair<unsigned,unsigned>> result(n);
    std::set<unsigned> seen;
    for(auto& [id,count]:result)
        require(bool(in>>id>>count)&&id&&id<1024&&count<=99&&seen.insert(id).second);
    require(!(in>>key));
    return result;
}
void resolveGear(const FieldSave& state,unsigned actor,std::array<unsigned,4>& gear,const auto& database){
    // The save stores the most recent equip per actor. Events that replace
    // both weapon and armor also record the outgoing and incoming grants.
    for(unsigned slot=0;slot<2;++slot){
        auto removed=state.itemChanges.find({actor,gear[slot]});
        if(removed==state.itemChanges.end()||removed->second>=0)continue;
        gear[slot]=0;
        for(auto& [owner,delta]:state.itemChanges){
            if(owner.first==actor&&delta>0&&database.contains(owner.second)&&
               database.at(owner.second).category==slot+1){
                gear[slot]=owner.second;
                break;
            }
        }
    }
    auto last=state.equippedItems.find(actor);
    if(last!=state.equippedItems.end()&&database.contains(last->second)){
        const auto category=database.at(last->second).category;
        if(category==1||category==2)gear[category-1]=last->second;
    }
    if(actor==1)for(unsigned i=0;i<4;++i){
        const auto selected=state.progress.counters.find(FieldGear::slotKey(i));
        if(selected!=state.progress.counters.end()&&
           (!selected->second||database.contains(selected->second)))gear[i]=selected->second;
    }
}
std::map<unsigned,unsigned> visibleStock(const FieldSave& state,const auto& database,
                                       const auto& starter,const std::set<unsigned>& worn){
    auto bag=state.progress.inventory;
    bag.erase(0);
    // Old saves may lack the initial key items. Do not refill zeroed stacks.
    for(auto [id,n]:starter)if(n)bag.try_emplace(id,n);
    for(const auto& [owner,delta]:state.itemChanges){
        auto id=owner.second;
        if(owner.first!=1||!database.contains(id))continue;
        const auto cat=database.at(id).category;
        // Gear starts on the actor, never in the loose bag (800/2).
        // Removing it, e.g. Jack's tunic in 500/5, must not also subtract
        // from a purchase or grant. Consumables still use signed deltas.
        if(cat>=1&&cat<=3&&delta<0)continue;
        auto& amount=bag[id];
        amount=unsigned(std::clamp<int64_t>(int64_t(amount)+delta,0,BagRule{database.at(id).flags}.maxCopies()));
    }
    for(auto id:worn){
        const auto grant=state.itemChanges.find({1,id});
        if(grant==state.itemChanges.end()||grant->second<=0)
            bag[id]=std::min(99u,bag[id])+1;
    }
    return bag;
}
}
void FieldMenu::seedItems(const AssetProfiles& assets,FieldProgress& progress){
    for(auto [id,n]:starterItems(assets))if(n)progress.inventory.try_emplace(id,n);
}
unsigned FieldMenu::equippedCount(const AssetProfiles& assets,const FieldSave& state,unsigned id){
    if(!id)return 0;
    std::ifstream in(assets.resolve("Config/field-status-gear.txt").path);
    std::string tag;unsigned n,actor;
    std::array<unsigned,4> gear{};
    require(bool(in>>tag>>n>>actor)&&actor==1);
    for(auto& item:gear)require(bool(in>>item));
    resolveGear(state,actor,gear,readItems(assets));
    return unsigned(std::count(gear.begin(),gear.end(),id));
}
std::map<unsigned,unsigned> FieldMenu::itemCounts(const AssetProfiles& assets,const FieldSave& state){
    auto database=readItems(assets);
    std::ifstream in(assets.resolve("Config/field-status-gear.txt").path);
    std::string magic;unsigned n,actor;
    require(bool(in>>magic>>n>>actor)&&n&&n<=304&&actor==1&&
            (magic=="RADIATA_FIELD_GEAR_V2"||magic=="RADIATA_FIELD_GEAR_V1"));
    std::array<unsigned,4> gear{};
    for(auto& id:gear)require(bool(in>>id)&&(!id||database.contains(id)));
    resolveGear(state,actor,gear,database);
    std::set<unsigned> worn;
    for(auto id:gear)if(id)worn.insert(id);
    return visibleStock(state,database,starterItems(assets),worn);
}
std::map<unsigned,FieldMenu::Item> FieldMenu::readItems(const AssetProfiles& assets){
    std::ifstream data(assets.resolve("Config/field-item-data.txt").path);
    unsigned n,id;std::string key;
    require(bool(data>>key>>n)&&key=="RADIATA_FIELD_ITEMS_V1"&&n<=1024);
    std::map<unsigned,Item> result;
    for(unsigned i=0;i<n;++i){
        require(bool(data>>id)&&id<1024&&!result.contains(id));
        auto& d=result[id];
        require(bool(data>>d.category>>d.tile>>d.palette>>d.heal>>d.flags>>std::quoted(d.name)
                     >>std::quoted(d.brief)>>std::quoted(d.description))&&d.tile<128&&d.palette<5);
    }
    require(!(data>>key));
    return result;
}
std::map<unsigned,std::string> FieldMenu::picturedItems(const AssetProfiles& assets){
    // The US table retains deleted and placeholder rows alongside actual
    // inventory. All released entries have authored detail text. Important
    // items are bag entries; granting one does not advance a story flag.
    std::ifstream pics(assets.resolve("Config/field-item-pictures.txt").path);
    unsigned n,id;
    std::string tag;
    require(bool(pics>>tag>>n)&&tag=="RADIATA_FIELD_PICTURES_V1"&&n<=1024);
    std::set<unsigned> linked;
    while(n--)require(bool(pics>>id>>tag)&&id&&linked.insert(id).second);
    std::map<unsigned,std::string> result;
    for(const auto& [item,row]:readItems(assets)){
        if(linked.erase(item)&&row.category>=1&&row.category<=9&&!row.name.empty()&&!row.description.empty())
            result.emplace(item,row.name);
    }
    require(linked.empty()&&!result.empty());
    return result;
}
void FieldMenu::initItems(){
    readPanels("field-items");
    readPanels("field-item-extra");
    std::ifstream order(assets_.resolve("Config/field-item-sort.txt").path);
    for(auto& value:order_)require(bool(order>>value)&&value<65536);
    gpu::TextureAssets art(assets_.resolve("Config/field-items-textures.txt").path,[this](const auto& path){
        auto f=assets_.resolve(path);return gpu::TextureAssets::File{f.path,f.original};
    });
    std::string key;unsigned n,id;
    database_=readItems(assets_);
    swingAtlas_=art.find("notice/items-0");require(bool(swingAtlas_));
    for(auto& [item,d]:database_){
        d.icons=art.find("notice/items-"+std::to_string(d.palette));require(bool(d.icons));
        for(auto* t:{&d.brief,&d.description})std::replace(t->begin(),t->end(),'|','\n');
        // The dialogue sheet contains a hyphen but no U+2014.
        for(auto pos=d.description.find("\xe2\x80\x94");pos!=std::string::npos;pos=d.description.find("\xe2\x80\x94"))
            d.description.replace(pos,3,"-");
    }
    starterItems_=starterItems(assets_);
    for(auto [item,count]:starterItems_)
        require(database_.contains(item)&&(!count||database_.at(item).category==9));
    std::ifstream labels(assets_.resolve("Config/field-item-labels.txt").path);
    require(bool(labels>>key>>n)&&key=="RADIATA_FIELD_ITEM_LABELS_V1"&&n<=128);
    for(unsigned i=0;i<n;++i){
        require(bool(labels>>id)&&!labels_.contains(id)&&bool(labels>>std::quoted(labels_[id])));
        auto& t=labels_[id];std::replace(t.begin(),t.end(),'|','\n');
    }
    require(!(labels>>key));
    pictures_=std::make_unique<gpu::TextureAssets>(assets_.resolve("Config/field-item-detail-textures.txt").path,[this](const auto& path){
        auto f=assets_.resolve(path);return gpu::TextureAssets::File{f.path,f.original};
    },gpu::TextureAssets::Storage::Streamed);
    std::ifstream links(assets_.resolve("Config/field-item-pictures.txt").path);
    require(bool(links>>key>>n)&&key=="RADIATA_FIELD_PICTURES_V1"&&n<=database_.size());
    for(unsigned i=0;i<n;++i){
        require(bool(links>>id>>key)&&database_.contains(id)&&database_[id].pictureKey.empty());
        database_[id].pictureKey=key;
    }
    require(!(links>>key));
}

void FieldMenu::init(){
    auto resolve=[this](const auto& path){
        auto file=assets_.resolve(path);
        return gpu::TextureAssets::File{file.path,file.original};
    };
    gpu::TextureAssets art(assets_.resolve("Config/field-menu-textures.txt").path,resolve);
    std::ifstream in(assets_.resolve("Config/field-menu.txt").path);
    std::string key;unsigned n,m;
    require(bool(in>>key>>n>>m)&&key=="RADIATA_FIELD_MENU_V1"&&n==backdrop_.size()&&m==commands_.size());
    auto read=[&](Slot& s){
        require(bool(in>>key>>s.x>>s.y>>s.w>>s.h)&&s.w>0&&s.h>0&&s.w<1024&&s.h<1024);
        s.sx=s.sy=1;s.texture=art.find(key);require(bool(s.texture));
        for(auto& c:s.tint){require(bool(in>>c)&&c>=0&&c<=128);c/=128;}
    };
    for(auto& s:backdrop_)read(s);
    unsigned options=0;
    for(auto& cmd:commands_){
        require(bool(in>>cmd.label>>cmd.enabled)&&cmd.enabled<=2);
        options+=cmd.enabled==1;
        for(auto& layer:cmd.layers)read(layer);
    }
    for(auto& [dx,s,a]:motion_)require(bool(in>>dx>>s>>a)&&a>=0&&a<=128);
    require(options&&!(in>>key));
    portraits_=std::make_unique<gpu::TextureAssets>(assets_.resolve("Config/field-status-textures.txt").path,resolve,
                                                    gpu::TextureAssets::Storage::Streamed);
    auto& hud=*portraits_;
    std::ifstream layout(assets_.resolve("Config/field-status.txt").path);
    require(bool(layout>>key>>n)&&key=="RADIATA_FIELD_MENU_HUD_V1"&&n<=64);
    for(unsigned i=0;i<n;++i){
        unsigned id,count,samples;
        require(bool(layout>>id>>count>>samples)&&!panels_.contains(id));
        panels_[id].read(layout,count,samples,hud);
    }
    for(unsigned i=0;i<hands_.size();++i){
        hands_[i]=hud.find("status/hand-"+std::to_string(i));require(bool(hands_[i]));
    }
    digits_=hud.find("status/digits");slash_=hud.find("status/slash");
    require(digits_&&slash_&&!(layout>>key));
    std::ifstream party(assets_.resolve("Config/field-status-roster.txt").path);
    require(bool(party>>key>>n)&&n&&n<=304);
    const bool extended=key=="RADIATA_FIELD_ROSTER_V2";
    require(extended||key=="RADIATA_FIELD_ROSTER_V1");
    std::set<unsigned> catalog;
    roster_.resize(n);
    for(auto& r:roster_){
        require(bool(party>>r.actor>>std::quoted(r.name)>>r.level>>r.hp>>r.maxHp>>r.volty>>r.xpLeft
                     >>r.skill>>r.rank>>std::quoted(r.ability))&&r.maxHp&&r.hp<=r.maxHp&&r.rank<=5);
        for(auto& v:r.stats)require(bool(party>>v));
        if(extended)require(bool(party>>r.xp));
        require(r.actor&&catalog.insert(r.actor).second);
    }
    require(roster_.front().actor==1&&!(party>>key));
    std::ifstream conditions(assets_.resolve("Config/battle-conditions.txt").path);
    conditions_=RoadConditions::load(conditions);
    initItems();
    readPanels("field-status-right");
    std::ifstream gear(assets_.resolve("Config/field-status-gear.txt").path);
    require(bool(gear>>key>>n)&&key==(extended?"RADIATA_FIELD_GEAR_V2":"RADIATA_FIELD_GEAR_V1")&&n==roster_.size());
    for(auto& r:roster_){
        unsigned who,attacks;
        require(bool(gear>>who)&&who==r.actor);
        for(auto& id:r.gear)require(bool(gear>>id)&&(!id||database_.contains(id)));
        require(bool(gear>>r.capacity>>attacks)&&attacks<=5);
        if(extended)require(bool(gear>>r.voltyTab));
        r.combo.resize(attacks);
        for(auto& [cost,name]:r.combo)require(bool(gear>>cost>>std::quoted(name))&&cost<=r.capacity);
        for(auto& value:r.stats)require(bool(gear>>value)&&value<=999);
    }
    require(!(gear>>key));
    initFriends();
    base_=roster_;
}

void FieldMenu::open(FieldSave state,bool battle){
    if(base_.empty())init();
    inBattle_=battle;
    heldItem_=answer_=0;
    save_=std::move(state);
    // The catalog is not the party: opening a solo save after an escort
    // save must drop all companions and their biographies immediately.
    roster_={base_.front()};
    member_=0;
    std::set<unsigned> joined{roster_.front().actor};
    for(auto actor:save_.companions){
        auto candidate=std::find_if(base_.begin(),base_.end(),[&](const Member& r){return r.actor==actor;});
        if(candidate!=base_.end()&&roster_.size()<4&&joined.insert(actor).second)
            roster_.push_back(*candidate);
    }
    for(auto& entry:book_){
        auto read=save_.progress.counters.find(0x48000000u|entry.actor);
        entry.status=entry.initial;
        if(joined.contains(entry.actor))entry.status=std::max(entry.status,1u);
        if(read!=save_.progress.counters.end()&&read->second<=2&&biographies_.contains(entry.actor))
            entry.status=std::max(entry.status,read->second);
    }
    worn_.clear();
    std::optional<PartyGrowth> growth;
    for(auto& r:roster_){
        const auto* form=gear_.forms.selected(save_,r.actor);
        r.portrait=form?form->portrait(assets_):portraits_->find("status/portrait-"+std::to_string(r.actor));
        require(bool(r.portrait));
        auto earned=save_.progress.counters.find(PartyGrowth::key(r.actor));
        if(earned!=save_.progress.counters.end()&&earned->second){
            if(!growth){
                std::ifstream in(assets_.resolve("Config/roadbattle-hud.txt").path);
                growth.emplace(in);
            }
            const auto state=growth->at(r.actor,earned->second);
            r.level=state.level;r.xpLeft=state.left;r.xp=state.total;
            r.maxHp=std::min(9999u,r.maxHp+state.hp);
            for(unsigned i=0;i<r.stats.size();++i)r.stats[i]=std::min(999u,r.stats[i]+state.stats[i]);
        }
        const auto personal=conditions_.at(r.actor).trained(save_.progress.counters,r.actor);
        r.rank=personal.tier;
        r.maxHp=std::min(9999u,r.maxHp+personal.delta(0x6c));
        const auto conditional=personal.statChange(save_.progress.clock[1]);
        for(unsigned i=0;i<r.stats.size();++i)
            r.stats[i]=std::min(999u,r.stats[i]+save_.progress.boost(r.actor,i)+unsigned(conditional[i]));
        r.maxHp=std::min(9999u,r.maxHp+save_.progress.boost(r.actor,4));
        if(auto it=save_.campaign.actors.find(r.actor);it!=save_.campaign.actors.end()&&it->second.maxHp>0){
            r.hp=it->second.hp;r.maxHp=it->second.maxHp;r.volty=std::clamp(it->second.volty,0,100);
        }
        resolveGear(save_,r.actor,r.gear,database_);
        if(form){
            r.name=form->name;
            r.gear[1]=form->armor;
        }
        // Each actor has a personal inventory. Never give Jack another
        // party member's worn items or expose them to the merchant.
        if(r.actor==1){
            r.gear=gear_.current(save_);
            const auto delta=gear_.adjustment(r.gear);
            for(unsigned i=0;i<4;++i)r.stats[i]=unsigned(std::clamp(int(r.stats[i])+delta.stats[i],0,999));
            const auto& weapon=gear_.records().at(r.gear[0]);
            r.capacity=weapon.cp();
            refreshCombo(r);
            for(auto id:r.gear)if(id)worn_.insert(id);
        }
    }
    bag_=visibleStock(save_,database_,starterItems_,worn_);
    if(!available(commands_[focus_]))select(1);
    gearSlot_=0;
    enter(Root);
    auto& jack=roster_.front();
    auto it=save_.campaign.actors.find(jack.actor);
    std::cout<<"field_roster actor="<<jack.actor;
    if(it!=save_.campaign.actors.end())std::cout<<" hp="<<it->second.hp<<"/"<<it->second.maxHp<<" volty="<<it->second.volty;
    for(auto& [key,count]:save_.itemChanges)std::cout<<" change="<<key.first<<":"<<key.second<<":"<<count;
    for(auto& [who,id]:save_.equippedItems)std::cout<<" equipped="<<who<<":"<<id;
    for(auto& r:roster_)std::cout<<" member="<<r.actor<<":"<<r.gear[0]<<":"<<r.gear[1];
    std::cout<<'\n';
    std::cout<<"field_menu opened map="<<save_.map<<" selection="<<command()<<'\n';
}
void FieldMenu::close(){
    enter(Closed);save_={};roster_.clear();
}
void FieldMenu::enter(Page next){
    opened_=last_=Clock::now();page_=next;
    picture_.reset();biography_.reset();
    if(next==Detail){
        const auto& key=database_.at(rows_.at(index_)).pictureKey;
        if(!key.empty()){
            picture_=pictures_->find(key);
            require(bool(picture_));
        }
    }
    if(next==Biography){
        biography_=friendsArt_->find("friends/portrait-"+std::to_string(book_.at(contact_).actor));
        require(bool(biography_));
    }
    if(next==Root)for(auto& cmd:commands_)cmd.weight=0;
    if(next==MemberSelect&&member_>=roster_.size())member_=0;
    if(next==Friends)sortContacts();
    if(next==Items){
        important_=!inBattle_&&highlight_&&database_.contains(highlight_)&&
                   BagRule{database_.at(highlight_).flags}.special()&&bag_.contains(highlight_)&&bag_.at(highlight_);
        tab_=0;filter();
        if(!inBattle_&&highlight_){
            auto row=std::find(rows_.begin(),rows_.end(),highlight_);
            if(row!=rows_.end()){
                index_=unsigned(row-rows_.begin());
                if(index_>=8)first_=index_-7;
            }
            highlight_=0;
        }
    }
    if(next==Settings)settings_.open("settings");
}
bool FieldMenu::available(const Command& command)const{
    return command.enabled==1&&(!inBattle_||command.label=="Status"||command.label=="Items");
}
void FieldMenu::select(int steps){
    unsigned count=0;
    for(auto& cmd:commands_)count+=available(cmd);
    require(count!=0);
    for(unsigned n=std::abs(steps%int(count));n;--n){
        do{focus_=unsigned((focus_+commands_.size()+(steps>0?1:-1))%commands_.size());}
        while(!available(commands_[focus_]));
    }
}
void FieldMenu::layout(MenuPointer& pointer)const{
    if(page_==Settings){settings_.layout(pointer);return;}
    std::vector<MenuItem> items;
    if((page_==Status||page_==GearSlot)&&!member_&&!inBattle_){
        for(unsigned i=page_==GearSlot?2:0;i<4;++i){
            auto text=panels_.at(170).slots.at(4+i);
            items.push_back({i,{331,(text.y-3)*yScale,633,(text.y+29)*yScale},!FieldGear::slotLocked(save_,i)});
        }
        if(page_==Status)for(unsigned i=0;i<5&&i<=moves_.size();++i){
            const auto y=panels_.at(190).slots.at(12+i).y;
            items.push_back({4+i,{331,y*yScale,633,(y+32)*yScale},true});
        }
    }
    if(page_==ComboList)for(unsigned i=0;i<rows_.size();++i){
        const auto y=65.f+i*32;
        items.push_back({i,{55,y*yScale,324,(y+32)*yScale},permitted(i)});
    }
    if(page_==GearList)for(unsigned i=0;i<8&&first_+i<rows_.size();++i){
        const auto y=panels_.at(70).slots.at(2+i).y-6;
        items.push_back({first_+i,{258,y*yScale,592,(y+32)*yScale},true});
    }
    if(page_==Root){
        for(unsigned i=0;i<commands_.size();++i){
            const auto& cmd=commands_[i];if(!cmd.enabled)continue;
            const auto& paper=cmd.layers[1];const auto& label=cmd.layers[3];
            const auto right=i==focus_?label.x+label.w:paper.x+paper.w+motion_.back()[0];
            items.push_back({i,{0,paper.y*yScale,right,(paper.y+paper.h)*yScale},available(cmd)});
        }
    }
    if(page_==MemberSelect||page_==ItemTarget){
        const auto& paper=panels_.at(252).slots.at(0);
        for(unsigned i=0;i<roster_.size();++i){
            float y=paper.y+116*i;
            items.push_back({i,{paper.x-15,y*yScale,640,(y+paper.height())*yScale},true});
        }
    }
    if(page_==ItemAction||page_==ItemConfirm||page_==DiscardConfirm||page_==DiscardCount){
        const bool action=page_==ItemAction;
        const auto& sheet=panels_.at(action?86:136).slots;
        for(unsigned i=0;i<2;++i){
            const auto& text=sheet[(action?2:4)+2*i];
            items.push_back({i,{text.x-36,(text.y-6)*yScale,text.x+92,(text.y+26)*yScale},!action||(i?discardLimit_!=0:canUse_)});
        }
    }
    if(page_==ItemRecovery)items.push_back({0,{0,0,640,448},true});
    if(page_==Items){
        const auto& sheet=panels_.at(70).slots;
        if(!rows_.empty())items.push_back({1040,{335,332*yScale,640,448},true});
        for(unsigned i=0;i<8&&first_+i<rows_.size();++i){
            const auto y=sheet.at(2+i).y-6;
            items.push_back({first_+i,{258,y*yScale,592,(y+32)*yScale},true});
        }
        for(unsigned i=0;i<2;++i){
            auto& t=sheet[49+i];items.push_back({1024+i,{t.x,t.y*yScale,t.x+t.width(),(t.y+t.height())*yScale},true});
        }
        if(!important_)items.push_back({1042,{491,24*yScale,595,56*yScale},true});
        if(!important_)for(unsigned i=0;i<4;++i){
            auto& t=panels_.at(104+2*i).slots[0];
            items.push_back({1030+i,{t.x,t.y*yScale,248,(t.y+t.height())*yScale},true});
        }
    }
    if(page_==Detail)items.push_back({1041,{0,0,640,448},true});
    if(page_==Friends){
        const auto& slots=panels_.at(714).slots;
        unsigned top=contact_/10*10;
        for(unsigned i=0;i<10&&top+i<book_.size();++i){
            const auto y=slots[7+i].y;
            items.push_back({top+i,{294,y*yScale,578,(y+32)*yScale},true});
        }
        for(unsigned i=0;i<2;++i){
            const auto& s=slots[5+i];
            items.push_back({2000+i,{s.x,s.y*yScale,s.x+s.width(),(s.y+s.height())*yScale},true});
        }
    }
    pointer.layout(62000+page_+16*tab_+64*int(important_)+128*int(byRace_),std::move(items),true,true);
}

FieldMenu::Result FieldMenu::input(uint32_t pressed,const MenuActions& mouse){
    using namespace PadButton;
    if(page_==ComboList)return editCombo(pressed,mouse);
    if(page_>=ItemAction)return useItem(pressed,mouse);
    if(page_==GearList||page_==GearSlot||
       (page_==Status&&!member_&&!inBattle_&&!(pressed&(Circle|Triangle))&&!mouse.back))return equip(pressed,mouse);
    if(page_==Settings){
        auto action=settings_.input(pressed,mouse);
        if(action.exit!=MenuExit::None)enter(Root);
        return {action.confirm?1:action.move?0:-1,false,action.changed};
    }
    if(page_==Detail){
        if((pressed&0xfffb)||mouse.back||mouse.activate){picture_.reset();page_=Items;return {1};}
        return {};
    }
    if(page_==Biography)return contacts(pressed,mouse);
    if((pressed&(Circle|Triangle))||mouse.back){
        if(page_==Root)close();
        else enter(page_==Status?MemberSelect:Root);
        return {1};
    }
    if(page_==MemberSelect){
        const int count=int(roster_.size());
        auto prev=member_;
        int step=(pressed&Up)?-1:(pressed&Down)?1:mouse.steps;
        if(auto target=mouse.activate?mouse.activate:mouse.focus;target&&*target<roster_.size())member_=*target;
        member_=unsigned((int(member_)+count+step%count)%count);
        if(pressed&Cross||mouse.activate){gearSlot_=0;enter(Status);return {1};}
        return {prev!=member_?0:-1};
    }
    if(page_==Items)return browse(pressed,mouse);
    if(page_==Friends)return contacts(pressed,mouse);
    if(page_!=Root)return {};
    auto now=Clock::now();
    float dt=60*std::chrono::duration<float>(now-last_).count();last_=now;
    auto old=focus_;
    auto target=mouse.activate?mouse.activate:mouse.focus;
    if(target&&*target<commands_.size()&&available(commands_[*target]))focus_=*target;
    if(pressed&Up)select(-1);else if(pressed&Down)select(1);else if(mouse.steps)select(mouse.steps);
    for(unsigned i=0;i<commands_.size();++i){
        auto& w=commands_[i].weight;
        w=std::clamp(w+(focus_==i?dt:-dt),0.f,float(motion_.size()-1));
    }
    if((pressed&Cross)||(mouse.activate&&*mouse.activate<commands_.size()&&available(commands_[*mouse.activate]))){
        if(command()=="Status")enter(MemberSelect);
        else if(command()=="Items")enter(Items);
        else if(command()=="Friends")enter(Friends);
        else if(command()=="Settings")enter(Settings);
        else if(command()=="Load")return {1,true};
        else return {2};
        return {1};
    }
    return {old!=focus_?0:-1};
}

void FieldMenu::draw(Canvas& out,Slot s,float fraction){
    float fill=std::clamp(fraction,0.f,1.f);
    if(!fill||s.tint[3]<=0)return;
    require(bool(s.texture));
    out.push_back({s.texture,{s.x/640,s.y/480,(s.x+s.width()*fill)/640,(s.y+s.height())/480},{0,0,fill,1},s.tint});
}
void FieldMenu::label(Canvas& out,Slot s,const std::string& text,float width,float leading)const{
    auto glyphs=font_.typeset(text,uint32_t(s.sx*4096),uint32_t(s.sy*4096));
    float extent=1;
    for(auto& g:glyphs)extent=std::max(extent,g.bounds[0]+g.bounds[2]);
    float scale=std::min(1.f,width/extent);
    for(auto& g:glyphs){
        auto& b=g.bounds;
        b[0]*=scale;b[2]*=scale;b[1]=(b[1]+b[3])/b[3]*leading*yScale;b[3]*=yScale;
    }
    font_.appendPositioned(out,glyphs,s.x,s.y*yScale,s.tint);
}
void FieldMenu::number(Canvas& out,Slot s,const std::string& text)const{
    const float w=20*s.sx;
    // PAF reserves equal-width digit fields on either side of a slash.
    // Missing leading digits in the second field don't shift the first.
    const auto slash=text.find('/');
    const float right=s.x+s.width();
    if(slash==std::string::npos)s.x=right-float(text.size())*w;
    else s.x+=(s.width()-w)*.5f-float(slash)*w;
    s.w=20;s.h=32;
    for(char c:text){
        s.texture=c=='/'?slash_:digits_;
        draw(out,s);
        if(c=='/'){
            s.x=right-float(text.size()-slash-1)*w;
            continue;
        }
        float u=(c-'0')*.1f;
        out.back().uv={u,0,std::min(1.f,u+.1f),1};
        s.x+=w;
    }
}

void FieldMenu::root(Canvas& out,float age)const{
    const auto& c=save_.progress.clock;
    int minutes=60*c[1]+c[2];
    scene::Vec4 light;
    if(minutes>=360&&minutes<420)light={6,58,60,90};
    else if(minutes>=420&&minutes<1050)light={0,0,0,0};
    else if(minutes>=1050&&minutes<1110)light={110,64,18,90};
    else light={0,16,56,90};
    for(auto& v:light)v/=128;
    for(unsigned i=0;i<backdrop_.size();++i){
        auto s=backdrop_[i];if(i>=2)s.tint=light;
        draw(out,s);
    }
    // PAF 514 is a party watermark, not a copy of the focused command.
    // Items draws its own watermark in 134; the book has its own backdrop.
    if(page_==Root||page_==MemberSelect||page_==Status){
        auto mark=commands_.front().layers[2];
        mark.x=154;mark.y=90;mark.sx=mark.sy=8;mark.tint[3]=40/128.f;
        draw(out,mark);
    }
    for(auto i:{0,minutes>360&&minutes<=1080?4:5,2,1,3}){
        auto slot=panels_.at(12).slots.at(i);
        if(i==3)slot.texture=hands_.at(c[1]%12);
        draw(out,slot);
    }
    auto sample=[&](float time,int axis){
        time=std::clamp(time,0.f,float(motion_.size()-1));
        size_t i=size_t(time);
        return std::lerp(motion_[i][axis],motion_[std::min(i+1,motion_.size()-1)][axis],time-float(i));
    };
    for(unsigned index=0;index<commands_.size();++index){
        const auto& cmd=commands_[index];
        if(!cmd.enabled)continue;
        const bool selected=page_==Root?cmd.weight>0:index==focus_;
        const float dx=page_==Root?sample(age,0)+sample(cmd.weight,1):0;
        for(unsigned j=0;j<(page_==Root?4u:3u);++j){
            auto s=cmd.layers[j==1&&selected?4:j];
            if(j<3)s.x+=dx;else s.tint[3]=sample(cmd.weight,2)/128;
            if(!available(cmd))s.tint[3]*=.5f;
            draw(out,s);
        }
        if(page_==Root&&index==focus_){
            const auto& icon=cmd.layers[2];
            auto cursor=panels_.at(2).slots.at(0);
            cursor.x+=icon.x+dx-320;cursor.y+=icon.y+35-240;
            draw(out,cursor);
        }
    }
}
void FieldMenu::hud(Canvas& out,float age)const{
    // The party sheet stays on screen when focus passes to a member.
    const auto& sheet=panels_.at(252);
    const bool target=page_==ItemTarget||page_==ItemConfirm||page_==ItemRecovery;
    const auto feedback=age;
    if(page_==MemberSelect||target)age=float(sheet.offsets.size()-1);
    auto render=[&](unsigned id,unsigned i){
        auto s=panels_.at(id).at(i,age);
        s.tint[3]*=std::clamp(age/3,.001f,1.f);return s;
    };
    draw(out,render(10,0));draw(out,render(10,1));
    auto wallet=save_.progress.inventory.find(0);
    number(out,render(10,2),std::to_string(wallet==save_.progress.inventory.end()?0:wallet->second));
    auto& lead=roster_.front();
    draw(out,render(502,0));draw(out,render(502,1));
    draw(out,render(502,2),lead.volty/100.f);number(out,render(502,3),std::to_string(lead.volty));
    for(unsigned index=0;index<roster_.size();++index){
        auto& r=roster_[index];
        // Target cards have the same 116-unit pitch as status (203:5,
        // 250/252). Group items move every card on the 260 selection track.
        const bool selected=(page_==MemberSelect&&index==member_)||
                            (target&&(index==member_||medicine_.party(heldItem_)));
        auto part=[&](int i){
            auto s=sheet.at(i,age);s.x-=2*(index%2)+(selected?15:0);s.y+=index*116;return s;
        };
        auto paper=part(0);
        if(selected)paper.texture=sheet.slots.at(2).texture;
        draw(out,paper);draw(out,part(1));draw(out,part(2));
        auto face=part(3);face.texture=r.portrait;draw(out,face);
        out.back().uv={1/64.f,1/64.f,63/64.f,63/64.f};
        if(!index)draw(out,part(4));
        draw(out,part(7));
        number(out,part(8),std::to_string(r.level));label(out,part(9),r.name,160);
        const unsigned hp=page_==ItemRecovery?
            unsigned(std::lround(std::lerp(float(r.oldHp),float(r.hp),std::clamp(feedback/16,0.f,1.f)))):r.hp;
        draw(out,part(10));draw(out,part(11),float(hp)/r.maxHp);
        number(out,part(12),std::to_string(hp)+"/"+std::to_string(r.maxHp));
        // Ailment order is different in the item RMF than in combat.
        constexpr unsigned conditionNames[]={0,9,8,7,6,5,11,13,10,12};
        const auto status=save_.progress.ailment(r.actor);
        if(status&&status<std::size(conditionNames))label(out,part(13),labels_.at(conditionNames[status]),160);
        else label(out,part(13),r.ability,160);
        for(unsigned i=0;i<5;++i)draw(out,star(part(14+i),i,r.rank));
        draw(out,part(19));number(out,part(20),std::to_string(r.xpLeft));
        if(!r.hp)draw(out,part(22));
        if(selected&&(page_==MemberSelect||page_==ItemTarget)){
            auto cursor=panels_.at(2).slots.at(0);
            auto frame=part(2);
            cursor.x+=frame.x-320;cursor.y+=frame.y+92-240;
            draw(out,cursor);
        }
    }
}

void FieldMenu::status(Canvas& out,float age)const{
    auto& r=roster_.at(member_);
    auto part=[&](int i){return panels_.at(512).at(i,age);};
    for(int i:{0,2,5,7,11,22,23,26,33})draw(out,part(i));
    // The Status sheet reuses the leader patch and face from the party strip.
    const auto& strip=panels_.at(252);
    auto dy=part(0).y-panels_.at(512).slots[0].y;
    auto shadow=commands_.at(0).layers[0];
    shadow.x=221;shadow.y=63+dy;shadow.w=256;shadow.h=256;shadow.sx=.64f;shadow.sy=.36f;
    shadow.tint={1,1,1,15/128.f};draw(out,shadow);
    auto paper=strip.slots[2];paper.x=233;paper.y=73+dy;paper.tint={110/128.f,98/128.f,70/128.f,1};draw(out,paper);
    auto face=strip.slots[3];face.texture=r.portrait;face.x=238;face.y=78+dy;draw(out,face);
    out.back().uv={1/64.f,1/64.f,63/64.f,63/64.f};
    if(!member_){auto leader=strip.slots[4];leader.x=231;leader.y=67+dy;draw(out,leader);}
    auto cursor=panels_.at(2).slots[0];
    if(!member_&&!inBattle_){
        auto row=gearSlot_<4?panels_.at(170).at(8+gearSlot_,age):panels_.at(190).at(7+gearSlot_-4,age);
        if(gearSlot_>=4)row.x-=11;
        cursor.x+=row.x-320;cursor.y+=row.y+15-240;
    }else{cursor.x+=69-320;cursor.y+=60+dy-240;}
    draw(out,cursor);
    label(out,part(1),r.name,210);
    number(out,part(6),std::to_string(r.level));
    number(out,part(8),std::to_string(r.xpLeft));
    number(out,part(9),std::to_string(r.xp));
    label(out,part(10),labels_.at(4),70);
    draw(out,part(12),float(r.hp)/r.maxHp);
    number(out,part(13),std::to_string(r.hp)+"/"+std::to_string(r.maxHp));
    // RMF 204:5 pages 0..4 and 33.
    for(int i=0;i<4;++i){
        label(out,part(14+i),labels_.at(i),56);
        number(out,part(18+i),std::to_string(r.stats[i]));
    }
    label(out,part(24),labels_.at(33),230);
    label(out,part(25),r.ability,180);
    for(int i=0;i<5;++i)draw(out,star(part(27+i),i,r.rank));
    auto gear=[&](unsigned i){return panels_.at(170).at(i,age);};
    auto combo=[&](unsigned i){return panels_.at(190).at(i,age);};
    auto volty=[&](unsigned i){return panels_.at(210).at(i,age);};
    for(unsigned i:{0,1,2})draw(out,gear(i));
    label(out,gear(3),labels_.at(page_==GearSlot?14:15),235);
    for(unsigned i=0;i<r.gear.size();++i){
        if(r.gear[i]){
            auto& d=database_.at(r.gear[i]);
            auto name=gear(4+i),picture=gear(8+i);
            if(!member_&&!inBattle_&&FieldGear::slotLocked(save_,i)){
                name.tint[3]*=.5f;picture.tint[3]*=.5f;
            }
            label(out,name,d.name,240);icon(out,picture,d);
        }else label(out,gear(4+i),labels_.at(39),240);
        draw(out,gear(12+i));
    }
    for(unsigned i:{0,1,2})draw(out,combo(i));
    label(out,combo(3),labels_.at(gearSlot_>=4?16:17),190);
    if(r.combo.size()>1){
        auto brace=combo(6);brace.sy=32.f*float(r.combo.size())/brace.h;draw(out,brace);
    }
    unsigned spent=0;
    for(unsigned i=0;i<5;++i){
        if(i<r.combo.size()){
            auto& [cost,name]=r.combo[i];spent+=cost;
            number(out,combo(7+i),std::to_string(i+1));
            label(out,combo(12+i),name,195);
            if(r.capacity){
                number(out,combo(17+i),std::to_string(cost));
                auto glyph=combo(22+i);
                if(r.actor==1){
                    // The weapon-family glyphs share the inventory's 16x8
                    // atlas. Use normalized tiles to support Custom artwork.
                    const unsigned tile=r.swingGlyphs[i];
                    if(glyph.texture&&((i==0&&tile==5)||(i==1&&tile==4)))draw(out,glyph);
                    else if(glyph.tint[3]>0){
                        glyph.texture=swingAtlas_;draw(out,glyph);
                        const float u=(5+tile)/16.f;
                        out.back().uv={u,7/8.f,u+1/16.f,1};
                    }
                }else if(glyph.texture)draw(out,glyph);
            }
        }
        else if(!member_&&!inBattle_&&i==r.combo.size())label(out,combo(12+i),labels_.at(39),170);
        draw(out,combo((gearSlot_==4+i?32:27)+i));
    }
    if(r.capacity)number(out,combo(5),std::to_string(spent)+"/"+std::to_string(r.capacity));
    if(!r.voltyTab)return;
    for(unsigned i:{0,1,3})draw(out,volty(i));
    label(out,volty(2),labels_.at(18),177);
}

void FieldMenu::initFriends(){
    readPanels("field-friends");
    std::ifstream in(assets_.resolve("Config/field-friend-data.txt").path);
    std::string key;unsigned count;
    require(bool(in>>key>>count)&&key=="RADIATA_FIELD_FRIENDS_V1"&&count&&count<1024);
    book_.resize(count);
    for(auto& c:book_){
        require(bool(in>>c.actor>>c.initial>>c.alphabetical>>c.racial>>std::quoted(c.name)
                  >>std::quoted(c.race)>>std::quoted(c.gender)>>std::quoted(c.description))&&c.initial<=2&&c.actor<1024);
        std::replace(c.description.begin(),c.description.end(),'|','\n');
        auto letters=std::count_if(c.name.begin(),c.name.end(),[](unsigned char ch){return (ch&192)!=128;});
        c.masked.assign(std::min<size_t>(20,letters),'?');
    }
    require(!(in>>key));
}
void FieldMenu::sortContacts(){
    std::sort(book_.begin(),book_.end(),[&](const auto& a,const auto& b){
        if(byRace_)return std::tie(a.racial,a.actor)<std::tie(b.racial,b.actor);
        return std::tie(a.alphabetical,a.actor)<std::tie(b.alphabetical,b.actor);
    });
    contact_=0;
}
FieldMenu::Result FieldMenu::contacts(uint32_t pressed,const MenuActions& mouse){
    using namespace PadButton;
    int size=int(book_.size());
    if(page_==Biography){
        if((pressed&(Cross|Circle|Triangle))||mouse.back){biography_.reset();page_=Friends;return {1};}
        return {};
    }
    if((pressed&(L1|R1))||mouse.activate==2000||mouse.activate==2001){
        byRace_=!byRace_;sortContacts();return {0};
    }
    auto old=contact_;
    int step=(pressed&Up)?-1:(pressed&Down)?1:mouse.steps;
    if(pressed&Left)step=-10;
    if(pressed&Right)step=10;
    auto target=mouse.activate?mouse.activate:mouse.focus;
    if(target&&*target<book_.size())contact_=*target;
    contact_=unsigned((int(contact_)+size+step%size)%size);
    if((pressed&Cross)||mouse.activate){
        auto& current=book_[contact_];
        if(!current.status)return {2};
        const auto read=current.status==1?current.actor:0;
        current.status=2;enter(Biography);return {1,false,false,read};
    }
    return {old!=contact_?0:-1};
}
void FieldMenu::friends(Canvas& out,float age)const{
    for(auto& layer:panels_.at(700).slots)draw(out,layer);
    if(page_==Biography){
        auto& c=book_.at(contact_);auto& b=panels_.at(708).slots;
        auto face=b[12];face.texture=biography_;
        draw(out,face);draw(out,b[13]);
        for(unsigned i=0;i<3;++i)label(out,b[i],labels_.at(48+i),92);
        label(out,b[3],c.name,210);label(out,b[4],c.race,210);label(out,b[5],c.gender,210);
        label(out,b[6],c.description,350);
        draw(out,b[11]);number(out,b[10],std::to_string(contact_+1)+"/"+std::to_string(book_.size()));
        return;
    }
    auto& footer=panels_.at(702).slots;
    auto found=std::count_if(book_.begin(),book_.end(),[](auto& c){return c.status!=0;});
    draw(out,footer[0]);number(out,footer[1],std::to_string(found)+"/"+std::to_string(book_.size()));
    label(out,footer[2],labels_.at(46),84);
    auto row=[&](unsigned i){return panels_.at(714).at(i,age);};
    for(unsigned i:{1,0,2,5,6})draw(out,row(i));
    label(out,row(3),labels_.at(47),120);label(out,row(4),labels_.at(byRace_?52:51),100);
    unsigned top=contact_/10*10;
    for(unsigned i=0;i<10&&top+i<book_.size();++i){
        auto& c=book_[top+i];auto name=row(7+i);
        if(c.status==1)draw(out,row(18+i));
        label(out,name,c.status?c.name:c.masked,245);
        if(top+i==contact_){
            draw(out,row(29+i));
            auto cursor=panels_.at(2).slots.at(0);cursor.x+=name.x-350;cursor.y+=name.y-213;draw(out,cursor);
        }
    }
}

bool FieldMenu::equippedRow(unsigned row)const{
    return page_!=GearList&&row<rows_.size()&&worn_.contains(rows_[row])&&(!row||rows_[row-1]!=rows_[row]);
}
BagRemoval FieldMenu::removal()const{
    const auto& bag=save_.progress.inventory;
    auto it=save_.itemChanges.find({1,heldItem_});
    const auto delta=it==save_.itemChanges.end()?0:it->second;
    return {heldItem_,discardCount_,database_.at(heldItem_).flags,
            bag.contains(heldItem_)?bag.at(heldItem_):0u,
            unsigned(delta>0&&worn_.contains(heldItem_)),delta};
}
void FieldMenu::filter(){
    rows_.clear();index_=first_=0;
    // The lookup map's numeric order is not the order of the original
    // actor inventory. Retain grant sequence until the player selects Sort.
    auto remaining=bag_;
    auto append=[&](unsigned id,unsigned amount){
        if(!amount||!database_.contains(id))return;
        const auto cat=database_.at(id).category;
        const BagRule rule{database_.at(id).flags};
        if(rule.special()!=important_)return;
        const unsigned group=cat>=1&&cat<=3?2:cat==7?1:3;
        if(important_||!tab_||tab_==group)
            rows_.insert(rows_.end(),rule.slots(std::min(amount,rule.maxCopies())),id);
    };
    for(auto& item:starterItems_){
        if(auto it=remaining.find(item.first);it!=remaining.end()){
            append(it->first,it->second);remaining.erase(it);
        }
    }
    for(auto [id,amount]:remaining)append(id,amount);
    if(sorted_&&!important_){
        std::stable_sort(rows_.begin(),rows_.end(),[&](unsigned a,unsigned b){return order_.at(a)<order_.at(b);});
    }
}
void FieldMenu::refreshCombo(Member& r){
    const unsigned family=gear_.records().at(r.gear[0]).family();
    moves_=gear_.chain(save_);
    r.combo.clear();
    for(auto clip:moves_){
        const auto& a=gear_.attack(family,clip);
        r.swingGlyphs[r.combo.size()]=a.glyph;
        r.combo.emplace_back(a.cost,a.name);
    }
}
FieldGear::Chain FieldMenu::candidate(unsigned row)const{
    auto seq=moves_;
    auto slot=gearSlot_-4;
    auto clip=rows_.at(row);
    if(!clip)seq.erase(seq.begin()+slot);
    else if(slot==seq.size())seq.push_back(clip);
    else seq.at(slot)=clip;
    return seq;
}
bool FieldMenu::permitted(unsigned row)const{
    const auto& w=gear_.records().at(roster_.front().gear[0]);
    unsigned cp=0;
    for(auto clip:candidate(row))cp+=gear_.attack(w.family(),clip).cost;
    return cp<=w.cp();
}
FieldMenu::Result FieldMenu::editCombo(uint32_t pressed,const MenuActions& mouse){
    using namespace PadButton;
    if(mouse.back||pressed&(Triangle|Circle)){page_=Status;return {1};}
    auto old=index_;
    if(auto hover=mouse.activate?mouse.activate:mouse.focus;hover&&*hover<rows_.size())index_=*hover;
    const int n=int(rows_.size()),step=pressed&Up?-1:pressed&Down?1:mouse.steps;
    index_=unsigned((int(index_)+n+step%n)%n);
    if(!(pressed&Cross)&&!mouse.activate)return {index_!=old?0:-1};
    if(!gear_.setChain(save_,candidate(index_)))return {2};
    refreshCombo(roster_.front());
    page_=Status;
    Result result{1};result.combo=moves_;return result;
}
void FieldMenu::comboList(Canvas& out,float)const{
    const auto& panel=panels_.at(70).slots;
    const auto family=gear_.records().at(roster_.front().gear[0]).family();
    for(unsigned i:{0,1,47}){
        auto paper=panel[i];paper.x-=218;
        if(i<2){paper.sx=1.21f;paper.sy=1.88f;}
        else paper.sx=1;
        draw(out,paper);
    }
    auto title=panel[48];title.x-=218;label(out,title,labels_.at(16),245);
    for(unsigned i=0;i<rows_.size();++i){
        auto text=panel[2],cost=panel[11];
        text.x=82;text.y=66+32.f*i;cost.x=269;cost.y=text.y+6;
        if(i==index_){
            auto bar=panels_.at(190).slots.at(32);bar.x=58;bar.y=text.y+21;draw(out,bar);
            auto cursor=panels_.at(2).slots[0];cursor.x+=49-320;cursor.y+=text.y+17-240;draw(out,cursor);
        }
        if(!rows_[i]){label(out,text,labels_.at(38),203);continue;}
        const auto& a=gear_.attack(family,rows_[i]);
        auto glyph=panels_.at(190).slots.at(22);
        glyph.x=51;glyph.y=text.y+2;glyph.texture=swingAtlas_;
        if(!permitted(i))glyph.tint[3]=cost.tint[3]=text.tint[3]=.42f;
        draw(out,glyph);
        const float u=(5+a.glyph)/16.f;
        out.back().uv={u,7/8.f,u+1/16.f,1};
        label(out,text,a.name,202);number(out,cost,std::to_string(a.cost));
    }
}
FieldMenu::Result FieldMenu::changeGear(unsigned slot,unsigned item){
    const bool fromList=page_==GearList;
    if(inBattle_||!gear_.change(save_,slot,item))return {2};
    const auto oldIndex=index_,oldFirst=first_,oldTab=tab_;
    open(std::move(save_));
    gearSlot_=slot;
    if(fromList)enter(Status);
    else{
        enter(Items);
        tab_=oldTab;filter();index_=rows_.empty()?0:std::min(oldIndex,unsigned(rows_.size()-1));
        first_=std::min(oldFirst,index_);
    }
    return {1,false,false,0,0,0,slot+1,item};
}
FieldMenu::Result FieldMenu::equip(uint32_t pressed,const MenuActions& mouse){
    using namespace PadButton;
    if(mouse.back||(pressed&(Triangle|Circle))){
        if(page_==GearSlot)page_=Items;
        else enter(Status);
        return {1};
    }
    const auto hover=mouse.activate?mouse.activate:mouse.focus;
    const bool confirm=(pressed&Cross)||mouse.activate;
    int step=pressed&Down?1:pressed&Up?-1:mouse.steps;
    if(page_==GearList){
        if(pressed&L2)step=-8;
        if(pressed&R2)step=8;
        const auto before=index_;const int n=int(rows_.size());
        if(hover&&*hover<rows_.size())index_=*hover;
        index_=unsigned((int(index_)+n+step%n)%n);
        if(index_<first_)first_=index_;else if(index_>=first_+8)first_=index_-7;
        if(confirm)return changeGear(gearSlot_,rows_[index_]);
        return {index_!=before?0:-1};
    }
    const auto before=gearSlot_;
    const int offset=page_==GearSlot?2:0,n=offset?2:4+std::min(5,int(moves_.size()+1));
    if(hover&&*hover>=unsigned(offset)&&*hover<unsigned(offset+n))gearSlot_=*hover;
    if(!offset&&(pressed&(Left|Right)))gearSlot_=gearSlot_<4?4:0;
    gearSlot_=unsigned(offset+(int(gearSlot_)-offset+n+step%n)%n);
    if(!confirm)return {gearSlot_!=before?0:-1};
    if(page_==GearSlot)return changeGear(gearSlot_,heldItem_);
    if(gearSlot_>=4){
        const auto family=gear_.records().at(roster_.front().gear[0]).family();
        rows_.clear();
        for(unsigned i=0;i<gear_.skills(save_,family);++i)rows_.push_back(25+i);
        if(gearSlot_-4<moves_.size()&&moves_.size()>1)rows_.push_back(0);
        index_=gearSlot_-4<moves_.size()?moves_[gearSlot_-4]-25:0;
        first_=0;page_=ComboList;return {1};
    }
    if(FieldGear::slotLocked(save_,gearSlot_))return {2};
    rows_.clear();first_=index_=0;important_=false;
    if(gearSlot_>=2&&roster_.front().gear[gearSlot_])rows_.push_back(0);
    for(const auto& [id,count]:bag_)if(count&&gear_.selectable(save_,id,gearSlot_)&&!worn_.contains(id))rows_.push_back(id);
    if(rows_.empty())return {2};
    enter(GearList);
    return {1};
}
FieldMenu::Result FieldMenu::browse(uint32_t pressed,const MenuActions& mouse){
    using namespace PadButton;
    if((pressed&(Left|Right|L1|R1))||mouse.activate==1024||mouse.activate==1025){
        important_=!important_;filter();return {0};
    }
    if(!important_){
        if(mouse.activate&&*mouse.activate>=1030&&*mouse.activate<1034){
            tab_=*mouse.activate-1030;filter();return {0};
        }
        if((pressed&Select)||mouse.activate==1042){
            unsigned row=index_,start=first_;
            sorted_=true;filter();index_=row;first_=start;return {0};
        }
        if(pressed&(L3|R3)){
            tab_=(tab_+1)%4;filter();return {0};
        }
    }
    if(rows_.empty())return {};
    if((pressed&Square)||mouse.activate==1040){enter(Detail);return {1};}
    int step=(pressed&Up)?-1:(pressed&Down)?1:mouse.steps;
    const auto target=mouse.activate?mouse.activate:mouse.focus;
    if(pressed&L2)step=-8;else if(pressed&R2)step=8;
    auto old=index_;
    if(target&&*target<rows_.size())index_=*target;
    auto size=int(rows_.size());
    index_=unsigned((int(index_)+step%size+size)%size);
    if(index_<first_)first_=index_;else if(index_>=first_+8)first_=index_-7;
    if((pressed&Cross)||mouse.activate){
        const auto id=rows_[index_];
        if(equippedRow(index_))return {2};
        const auto cat=database_.at(id).category;
        const BagRule rule{database_.at(id).flags};
        discardLimit_=rule.discardable()?(rule.individual()?1u:bag_.at(id)):0;
        canUse_=cat>=1&&cat<=3
            ?!inBattle_&&!worn_.contains(id)&&gear_.selectable(save_,id,cat-1)
            :rule.usable(inBattle_)&&medicine_.quantity(save_,id,inBattle_);
        if(canUse_&&medicine_.remedy(id)&&std::none_of(roster_.begin(),roster_.end(),[&](const auto& p){
            return medicine_.eligible(save_,id,p.actor,inBattle_);
        }))canUse_=false;
        if(!canUse_&&!discardLimit_)return {2};
        action_=canUse_?0:1;
        heldItem_=id;
        enter(ItemAction);
        return {1};
    }
    return {old!=index_?0:-1};
}
void FieldMenu::refreshHealing(){
    // All quantities, including scripted grants, belong to the same inventory
    // view. Rebuild only its current filter, without losing the category or
    // scrolling to the first row after the final copy disappears.
    bag_[heldItem_]=medicine_.quantity(save_,heldItem_,inBattle_);
    refreshRows();
}
void FieldMenu::refreshRows(){
    const auto index=index_,first=first_;
    filter();
    if(!rows_.empty()){
        index_=std::min(index,unsigned(rows_.size()-1));
        first_=std::min(first,rows_.size()>8?unsigned(rows_.size()-8):0u);
    }
    for(auto& row:roster_){
        row.oldHp=row.hp;
        const auto found=save_.campaign.actors.find(row.actor);
        if(found!=save_.campaign.actors.end()&&found->second.maxHp>0){
            row.hp=unsigned(found->second.hp);
            row.maxHp=unsigned(found->second.maxHp);
            row.volty=unsigned(std::clamp(found->second.volty,0,100));
        }
    }
}
FieldMenu::Result FieldMenu::useItem(uint32_t pressed,const MenuActions& mouse){
    using namespace PadButton;
    const bool back=(pressed&(Circle|Triangle))||mouse.back;
    const bool confirm=(pressed&Cross)||mouse.activate;
    if(page_==ItemRecovery){
        // 30:409e90..40a120: the successful field display has two
        // intervals, 16 and 30 ticks. Its confirm is not a second use.
        if(back||confirm||60*std::chrono::duration<float>(Clock::now()-opened_).count()>=46)
            page_=Items;
        return {};
    }
    if(back){
        if(page_==DiscardConfirm)page_=discardLimit_>1?DiscardCount:ItemAction;
        else if(page_==DiscardCount)page_=ItemAction;
        else if(page_==ItemConfirm)page_=medicine_.book(heldItem_)||medicine_.escape(heldItem_)?ItemAction:ItemTarget;
        else if(page_==ItemTarget)page_=ItemAction;
        else page_=Items;
        return {1};
    }
    if(page_==DiscardCount){
        const auto old=discardCount_;
        const int delta=pressed&Up?1:pressed&Down?-1:pressed&Right?10:pressed&Left?-10:-mouse.steps;
        discardCount_=unsigned(std::clamp(int(discardCount_)+delta,1,int(discardLimit_)));
        if(!confirm)return {old==discardCount_?-1:0};
        if(mouse.activate&&*mouse.activate){page_=ItemAction;return {1};}
        answer_=0;enter(DiscardConfirm);return {1};
    }
    if(page_==ItemAction){
        const auto old=action_;
        auto hover=mouse.activate?mouse.activate:mouse.focus;
        if(hover&&*hover<2&&(*hover?discardLimit_!=0:canUse_))action_=*hover;
        if(((pressed&(Up|Down))||mouse.steps)&&canUse_&&discardLimit_)action_^=1;
        if(!confirm)return {old==action_?-1:0};
        if(mouse.activate&&*mouse.activate!=action_)return {2};
        if(action_){
            if(!discardLimit_)return {2};
            discardCount_=1;answer_=0;
            enter(discardLimit_>1?DiscardCount:DiscardConfirm);return {1};
        }
        if(!canUse_)return {2};
        const auto cat=database_.at(heldItem_).category;
        if(cat>=1&&cat<=3){
            if(cat<3)return changeGear(cat-1,heldItem_);
            gearSlot_=2;member_=0;enter(GearSlot);return {1};
        }
        member_=0;
        // 30:40b4f0 -> 40bb60: command books are read once by the leader,
        // with confirmation instead of a recipient list.
        if(inBattle_&&medicine_.opponent(heldItem_)){
            enter(Closed);
            return {1,false,false,0,heldItem_,0};
        }
        if(inBattle_&&medicine_.escape(heldItem_)){
            answer_=0;enter(ItemConfirm);return {1};
        }
        if(medicine_.book(heldItem_)){
            if(!medicine_.eligible(save_,heldItem_,1,inBattle_))return {2};
            answer_=0;enter(ItemConfirm);
        }else enter(ItemTarget);
        return {1};
    }
    auto move=[&](unsigned& index,unsigned count){
        const auto before=index;
        auto hover=mouse.activate?mouse.activate:mouse.focus;
        if(hover&&*hover<count)index=*hover;
        const int step=(pressed&Up)?-1:(pressed&Down)?1:mouse.steps;
        index=unsigned((int(index)+int(count)+step%int(count))%int(count));
        return before!=index?0:-1;
    };
    if(page_==ItemTarget){
        const bool group=medicine_.party(heldItem_);
        const int cue=group?-1:move(member_,unsigned(roster_.size()));
        if(!confirm)return {cue};
        if((mouse.activate&&*mouse.activate>=roster_.size())||
           !medicine_.eligible(save_,heldItem_,roster_[member_].actor,inBattle_))return {2};
        answer_=0;enter(ItemConfirm);return {1};
    }
    const int cue=move(answer_,2);
    if(!confirm)return {cue};
    if(mouse.activate&&*mouse.activate>=2)return {2};
    if(page_==DiscardConfirm){
        if(answer_){page_=discardLimit_>1?DiscardCount:ItemAction;return {1};}
        auto request=removal();
        if(!request.apply(save_)){page_=Items;return {2};}
        bag_=visibleStock(save_,database_,starterItems_,worn_);
        refreshRows();page_=Items;
        Result result{1};result.discard=request;return result;
    }
    if(answer_){page_=medicine_.book(heldItem_)||medicine_.escape(heldItem_)?ItemAction:ItemTarget;return {1};}
    if(inBattle_&&medicine_.escape(heldItem_)){enter(Closed);return {1,false,false,0,heldItem_,1};}
    auto& member=roster_[member_];
    const unsigned actor=member.actor;
    std::array<unsigned,4> before;
    for(unsigned i=0;i<4;++i)before[i]=save_.progress.boost(actor,i);
    if(!medicine_.use(save_,heldItem_,actor,inBattle_)){page_=ItemAction;return {2};}
    for(unsigned i=0;i<4;++i)
        member.stats[i]=std::min(999u,member.stats[i]+save_.progress.boost(actor,i)-before[i]);
    refreshHealing();
    // The field and combat owners reapply this one request to authoritative
    // state. The menu never writes its suspended snapshot back over the game.
    enter(inBattle_?Closed:ItemRecovery);
    return {94,false,false,0,heldItem_,actor};
}
void FieldMenu::itemPrompt(Canvas& out,float age)const{
    // Physical 30:408040/408170 and 4085a0/408680: action panel 86
    // uses pages 21 and 22, confirmation 136 pages 24 through 26.
    const bool action=page_==ItemAction;
    const auto& panel=panels_.at(action?86:136);
    draw(out,panel.at(0,age));draw(out,panel.at(1,age));
    if(!action){
        draw(out,panel.at(2,age));
        if(page_==DiscardCount||page_==DiscardConfirm){
            const auto message=labels_.at(page_==DiscardCount?22:24)+" x"+std::to_string(discardCount_);
            label(out,panel.at(3,age),message,160);
        }else label(out,panel.at(3,age),labels_.at(24),160);
    }
    for(unsigned i=0;i<2;++i){
        const auto slot=(action?2:4)+i*2;
        auto text=panel.at(slot,age);
        if(action&&(i?!discardLimit_:!canUse_))text.tint={40/128.f,40/128.f,40/128.f,1};
        draw(out,panel.at(slot+1,age));
        const auto heading=action&&!i&&database_.at(heldItem_).category>=1&&database_.at(heldItem_).category<=3?15u:
            action&&!i&&medicine_.book(heldItem_)?23u:(action?21:25)+i;
        label(out,text,labels_.at(heading),86);
        if(i==(action?action_:page_==DiscardCount?0:answer_)){
            auto cursor=panels_.at(2).slots.at(0);
            cursor.x+=text.x-320;cursor.y+=text.y+22-240;
            draw(out,cursor);
        }
    }
}
void FieldMenu::icon(Canvas& out,Slot s,const Item& d)const{
    s.texture=d.icons;
    draw(out,s);
    const float u=(d.tile%16)/16.f,v=(d.tile/16)/8.f;
    out.back().uv={u,v,u+1/16.f,v+1/8.f};
}
void FieldMenu::items(Canvas& out,float age)const{
    auto part=[&](unsigned i){return panels_.at(70).at(i,age);};
    auto count=[&](unsigned i){return panels_.at(134).at(i,age);};
    draw(out,count(3));
    if(!rows_.empty()&&rows_[index_]){
        auto& detail=panels_.at(132);draw(out,detail.at(0,age));
        label(out,detail.at(2,age),database_.at(rows_[index_]).brief,250);
    }
    if(!important_&&page_!=GearList){
        auto caption=count(0),quantity=count(1);
        caption.tint[3]=quantity.tint[3]=1;
        draw(out,count(2));label(out,caption,labels_.at(20),100);
        const auto total=BagRule::used(database_,bag_,false);
        number(out,quantity,std::to_string(total)+"/100");
        for(unsigned i=0;i<4;++i)for(int j=0;j<2;++j){
            auto t=panels_.at(104+2*i).at(j,age);
            if(i==tab_&&!j)t.texture=panels_.at(76).slots.at(1).texture;
            draw(out,t);
        }
    }
    auto paper=part(1),header=part(47);
    if(important_)paper.texture=panels_.at(76).slots.at(0).texture;
    paper.tint={1,1,1,1};header.tint[3]=100/128.f;
    draw(out,part(0));draw(out,paper);draw(out,header);
    if(!important_)draw(out,part(51));
    label(out,part(48),labels_.at(page_==GearList?14:important_?45:44),202);
    if(page_!=GearList)for(unsigned arrow:{0,1}){
        auto anchor=part(49+arrow);
        auto& panel=panels_.at(516+2*arrow);
        for(unsigned layer:{0,1}){
            auto s=panel.at(layer,std::fmod(age,float(panel.offsets.size())));
            s.x+=anchor.x;s.y+=anchor.y;draw(out,s);
        }
    }
    for(unsigned i=0;i<8;++i){
        const auto row=first_+i;
        if(row>=rows_.size())break;
        auto id=rows_[row];
        auto name=part(2+i),amount=part(11+i),tile=part(20+i);
        if(row==index_){
            auto line=panels_.at(4).slots.at(0);
            line.y=part(29+i).y;draw(out,line);
        }
        if(id){
        auto& d=database_.at(id);
        icon(out,tile,d);
        if(equippedRow(row))draw(out,part(38+i));
        if(important_||equippedRow(row))
            name.tint=amount.tint=scene::Vec4{40/128.f,40/128.f,40/128.f,1};
        label(out,name,d.name,245);number(out,amount,std::to_string(BagRule{d.flags}.individual()?1:bag_.at(id)));
        }else label(out,name,labels_.at(38),245);

        if(row==index_){
            if(page_==Items||page_==GearList){
                auto cursor=panels_.at(2).slots.at(0);
                cursor.x+=tile.x-320;cursor.y+=part(29+i).y+10-240;draw(out,cursor);
            }
        }
    }
    if(!rows_.empty()){
        auto marker=panels_.at(364).slots.at(0);
        marker.y+=part(2).y-70;
        if(rows_.size()>8)marker.y+=224.f*first_/float(rows_.size()-8);
        draw(out,marker);
    }
}

FieldMenu::Canvas FieldMenu::sprites()const{
    Canvas out;
    if(!active())return out;
    float age=60*std::chrono::duration<float>(Clock::now()-opened_).count();
    if(page_==Settings){
        out=artwork_.sprites(settings_,true);
        for(auto& s:out)for(auto& v:s.tint)v=std::clamp(v,0.f,1.f);
    }else{
        root(out,age);
        if(page_==Root||page_==MemberSelect||page_==ItemTarget||page_==ItemConfirm||page_==ItemRecovery)
            hud(out,age);
        if(page_==Status||page_==GearSlot||page_==ComboList)status(out,age);
        if(page_==ComboList)comboList(out,age);
        if(page_==GearList)items(out,age);
        const bool dropping=page_==DiscardCount||page_==DiscardConfirm;
        if(page_==Items||page_==Detail||page_==ItemAction||dropping)items(out,page_==Items?age:9);
        if(page_==ItemAction||page_==ItemConfirm||dropping)itemPrompt(out,age);
        if(page_==Detail){
            const auto& item=database_.at(rows_.at(index_));
            paf::itemDetail(detail_,age,item.name,item.description,picture_,
                [&](Slot s){draw(out,s);},
                [&](Slot s,const auto& text,float width,float leading){label(out,s,text,width,leading);});
        }
        if(page_==Friends||page_==Biography)friends(out,age);
    }
    paf::clip(out);return out;
}
}
