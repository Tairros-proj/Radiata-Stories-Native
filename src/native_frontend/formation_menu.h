#pragma once
#include "debug_encounters.h"
#include "field_panel.h"
#include "gamepad.h"
#include "native_menu.h"
#include "party_forms.h"
#include "road_conditions.h"
#include <chrono>
#include <memory>

namespace radiata::frontend {

// The party overlay uses two independent cursors. Keep a fixed target while
// browsing the friends, even across scrolls and changes in sort order. The
// caller supplies the eligible roster; this page edits its draft only.
class FormationMenu {
    using Clock=std::chrono::steady_clock;
    using Canvas=std::vector<scene::CanvasSprite>;
    using Slot=paf::Slot;
    struct Member {
        std::string name,ability;
        gpu::TextureHandle formPortrait;
        unsigned level=0,hp=0,maxHp=0,left=0,rank=0,race=0,alphabet=0;
        std::array<unsigned,4> stats{};
        unsigned key(unsigned sort)const{
            switch(sort){
            case 0:return level;
            case 1:return maxHp;
            case 6:return race;
            case 7:return alphabet;
            default:return stats.at(sort-2);
            }
        }
    };
    static constexpr unsigned visible=10,endId=10002,previous=10000,next=10001;
    static constexpr float yScale=448.f/480;
    const AssetProfiles& assets_;
    std::map<unsigned,paf::Panel> panels_;
    std::map<std::pair<unsigned,unsigned>,std::array<scene::Vec4,3>> edges_;
    std::map<unsigned,std::string> labels_;
    std::unique_ptr<gpu::TextureAssets> portraits_;
    gpu::TextureHandle digits_,slash_,focus_;
    mutable gpu::TextureHandle portrait_;
    mutable unsigned portraitId_=0;
    std::map<unsigned,Member> members_;
    std::vector<unsigned> order_;
    std::array<unsigned,3> party_{};
    unsigned target_=0,row_=0,top_=0,sort_=0;
    bool browsing_=false,end_=false;
    Clock::time_point opened_,scrolled_;
    struct ScrollFrame {float dy,outgoing,incoming;};
    std::array<std::array<ScrollFrame,7>,2> scroll_{};
    std::vector<float> bob_;
    int scrollDir_=0;
    static void check(bool ok){
        if(!ok)throw std::runtime_error("Invalid party formation data");
    }
    void load(){
        auto resolve=[this](const auto& path){
            auto f=assets_.resolve(path);return gpu::TextureAssets::File{f.path,f.original};
        };
        gpu::TextureAssets art(assets_.resolve("Config/formation-textures.txt").path,resolve);
        digits_=art.find("digits");slash_=art.find("slash");focus_=art.find("focus");
        check(digits_&&slash_&&focus_);
        std::ifstream file(assets_.resolve("Config/formation.txt").path);
        std::string tag;
        unsigned n,id,count,samples;
        check(bool(file>>tag>>n>>count)&&tag=="RADIATA_FORMATION_V1"&&n==6&&count==16);
        for(unsigned i=0;i<count;++i){
            std::string label;
            check(bool(file>>id>>std::quoted(label))&&labels_.emplace(id,label).second);
        }
        const std::map<unsigned,unsigned> expected{{210,26},{228,14},{254,28},{388,3},{234,1},{2,1}};
        for(unsigned i=0;i<n;++i){
            check(bool(file>>id>>count>>samples)&&expected.at(id)==count&&!panels_.contains(id));
            panels_[id].read(file,count,samples,art);
        }
        check(bool(file>>n)&&n<=80);
        while(n--){
            check(bool(file>>id>>count)&&count<panels_.at(id).slots.size());
            for(auto& color:edges_[{id,count}])for(auto& channel:color){
                check(bool(file>>channel)&&channel>=0&&channel<=255);
                channel=std::min(1.f,channel/128.f);
            }
        }
        check(bool(file>>n)&&n>=2&&n<=128);
        bob_.resize(n);
        for(auto& value:bob_)check(bool(file>>value)&&std::abs(value)<=64);
        for(auto& track:scroll_)for(auto& frame:track){
            check(bool(file>>frame.dy>>frame.outgoing>>frame.incoming)&&std::abs(frame.dy)<=32&&
                  frame.outgoing>=0&&frame.outgoing<=128&&frame.incoming>=0&&frame.incoming<=128);
            frame.outgoing/=128;frame.incoming/=128;
        }
        check(!(file>>tag));
        portraits_=std::make_unique<gpu::TextureAssets>(assets_.resolve("Config/field-status-textures.txt").path,
                                                      resolve,gpu::TextureAssets::Storage::Streamed);
    }
    void readMembers(const FieldSave& draft){
        members_.clear();
        const PartyForms forms(assets_);
        std::ifstream roster(assets_.resolve("Config/field-status-roster.txt").path);
        std::ifstream gear(assets_.resolve("Config/field-status-gear.txt").path);
        std::ifstream friends(assets_.resolve("Config/field-friend-data.txt").path);
        std::ifstream hud(assets_.resolve("Config/roadbattle-hud.txt").path);
        PartyGrowth growth(hud);
        std::ifstream data(assets_.resolve("Config/battle-conditions.txt").path);
        const auto conditions=RoadConditions::load(data);
        unsigned n,m,id,num;
        std::string tag,line;
        check(bool(roster>>tag>>n)&&tag=="RADIATA_FIELD_ROSTER_V2"&&n&&n<=304);
        check(bool(gear>>tag>>m)&&tag=="RADIATA_FIELD_GEAR_V2"&&m==n);
        for(unsigned row=0;row<n;++row){
            Member r;
            unsigned skill,total,slot,attackCount;
            check(bool(roster>>id>>std::quoted(r.name)>>r.level>>r.hp>>r.maxHp>>num>>r.left
                        >>skill>>r.rank>>std::quoted(r.ability))&&id&&r.maxHp&&r.hp<=r.maxHp&&r.rank<=5);
            if(auto form=forms.selected(draft,id)){
                r.name=form->name;
                r.formPortrait=form->portrait(assets_);
            }
            for(auto& stat:r.stats)check(bool(roster>>stat));
            check(bool(roster>>total));
            // Same geared stats and save deltas as the field Status sheet.
            check(bool(gear>>slot>>num>>num>>num>>num>>num>>attackCount>>num)&&slot==id&&attackCount<=5);
            while(attackCount--)check(bool(gear>>num>>std::quoted(line)));
            for(auto& stat:r.stats)check(bool(gear>>stat)&&stat<=999);
            auto earned=draft.progress.counters.find(PartyGrowth::key(id));
            if(earned!=draft.progress.counters.end()&&earned->second){
                auto state=growth.at(id,earned->second);
                r.level=state.level;r.left=state.left;
                r.maxHp=std::min(9999u,r.maxHp+state.hp);
                for(unsigned i=0;i<4;++i)r.stats[i]=std::min(999u,r.stats[i]+state.stats[i]);
            }
            const auto personal=conditions.at(id).trained(draft.progress.counters,id);
            const auto bonus=personal.statChange(draft.progress.clock[1]);
            r.rank=personal.tier;
            for(unsigned i=0;i<4;++i)r.stats[i]=std::min(999u,r.stats[i]+draft.progress.boost(id,i)+bonus[i]);
            r.maxHp=std::min(9999u,r.maxHp+draft.progress.boost(id,4)+personal.delta(0x6c));
            r.hp=r.maxHp;
            if(auto it=draft.campaign.actors.find(id);it!=draft.campaign.actors.end()&&it->second.maxHp>0){
                r.hp=it->second.hp;r.maxHp=it->second.maxHp;
            }
            check(members_.emplace(id,std::move(r)).second);
        }
        check(bool(friends>>tag>>n)&&tag=="RADIATA_FIELD_FRIENDS_V1"&&n<=304);
        for(unsigned i=0;i<n;++i){
            unsigned race,alphabet;
            check(bool(friends>>id>>num>>alphabet>>race));
            if(auto it=members_.find(id);it!=members_.end()){
                it->second.race=race;it->second.alphabet=alphabet;
            }
            std::getline(friends,line);
        }
    }
    void position(unsigned index){
        const auto old=top_;
        row_=index;
        if(row_<top_)top_=row_;
        if(row_>=top_+visible)top_=row_+1-visible;
        scrollDir_=int(top_)-int(old);
        scrolled_=Clock::now();
    }
    void sortList(unsigned by){
        auto actor=order_.at(row_);
        sort_=by;
        // The Remove command is outside the sortable friend range.
        std::sort(order_.begin()+1,order_.end(),[&](unsigned a,unsigned b){
            const auto x=members_.at(a).key(by),y=members_.at(b).key(by);
            return x==y?a<b:by<6?x>y:x<y;
        });
        position(unsigned(std::find(order_.begin(),order_.end(),actor)-order_.begin()));
        scrollDir_=0;
    }
    bool active(unsigned actor)const{
        return actor&&std::find(party_.begin(),party_.end(),actor)!=party_.end();
    }
    void targetVacancy(){
        auto it=std::find(party_.begin(),party_.end(),0u);
        if(it!=party_.end())target_=unsigned(it-party_.begin());
    }
    void browse(){
        if(target_==3){end_=true;return;}
        browsing_=true;
        if(party_[target_])position(0);
        else{
            const auto it=std::find_if(order_.begin()+1,order_.end(),[this](unsigned actor){return !active(actor);});
            position(it==order_.end()?0:unsigned(it-order_.begin()));
        }
    }
public:
    explicit FormationMenu(const AssetProfiles& assets):assets_(assets){}
    void open(const DebugEncounters& fights,const FieldSave& draft){
        if(!portraits_)load();
        readMembers(draft);
        order_={0};
        for(const auto& [id,name]:fights.party()){
            check(id!=1&&members_.contains(id));order_.push_back(id);
        }
        check(members_.contains(1)&&order_.size()>1&&draft.companions.size()<=3);
        party_.fill(0);
        std::copy(draft.companions.begin(),draft.companions.end(),party_.begin());
        target_=top_=row_=0;targetVacancy();
        browsing_=end_=false;
        sortList(0);opened_=Clock::now();
    }
    unsigned cursor()const{return browsing_?4+row_:target_;}
    MenuScroll::Lane scrolling(uint32_t held)const{
        return browsing_?MenuScroll::list(held,row_,order_.size(),top_,visible):MenuScroll::Row;
    }
    bool end()const{return end_;}
    bool input(uint32_t pressed,const MenuActions& mouse,const DebugEncounters& fights,FieldSave& draft){
        using namespace PadButton;
        const auto hit=mouse.activate;
        if(hit==endId){end_=true;return false;}
        if(mouse.back||(pressed&(EscapeKey|Circle))){
            if(browsing_)browsing_=false;else end_=true;
            return false;
        }
        if((pressed&(L1|R1|Square))||hit==previous||hit==next){
            sortList((sort_+((pressed&L1)||hit==previous?7:1))%8);
            return false;
        }
        const int step=(pressed&Up)?-1:(pressed&Down)?1:mouse.steps;
        if(pressed&Left){browsing_=false;return false;}
        if(auto id=hit?hit:mouse.focus;id){
            if(*id<3||*id==endId){
                // A diagonal mouse trip to the right list crosses the
                // other slots. Do not redirect an already chosen target.
                if(!browsing_||hit){browsing_=false;target_=*id==endId?3:*id;}
            }else if(*id>=4&&*id<4+order_.size()&&*id>=4+top_&&*id<4+top_+visible){
                if(target_==3){target_=0;targetVacancy();}
                browsing_=true;position(*id-4);
            }
        }
        if(!browsing_){
            if(step)target_=unsigned((int(target_)+4+step%4)%4);
            if((pressed&(Right|Cross))||hit)browse();
            return false;
        }
        const int delta=(pressed&L2)?-int(visible):(pressed&R2)?int(visible):step;
        const int count=int(order_.size());
        if(delta)position(unsigned((int(row_)+count+delta%count)%count));
        if(!(pressed&Cross)&&hit!=cursor())return false;
        const auto actor=order_.at(row_);
        if(!actor&&!party_[target_])return false;
        if(active(actor)||(actor&&!fights.ensureMember(draft,actor)))return false;
        party_[target_]=actor;
        draft.companions.clear();
        for(auto companion:party_)if(companion)draft.companions.push_back(companion);
        readMembers(draft);
        party_.fill(0);
        std::copy(draft.companions.begin(),draft.companions.end(),party_.begin());
        browsing_=false;targetVacancy();
        return true;
    }
    void layout(MenuPointer& pointer,uint64_t context)const{
        std::vector<MenuItem> buttons;
        auto bind=[&](unsigned id,unsigned panel,unsigned i,float width,float left=0.f){
            const auto& s=panels_.at(panel).slots.at(i);
            buttons.push_back({id,{s.x-left,s.y*yScale,s.x+width,(s.y+32)*yScale}});
        };
        for(unsigned i=0;i<3;++i)bind(i,228,5+i,210,32);
        bind(endId,228,12,58,30);
        for(unsigned i=0;i<visible&&top_+i<order_.size();++i)bind(4+top_+i,210,2+i,210,24);
        bind(previous,388,1,32);bind(next,388,2,32);
        pointer.layout(context^(uint64_t(sort_+8*top_)<<24),std::move(buttons),true,true);
    }
    Canvas sprites(const NativeMenuArtwork& art,const FieldSave& draft)const;
};

inline FormationMenu::Canvas FormationMenu::sprites(const NativeMenuArtwork& art,const FieldSave& draft)const{
    const float age=60*std::chrono::duration<float>(Clock::now()-opened_).count();
    Canvas out{{art.solid,{0,0,1,1},{0,0,1,1},{0,0,0,.57f},true}};
    auto slot=[&](unsigned id,unsigned index){return panels_.at(id).at(index,age);};
    auto draw=[&](Slot s,float fraction=1.f){
        const float fill=std::clamp(fraction,0.f,1.f);
        if(!fill||s.tint[3]<=0)return;
        check(bool(s.texture));
        out.push_back({s.texture,{s.x/640,s.y/480,(s.x+s.width()*fill)/640,(s.y+s.height())/480},
                       {0,0,fill,1},s.tint});
    };
    // Presenter's overlaid canvases share the edge-alpha path with the
    // scene canvas. Express horizontal ink fades there, not twice in tint.
    auto fade=[&](float right){
        auto& sprite=out.back();
        sprite.edgeAlpha={1,std::clamp(right/sprite.tint[3],0.f,1.f)};
    };
    auto paint=[&](unsigned id,unsigned i){
        auto s=slot(id,i);
        if(i==1&&id==(browsing_?210u:228u))s.texture=focus_;
        draw(s);
        if(auto it=edges_.find({id,i});it!=edges_.end()){
            const auto& c=it->second;
            if(c[0][3]!=s.tint[3])fade(c[0][3]);
            else{
                out.back().rightTint=c[0];out.back().bottomLeftTint=c[1];out.back().bottomRightTint=c[2];
            }
        }
    };
    auto label=[&](Slot s,const std::string& text,float width,bool locked=false){
        auto glyphs=art.font.typeset(text,uint32_t(s.sx*4096),uint32_t(s.sy*4096));
        float extent=1;
        for(auto& g:glyphs)extent=std::max(extent,g.bounds[0]+g.bounds[2]);
        const float scale=std::min(1.f,width/extent);
        for(auto& g:glyphs){
            auto& b=g.bounds;
            b[0]*=scale;b[2]*=scale;b[1]=0;b[3]*=yScale;
        }
        if(locked)s.tint={40/128.f,40/128.f,40/128.f,s.tint[3]};
        art.font.appendPositioned(out,glyphs,s.x,s.y*yScale,s.tint);
    };
    auto number=[&](Slot s,const std::string& text){
        const float w=20*s.sx,right=s.x+s.width();
        const auto slash=text.find('/');
        if(slash==std::string::npos)s.x=right-float(text.size())*w;
        else s.x+=(s.width()-w)*.5f-float(slash)*w;
        s.w=20;s.h=32;
        for(char c:text){
            s.texture=c=='/'?slash_:digits_;draw(s);
            if(c=='/'){s.x=right-float(text.size()-slash-1)*w;continue;}
            const float u=(c-'0')*.1f;
            out.back().uv={u,0,std::min(1.f,u+.1f),1};
            s.x+=w;
        }
    };
    auto cursor=[&](Slot row){
        auto tip=slot(2,0);
        tip.x+=row.x-320;tip.y+=row.y+28-240;
        draw(tip);
    };

    // 28:39ef74 current party; Jack is shown but may not be replaced.
    for(unsigned i:{0,1,2})paint(228,i);
    label(slot(228,3),labels_.at(31),227);
    for(unsigned i=0;i<4;++i){
        const unsigned id=i?party_[i-1]:1;
        paint(228,8+i);
        if(id)label(slot(228,4+i),members_.at(id).name,210,!i);
    }
    auto ending=slot(228,13);
    ending.tint=slot(228,9).tint;draw(ending);fade(edges_.at({228,9})[0][3]);
    label(slot(228,12),labels_.at(57),58);
    // 28:39f960 list. The extra row in panel 210 is a scroll buffer.
    for(unsigned i:{0,1,24})paint(210,i);
    label(slot(210,25),labels_.at(27),218);
    paint(388,1);paint(388,2);label(slot(388,0),labels_.at(47+sort_),122);
    // On single-row advances use the authored 218/220 edge fades and the
    // buffer row. Larger jumps (wrap, sort, page) replace the whole window.
    const auto tick=unsigned(60*std::chrono::duration<float>(Clock::now()-scrolled_).count());
    const int dir=tick<7&&std::abs(scrollDir_)==1?scrollDir_:0;
    const auto motion=dir?scroll_[dir<0][tick]:ScrollFrame{};
    const unsigned first=unsigned(int(top_)-dir);
    for(unsigned i=0;i<visible+unsigned(bool(dir));++i){
        const auto index=i==visible?(dir<0?top_:top_+visible-1):first+i;
        if(index>=order_.size())continue;
        const auto actor=order_[index];
        const bool locked=actor?active(actor):target_>=3||!party_[target_];
        const bool spare=i==visible;
        const float alpha=spare?motion.incoming:dir&&i==(dir>0?0:visible-1)?motion.outgoing:1.f;
        if(alpha<=0)continue;
        auto rule=slot(210,13+(spare?0:i));
        auto name=slot(210,2+(spare?0:i));
        const float offset=motion.dy+(spare?(dir<0?-32.f:320.f):0.f);
        name.y+=offset;rule.y+=offset;
        const auto style=locked?8u:9u;
        rule.tint=slot(228,style).tint;
        rule.tint[3]*=alpha;draw(rule);fade(edges_.at({228,style})[0][3]*alpha);
        name.tint[3]*=alpha;
        label(name,actor?members_.at(actor).name:labels_.at(56),208,locked);
    }
    const auto selected=slot(228,target_==3?12:5+target_);
    if(age>0){
        auto arrow=slot(234,0);
        arrow.x+=bob_[size_t(age)%(bob_.size()-1)];
        arrow.tint[3]*=std::clamp(age/10.f,0.f,1.f);
        draw(arrow);
        out.back().uv=browsing_?scene::Vec4{.5f,0,1,1}:scene::Vec4{0,0,.5f,1};
    }
    if(browsing_)cursor(slot(210,2+row_-top_));
    else cursor(selected);

    // 28:39dfa0 compact actor sheet; HP comes from the live draft and
    // rewards from practice are never reflected in the preview.
    unsigned actor=target_<3?party_[target_]:0;
    if(browsing_&&order_[row_])actor=order_[row_];
    if(actor){
        auto& r=members_.at(actor);
        auto card=[&](unsigned i){return slot(254,i);};
        for(unsigned i:{27,0,1,3,5,7,16})paint(254,i);
        if(portraitId_!=actor){
            portrait_=portraits_->find("status/portrait-"+std::to_string(actor));
            check(bool(portrait_));portraitId_=actor;
        }
        auto face=card(4);face.texture=r.formPortrait?r.formPortrait:portrait_;draw(face);
        out.back().uv={1/64.f,1/64.f,63/64.f,63/64.f};
        label(card(2),r.name,192);
        number(card(6),std::to_string(r.level));
        number(card(17),std::to_string(r.left));
        unsigned hp=r.hp,maxHp=r.maxHp;
        if(auto it=draft.campaign.actors.find(actor);it!=draft.campaign.actors.end()&&it->second.maxHp>0){
            hp=it->second.hp;maxHp=it->second.maxHp;
        }
        draw(card(8),float(hp)/maxHp);
        number(card(9),std::to_string(hp)+"/"+std::to_string(maxHp));
        label(card(10),r.ability,192);
        for(unsigned i=0;i<5;++i){
            auto star=card(11+i);
            if(i<r.rank)star.tint=r.rank==5?scene::Vec4{100/128.f,50/128.f,5/128.f,1}:scene::Vec4{1,100/128.f,0,1};
            draw(star);
        }
        for(unsigned i=0;i<4;++i){
            label(card(19+i),labels_.at(17+i),62);
            number(card(23+i),std::to_string(r.stats[i]));
        }
    }
    paf::clip(out);
    return out;
}
}
