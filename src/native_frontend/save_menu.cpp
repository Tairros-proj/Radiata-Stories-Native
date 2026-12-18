#include "save_menu.h"
#include "asset_profiles.h"
#include "gamepad.h"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace radiata::frontend {
SaveMenu::SaveMenu(std::filesystem::path directory,const std::filesystem::path& font,const gpu::TextureAssets& art,
                   const AssetProfiles& assets)
    :storage_(std::move(directory)),font_(font,art),paper_(art.find("newgame/paper")),
     feather_(art.find("newgame/feather")){
    for(std::string component:{"trainee","escort"}){
        std::ifstream fields(assets.resolve("Config/"+component+"-fields.txt").path);
        locations_.read(fields,component);
    }
    gpu::TextureAssets skin(assets.resolve("Config/field-flag-textures.txt").path,[&](const auto& path){
        const auto file=assets.resolve(path);
        return gpu::TextureAssets::File{file.path,file.original};
    });
    flagPaper_=skin.find("flag/paper");flagShadow_=skin.find("flag/shadow");
    flagMark_=skin.find("flag/mark");flagCursor_=skin.find("flag/cursor");
    if(!flagPaper_||!flagShadow_||!flagMark_||!flagCursor_)throw std::runtime_error("Missing save flag artwork");
}
void SaveMenu::open(Page p,FieldSave s){
    mode_=p;change(p);snapshot_=std::move(s);
    if(p==Flag||p==Load||p==Save){
        for(unsigned i=0;i<slots_.size();++i)slots_[i]=storage_.read(i);
        if(p==Load)for(unsigned i=0;i<slots_.size();++i)if(slots_[i].status==SaveSlot::Valid){cursor_=i;break;}
    }
    if(p==Flag)flagOpened_=std::chrono::steady_clock::now();
}
void SaveMenu::write(){
    const auto ok=storage_.write(slot_,snapshot_,slots_[slot_]);
    slots_[slot_]=storage_.read(slot_);
    change(ok&&slots_[slot_].status==SaveSlot::Valid?Done:Error);
}
int SaveMenu::rows()const{
    if(page_==Save||page_==Load)return FieldStorage::count;
    if(page_==Done||page_==Error)return 1;
    return page_==Flag?3:2;
}
SaveMenu::Result SaveMenu::input(uint32_t pressed,const MenuActions& mouse){
    using namespace PadButton;
    auto finish=[&](Result result){change(Closed);return result;};
    if((pressed&Circle)||mouse.back){
        if(page_==Overwrite||page_==Error)change(mode_==Load?Load:Save,slot_);
        else return finish(mode_==Load?Title:Resume);
        return None;
    }
    int steps=mouse.steps+!!(pressed&Down)-!!(pressed&Up);
    if(page_==Save||page_==Load)steps+=4*(int(bool(pressed&(Right|R1)))-int(bool(pressed&(Left|L1))));
    cursor_=(cursor_+steps%rows()+rows())%rows();
    if(mouse.focus&&*mouse.focus<unsigned(rows()))cursor_=int(*mouse.focus);
    if(mouse.activate&&*mouse.activate<unsigned(rows()))cursor_=int(*mouse.activate);
    else if(!(pressed&Cross))return None;
    switch(page_){
    case Flag:
        if(cursor_==0)change(Save);
        else if(cursor_==1)change(Sleep);
        else return finish(Resume);
        break;
    case Sleep:return finish(cursor_==0?Rest:Resume);
    case Save:case Load:
        slot_=cursor_;
        if(slots_[slot_].status==SaveSlot::Unreadable)change(Error);
        else if(page_==Load){
            if(slots_[slot_].status==SaveSlot::Valid)return finish(Restore);
        }else if(slots_[slot_].status==SaveSlot::Valid)change(Overwrite,1);
        else write();
        break;
    case Overwrite:if(cursor_==0)write();else change(Save,slot_);break;
    case Error:change(mode_==Load?Load:Save,slot_);break;
    case Done:return finish(Resume);
    case Pause:if(cursor_)change(Quit,1);else return finish(Resume);break;
    case Quit:return finish(cursor_?Resume:Title);
    default:break;
    }
    return None;
}
std::vector<MenuItem> SaveMenu::items()const{
    std::vector<MenuItem> v;
    if(page_==Load||page_==Save){
        for(int i=0;i<4;++i)v.push_back({unsigned(cursor_/4*4+i),{27,123+i*79.f,612,201+i*79.f}});
    }else if(page_==Flag){
        for(int i=0;i<3;++i){
            const float y=(205.f+i*30)*448/480;
            v.push_back({unsigned(i),{289,y,434,y+28.f}});
        }
    }else if(page_==Error||page_==Done)v.push_back({0,{0,0,640,448}});
    else for(int i=0;i<rows();++i){
        const float y=199.f+i*34;
        v.push_back({unsigned(i),{213,y,452,y+34}});
    }
    return v;
}
void SaveMenu::layout(MenuPointer& p)const{
    p.layout(80000+unsigned(page_)*100+cursor_/4,items(),true,true);
}
std::vector<scene::CanvasSprite> SaveMenu::sprites()const{
    using scene::Vec4;
    std::vector<scene::CanvasSprite> out;
    if(page_==Flag){
        // EVD 800:5 opens window 9 at offset -320. The common atlas contains
        // both the flag watermark and the feather with its own painted shadow.
        // Layout measured on the 640x480 UI plane, independently of map height.
        const auto age=std::chrono::duration<float>(std::chrono::steady_clock::now()-flagOpened_).count();
        const auto dx=-320.f*(1-std::clamp(age*60/8,0.f,1.f));
        auto draw=[&](const gpu::TextureHandle& image,float x,float y,float w,float h){
            out.push_back({image,{(x+dx)/640,y/480,(x+w+dx)/640,(y+h)/480},{0,0,1,1},{1,1,1,1}});
        };
        draw(flagShadow_,180,158,272,170);
        draw(flagPaper_,186,164,272,170);
        draw(flagMark_,216,184,64,128);
        constexpr const char* names[]={"Save","Sleep","Cancel"};
        for(int i=0;i<3;++i){
            auto letters=font_.typeset(names[i],4096,4096);
            for(auto& g:letters){
                g.bounds[0]*=.70f;g.bounds[2]*=.70f;
                g.bounds[1]=0;g.bounds[3]=44*448.f/480;
            }
            font_.appendPositioned(out,letters,336+dx,(199+i*30)*448.f/480,{0,0,0,1});
        }
        draw(flagCursor_,292,192+cursor_*30.f,42,42);
        // Only the left edge may be clipped while entering.
        std::erase_if(out,[](const auto& s){return s.bounds[2]<=0;});
        for(auto& s:out)if(s.bounds[0]<0){
            const float cut=-s.bounds[0]/(s.bounds[2]-s.bounds[0]);
            s.uv[0]+=cut*(s.uv[2]-s.uv[0]);s.bounds[0]=0;
        }
        return out;
    }
    const Vec4 ink{.11f,.059f,.036f,1},gold{1,1,.94f,1};
    auto box=[](float x,float y,float w,float h){return Vec4{x/640,y/448,(x+w)/640,(y+h)/448};};
    auto paper=[&](float x,float y,float w,float h,Vec4 tint=Vec4{1,1,1,1}){
        out.push_back({paper_,box(x,y,w,h),{.075f,.1f,.925f,.9f},tint});
    };
    auto type=[&](const std::string& s,float x,float y,float scale=.79f){
        auto glyphs=font_.typeset(s,4096,4096);
        for(auto& g:glyphs){
            g.bounds[0]*=scale*.89f;
            g.bounds[2]*=scale*.89f;
            g.bounds[1]*=scale*1.13f;
            g.bounds[3]*=scale*1.13f;
        }
        font_.appendPositioned(out,glyphs,x,y+scale*35,ink);
    };
    auto cursor=[&](float x,float y){
        out.push_back({feather_,box(x,y,36,32),{0,0,.5f,.91f},{1,1,1,1}});
    };
    if(fullPage()){
        const int selected=(page_==Save||page_==Load)?cursor_:slot_;
        paper(0,0,640,448,{.71f,.70f,.61f,1});
        paper(8,0,624,116);
        type(mode_==Load?"Continue":"Save",26,6,1.06f);
        type("Page "+std::to_string(selected/4+1)+" / 9",466,8);
        type(page_==Done?"Save complete.":page_==Error?"Unable to use this save file.":page_==Overwrite?
            "Game data already exists.\nOverwrite existing file?":mode_==Load?"Select a file to load.":"Select a file to save.",26,49);
        for(int n=0;n<4;++n){
            const int i=selected/4*4+n;const auto& slot=slots_[i];
            const float y=123+n*79.f;
            paper(26,y,588,77,selected==i?gold:Vec4{.81f,.79f,.72f,1});
            if(selected==i)cursor(4,y+19);
            type("No."+std::to_string(i+1),48,y+4,.69f);
            if(slot.status==SaveSlot::Valid){
                const auto time=slot.data.progress.playTicks/60;
                std::ostringstream s;s<<time/3600<<':'<<std::setfill('0')<<std::setw(2)<<(time/60)%60<<':'<<std::setw(2)<<time%60;
                type("Playing Time   "+s.str(),185,y+4,.69f);
                type(locations_.location(slot.data.map),48,y+36);
            }else type(slot.status==SaveSlot::Empty?"No Data":"Unreadable",48,y+36);
        }
        if(page_!=Overwrite)return out;
    }
    const float height=130.f;
    paper(192,231-height/2,268,height,{.2f,.12f,.08f,.4f});
    paper(186,225-height/2,268,height,page_==Overwrite?Vec4{1,.7f,.49f,1}:Vec4{1,1,1,1});
    const char* labels[2]={"Yes","No"};
    if(page_==Sleep){labels[1]="Just kidding";type("Sleep?",259,168);}
    if(page_==Pause){labels[0]="Resume";labels[1]="Return to Title";}
    if(page_==Quit)type("Leave without saving?",202,167,.67f);
    for(const auto& item:items()){
        const float y=item.bounds.top;
        if(item.id==cursor_)cursor(212,y);
        type(labels[item.id],250,y,.83f);
    }
    return out;
}
}
