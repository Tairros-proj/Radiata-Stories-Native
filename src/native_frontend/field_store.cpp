#include "field_store.h"
#include "field_menu.h"
#include "gamepad.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <set>
#include <stdexcept>

namespace radiata::frontend {
namespace {
constexpr uint32_t itemLimit=99, moneyLimit=99999999;
constexpr uint32_t less=2000,more=2001,confirm=2002,cancel=2003;
constexpr float scaleY=448.f/480;
int cycle(int n,int delta,int size){
    return size?(n+size+delta%size)%size:0;
}
void checkUI(bool ok){
    if(!ok)throw std::runtime_error("Invalid merchant UI catalog");
}
using paf::clip;
}

FieldChoices::FieldChoices(const AssetProfiles& assets,const gpu::TextureAssets& art)
    :sheet_(art.find("store/choice-balloons")){
    std::ifstream in(assets.resolve("Config/field-choices.txt").path);
    std::string token;
    checkUI(sheet_&&bool(in>>token)&&token=="RADIATA_FIELD_CHOICES_V1");
    for(unsigned i=0;i<anchors_.size();++i){
        for(auto& layer:anchors_[i])for(unsigned j=0;j<i+2;++j){
            auto& p=layer[j];
            checkUI(bool(in>>p.x>>p.y)&&p.x>=0&&p.x<640&&p.y>=0&&p.y<480);
        }
    }
    for(auto& t:tracks_){
        checkUI(bool(in>>t.duration>>t.px>>t.py>>t.w>>t.h)&&t.duration>0&&t.duration<=120
                &&t.w>0&&t.h>0&&t.w<=256&&t.h<=128&&t.px>=0&&t.px<t.w&&t.py>=0&&t.py<t.h);
        int previous=-1;
        for(auto& k:t.keys){
            checkUI(bool(in>>k.time>>k.u>>k.v)&&k.u>=0&&k.u<=512-t.w&&k.v>=0&&k.v<=256-t.h
                    &&k.time>previous&&k.time<t.duration);
            previous=k.time;
        }
        checkUI(!t.keys.front().time);
    }
    checkUI(!(in>>token));
}

std::vector<MenuItem> FieldChoices::targets(unsigned count,bool mirrored)const{
    const auto& choices=anchors_.at(count-2)[0];
    std::vector<MenuItem> items;
    const auto& t=tracks_[0];
    for(unsigned i=0;i<count;++i){
        auto [x,y]=choices[i];
        if(mirrored)x=640-x-t.w;
        items.push_back({i,{x+12,(y+12)*scaleY,x+t.w-12,(y+t.h-12)*scaleY}});
    }
    return items;
}

void FieldChoices::append(std::vector<scene::CanvasSprite>& out,const BitmapFont& font,
        std::span<const std::string> labels,unsigned selected,float frame,bool mirrored)const{
    const auto& pos=anchors_.at(labels.size()-2);
    checkUI(selected<labels.size()&&std::isfinite(frame)&&frame>=0);
    auto sprite=[&](int track,float x,float y,float scale,float opacity){
        const auto& t=tracks_[track];
        const float tick=std::fmod(frame,float(t.duration));
        const auto* key=&t.keys[0];
        for(const auto& k:t.keys)if(tick>=k.time)key=&k;
        x-=t.px*scale;y-=t.py*scale;
        out.push_back({sheet_,{x/640,y/480,(x+t.w*scale)/640,(y+t.h*scale)/480},
            {key->u/512.f,key->v/256.f,(key->u+t.w)/512.f,(key->v+t.h)/256.f},{1,1,1,opacity}});
    };
    // 2ed300: two half-cycle-spaced particles travel along the selected
    // path. They grow from .5 to 1.3 as their opacity rises to full.
    auto from=pos[1][selected],to=pos[2][selected];
    for(float phase:{0.f,50.f}){
        const float a=std::fmod(phase+1.5f*frame,100.f)*.01f;
        const float x=std::lerp(from.x,to.x,a);
        sprite(1,mirrored?640-x:x,std::lerp(from.y,to.y,a),.5f+.8f*a,a);
    }
    // The current answer is composited last. Both inactive paper and
    // lettering receive their original half-opacity tints (2ed734/2f0a74).
    for(unsigned i=0;i<labels.size();++i){
        const unsigned index=i==labels.size()-1?selected:i+(i>=selected);
        const bool active=index==selected;
        auto [x,y]=pos[0][index];
        if(mirrored)x=640-x-tracks_[0].w;
        sprite(0,x,y,1,active?1.f:.5f);
        auto glyphs=font.typeset(labels[index],2867,5734);
        float extent=1;
        for(auto& g:glyphs)extent=std::max(extent,g.bounds[0]+g.bounds[2]);
        const float fit=std::min(1.f,208/extent);
        for(auto& g:glyphs){
            auto& b=g.bounds;b[0]*=fit;b[2]*=fit;
            b[1]=(b[1]+b[3])*scaleY;b[3]*=scaleY;
        }
        const scene::Vec4 ink=active?scene::Vec4{.375f,.25f,.125f,1}:scene::Vec4{.375f,.375f,.375f,.5f};
        font.appendPositioned(out,glyphs,x+(256-extent*fit)*.5f,(y+(139-44)*.5f)*scaleY,ink);
    }
}

FieldStore::Catalog FieldStore::load(const AssetProfiles& assets){
    std::ifstream in(assets.resolve("Config/field-store.txt").path);
    std::string token;Catalog data;
    auto check=[](bool ok){if(!ok)throw std::runtime_error("Invalid field store data");};
    unsigned grants,items,stocks;
    check(bool(in>>token>>grants>>items>>stocks)&&token=="RADIATA_FIELD_STORE_V2"
        &&grants<=1024&&items<=1023&&stocks&&stocks<=1024);
    for(auto& s:data.labels)check(bool(in>>std::quoted(s))&&!s.empty()&&s.size()<=64);
    uint32_t id,n;
    for(unsigned i=0;i<grants;++i){
        check(bool(in>>id>>n)&&id<1024&&n<=(id?itemLimit:moneyLimit)&&data.grants.emplace(id,n).second);
    }
    for(unsigned i=0;i<items;++i){
        Product p{};
        check(bool(in>>id>>p.buy>>p.sell>>std::quoted(p.name))&&id&&id<1024&&p.buy&&p.buy<=moneyLimit
              &&p.sell<=p.buy&&!p.name.empty()&&p.name.size()<=128&&data.items.emplace(id,std::move(p)).second);
    }
    for(auto [item,amount]:data.grants)check(!item||data.items.contains(item));
    for(unsigned i=0;i<stocks;++i){
        uint32_t cue,size;
        check(bool(in>>cue>>size)&&cue&&size&&size<=items&&!data.stocks.contains(cue));
        std::set<uint32_t> seen;
        auto& row=data.stocks[cue];
        for(unsigned j=0;j<size;++j){
            check(bool(in>>id)&&data.items.contains(id)&&seen.insert(id).second);
            row.push_back(id);
        }
    }
    check(!(in>>token));
    return data;
}

void FieldStore::initialize(const AssetProfiles& assets,FieldProgress& progress){
    for(auto [id,n]:load(assets).grants)progress.inventory.try_emplace(id,n);
}

FieldStore::FieldStore(const AssetProfiles& assets,const gpu::TextureAssets& art)
    :catalog_(load(assets)),assets_(assets),gear_(assets),font_(assets.resolve("Config/dialogue-font.txt").path,art),choices_(assets,art){
    for(auto& [id,row]:FieldMenu::readItems(assets))rules_[id]={row.flags};
    loadUI(assets,art);
    // Merchant stock limits purchases only. F8 grants, field loot and
    // equipment removed from a slot can have a resale value independently.
    std::ifstream rates(assets.resolve("Config/field-resale.txt").path);
    std::string tag;
    unsigned n=0;
    checkUI(bool(rates>>tag>>n)&&tag=="RADIATA_RESALE_V1"&&n<1024);
    std::map<unsigned,unsigned> sell;
    while(n--){
        unsigned id=0,value=0;
        checkUI(bool(rates>>id>>value)&&id<1024&&value&&value<=moneyLimit&&sell.emplace(id,value).second);
    }
    checkUI(!(rates>>tag));
    std::ifstream data(assets.resolve("Config/field-item-data.txt").path);
    checkUI(bool(data>>tag>>n)&&tag=="RADIATA_FIELD_ITEMS_V1"&&n<=1024);
    while(n--){
        unsigned id,category,palette,heal,flags;
        Product p{};
        std::string brief;
        checkUI(bool(data>>id>>category>>p.tile>>palette>>heal>>flags>>std::quoted(p.name)
            >>std::quoted(brief)>>std::quoted(p.description))&&p.tile<128&&palette<5);
        if(!sell.contains(id)||p.description.empty())continue;
        if(auto old=catalog_.items.find(id);old!=catalog_.items.end()){
            checkUI(old->second.sell==sell.at(id));
            continue;
        }
        p.sell=sell.at(id);
        p.icons=art.find("notice/items-"+std::to_string(palette));checkUI(bool(p.icons));
        std::replace(p.description.begin(),p.description.end(),'|','\n');
        catalog_.items.emplace(id,std::move(p));
    }
    detailArt_=std::make_unique<gpu::TextureAssets>(assets.resolve("Config/field-item-detail-textures.txt").path,
        [&assets](const auto& path){
            auto f=assets.resolve(path);return gpu::TextureAssets::File{f.path,f.original};
        },gpu::TextureAssets::Storage::Streamed);
    std::ifstream links(assets.resolve("Config/field-item-pictures.txt").path);
    checkUI(bool(links>>tag>>n)&&tag=="RADIATA_FIELD_PICTURES_V1"&&n<=1024);
    while(n--){
        unsigned id;
        checkUI(bool(links>>id>>tag));
        if(auto it=catalog_.items.find(id);it!=catalog_.items.end())it->second.pictureKey=tag;
    }
}

void FieldStore::loadUI(const AssetProfiles& assets,const gpu::TextureAssets& art){
    std::ifstream in(assets.resolve("Config/field-store-ui.txt").path);
    std::string token;unsigned products,panels;
    const std::map<unsigned,unsigned> expected{{70,69},{106,69},{82,3},{130,4},{150,8},
        {110,5},{88,3},{2,1},{94,8},{364,7}};
    checkUI(bool(in>>token>>products>>panels)&&token=="RADIATA_FIELD_STORE_UI_V3"
            &&products==catalog_.items.size()&&panels==expected.size());
    for(auto& label:labels_)checkUI(bool(in>>std::quoted(label))&&!label.empty()&&label.size()<=80);
    for(unsigned i=0;i<products;++i){
        unsigned id,tile,palette,picture;
        checkUI(bool(in>>id>>tile>>palette>>picture)&&tile<128&&palette<5&&picture<511&&catalog_.items.contains(id));
        auto& p=catalog_.items.at(id);
        checkUI(!p.icons&&bool(in>>std::quoted(p.description))&&p.description.size()<=400);
        std::replace(p.description.begin(),p.description.end(),'|','\n');
        p.tile=tile;
        p.icons=art.find("notice/items-"+std::to_string(palette));checkUI(bool(p.icons));
        if(picture){
            p.picture=art.find("store/product-"+std::to_string(picture));
            checkUI(bool(p.picture));
        }
    }
    for(unsigned i=0;i<panels;++i){
        unsigned id,count,samples;
        checkUI(bool(in>>id>>count>>samples)&&expected.contains(id)&&expected.at(id)==count
                &&!panels_.contains(id)&&samples&&samples<=60);
        panels_[id].read(in,count,samples,art);
    }
    checkUI(!(in>>token));
}



float FieldStore::quantityOffset()const{
    // 2f8a54 -> 31b2f0 anchors the arrow strip to the selected rate slot.
    return list().slots.at(29+selection_-first_).y-240.f-6.f;
}

void FieldStore::open(FieldProgress& progress,uint32_t cue,const FieldSave* snapshot){
    if(!catalog_.stocks.contains(cue))throw std::runtime_error("Missing merchant inventory");
    merchant_=cue;
    progress_=&progress;
    FieldSave fallback;
    if(!snapshot){fallback.progress=progress;snapshot=&fallback;}
    stock_=FieldMenu::itemCounts(assets_,*snapshot);
    page_=Choice;mode_=selection_=first_=0;started_=Clock::now();
    refresh();
}

uint32_t FieldStore::count(uint32_t id)const{
    const auto it=progress_->inventory.find(id);
    return it==progress_->inventory.end()?0:it->second;
}
uint32_t FieldStore::price(uint32_t id)const{
    const auto& item=catalog_.items.at(id);
    if(mode_!=0)return item.sell;
    for(unsigned slot=2;slot<=3;++slot){
        auto found=progress_->counters.find(FieldGear::slotKey(slot));
        if(found==progress_->counters.end()||!gear_.fits(found->second,slot)||!found->second)continue;
        const auto& r=gear_.records().at(found->second);
        if(r.effect==0x2072)return std::max(1u,item.buy*(100-std::min(100u,r.operand))/100);
    }
    return item.buy;
}
int FieldStore::available(uint32_t id)const{
    const auto balance=count(0),owned=count(id),unit=price(id);
    if(!unit)return 0;
    if(!mode_)return int(std::min(balance/unit,BagRule::space(rules_,stock_,id)));
    return int(std::min(owned,(moneyLimit-std::min(balance,moneyLimit))/unit));
}
void FieldStore::refresh(){
    quantity_=1;
    rows_.clear();
    if(!mode_)rows_=catalog_.stocks.at(merchant_);
    else if(mode_==1){
        for(auto [id,n]:progress_->inventory)
            if(n&&catalog_.items.contains(id)&&price(id))rows_.push_back(id);
    }
    selection_=std::clamp(selection_,0,std::max(0,int(rows_.size())-1));
    scroll();
}
void FieldStore::scroll(){
    first_=std::clamp(first_,selection_-visible+1,selection_);
    first_=std::min(first_,std::max(0,int(rows_.size())-visible));
}
void FieldStore::trade(){
    const auto id=rows_.at(selection_);
    // Check again at commitment. Partial transfers, overflows and purchases
    // based on stale inventory are rejected without mutating either balance.
    if(quantity_>0&&quantity_<=available(id)){
        const auto quantity=uint32_t(quantity_);
        const auto total=quantity*price(id);
        auto& bag=progress_->inventory;
        auto& balance=bag[0];
        auto& owned=bag[id];
        if(mode_==0){owned+=quantity;balance-=total;stock_[id]+=quantity;}
        else {owned-=quantity;balance+=total;stock_[id]-=std::min(stock_[id],quantity);}
        std::cout<<"field_store action="<<catalog_.labels[mode_]<<" item="<<id<<" amount="<<quantity
                 <<" owned="<<owned<<" dagol="<<balance<<'\n';
        if(!owned)bag.erase(id);
    }
    page_=List;refresh();
}
void FieldStore::input(uint32_t pressed,const MenuActions& mouse){
    using namespace PadButton;
    if(!active())return;
    if((pressed&Circle)||mouse.back||mouse.activate==cancel){
        if(page_==Verify)page_=Quantity;
        else if(page_==Quantity||page_==Message||page_==Inspect)page_=List;
        else if(page_==List){page_=Choice;started_=Clock::now();}
        else progress_=nullptr;
        return;
    }
    if(page_==Message||page_==Inspect){
        if((pressed&(Cross|Square))||mouse.activate)page_=List;
        return;
    }
    if(page_==Quantity){
        const int maximum=available(rows_.at(selection_));
        if(!maximum){page_=List;refresh();return;}
        const int steps=!!(pressed&Right)-!!(pressed&Left)+!!(pressed&Up)-!!(pressed&Down)
            +int(mouse.activate==more)-int(mouse.activate==less)-mouse.steps;
        // 31af74 / 31b08c: a fresh press wraps at one and the current limit.
        quantity_=1+cycle(quantity_-1,steps,maximum);
        if((pressed&Cross)||mouse.activate==confirm){
            page_=Verify;answer_=0;promptStarted_=Clock::now();
        }
        return;
    }
    auto& cursor=page_==Choice?mode_:page_==Verify?answer_:selection_;
    const int size=page_==Choice?3:page_==Verify?2:int(rows_.size());
    int steps=mouse.steps+!!(pressed&Down)-!!(pressed&Up);
    if(page_==List)steps+=visible*(int(bool(pressed&(Right|R1)))-int(bool(pressed&(Left|L1))));
    cursor=cycle(cursor,steps,size);
    if(mouse.focus&&*mouse.focus<unsigned(size))cursor=int(*mouse.focus);
    if(mouse.activate&&*mouse.activate<unsigned(size))cursor=int(*mouse.activate);
    if(page_==List)scroll();
    if(page_==List&&size&&((pressed&Square)||mouse.activate==confirm)){
        const auto& p=catalog_.items.at(rows_.at(selection_));
        inspected_=p.picture;
        if(!inspected_&&!p.pictureKey.empty())inspected_=detailArt_->find(p.pictureKey);
        page_=Inspect;promptStarted_=Clock::now();return;
    }
    if(!(pressed&Cross)&&(!mouse.activate||*mouse.activate>=unsigned(size)))return;
    if(page_==Choice){
        if(mode_==2){progress_=nullptr;return;}
        page_=List;selection_=first_=0;refresh();started_=Clock::now();
    }else if(page_==Verify){
        if(answer_==0)trade();
        else page_=Quantity;
    }else if(!size){page_=Choice;started_=Clock::now();}
    else if(available(rows_[selection_])){
        page_=Quantity;quantity_=1;quantityStarted_=Clock::now();
    }else{
        page_=Message;promptStarted_=Clock::now();
    }
}
std::vector<MenuItem> FieldStore::hitBoxes()const{
    std::vector<MenuItem> items;
    auto add=[&](uint32_t id,float x,float y,float w,float h){
        items.push_back({id,{x,y*scaleY,x+w,(y+h)*scaleY}});
    };
    if(page_==Choice)return choices_.targets(3);
    if(page_==Verify){
        const auto& slots=panels_.at(94).slots;
        for(unsigned i=0;i<2;++i){
            const auto& s=slots[4+i];add(i,s.x-31,s.y-6,152,32);
        }
    }else if(page_==Quantity){
        const auto& arrow=panels_.at(110).slots[1];
        const float y=arrow.y+quantityOffset();
        add(more,arrow.x-8,y,arrow.width()+16,30);
        add(less,arrow.x-8,y+arrow.height()-30,arrow.width()+16,30);
        add(confirm,arrow.x-54,y+30,arrow.width()+108,arrow.height()-60);
    }else if(page_==Message||page_==Inspect){
        add(confirm,0,0,640,480);
    }else{
        for(int i=first_;i<std::min(int(rows_.size()),first_+visible);++i){
            const auto& s=list().slots.at(20+i-first_);
            add(unsigned(i),s.x-20,s.y-26,s.width()+30,32);
        }
        if(!rows_.empty()){
            const auto& detail=panels_.at(82).slots[1];
            add(confirm,detail.x,detail.y,detail.width(),detail.height());
        }
    }
    return items;
}
void FieldStore::layout(MenuPointer& pointer)const{
    if(active())pointer.layout(91000+page_*4096+mode_*1024+first_,hitBoxes(),true,true);
}

std::vector<scene::CanvasSprite> FieldStore::sprites()const{
    using scene::Vec4;
    std::vector<scene::CanvasSprite> out;
    if(!active())return out;
    const auto now=Clock::now();
    auto elapsed=[&](auto time){return 60.f*std::chrono::duration<float>(now-time).count();};
    const float age=elapsed(started_);
    auto box=[](float x,float y,float w,float h){return Vec4{x/640,y/480,(x+w)/640,(y+h)/480};};
    auto draw=[&](Slot s,float dx=0,float dy=0){
        checkUI(bool(s.texture));
        out.push_back({s.texture,box(s.x+dx,s.y+dy,s.width(),s.height()),{0,0,1,1},s.tint});
    };
    auto paper=[&](const Panel& panel,float time){
        draw(panel.at(0,time));draw(panel.at(1,time));
    };
    auto label=[&](Slot slot,const std::string& text,float width,float leading=28.f){
        auto glyphs=font_.typeset(text,uint32_t(slot.sx*4096),uint32_t(slot.sy*4096));
        if(glyphs.empty())return;
        float extent=1.f;
        for(auto& g:glyphs)extent=std::max(extent,g.bounds[0]+g.bounds[2]);
        const float stretch=std::min(1.f,width/extent);
        for(auto& g:glyphs){
            auto& b=g.bounds;
            b[0]*=stretch;b[2]*=stretch;
            b[1]=((b[1]+b[3])/b[3])*leading*scaleY;
            b[3]*=scaleY;
        }
        font_.appendPositioned(out,glyphs,slot.x,slot.y*scaleY,slot.tint);
    };
    auto cursor=[&](float x,float y){
        draw(panels_.at(2).slots[0],x-320,y-240);
    };
    auto number=[&](Slot s,uint32_t value){
        const auto& digits=panels_.at(130).slots[2].texture;
        auto str=std::to_string(value);
        const float width=20*s.sx;
        float x=s.x+s.width()-float(str.size())*width;
        for(char digit:str){
            float u=float(digit-'0')*.1f;
            out.push_back({digits,box(x,s.y,width,32*s.sy),{u,0,std::min(1.f,u+.1f),1},s.tint});
            x+=width;
        }
    };
    const auto& prompt=panels_.at(94);
    if(page_==Choice){
        choices_.append(out,font_,catalog_.labels,unsigned(mode_),age);
        clip(out);return out;
    }

    const auto& pos=list();
    paper(pos,age);
    draw(pos.at(65,age));
    label(pos.at(66,age),labels_[mode_],252);
    label(pos.at(67,age),labels_[2],85);
    label(pos.at(68,age),labels_[3],76);
    // The ninth row in the PAF is the masked offscreen scrolling slot.
    for(int i=0;i<visible;++i){
        draw(pos.at(20+i,age));
        if(first_+i>=int(rows_.size()))continue;
        const auto id=rows_[first_+i];
        const auto& item=catalog_.items.at(id);
        auto icon=pos.at(2+i,age),name=pos.at(11+i,age);
        auto rate=pos.at(29+i,age),owned=pos.at(38+i,age);
        // The 32-high inventory column uses a tighter baseline than the
        // portrait/dialogue font. Align the icon and digits with its ink.
        name.y-=8;icon.y-=6;rate.y-=6;owned.y-=6;
        if(!available(id))icon.tint[3]=name.tint[3]=rate.tint[3]=.5f;
        const float u=(item.tile%16)/16.f,v=(item.tile/16)/8.f;
        out.push_back({item.icons,box(icon.x,icon.y,icon.width(),icon.height()),{u,v,u+1/16.f,v+1/8.f},icon.tint});
        label(name,item.name,243);
        number(rate,price(id));number(owned,count(id));
        if(first_+i==selection_)cursor(icon.x,icon.y+25);
    }
    const auto& wallet=panels_.at(130);
    const auto& details=panels_.at(82);
    if(!rows_.empty()&&page_!=Verify){
        paper(details,age);
        auto text=details.at(2,age);
        const auto& desc=catalog_.items.at(rows_[selection_]).description;
        label(text,desc,248);
    }
    if(page_==Quantity||page_==Verify){
        const auto id=rows_.at(selection_);
        const auto cost=uint32_t(quantity_)*price(id);
        const float time=elapsed(quantityStarted_),dy=quantityOffset();
        const auto& sum=panels_.at(150);
        paper(sum,time);
        number(sum.at(2,time),cost);draw(sum.at(3,time));label(sum.at(4,time),labels_[4],85);
        number(sum.at(5,time),mode_?count(0)+cost:count(0)-cost);
        draw(sum.at(6,time));label(sum.at(7,time),labels_[5],85);
        const auto& qty=panels_.at(110);
        draw(qty.at(0,time),0,dy);draw(qty.at(1,time),0,dy);
        auto amount=qty.at(2,time);amount.y+=dy;
        number(amount,uint32_t(quantity_));
    }
    paper(wallet,age);number(wallet.at(2,age),count(0));draw(wallet.at(3,age));
    if(page_==Verify){
        const auto time=elapsed(promptStarted_);
        paper(prompt,time);draw(prompt.at(2,time));
        label(prompt.at(3,time),labels_[8],166);
        for(int i=0;i<2;++i){
            auto s=prompt.at(4+i,time);s.y-=6;
            draw(prompt.at(6+i,time));label(s,labels_[9+i],130);
            if(answer_==i)cursor(s.x-7,s.y+25);
        }
    }else if(page_==Message){
        const auto& popup=panels_.at(88);
        const auto time=elapsed(promptStarted_);
        paper(popup,time);
        label(popup.at(2,time),labels_[!mode_&&count(0)<price(rows_[selection_])?7:6],366);
    }else if(page_==Inspect){
        // Square (2f8b48), or click the description. PAF 364 uses the
        // large picture at record+2 rather than magnifying the list tile.
        const auto& panel=panels_.at(364);
        const auto& item=catalog_.items.at(rows_.at(selection_));
        const auto time=elapsed(promptStarted_);
        paf::itemDetail(panel,time,item.name,item.description,inspected_,draw,label);
    }
    clip(out);return out;
}
}
