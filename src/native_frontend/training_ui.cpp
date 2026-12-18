#include "training_player.h"
#include <algorithm>
#include <cmath>

namespace radiata::frontend {
namespace {
using Color=scene::Vec4;
Color box(float x,float y,float w,float h){return {x/640,y/448,(x+w)/640,(y+h)/448};}
constexpr float sy=448.f/480;
float pitch(int count){return count>0?28.f*sy:0;}
float first(int count){return 224.f+(14-14*count)*sy;}
float panelWidth(const BitmapFont& font,const std::string& title,const std::vector<std::string>& rows){
    auto width=[&](const std::string& str){return font.typeset(str+"_",2867,5734).back().bounds[0];};
    float w=width(title);
    for(auto& row:rows)w=std::max(w,width(row)+40);
    return std::clamp(w+32,200.f,618.f);
}
}
void TrainingPlayer::layout(MenuPointer& pointer)const{
    auto rows=choices();std::vector<MenuItem> items;
    const float w=bag_==Bag::Closed&&!rows.empty()?panelWidth(font_,session_.text().lines.at(0),rows):380.f;
    const float dy=pitch(int(rows.size()));
    for(unsigned i=0;i<rows.size();++i){
        float y=first(int(rows.size()))+dy*i;
        items.push_back({i,{320-w/2,y,320+w/2,y+dy}});
    }
    if(session_.state==State::Speaking)items.push_back({0,{0,0,640,448}});
    pointer.layout(20000ull+session_.serial*8+unsigned(bag_),std::move(items),!rows.empty(),!rows.empty());
}
void TrainingPlayer::interface(std::vector<gpu::CanvasSprite>& out,bool right)const{
    const auto outline=panels_.find("dialogue/outline");
    auto label=[&](const std::string& text,float x,float y,unsigned size,Color color,bool edge=false){
        const auto glyphs=font_.typeset(text,size,2*size);
        const auto start=out.size();
        font_.appendPositioned(out,glyphs,x,y,color);
        if(edge)BitmapFont::outline(out,start,outline);
    };
    constexpr Color gold={1,.69f,.27f,1},ink={.24f,.14f,.06f,1},wine={.63f,.15f,.06f,1};
    if(session_.state==State::Speaking&&session_.text().actor){
        const auto& page=session_.text();
        const auto& layout=layouts_.at({session_.task,session_.message,session_.page});
        const auto& speaker=names_.at(page.actor);
        const auto letters=font_.typeset(speaker,2867,5734);
        const auto width=letters.back().bounds[0]+letters.back().bounds[2];
        label(speaker,right?35:605-width,(240+layout.nameY)*448.f/480,2867,gold,true);
        for(unsigned i=0;i<page.lines.size();++i){
            const auto& line=page.lines[i];
            auto [left,top]=layout.lines[i];float x=float(320+left),y=(240+top)*448.f/480;
            size_t pos=0;
            while(pos<line.size()){
                const auto at=line.find('[',pos);
                auto glyphs=font_.typeset(line.substr(pos,at-pos)+"_",2867,5734);
                const auto length=glyphs.back().bounds[0];glyphs.pop_back();
                const auto start=out.size();
                font_.appendPositioned(out,glyphs,x,y,{1,1,.95f,1});
                BitmapFont::outline(out,start,outline);x+=length;
                if(at==std::string::npos)break;
                pos=line.find(']',at)+1;
                if(!pos)throw std::runtime_error("Invalid inline button");
                auto key="icon/"+line.substr(at,pos-at);
                auto art=icons_.find(key);if(!art)throw std::runtime_error("Unknown training icon");
                out.push_back({art,box(x-2,y-37,28,31)});x+=22;
            }
        }
        if(page.policy==3)out.push_back({panels_.find("dialogue/page-corner"),box(606,410+4*std::sin(float(tick_)*.11f),24,23)});
        return;
    }
    const auto rows=choices();
    const bool gift=session_.state==State::Speaking;
    if(!gift&&rows.empty())return;
    auto paper=[&](float x,float y,float w,float h){
        const auto sheet=paper_.find("flag/paper");
        out.push_back({paper_.find("flag/shadow"),box(x-6,y-6,w+18,h+17),{0,0,1,1},{.24f,.1f,.04f,.6f}});
        out.push_back({sheet,box(x,y,w,h),{0,0,1,1},{1.32f,1.25f,1.28f,1}});
    };
    auto icon=[&](float x,float y){
        const auto& item=supplies_.at(item_);
        const float u=(item.tile%16)/16.f,v=(item.tile/16)/8.f;
        out.push_back({items_.find("notice/items-"+std::to_string(item.palette)),box(x,y,30,30),{u,v,u+1/16.f,v+1/8.f}});
    };
    if(gift){
        const auto& text=session_.text().lines.at(0);
        const auto w=panelWidth(font_,text,{});
        paper(320-w/2,192,w,64);
        label(text,336-w/2,245,2867,{0,0,0,1});
        return;
    }
    const auto y=first(int(rows.size()));
    const auto title=bag_==Bag::Closed?session_.text().lines.at(0):
        bag_==Bag::Confirm?labels_.at(24):bag_==Bag::Menu?labels_.at(42):
        bag_==Bag::Item?labels_.at(20):supplies_.at(item_).name;
    const float w=bag_==Bag::Closed?panelWidth(font_,title,rows):380.f;
    const float left=320-w/2,dy=pitch(int(rows.size())),height=(28*float(rows.size()+1)+40)*sy;
    paper(left,224-height/2,w,height);
    constexpr Color black={0,0,0,1};
    label(title,left+16,y+6,2867,black);
    const auto focus=bag_==Bag::Closed?session_.focus:row_;
    for(int i=0;i<int(rows.size());++i){
        const float top=y+dy*i;const bool selected=i==focus;
        if(selected)out.push_back({items_.find("items/cursor"),box(left+10,top-9,42,42*sy)});
        if(bag_==Bag::Item)icon(left+53,top-2);
        label(rows[i],left+(bag_==Bag::Item?86.f:54.f),top+dy+6,2867,black);
        if(bag_==Bag::Target){
            const auto& s=bodies_[i].stats;
            label(std::to_string(s.hp)+"/"+std::to_string(s.stats.maxHp),357,top+32,2110,ink);
        }
    }
}
void TrainingPlayer::draw(){
    const auto& view=renderer_.layout();
    using View=scene::ViewLayout;
    auto frame=anim_.evaluate(double(tick_));
    dynamics_.apply(frame);faces_.apply(frame,double(tick_));
    environment_.apply(frame,origin_.progress.clock);
    auto shadow=shadows_.evaluate(frame);
    effects_.apply(frame,world_,camera_);
    const auto e=session_.exercise();
    if(e>=Exercise::Attack&&e<=Exercise::Order){
        marker_.place(frame,camera_,bodies_.at(goal_).pos,locked_);
        if(e==Exercise::Order&&session_.age>=session_.current().d)
            order_.place(frame,camera_,bodies_.at(session_.current().c).pos,true);
    }
    std::optional<scene::ActorInset> portrait;
    std::vector<scene::CanvasSprite> sprites;
    if(session_.state==State::Speaking&&session_.text().actor){
        auto id=session_.text().actor-1;
        if(!layouts_.at({session_.task,session_.message,session_.page}).mode)
            portrait=portraits_[id].inset(anim_,frame,camera_,bodies_[1-id].node);
        if(portrait){
            view.place(portrait->bounds,portrait->bounds[0]>0?View::Right:View::Left);
            appendStoryMatte(sprites);portrait->backdrop=sprites;
            portrait->opacity=std::min(1.f,float(session_.age+1)/5);
        }
    }
    renderer_.render(frame,camera_,[this](float at){
        auto pose=anim_.evaluate(at);effects_.apply(pose,world_,camera_);return pose;
    },nullptr,&shadow,0,true,portrait?&*portrait:nullptr);
    effects_.presented(frame.ticks);
    sprites.clear();
    // Damage and status text use the expanded camera, measured in logical
    // pixels from the left edge. The lesson paper and its hit boxes keep
    // the same centered 640x448 canvas as the other menus.
    auto project=[&](unsigned i){return CombatHud::project(world_,frame,camera_,bodies_.at(i).node,view);};
    if(session_.state==State::Practice)hud_->append(sprites,project,view);
    const auto statuses=sprites.size();
    static constexpr unsigned statusLabels[]={0,9,8,7,6,5,11,13,10,12};
    for(unsigned i:{0u,1u})if(auto id=bodies_[i].status){
        if(auto point=project(i)){
            const auto letters=font_.typeset(labels_.at(statusLabels[id]),2030,4060);
            const auto start=sprites.size();
            font_.appendPositioned(sprites,letters,point->x-32,point->y*.9333f-85,{1,.69f,.27f,1});
            BitmapFont::outline(sprites,start,panels_.find("dialogue/outline"));
        }
    }
    view.place(std::span(sprites).subspan(statuses),View::Left);
    const auto controls=sprites.size();
    interface(sprites,portrait&&portrait->bounds[0]>0);
    view.place(std::span(sprites).subspan(controls),View::Center);
    renderer_.renderCanvas(sprites,false);
}
}
