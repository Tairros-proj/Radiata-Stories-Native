#include "combat_hud.h"
#include "combat_chain.h"
#include "camera.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace radiata::frontend {
namespace {
using Color=scene::Vec4;
using Sprites=std::vector<gpu::CanvasSprite>;
struct Part {
    gpu::TextureHandle atlas;
    float u,v,w,h,x,y,px,py,sx,sy;
    Color left,right;
};
using Tracks=std::map<std::string,std::map<unsigned,Part>>;
using Palette=std::map<std::string,std::vector<Color>>;
void check(bool ok){if(!ok)throw std::runtime_error("Invalid native combat HUD layout");}
Color color(std::istream& in){
    Color result{};
    for(size_t i=0;i<4;++i)check(bool(in>>result[i])&&result[i]>=0&&result[i]<=(i==3?1.f:2.f));
    return result;
}
std::ifstream catalog(const AssetProfiles& assets,const char* path,const char* magic,unsigned& count){
    const auto file=assets.resolve(path).path;check(std::filesystem::file_size(file)<=1024*1024);
    std::ifstream in(file);std::string header;
    check(bool(in>>header>>count)&&header==magic&&count>0&&count<=4096);return in;
}
// PAF sprite coordinates remain in authored pixels. UVs are normalized by
// the *original* atlas dimensions even for high resolution profile overrides.
Tracks load(const AssetProfiles& assets,const char* path,const char* magic,
            const gpu::TextureAssets& meters,const gpu::TextureAssets& damage,bool animated){
    Tracks result;unsigned count=0;auto in=catalog(assets,path,magic,count);
    std::string id,texture;
    while(count--){
        unsigned tick=0;Part s{};
        if(animated)check(bool(in>>tick)&&tick<3600);
        check(bool(in>>id>>texture>>s.u>>s.v>>s.w>>s.h>>s.x>>s.y>>s.px>>s.py>>s.sx>>s.sy));
        s.atlas=texture=="meters"||texture=="fills"?meters.find(texture):damage.find(texture);
        check(s.atlas&&s.u>=0&&s.v>=0&&s.w>0&&s.h>0&&s.u+s.w<=512&&s.v+s.h<=256&&
              std::abs(s.x)<=1280&&std::abs(s.y)<=896&&std::abs(s.px)<=512&&std::abs(s.py)<=256&&
              s.sx>0&&s.sy>0&&s.sx<=8&&s.sy<=8);
        s.left=color(in);s.right=animated?color(in):s.left;
        check(result[id].emplace(tick,std::move(s)).second);
    }
    check(!(in>>id));return result;
}
Palette effects(const AssetProfiles& assets){
    Palette out;unsigned count=0;auto in=catalog(assets,"Config/combat-meter-effects.txt","RADIATA_METER_EFFECTS_V1",count);
    unsigned tick=0;std::string id;
    while(count--){check(bool(in>>tick>>id)&&out[id].size()==tick);out[id].push_back(color(in));}
    check(!(in>>id)&&out.contains("vpPulse")&&out.contains("hpPulse")&&out.contains("trail"));return out;
}
void tint(Part& s,Color c){s.left=s.right=c;}
void sprite(Sprites& out,const Part& s,float x,float y,unsigned cell=0,float fill=1,bool bottomLeft=false,float canvasWidth=640){
    if(fill<=0||(s.left[3]==0&&s.right[3]==0))return;
    x+=s.x-s.px*s.sx;y+=s.y-s.py*s.sy;
    const float u=s.u+cell*s.w,w=s.w*fill;
    const float end=x+w*s.sx,bottom=y+s.h*s.sy;
    if(end<=0||bottom<=0||x>=canvasWidth||y>=480||end<=x||u+w<=u)return;
    check(u+w<=512);
    gpu::CanvasSprite item{s.atlas,{x/canvasWidth,y/480,end/canvasWidth,bottom/480},
        {u/512,s.v/256,(u+w)/512,(s.v+s.h)/256},s.left};
    if(s.left!=s.right){
        if(bottomLeft)item.bottomLeftTint=s.right;
        else item.rightTint=s.right;
    }
    out.push_back(std::move(item));
}
struct Level {
    float value=0,old=0;
    uint64_t changed=0;
    void set(float next,uint64_t tick){if(next!=value){old=value;changed=tick;value=next;}}
};
struct Popup {
    uint32_t target;uint64_t start;int value;bool friendly,recovery=false;
    uint64_t age(uint64_t tick)const{return tick>start?tick-start:0;}
};
}
struct CombatHud::Impl {
    Tracks layout,totals,impacts,full,hits;
    scene::CombatChainDisplay chain;
    uint32_t chainValue=0;
    uint64_t chainAt=0;
    bool exiting=false,punch=false;
    void drawChain(Sprites&)const;
    Palette colors;
    Level health,volty;
    int hp=0,maxHp=0,vp=0,total=0;
    uint64_t now=0,totalAt=0,sequence=0;
    bool cinematic=false,totalFriendly=false;
    std::vector<Popup> popups;
    explicit Impl(const AssetProfiles& assets):colors(effects(assets)){
        const auto resolve=[&](const auto& name){const auto f=assets.resolve(name);return gpu::TextureAssets::File{f.path,f.original};};
        gpu::TextureAssets meters(assets.resolve("Config/combat-meters.txt").path,resolve);
        gpu::TextureAssets damage(assets.resolve("Config/combat-damage.txt").path,resolve);
        layout=load(assets,"Config/combat-meter-layout.txt","RADIATA_METER_LAYOUT_V1",meters,damage,false);
        totals=load(assets,"Config/combat-total.txt","RADIATA_COMBAT_TOTAL_V1",meters,damage,true);
        impacts=load(assets,"Config/combat-impact.txt","RADIATA_COMBAT_IMPACT_V1",meters,damage,true);
        full=load(assets,"Config/combat-full.txt","RADIATA_COMBAT_FULL_V1",meters,damage,true);
        hits=load(assets,"Config/combat-hits.txt","RADIATA_COMBAT_HITS_V1",meters,damage,true);
        for(std::string prefix:{"in","out","punch"}){
            const unsigned last=prefix=="punch"?4:8;
            for(std::string kind:{"Digit0","Digit1","Shadow0","Shadow1","Label","Brush","BrushBottom"}){
                if(last==4&&(kind=="Label"||kind.starts_with("Brush")))continue;
                const auto& track=hits.at(prefix+kind);
                check(track.size()==last+1&&track.rbegin()->first==last);
            }
        }
        for(auto id:{"brush","max","round","vpPaper"})check(full.contains(id)&&full.at(id).begin()->first==0);
        for(const auto* id:{"hpPaper","vpPaper","hpPaperShadow","vpPaperShadow","round","roundShadow",
            "hpFill","vpFill","hpTrail","vpTrail","hpDigits","vpDigits","hpDigitsShadow","vpDigitsShadow"})
            check(layout.contains(id));
        for(auto id:{"brush","shadow","digits"})check(totals.contains(id));
        for(unsigned i=0;i<4;++i)for(auto id:{"digits","shadow"})check(impacts.contains(id+std::to_string(i)));
    }
    const Part& part(const char* id)const{return layout.at(id).begin()->second;}
    void drawMeters(Sprites& out)const;
    void drawImpact(Sprites& out,const Popup&,Anchor,float canvasWidth)const;
    void drawTotal(Sprites& out)const;
};
CombatHud::CombatHud(const AssetProfiles& assets,const scene::CombatHitActor& initial):impl_(std::make_unique<Impl>(assets)){
    update(0,initial,false);
}
CombatHud::~CombatHud()=default;
void CombatHud::update(uint64_t tick,const scene::CombatHitActor& actor,bool cinematic){
    auto& h=*impl_;check(tick>=h.now);h.now=tick;
    if(h.cinematic!=cinematic){h.cinematic=cinematic;h.popups.clear();h.total=0;h.chain={};h.chainValue=0;}
    h.maxHp=std::max(0,actor.stats.maxHp);h.hp=std::clamp(actor.hp,0,h.maxHp);
    h.vp=std::clamp(actor.volty.meter,0,100);
    h.health.set(h.maxHp?float(h.hp)/h.maxHp:0,tick);h.volty.set(float(h.vp)/100,tick);
    std::erase_if(h.popups,[&](const Popup& p){return p.age(tick)>h.impacts.at("digits0").rbegin()->first;});
}
void CombatHud::chain(uint32_t count,bool armed){
    auto& h=*impl_;
    if(h.cinematic)return;
    h.chain.step(count,armed);
    if(h.chain.event==scene::CombatChainEvent::None)return;
    h.chainAt=h.now;
    h.exiting=h.chain.event==scene::CombatChainEvent::End;
    h.punch=h.chain.event==scene::CombatChainEvent::Update;
    if(!h.exiting)h.chainValue=h.chain.value;
}
void CombatHud::Impl::drawChain(Sprites& out)const{
    if(!chainValue||(exiting&&now-chainAt>8))return;
    const std::string base=exiting?"out":"in";
    const unsigned age=unsigned(std::min<uint64_t>(now-chainAt,8));
    const auto& track=[&](const char* name)->const Part&{return hits.at(base+name).at(punch?8:age);};
    const auto paint=[&](const Part& top,Color bl,Color br){
        const auto start=out.size();sprite(out,top,0,0);
        if(out.size()!=start){out.back().bottomLeftTint=bl;out.back().bottomRightTint=br;}
    };
    const auto& brush=track("BrushBottom");
    paint(track("Brush"),brush.left,brush.right);
    for(std::string part:{"Shadow","Digit"}){
        for(unsigned i=0,n=chainValue;n&&i<2;++i,n/=10){
            auto digit=hits.at((punch?"punch":base)+part+std::to_string(i)).at(punch?std::min(age,4u):age);
            digit.u+=40.f*float(n%10);
            sprite(out,digit,0,0);
        }
    }
    auto label=track("Label");const auto lower=label.right;label.right=label.left;
    paint(label,lower,lower);
}
void CombatHud::recovery(uint32_t target,int amount){
    if(amount<=0)return;
    auto& h=*impl_;
    // Recovery displays the spell amount, even when HP caps below it.
    // It never consumes a damage-event sequence number or hit-chain slot.
    if(h.popups.size()==64)h.popups.erase(h.popups.begin());
    h.popups.push_back({target,h.now,std::min(9999,amount),false,true});
}
void CombatHud::contact(const scene::CombatBattleEvent& e,bool friendly){
    using Kind=scene::CombatBattleEventKind;
    auto& h=*impl_;
    if(e.sequence<=h.sequence||e.damage<=0||(e.kind!=Kind::NormalContactTail&&e.kind!=Kind::SpecialDamage))return;
    h.sequence=e.sequence;
    // Scripted HP protection and overkill both decouple computed damage
    // from the difference between successive HP readings.
    const int value=std::min(9999,e.damage);
    if(e.kind==Kind::SpecialDamage){h.total=std::min(9999,h.total+value);h.totalAt=h.now;h.totalFriendly=friendly;}
    if(h.popups.size()==64)h.popups.erase(h.popups.begin());
    // A normal contact shows frame zero throughout hit-stop (e.g. the
    // second swing in the recording). Its HP number changes immediately.
    // Staggered launches use the PAF keys after that per-hit hold. Do not
    // delay other popups or pause gameplay from this presentation owner.
    check(e.sourceHitStopFrames>=0&&e.sourceHitStopFrames<=65535);
    const auto delay=e.kind==Kind::NormalContactTail?uint64_t(e.sourceHitStopFrames):0;
    h.popups.push_back({e.target,h.now+delay,value,friendly});
}
std::optional<CombatHud::Anchor> CombatHud::project(const scene::Scene& world,const scene::Frame& frame,size_t camera,size_t actor,scene::ViewLayout layout){
    using namespace DirectX;
    const auto m=scene::cameraMatrices(world,frame,camera,640,448,layout);
    const auto view=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(m.view.data()));
    const auto projection=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(m.projection.data()));
    const auto& root=frame.hierarchy.at(actor);XMFLOAT4 p;
    XMStoreFloat4(&p,XMVector4Transform(XMVectorSet(root[12],root[13]-50,root[14],1),view*projection));
    if(!(p.w>0&&p.z>=0&&p.z<=p.w&&std::abs(p.x)<=p.w&&std::abs(p.y)<=p.w))return {};
    return Anchor{(p.x/p.w+1)*(.5f*layout.logicalWidth()),(1-p.y/p.w)*240};
}
void CombatHud::Impl::drawMeters(Sprites& out)const{
    // The battle overlay is authored in a 640x480 plane, including its
    // nine-step slide from the left. Keep it independent of raster size.
    const float x=22-24*float(9-std::min<uint64_t>(9,now)),y=38;
    const auto pulse=[&](const char* id){const auto& c=colors.at(id);return c[now%c.size()];};
    const auto charged=[&](const char* id)->const Part&{
        const auto& track=full.at(id);
        return std::prev(track.upper_bound(unsigned((now-volty.changed)%(track.rbegin()->first+1))))->second;
    };
    for(const auto* id:{"hpPaperShadow","vpPaperShadow","roundShadow","hpPaper","vpPaper","round"}){
        auto s=part(id);
        if(vp==100&&full.contains(id))s=charged(id);
        if(vp<10&&(std::string_view(id)=="vpPaper"||std::string_view(id)=="round"))tint(s,pulse("vpPulse"));
        sprite(out,s,x,y);
    }
    const auto bar=[&](const Level& level,const char* fill,const char* loss,bool danger){
        const auto& fade=colors.at("trail");
        if(level.old>level.value&&now-level.changed<fade.size()){
            auto trail=part(loss);tint(trail,fade[now-level.changed]);sprite(out,trail,x,y,0,level.old);
        }
        auto ink=part(fill);if(danger)tint(ink,pulse("hpPulse"));
        sprite(out,ink,x,y,0,level.value);
    };
    bar(health,"hpFill","hpTrail",health.value<.30f);
    bar(volty,"vpFill","vpTrail",false);
    const auto number=[&](const Part& layer,int value,int column,float step){
        do{sprite(out,layer,x+step*column--,y,unsigned(value%10));value/=10;}while(value>0);
    };
    for(const auto* id:{"hpDigitsShadow","hpDigits"}){
        const auto& digits=part(id);
        number(digits,std::min(9999,hp),3,12);
        sprite(out,digits,x+48,y,10);
        number(digits,std::min(9999,maxHp),8,12);
    }
    if(vp==100){
        sprite(out,charged("brush"),x,y,0,1,true);
        sprite(out,charged("max"),x,y);
    }else for(const auto* id:{"vpDigitsShadow","vpDigits"})number(part(id),vp,2,15);
}
void CombatHud::Impl::drawImpact(Sprites& out,const Popup& p,Anchor at,float canvasWidth)const{
    const auto value=std::to_string(p.value);
    for(const auto* prefix:{"shadow","digits"}){
        for(size_t i=0;i<value.size();++i){
            const auto& track=impacts.at(prefix+std::to_string(i));
            const auto key=track.upper_bound(unsigned(p.age(now)));if(key==track.begin())continue;
            auto s=std::prev(key)->second;
            if(p.recovery&&prefix[0]=='d')tint(s,{112.f/128,150.f/128,32.f/128,s.left[3]});
            else if(p.friendly&&prefix[0]=='d')tint(s,{175.f/128,70.f/128,35.f/128,s.left[3]});
            sprite(out,s,at.x-80+10*float(value.size()),at.y,value[value.size()-1-i]-'0',1,false,canvasWidth);
        }
    }
}
void CombatHud::Impl::drawTotal(Sprites& out)const{
    if(!total||now-totalAt>totals.at("digits").rbegin()->first)return;
    for(const auto* id:{"brush","shadow","digits"}){
        const auto& track=totals.at(id);const auto key=track.upper_bound(unsigned(now-totalAt));
        if(key==track.begin())continue;
        auto s=std::prev(key)->second;
        // Center-origin animation was exported relative to y=224.
        if(std::string_view(id)=="brush"){sprite(out,s,0,16);continue;}
        if(totalFriendly&&std::string_view(id)=="digits")tint(s,{175.f/128,70.f/128,35.f/128,s.left[3]});
        int n=total;float shift=0;
        do{sprite(out,s,shift,16,n%10);n/=10;shift-=39;}while(n);
    }
}
void CombatHud::append(Sprites& out,const Projector& project,scene::ViewLayout layout)const{
    const auto& h=*impl_;
    const auto first=out.size();
    if(!h.cinematic){h.drawMeters(out);h.drawChain(out);}
    else h.drawTotal(out);
    layout.place(std::span(out).subspan(first),h.cinematic?scene::ViewLayout::Center:scene::ViewLayout::Left);
    for(const auto& p:h.popups)if(auto at=project(p.target))h.drawImpact(out,p,*at,layout.logicalWidth());
}
}
