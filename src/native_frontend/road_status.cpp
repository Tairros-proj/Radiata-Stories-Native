#include "road_status.h"
#include "native_menu.h"
#include "scene_audio.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <stdexcept>

namespace radiata::frontend {
namespace {
using Canvas=std::vector<gpu::CanvasSprite>;
using Color=scene::Vec4;
using Texture=gpu::TextureHandle;

void check(bool ok){
    if(!ok)throw std::runtime_error("Invalid party battle HUD data");
}
Color tint(std::istream& in){
    Color c;
    for(size_t i=0;i<c.size();++i){
        auto& v=c[i];
        check(bool(in>>v)&&v>=0&&v<=(i==3?128:255));v/=128;
    }
    return c;
}
struct Slot {
    float x,y,w,h,sx,sy,u,v;
    Color left,right;
    Texture image;
    Slot at(const Slot& anchor) const {
        auto s=*this;
        s.x+=anchor.x;s.y+=anchor.y;
        return s;
    }
};
void draw(Canvas& out,const Slot& s,const Texture& image,const Color& uv,float fraction=1){
    if(fraction<=0)return;
    check(bool(image));
    gpu::CanvasSprite sprite{image,{s.x/640,s.y/480,(s.x+s.w*s.sx*fraction)/640,
                                   (s.y+s.h*s.sy)/480},uv,s.left};
    if(s.left!=s.right)sprite.rightTint=s.right;
    out.push_back(std::move(sprite));
}
void draw(Canvas& out,const Slot& s,float fraction=1){
    draw(out,s,s.image,{s.u/512,s.v/256,(s.u+s.w*fraction)/512,(s.v+s.h)/256},fraction);
}
// Result tracks start outside the authored viewport. When centering that
// viewport on a wider display, keep the offscreen sections hidden. Clip UVs
// and the two-color fades by the same fraction as the painted rectangle.
void clipResults(Canvas& out,size_t first){
    size_t write=first;
    for(size_t i=first;i<out.size();++i){
        auto& s=out[i];
        const float x=s.bounds[0],end=s.bounds[2];
        if(end<=0||x>=1||x>=end)continue;
        if(x<0||end>1){
            const float left=std::max(0.f,x),right=std::min(1.f,end);
            const float a=(left-x)/(end-x),b=(right-x)/(end-x);
            const float u=s.uv[0],v=s.uv[2];
            s.bounds[0]=left;s.bounds[2]=right;
            s.uv[0]=std::lerp(u,v,a);s.uv[2]=std::lerp(u,v,b);
            if(s.rightTint)for(size_t j=0;j<4;++j){
                const float start=s.tint[j],finish=(*s.rightTint)[j];
                s.tint[j]=std::lerp(start,finish,a);
                (*s.rightTint)[j]=std::lerp(start,finish,b);
            }
        }
        if(i!=write)out[write]=std::move(s);
        ++write;
    }
    out.resize(write);
}
struct Item {
    std::string name;
    unsigned tile;
    Texture atlas;
};

// PAF motion is relative, while the shared HUD table stores the settled
// positions. Precompute offsets so the entire card (including dynamic text)
// follows the author's track from either side.
struct Slide {
    std::vector<float> enter,leave;
    void read(std::istream& in,unsigned panel){
        unsigned id,n;
        check(bool(in>>id>>n)&&id==panel&&n>0&&n<=30);
        for(auto* path:{&enter,&leave}){
            path->push_back(0);
            for(unsigned i=0;i<n;++i){
                int dx;
                check(bool(in>>dx)&&dx>=-640&&dx<=640);
                path->push_back(path->back()+float(dx));
            }
        }
        check(enter.back()!=0&&enter.back()==-leave.back());
        const auto delta=enter.back();
        for(float& x:enter)x-=delta;
    }
    unsigned ticks()const{return unsigned(enter.size()-1);}
    float offset(unsigned age,unsigned closing)const{
        return closing?leave[std::min(closing,ticks())]:enter[std::min(age,ticks())];
    }
};

struct Spark {
    Slot sprite{};
    struct Key {unsigned tick;float u,v;};
    std::vector<Key> keys;
    unsigned duration=0;
    void read(std::istream& in,Texture image){
        auto& s=sprite;
        check(image&&bool(in>>s.x>>s.y>>s.w>>s.h>>s.sx>>s.sy)&&s.w>0&&s.h>0&&
              s.x>=0&&s.x<=s.w&&s.y>=0&&s.y<=s.h&&s.sx>0&&s.sy>0&&s.sx<=4&&s.sy<=4);
        s.image=std::move(image);
        s.x*=-s.sx;s.y*=-s.sy;
        s.left=s.right=tint(in);
        unsigned n;
        check(bool(in>>duration>>n)&&n&&n<=duration&&duration<=120);
        for(unsigned i=0;i<n;++i){
            Key k{};
            check(bool(in>>k.tick>>k.u>>k.v)&&(i?k.tick>keys.back().tick:k.tick==0)
                &&k.tick<duration&&k.u>=0&&k.u+s.w<=513&&k.v>=0&&k.v+s.h<=256);
            keys.push_back(k);
        }
    }
    void append(Canvas& out,const Slot& anchor,unsigned t)const{
        if(t>=duration)return;
        auto s=sprite.at(anchor);
        for(const auto& k:keys){
            if(k.tick>t)break;
            s.u=k.u;s.v=k.v;
        }
        // The last cell of each row includes the far edge of the atlas.
        s.w=std::min(s.w,512.f-s.u);
        draw(out,s);
    }
};
}

struct RoadStatus::Impl {
    gpu::TextureAssets textures;
    BitmapFont font;
    Texture digits;
    std::optional<PartyGrowth> growth;
    mutable std::map<unsigned,Texture> portraits;
    std::map<unsigned,Item> items;
    std::map<std::pair<unsigned,unsigned>,Slot> slots;
    const Slot& slot(unsigned id,unsigned n) const {return slots.at({id,n});}
    std::array<std::string,5> statNames;
    std::map<unsigned,PartyGrowth::Gains> bases;
    unsigned leader=0;
    Slide tally,loot,party,level;
    Slide listing,recipient,commands;
    std::string itemPrompt,targetPrompt,all;
    std::vector<unsigned> itemIds;
    Spark spark;
    BattleResults results;

    void readResults(std::istream& in){
        std::string magic;
        unsigned n;
        check(bool(in>>magic>>leader>>n)&&magic=="RADIATA_ROAD_RESULTS_V1"&&
              growth->members.contains(leader)&&n==growth->members.size());
        for(auto& name:statNames)check(bool(in>>std::quoted(name))&&!name.empty());
        for(unsigned i=0;i<n;++i){
            unsigned id;
            PartyGrowth::Gains base{};
            check(bool(in>>id>>base.hp)&&base.hp&&base.hp<=9999&&growth->members.contains(id));
            for(auto& v:base.stats)check(bool(in>>v)&&v<=999);
            check(bases.emplace(id,base).second);
        }
        tally.read(in,100);loot.read(in,106);party.read(in,114);level.read(in,120);
        spark.read(in,textures.find("level-up"));
        check(!(in>>magic));
    }

    void readSlots(std::istream& in,unsigned expected,unsigned panel=0){
        std::string key;
        unsigned count;
        check(bool(in>>count)&&count==expected);
        for(unsigned i=0;i<count;++i){
            unsigned id,n;
            Slot s{};
            check(bool(in>>id>>n>>key>>s.x>>s.y>>s.w>>s.h>>s.sx>>s.sy>>s.u>>s.v));
            check(!panel||(id==panel&&n==i));
            check(std::abs(s.x)<=1024&&std::abs(s.y)<=512&&s.w>0&&s.h>0&&s.sx>.1f&&
                  s.sy>.1f&&s.sx<=4&&s.sy<=4&&s.u>=0&&s.v>=0&&s.u+s.w<=512&&s.v+s.h<=256);
            s.left=tint(in);s.right=tint(in);
            if(key!="-"){s.image=textures.find(key);check(bool(s.image));}
            check(slots.emplace(std::make_pair(id,n),std::move(s)).second);
        }
    }
    explicit Impl(const AssetProfiles& assets):
        textures(assets.resolve("Config/roadbattle-textures.txt").path,[&assets](const auto& path){
            const auto file=assets.resolve(path);
            return gpu::TextureAssets::File{file.path,file.original};
        },gpu::TextureAssets::Storage::Streamed),font(assets.resolve("Config/dialogue-font.txt").path,textures),
        digits(textures.find("meters")){
        std::ifstream in(assets.resolve("Config/roadbattle-hud.txt").path);
        std::string key;
        unsigned count=0;
        check(bool(digits));
        growth.emplace(in);
        readSlots(in,110);
        for(unsigned i=1;i<=9;++i)check(slots.contains({250,i}));
        check(slots.contains({252,0})&&slots.contains({252,55}));
        check(!(in>>key));
        std::ifstream timeline(assets.resolve("Config/roadbattle-results.txt").path);
        readResults(timeline);
        std::ifstream quick(assets.resolve("Config/roadbattle-items.txt").path);
        unsigned kind,mask,visible;
        check(bool(quick>>key>>kind>>mask>>visible>>std::quoted(itemPrompt)>>std::quoted(targetPrompt)>>std::quoted(all))
              &&key=="RADIATA_BATTLE_ITEMS_V1"&&kind==7&&mask==1024&&visible==BattleBag::visible);
        listing.read(quick,36);readSlots(quick,32,36);
        recipient.read(quick,62);readSlots(quick,13,62);
        check(!(quick>>key));
        std::ifstream orders(assets.resolve("Config/battle-orders-panel.txt").path);
        check(bool(orders>>key)&&key=="RADIATA_ORDER_PANEL_V1");
        commands.read(orders,50);readSlots(orders,23,50);
        check(!(orders>>key));
        std::ifstream db(assets.resolve("Config/field-item-data.txt").path);
        check(bool(db>>key>>count)&&key=="RADIATA_FIELD_ITEMS_V1"&&count<=1024);
        for(unsigned i=0;i<count;++i){
            unsigned id,category,palette,flags;
            int heal;
            Item item{};
            check(bool(db>>id>>category>>item.tile>>palette>>heal>>flags
                          >>std::quoted(item.name)>>std::quoted(key)>>std::quoted(key))&&
                  id<1024&&item.tile<128&&palette<5);
            if(category==kind&&(flags&mask))itemIds.push_back(id);
            item.atlas=textures.find("items-"+std::to_string(palette));
            check(item.atlas&&items.emplace(id,std::move(item)).second);
        }
        check(!(db>>key));
        std::ifstream order(assets.resolve("Config/field-item-sort.txt").path);
        std::array<unsigned,1024> rank;
        for(auto& v:rank)check(bool(order>>v));
        std::stable_sort(itemIds.begin(),itemIds.end(),[&](unsigned a,unsigned b){return rank[a]<rank[b];});
    }

    Slot bagSlot(const BattleBag& bag,unsigned n)const{
        auto s=slot(bag.compact()?62:bag.orderPage?50:36,n);
        s.x+=(bag.compact()?recipient:bag.orderPage?commands:listing).offset(bag.age,0);
        return s;
    }
    void itemPanel(Canvas& out,const BattleBag& bag)const{
        auto part=[&](unsigned n){return bagSlot(bag,n);};
        const bool target=bag.compact();
        const unsigned prompt=target?1:bag.orderPage?19:28;
        draw(out,part(0));draw(out,part(prompt+1));
        label(out,part(prompt),bag.orderPage||bag.hostile?bag.heading:target?targetPrompt:itemPrompt,target?198.f:270.f);
        const auto& rows=bag.rows();
        if(!target&&bag.first)draw(out,part(prompt+2));
        if(!target&&bag.first+bag.visible<rows.size()){
            auto down=part(prompt+3);
            down.x-=down.w;down.y-=down.h;
            draw(out,down,down.image,{(down.u+down.w)/512,(down.v+down.h)/256,down.u/512,down.v/256});
        }
        for(unsigned i=0;i<bag.visible&&i+bag.start()<rows.size();++i){
            const auto& r=rows[i+bag.start()];
            auto name=part((target?8:1)+i);
            draw(out,part((target?3:10)+i));
            if(!r.enabled)name.left=name.right={.3125f,.3125f,.3125f,1};
            if(bag.orderPage)label(out,name,r.label,target?196.f:244.f);
            else if(bag.hostile)label(out,name,r.label,276);
            else if(target)label(out,name,bag.all?all:growth->members.at(r.id).name,196);
            else{
                label(out,name,items.at(r.id).name,245);
                auto count=part(19+i);
                count.left=count.right=name.left;
                number(out,count,r.count,2);
            }
            if(!bag.report&&i+bag.start()==bag.focus()){
                auto hand=name;hand.x-=31;hand.w=hand.h=32;hand.sx=hand.sy=1;
                hand.u=64;hand.v=32;hand.image=digits;hand.left=hand.right={1,1,1,1};
                draw(out,hand);
            }
        }
    }

    void label(Canvas& out,const Slot& s,const std::string& value,float available) const {
        auto glyphs=font.typeset(value,uint32_t(s.sx*4096),uint32_t(s.sy*4096));
        float extent=1;
        for(const auto& g:glyphs)extent=std::max(extent,g.bounds[0]+g.bounds[2]);
        const float fit=std::min(1.f,available/extent);
        constexpr float yScale=448.f/480;
        for(auto& g:glyphs){
            g.bounds[0]*=fit;g.bounds[1]=0;g.bounds[2]*=fit;g.bounds[3]*=yScale;
        }
        font.appendPositioned(out,glyphs,s.x,s.y*yScale,s.left);
    }
    // Result vtable 1651c8+80 -> 401380 -> 3f0860 specifies plane 44,
    // palette 4 and 20x32 cells at (0,224). 322c80 paints right to left.
    void number(Canvas& out,Slot s,unsigned value,unsigned columns) const {
        s.image=digits;s.v=224;s.w=20;s.h=32;
        s.x+=float(columns)*s.w*s.sx;
        do {
            s.x-=s.w*s.sx;
            s.u=float(value%10)*s.w;
            draw(out,s);
            value/=10;
        }while(value&&--columns);
    }
    void levelUp(Canvas& out,const BattleResults::Card& card,Slot anchor)const{
        if(!card.age)return;
        const auto leave=card.age>=card.leave?card.age-card.leave+1:0;
        anchor.x+=level.offset(card.age,leave);
        const auto part=[&](unsigned n){return slot(120,n).at(anchor);};
        const auto& base=bases.at(card.actor);
        const auto old=card.values(base,card.before);
        const auto values=card.age>=card.reveal?card.values(base,card.current):old;
        draw(out,part(0));draw(out,part(1));
        for(unsigned i=0;i<5;++i)label(out,part(2+i),statNames[i],i?72.f:92.f);
        for(unsigned i=0;i<6;++i){
            auto s=part(7+i);
            if(values[i]>old[i])s.left=s.right={110.f/128,65.f/128,40.f/128,1};
            number(out,s,values[i],i==0?2:i==1?4:3);
        }
        if(!leave&&card.age>=card.reveal)
            for(unsigned i=0;i<6;++i)if(values[i]>old[i])
                spark.append(out,part(13+i),card.age-card.reveal);
    }
    void condition(Canvas& out,const Slot& anchor,unsigned id,unsigned age)const{
        if(!id||id>9)return;
        // PAF 252 moves the plate and the inlaid icon together. The last
        // portion is a rest; do not advance on redraws or while paused.
        const auto pose=std::prev(slots.upper_bound({252,age%56}));
        const auto plate=pose->second.at(anchor);
        draw(out,plate);
        draw(out,slot(250,id).at(plate));
    }
    void member(Canvas& out,const RoadResultRow& actor,unsigned index,bool showResults) const {
        auto& portrait=portraits[actor.actor];
        if(!portrait)portrait=textures.find("portrait-"+std::to_string(actor.actor));
        check(bool(portrait));
        const auto& card=results.cards[index];
        const bool prior=showResults&&!card.healed;
        const int hp=prior?card.hp:actor.hp,maxHp=prior?card.maxHp:actor.maxHp;
        const float ratio=std::clamp(float(hp)/float(std::max(1,maxHp)),0.f,1.f);
        if(!showResults){
            // Group 68 stores the three companions from right to left.
            const auto part=[&](unsigned n)->const Slot&{return slot(68,n+3-index);};
            draw(out,part(0));draw(out,part(21));
            draw(out,part(18),portrait,{0,0,1,1});
            draw(out,part(3));draw(out,part(6),ratio);
            if(hp>0)condition(out,part(24),actor.ailment,actor.ailmentAge);
            return;
        }
        auto anchor=slot(112,4+index);
        anchor.x+=party.offset(results.age,results.closing);
        const auto part=[&](unsigned n){return slot(114,n).at(anchor);};
        for(unsigned n:{0,10,11})draw(out,part(n));
        draw(out,part(1),portrait,{0,0,1,1});
        if(hp<=0)draw(out,part(9));
        if(actor.actor==leader)draw(out,part(12));
        draw(out,part(7));draw(out,part(8),ratio);
        const auto& state=card.current;
        label(out,part(2),growth->members.at(actor.actor).name,190);
        draw(out,part(3));number(out,part(4),state.level,2);
        draw(out,part(5));number(out,part(6),state.left,7);
        if(hp>0&&!results.closing&&results.age>=party.ticks())
            condition(out,part(13),prior?card.ailment:actor.ailment,results.age-party.ticks());
        levelUp(out,card,anchor);
    }
    void rewards(Canvas& out,std::span<const uint32_t> drops) const {
        const auto& headings=growth->headings;
        Slot a{},b{};
        a.x=tally.offset(results.age,results.closing);
        b.x=loot.offset(results.age,results.closing);
        const auto field=[&](unsigned i){return slot(100,i).at(a);};
        const auto row=[&](unsigned i){return slot(106,i).at(b);};
        for(unsigned i:{0,1,4})draw(out,field(i));
        label(out,field(2),headings[0],130);
        label(out,field(5),headings[1],130);
        number(out,field(3),results.remaining,7);number(out,field(6),results.coins,8);
        draw(out,row(0));draw(out,row(26));
        label(out,row(25),headings[2],290);
        std::vector<std::pair<unsigned,unsigned>> awards;
        for(auto id:drops){
            auto entry=std::find_if(awards.begin(),awards.end(),[id](auto a){return a.first==id;});
            if(entry==awards.end())awards.emplace_back(id,1);
            else ++entry->second;
        }
        // The sixth row is the scroll buffer, not a visible award row.
        for(unsigned i=0;i<awards.size()&&i<5;++i){
            const auto& item=items.at(awards[i].first);
            const float u=float(item.tile%16)/16,v=float(item.tile/16)/8;
            draw(out,row(19+i));
            draw(out,row(1+i),item.atlas,{u,v,u+1.f/16,v+1.f/8});
            label(out,row(7+i),item.name,230);
            number(out,row(13+i),awards[i].second,2);
        }
    }
};

RoadStatus::RoadStatus(const AssetProfiles& assets):impl_(std::make_unique<Impl>(assets)){}
RoadStatus::~RoadStatus()=default;
void RoadStatus::setForm(unsigned actor,const std::string& name,gpu::TextureHandle portrait){
    impl_->growth->members.at(actor).name=name;
    impl_->portraits[actor]=std::move(portrait);
}
const std::vector<unsigned>& RoadStatus::itemIds()const{return impl_->itemIds;}
void RoadStatus::layout(MenuPointer& pointer,const BattleBag& bag)const{
    constexpr float y=448.f/480;
    std::vector<MenuItem> hits;
    for(unsigned i=0;i<bag.visible&&i+bag.start()<bag.rows().size();++i){
        auto s=impl_->bagSlot(bag,(bag.compact()?8:1)+i);
        const float h=bag.compact()?32.f:36.f;
        hits.push_back({i+bag.start(),{s.x-28,s.y*y,s.x+(bag.compact()?197:285),(s.y+h)*y},true});
    }
    pointer.layout(bag.orderPage?82000+64*bag.orderPage+bag.first:77000+(bag.choosing()?1024+bag.item:bag.first),std::move(hits),true,true);
}
void RoadStatus::appendItems(Canvas& out,const BattleBag& bag,scene::ViewLayout layout)const{
    const auto first=out.size();
    impl_->itemPanel(out,bag);
    if(layout.scaleX()<1)clipResults(out,first);
    layout.place(std::span(out).subspan(first),scene::ViewLayout::Center);
}
void RoadStatus::begin(std::span<const RoadResultRow> rows,unsigned coins,unsigned xp){
    impl_->results.begin(*impl_->growth,rows,coins,xp);
}
bool RoadStatus::advance(bool pressed,SceneAudio& audio){
    const auto e=impl_->results.advance(*impl_->growth,pressed,impl_->level.ticks(),
                                       impl_->party.ticks());
    const auto cue=[&](unsigned id){
        if(audio.hasEffect(0,id))audio.effect(0,id,112,64,0);
    };
    // The per-row animations share cues. Avoid stacking the same sound
    // multiple times when one press advances more than one member.
    if(e.count)cue(16);
    if(e.skip)cue(1);
    if(e.level)cue(18);
    if(e.dismiss)cue(3);
    return e.done;
}
void RoadStatus::append(Canvas& out,std::span<const RoadResultRow> rows,scene::ViewLayout layout,
                        bool results,unsigned coins,unsigned xp,std::span<const uint32_t> drops) const {
    check(rows.size()<=4);
    const auto first=out.size();
    if(results){
        check(impl_->results.coins==coins&&impl_->results.award==xp);
        impl_->rewards(out,drops);
    }
    for(unsigned i=results?0:1;i<rows.size();++i)impl_->member(out,rows[i],i,results);
    if(results&&layout.scaleX()<1)clipResults(out,first);
    layout.place(std::span(out).subspan(first),results?scene::ViewLayout::Center:scene::ViewLayout::Right);
}
}
