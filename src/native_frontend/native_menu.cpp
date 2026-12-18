#include "native_menu.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <set>
#include <stdexcept>

namespace radiata::frontend {
namespace {
constexpr const char* fields[]{"vibration","sound","voices","camera","textures",
                              "fullscreen","resolution","vsync","antialiasing"};
constexpr int limits[]{2,3,3,2,2,2,5,2,2};
static_assert(std::size(fields)==std::size(limits)&&std::size(fields)==std::tuple_size_v<decltype(GameSettings::values)>);
constexpr size_t settingsBudget=8*1024*1024;
void require(bool valid,const char* why){if(!valid)throw std::runtime_error(why);}
bool archiveName(const std::string& name){
    if(name.size()<=4||name.size()>1020||_stricmp(name.c_str()+name.size()-4,".zip")!=0)return false;
    if(name.find_first_of("/\\:<>\"|?*")!=std::string::npos||
       std::any_of(name.begin(),name.end(),[](unsigned char c){return c<32;}))return false;
    const int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,name.data(),int(name.size()),nullptr,0);
    return count>0&&count<=255;
}
scene::Vec4 box(float l,float t,float r,float b){return {l/640,t/448,r/640,b/448};}
void textValid(const std::string& value,size_t maximum){
    require(value.size()<=maximum,"Native menu string too long");
    for(unsigned char c:value)require((c>=32&&c<=126)||c=='\n',"Unsupported native menu character");
}
std::vector<unsigned> codepoints(const std::string& text){
    require(text.size()<=65536,"Native text exceeds budget");std::vector<unsigned> points;
    for(size_t i=0;i<text.size();){unsigned c=uint8_t(text[i++]);
        if(c>=128){unsigned extra=c>=0xc2&&c<=0xdf?1:c>=0xe0&&c<=0xef?2:c>=0xf0&&c<=0xf4?3:0;
            require(extra&&extra<=text.size()-i,"Invalid UTF-8 text");c&=(1u<<(6-extra))-1;
            for(unsigned j=0;j<extra;++j){unsigned b=uint8_t(text[i++]);require((b&0xc0)==0x80,"Invalid UTF-8 continuation");c=(c<<6)|(b&63);}
            require(c>=(extra==1?128u:extra==2?2048u:65536u)&&c<=0x10ffff&&!(c>=0xd800&&c<=0xdfff),"Invalid UTF-8 scalar");}
        require(c>=32||c=='\n',"Unsupported native text control");points.push_back(c);
    }return points;
}
}
size_t GameSettings::field(const std::string& name){for(size_t i=0;i<std::size(fields);++i)if(name==fields[i])return i;throw std::runtime_error("Unknown game setting");}
bool GameSettings::set(const std::string& name,int value){const auto i=field(name);require(value>=0&&value<limits[i],"Game setting outside supported range");const bool changed=values[i]!=value;values[i]=value;return changed;}
GameSettings GameSettings::load(const std::filesystem::path& path){
    GameSettings result;if(!std::filesystem::exists(path))return result;
    require(std::filesystem::file_size(path)<settingsBudget,"Settings file too large");
    std::ifstream in(path);std::string magic,name;int value;
    require(bool(in>>magic)&&(magic=="RADIATA_SETTINGS_V1"||magic=="RADIATA_SETTINGS_V2"||magic=="RADIATA_SETTINGS_V3"||magic=="RADIATA_SETTINGS_V4"),
            "Unrecognized user settings; file left unchanged");
    const bool legacy=magic=="RADIATA_SETTINGS_V1"||magic=="RADIATA_SETTINGS_V2";
    const size_t count=legacy?(magic=="RADIATA_SETTINGS_V1"?5:6):result.values.size()+(magic=="RADIATA_SETTINGS_V3");
    std::set<std::string> seen;
    while(in>>name){
        if(!legacy&&name=="enabled_mod"){
            std::string file;
            require(bool(in>>std::quoted(file))&&archiveName(file)&&result.enabledMods.insert(file).second,
                    "Invalid or duplicate mod preference");
            continue;
        }
        require(bool(in>>value)&&seen.insert(name).second,"Invalid or duplicate user setting");
        if(magic=="RADIATA_SETTINGS_V3"&&name=="remastered_combat"){
            require(value==0||value==1,"Invalid retired setting");continue;
        }
        if(legacy&&name=="screen"){require(value==0||value==1,"Invalid legacy screen mode");continue;}
        if(legacy)require(field(name)<count-1,"Unexpected legacy setting");
        result.set(name,value);
    }
    require(in.eof()&&seen.size()==count,"Incomplete user settings");return result;
}
void GameSettings::save(const std::filesystem::path& path)const{
    if(std::filesystem::exists(path))load(path); // Never overwrite another format.
    const auto temporary=std::filesystem::path(path.wstring()+L".pending-"+std::to_wstring(GetCurrentProcessId()));
    require(!std::filesystem::exists(temporary),"Settings temporary file already exists");
    size_t bytes=512;
    for(const auto& name:enabledMods){bytes+=name.size()+20;require(archiveName(name)&&bytes<settingsBudget,"Invalid mod preferences");}
    {std::ofstream out(temporary);out<<"RADIATA_SETTINGS_V4\n";
        for(size_t i=0;i<values.size();++i){require(values[i]>=0&&values[i]<limits[i],"Invalid settings value");out<<fields[i]<<' '<<values[i]<<'\n';}
        for(const auto& name:enabledMods)out<<"enabled_mod "<<std::quoted(name)<<'\n';
        out.close();require(bool(out),"Cannot save game settings");}
    require(MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0,"Cannot replace game settings; pending file retained");
}
NativeMenu::NativeMenu(const std::filesystem::path& definition,GameSettings settings,std::filesystem::path modsFolder)
    :preferences(std::move(settings)),modsFolder_(std::move(modsFolder)){
    require(std::filesystem::file_size(definition)<=1024*1024,"Native menu definition too large");
    std::ifstream in(definition);std::string magic;size_t count=0;
    require(bool(in>>magic>>count)&&magic=="RADIATA_MENU_V1"&&count&&count<=64,"Invalid native menu definition");
    for(size_t p=0;p<count;++p){NativeMenuPage page;size_t rows=0;
        require(bool(in>>std::quoted(page.id)>>std::quoted(page.title)>>rows)&&!page.id.empty()&&rows&&rows<=64,"Invalid menu page");textValid(page.id,64);textValid(page.title,128);
        for(size_t i=0;i<rows;++i){NativeMenuRow row;auto& b=row.bounds;
            require(bool(in>>std::quoted(row.label)>>std::quoted(row.description)>>b.left>>b.top>>b.right>>b.bottom>>std::quoted(row.action)>>std::quoted(row.target)>>row.value),"Truncated menu row");
            textValid(row.label,128);textValid(row.description,1024);textValid(row.target,64);
            require(std::isfinite(b.left)&&std::isfinite(b.top)&&std::isfinite(b.right)&&std::isfinite(b.bottom)&&b.left>=0&&b.top>=0&&b.left<b.right&&b.top<b.bottom&&b.right<=640&&b.bottom<=448,"Invalid native menu hit rectangle");
            require(row.action=="page"||row.action=="set"||row.action=="back"||row.action=="start"||row.action=="title","Unsupported native menu action");
            if(row.action=="set"){
                if(page.id=="screen"&&row.target=="screen")require(row.value==0||row.value==1,"Invalid legacy screen mode");
                else GameSettings{}.set(row.target,row.value);
            }
            page.rows.push_back(std::move(row));}
        require(pages.emplace(page.id,page).second,"Duplicate menu page");}
    require(!(in>>magic),"Trailing menu definition data");
    addPcSettings();
    for(const auto& [id,page]:pages)for(const auto& row:page.rows)if(row.action=="page")require(pages.contains(row.target),"Menu links to missing page");
    if(!modsFolder_.empty()){std::error_code ec;std::filesystem::create_directory(modsFolder_,ec);}
    open("settings");
}
namespace {
NativeMenuRow endRow(const std::string& help){
    return {"End",help,"back","",{170,365,290,403}};
}
void arrange(NativeMenuPage& page,float top,float spacing){
    for(size_t i=0;i<page.rows.size();++i){
        auto& row=page.rows[i];
        if(row.action=="start"||row.action=="back")continue;
        const float y=top+spacing*float(i);
        row.bounds={305,y,603,y+std::min(38.f,spacing-1)};
    }
}
constexpr size_t modsPerPage=6;
}
void NativeMenu::addPcSettings(){
    // Retain the extracted menus and artwork. PC pages are independent of
    // disc revisions and never require a manual edit to Original/Config.
    auto& root=pages.at("settings");
    auto screen=std::find_if(root.rows.begin(),root.rows.end(),[](const auto& r){return r.action=="page"&&r.target=="screen";});
    require(screen!=root.rows.end()&&root.rows.back().action=="start","Missing settings navigation");
    *screen={"Graphics","","page","graphics"};
    pages.erase("screen");
    root.rows.insert(root.rows.end()-1,{"Mods","","page","mods"});
    arrange(root,94,38);

    auto group=[&](std::string id,std::string title,std::initializer_list<NativeMenuRow> rows){
        NativeMenuPage page{id,title,rows};
        page.rows.push_back(endRow("Return to Settings Menu."));
        arrange(page,120,48);
        pages[id]=std::move(page);
    };
    auto options=[&](std::string id,std::string title,std::string parent,std::initializer_list<std::pair<std::string,std::string>> items){
        NativeMenuPage page{id,title,{}};
        for(const auto& [label,help]:items)page.rows.push_back({label,help,"set",id,{},int(page.rows.size())});
        page.rows.push_back(endRow("Return to "+parent+"."));
        arrange(page,120,48);
        pages[id]=std::move(page);
    };
    group("graphics","Graphics",{
        {"Display Mode","Use a window or fill the monitor.","page","fullscreen"},
        {"Resolution","The picture adapts to your window. Choose a limit for 3D rendering.","page","resolution"},
        {"VSync","Match frame presentation to the display refresh.","page","vsync"},
        {"Anti-Aliasing","Smooth jagged edges.","page","antialiasing"}});
    options("fullscreen","Display Mode","Graphics",{
        {"Windowed","Play in a resizable window."},
        {"Borderless Fullscreen","Fill the monitor without changing its resolution."}});
    options("resolution","Resolution","Graphics",{
        {"Auto","Render at the size of the window."},
        {"1280 x 720","Limit 3D rendering to 1280 x 720. Keep the window aspect ratio."},
        {"1920 x 1080","Limit 3D rendering to 1920 x 1080. Keep the window aspect ratio."},
        {"2560 x 1440","Limit 3D rendering to 2560 x 1440. Keep the window aspect ratio."},
        {"3840 x 2160","Limit 3D rendering to 3840 x 2160. Keep the window aspect ratio."}});
    options("vsync","VSync","Graphics",{
        {"Off","Present frames without waiting for the display."},
        {"On","Wait for the display refresh to reduce tearing."}});
    options("antialiasing","Anti-Aliasing","Graphics",{
        {"Off","Leave edges unfiltered."},{"FXAA","Smooth jagged edges with a fast image filter."}});
    pages["mods"]={"mods","Mods",{}};
}
void NativeMenu::refreshMods(){
    namespace fs=std::filesystem;
    archives_.clear();
    std::error_code ec;
    if(!modsFolder_.empty()){
        fs::create_directory(modsFolder_,ec);
        // Only inspect directory metadata. Never open a ZIP, visit a subfolder
        // or use the settings file as a source of paths to scan.
        if(!ec)for(fs::directory_iterator it(modsFolder_,ec),end;!ec&&it!=end;it.increment(ec)){
            std::error_code statusError;
            if(!fs::is_regular_file(it->symlink_status(statusError))||statusError)continue;
            const auto file=it->path().filename().native();
            std::string name(file.size()*3,'\0');
            const int size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,file.data(),int(file.size()),name.data(),int(name.size()),nullptr,nullptr);
            if(size<=0)continue;
            name.resize(size);
            if(archiveName(name))archives_.push_back(std::move(name));
        }
    }
    std::sort(archives_.begin(),archives_.end(),[](const auto& a,const auto& b){
        const int cmp=_stricmp(a.c_str(),b.c_str());return cmp==0?a<b:cmp<0;
    });
    showMods(0);
    if(ec)pages.at("mods").rows.back().description="Cannot read the Mods folder. Check its location and permissions.";
}
void NativeMenu::showMods(size_t index){
    archivePage_=index;
    const auto count=(archives_.size()+modsPerPage-1)/modsPerPage;
    auto& page=pages.at("mods");
    page.title="Mods";
    if(count>1)page.title+="  "+std::to_string(index+1)+"/"+std::to_string(count);
    page.rows.clear();
    const auto end=std::min(archives_.size(),(index+1)*modsPerPage);
    for(size_t i=index*modsPerPage;i<end;++i){
        const auto& name=archives_[i];
        page.rows.push_back({name.substr(0,name.size()-4),"Toggle a character mod. Changes apply when you return to the field.",
                             "mod",name,{},int(preferences.enabledMods.contains(name))});
    }
    arrange(page,100,40);
    if(index>0)page.rows.push_back({"Previous","Show the previous mods.","previous","",{305,358,451,399}});
    if(index+1<count)page.rows.push_back({"Next","Show more mods.","next","",{470,358,601,399}});
    page.rows.push_back(endRow(archives_.empty()?"No mods found. Put ZIP files in the Mods folder, then reopen this menu.":"Return to Settings Menu."));
}
void NativeMenu::enter(const std::string& id){require(pages.contains(id),"Unknown menu page");
    if(id=="mods")refreshMods();
    current=id;focus=0;++generation;
    for(uint32_t i=0;i<page().rows.size();++i)if(selected(page().rows[i])){focus=i;break;}}
void NativeMenu::open(const std::string& id){stack.clear();enter(id);}
void NativeMenu::openSetting(const std::string& id){
    open("settings");
    for(uint32_t i=0;i<page().rows.size();++i){
        const auto& row=page().rows[i];
        if(row.action=="page"&&row.target==id){stack.emplace_back(current,i);enter(id);return;}
    }
    throw std::runtime_error("Missing settings page: "+id);
}
bool NativeMenu::selected(const NativeMenuRow& row)const{return row.action=="set"&&preferences.get(row.target)==row.value;}
void NativeMenu::layout(MenuPointer& pointer)const{std::vector<MenuItem> items;for(uint32_t i=0;i<page().rows.size();++i)items.push_back({i,page().rows[i].bounds,true});pointer.layout(generation,std::move(items),true,true);}
MenuResult NativeMenu::back(){MenuResult result;result.confirm=true;
    if(stack.empty())result.exit=MenuExit::Title;
    else{auto previous=stack.back();stack.pop_back();enter(previous.first);focus=previous.second;}return result;}
MenuResult NativeMenu::input(uint32_t pressed,const MenuActions& mouse){
    if((pressed&0x2000)||mouse.back)return back();
    const auto before=focus;const auto count=uint32_t(page().rows.size());
    if(mouse.focus&&*mouse.focus<count)focus=*mouse.focus;
    if(mouse.steps)focus=uint32_t((int(focus)+mouse.steps%int(count)+int(count))%int(count));
    if(pressed&(16|128))focus=(focus+count-1)%count;else if(pressed&(64|32))focus=(focus+1)%count;
    const bool click=mouse.activate&&*mouse.activate<count;if(click)focus=*mouse.activate;
    MenuResult result;result.move=focus!=before;
    if(!(pressed&(0x4000|8))&&!click)return result;
    const auto row=page().rows[focus];result.confirm=true;
    if(row.action=="page"){require(stack.size()<32,"Menu nesting limit exceeded");stack.emplace_back(current,focus);enter(row.target);}
    else if(row.action=="set")result.changed=preferences.set(row.target,row.value);
    else if(row.action=="mod"){
        if(row.value)preferences.enabledMods.erase(row.target);
        else preferences.enabledMods.insert(row.target);
        pages.at(current).rows[focus].value=!row.value;
        result.changed=true;
    }else if(row.action=="next"||row.action=="previous"){
        showMods(row.action=="next"?archivePage_+1:archivePage_-1);
        focus=0;++generation;
    }
    else if(row.action=="back")return back();
    else if(row.action=="start")result.exit=MenuExit::Start;
    else if(row.action=="title")result.exit=MenuExit::Title;
    return result;
}
void BitmapFont::outline(std::vector<scene::CanvasSprite>& out,size_t first,const gpu::TextureHandle& atlas,
                         const gpu::TextureHandle& symbols){
    if(!atlas||first>=out.size())return;
    // Underprint the entire run first: adjacent glyphs overlap. Preserve the
    // reveal mask and fade, with a translucent edge instead of a black stroke.
    const auto end=out.size();out.reserve(end+(end-first));
    for(auto i=first;i<end;++i){
        out.push_back(out[i]);auto& edge=out[i];
        if(symbols&&edge.texture==symbols){
            edge.uv[1]+=.5f;edge.uv[3]+=.5f;
        }else edge.texture=atlas;
        edge.tint={.075f,.065f,.06f,edge.tint[3]*.50f};
    }
}
BitmapFont::BitmapFont(const std::filesystem::path& definition,const gpu::TextureAssets& textures){
    std::ifstream in(definition);std::string magic,name;size_t count=0;
    require(bool(in>>magic>>std::quoted(name)>>count)&&magic=="RADIATA_BITMAP_FONT_V1"&&count&&count<=4096,"Invalid bitmap font");
    texture=textures.find(name);require(bool(texture),"Missing bitmap font atlas");
    for(size_t i=0;i<count;++i){unsigned code;Glyph glyph{};require(bool(in>>code>>glyph.advance),"Truncated bitmap font");
        require(code>=32&&code<=0x10ffff&&!(code>=0xd800&&code<=0xdfff)&&std::isfinite(glyph.advance)&&glyph.advance>0&&glyph.advance<=32,"Invalid font glyph");
        for(auto& v:glyph.uv)require(bool(in>>v)&&std::isfinite(v)&&v>=0&&v<=1,"Invalid glyph UV");
        require(glyph.uv[0]<glyph.uv[2]&&glyph.uv[1]<glyph.uv[3]&&glyphs.emplace(code,glyph).second,"Duplicate or empty glyph");}
    require(!(in>>name),"Trailing bitmap font data");
    if(!glyphs.contains(39)&&glyphs.contains(0x2019))glyphs.emplace(39,glyphs.at(0x2019));
}
void BitmapFont::append(std::vector<scene::CanvasSprite>& out,const std::string& text,float x,float y,float scale,float width,scene::Vec4 tint)const{
    const auto points=codepoints(text);const float origin=x;float wordWidth=0;
    for(size_t i=0;i<points.size();++i){const unsigned c=points[i];if(c=='\n'){x=origin;y+=32*scale;continue;}
        require(glyphs.contains(c),"Menu text references missing font glyph");
        if(c!=' '&&(i==0||points[i-1]==' '||points[i-1]=='\n')){wordWidth=0;
            for(size_t j=i;j<points.size()&&points[j]!=' '&&points[j]!='\n';++j){require(glyphs.contains(points[j]),"Missing font glyph");wordWidth+=glyphs.at(points[j]).advance*scale;}
            if(x>origin&&x-origin+wordWidth>width){x=origin;y+=32*scale;}}
        const auto& g=glyphs.at(c);if(c!=' '){if(x-origin+g.advance*scale>width){x=origin;y+=32*scale;}
            out.push_back({texture,box(x,y,x+32*scale,y+32*scale),g.uv,tint});}
        x+=g.advance*scale;
    }
}
std::string BitmapFont::archiveLabel(const std::string& text,float width,float scale)const{
    // The disc font is a small Latin atlas. Preserve unsupported characters as
    // distinct codepoints for display; file identity never depends on this label.
    std::string label;
    for(const auto code:codepoints(text)){
        if(code<128&&glyphs.contains(code)){label+=char(code);continue;}
        char digits[10]{};
        std::snprintf(digits,sizeof(digits),"U+%04X",code);
        label+=digits;
    }
    const auto advance=[&](char c){return glyphs.at(c).advance*scale;};
    float length=0;
    for(char c:label)length+=advance(c);
    if(length<=width)return label;
    // Keep both the prefix and the version suffix of long archive names.
    size_t left=0,right=label.size();
    float remaining=width-3*advance('.');
    while(left<right){
        const bool front=left<=label.size()-right;
        remaining-=advance(front?label[left]:label[right-1]);
        if(remaining<0)break;
        if(front)++left;else --right;
    }
    return label.substr(0,left)+"..."+label.substr(right);
}
std::vector<scene::DialogueGlyph> BitmapFont::typeset(const std::string& text,uint32_t widthQ12,uint32_t heightQ12)const{
    require(widthQ12>=128&&widthQ12<=16384&&heightQ12>=128&&heightQ12<=16384,"Invalid dialogue glyph size");
    const float w=float((widthQ12*32)>>12),h=float((heightQ12*32)>>12);
    float x=0,y=-h;
    std::vector<scene::DialogueGlyph> result;
    for(const auto code:codepoints(text)){
        if(code=='\n'){x=0;y+=h;continue;}
        const auto g=glyphs.find(code);require(g!=glyphs.end(),"Missing authored speech glyph");
        if(code!=' ')result.push_back({code,0,{x,y,w,h},{}});
        x+=float((widthQ12*uint32_t(code==' '?12:g->second.advance))>>12);
    }
    return result;
}
void BitmapFont::appendLayout(std::vector<scene::CanvasSprite>& out,const scene::DialogueLayout& page,std::string_view visible,
                              const gpu::TextureHandle& symbols)const{
    require(visible.size()<=page.text.size()&&std::string_view(page.text).substr(0,visible.size())==visible,"Dialogue reveal is not the layout's text prefix");
    require(visible.empty()||std::any_of(page.glyphs.begin(),page.glyphs.end(),[&](const auto& g){return g.endByte==visible.size();}),"Dialogue reveal splits a glyph");
    for(const auto& glyph:page.glyphs){if(glyph.endByte>visible.size())break;if(glyph.code==' '||glyph.code=='\n')continue;
        const auto& b=glyph.bounds;
        const auto rect=box(b[0],b[1],b[0]+b[2],b[1]+b[3]);
        // RMF-local tiles: first row face, second row contour. Bounds and
        // UTF-8 reveal offsets are already positioned by the layout compiler.
        if(symbols&&(glyph.code==0x2014||glyph.code==0x266a)){
            const float x=glyph.code==0x2014?0.f:.5f;
            out.push_back({symbols,rect,{x,0,x+.5f,.5f},glyph.color});
        }else{
            const auto found=glyphs.find(glyph.code);require(found!=glyphs.end(),"Authored dialogue font lacks a glyph");
            out.push_back({texture,rect,found->second.uv,glyph.color});
        }
    }
}
void BitmapFont::appendPositioned(std::vector<scene::CanvasSprite>& out,std::span<const scene::DialogueGlyph> letters,float x,float y,scene::Vec4 color)const{
    require(std::isfinite(x)&&std::isfinite(y),"Invalid positioned text anchor");
    for(auto v:color)require(std::isfinite(v)&&v>=0&&v<=1,"Invalid positioned text color");
    for(const auto& glyph:letters){if(glyph.code==' '||glyph.code=='\n')continue;
        const auto found=glyphs.find(glyph.code);require(found!=glyphs.end(),"Missing positioned font glyph");
        const auto& b=glyph.bounds;out.push_back({texture,box(x+b[0],y+b[1],x+b[0]+b[2],y+b[1]+b[3]),found->second.uv,color});}
}
NativeMenuArtwork::NativeMenuArtwork(const std::filesystem::path& path,const gpu::TextureAssets& textures):font(path,textures){
    solid=std::make_shared<const gpu::Texture>(gpu::Texture{gpu::Image{1,1,{0xffffffff}},1});
    paper=textures.find("newgame/paper");feather=textures.find("newgame/feather");require(bool(paper)&&bool(feather),"Missing native menu artwork");
    settingsPaper=textures.find("newgame/settings-paper");
    settingsShadow=textures.find("newgame/settings-shadow");
    require(bool(settingsPaper)==bool(settingsShadow),"Incomplete settings artwork");
}
std::vector<scene::CanvasSprite> NativeMenuArtwork::sprites(const NativeMenu& menu)const{
    const auto& id=menu.page().id;
    const bool settings=settingsPaper&&(id=="settings"||id=="graphics"||id=="mods"||menu.page().rows.front().action=="set");
    std::vector<scene::CanvasSprite> out;
    if(settings){
        // 203:5:432. This illustration uses a 640x480 design canvas, unlike
        // the 640x448 button hit boxes. Keep the two rotated paper halves
        // independent so each can fade to its own edge color.
        auto rect=[](float x,float y,float w,float h)->scene::Vec4{return {x/640,y/480,(x+w)/640,(y+h)/480};};
        constexpr float w=128*2.68f,h=256*1.9f;
        out.push_back({settingsPaper,rect(-19,482-h,w,h),{0,0,.5f,1},{140/128.f,140/128.f,140/128.f,1}});
        out.back().rightTint=scene::Vec4{1,1,1,1};
        out.push_back({settingsPaper,rect(661-w,-2,w,h),{.5f,0,1,1},{1,1,1,1}});
        out.back().rightTint=scene::Vec4{1,115/128.f,100/128.f,1};
        out.push_back({settingsShadow,rect(-80,-89,768,768),{.5f,0,1,1},{41/128.f,10/128.f,5/128.f,50/128.f}});
        out.push_back({settingsShadow,rect(275,7,256*1.15f,96),{0,.625f,.5f,1},{51/128.f,10/128.f,0,20/128.f}});
    }else out.push_back({paper,{0,0,1,1},{0,0,1,1},{1,1,1,1}});
    const scene::Vec4 ink{.16f,.10f,.06f,1},selected{.07f,.035f,.01f,1};
    // PAF 434: source text origins relative to the screen center. Keep the
    // interactive rectangle as the anchor for alternate layouts/subpages.
    auto anchor=[&](uint32_t i){
        const auto& row=menu.page().rows[i];
        if(settings&&(row.action=="start"||row.action=="back"))return std::array{170.f,385.f};
        return std::array{row.bounds.left,row.bounds.top*480/448};
    };
    auto authoredLabel=[&](const std::string& text,float x,float y,bool title,bool end,float width){
        const uint32_t size=title?3686:2867; // Q12 .9 / .7, with double height
        auto glyphs=font.typeset(text,size,2*size);
        const float length=glyphs.empty()?0:glyphs.back().bounds[0]+glyphs.back().bounds[2];
        const float scale=length>width?width/length:1.f;
        for(auto& glyph:glyphs){
            glyph.bounds[0]*=scale;glyph.bounds[2]*=scale;
            glyph.bounds[1]=0;
            glyph.bounds[3]*=(id=="settings"&&!title&&!end)?36.f/44:448.f/480;
        }
        const scene::Vec4 tint=title||end?scene::Vec4{20/128.f,12/128.f,7/128.f,1}
                                          :scene::Vec4{30/128.f,22/128.f,17/128.f,1};
        // Authored glyph cells are anchored at texel centers. Compensate
        // for the half-open edges of native quads at this UI's 2:1 aspect.
        font.appendPositioned(out,glyphs,x+1,(y+2)*448/480,tint);
    };
    // The settings labels use taller glyph cells than the help paragraphs.
    // Leave horizontal advances and the interactive row bounds unchanged.
    auto label=[&](const std::string& text,float left,float top,float scale,float width,scene::Vec4 tint){
        const auto first=out.size();
        font.append(out,text,left,top,scale,width,tint);
        for(auto i=first;i<out.size();++i){
            auto& r=out[i].bounds;
            const float extra=(r[3]-r[1])*.28f;
            r[1]-=extra;r[3]+=extra;
        }
    };
    if(settings)authoredLabel(menu.page().title,291,46,true,false,325);
    else label(menu.page().title,292,54,.87f,340,ink);
    const auto& focus=menu.page().rows[menu.focused()];
    if(focus.action=="mod"){
        font.append(out,focus.description,35,112,.58f,220,ink);
        font.append(out,font.archiveLabel(focus.target,770,.52f),35,218,.52f,220,ink);
    }else if(id!="settings")font.append(out,focus.description,35,125,.62f,220,ink);
    for(uint32_t i=0;i<menu.page().rows.size();++i){const auto& row=menu.page().rows[i];const auto& b=row.bounds;
        if(row.action=="mod"){
            label(font.archiveLabel(row.label,224,.59f),b.left,b.top+7,.59f,228,ink);
            label(row.value?"On":"Off",b.right-48,b.top+7,.59f,55,row.value?scene::Vec4{.15f,.30f,.10f,1}:ink);
        }else if(settings){
            const auto [x,y]=anchor(i);
            authoredLabel(row.label,x,y,false,row.action=="start"||row.action=="back",b.right-b.left-(row.action=="set"?28:0));
        }else label(row.label,b.left,b.top+4,.77f,b.right-b.left,i==menu.focused()?selected:ink);
        if(menu.selected(row))font.append(out,"*",b.right-18,b.top,.75f,20,ink);}
    const auto& b=focus.bounds;
    if(settings){
        // 203:5:430, pivot at (141,146) in the 149x152 shadow crop.
        // Track the actual focused button, including End and submenu rows.
        constexpr float sx=2.7f,sy=sx*448/480;
        const auto [left,top]=anchor(menu.focused());
        const float x=left-141*sx,y=(top+40)*448/480-146*sy;
        out.push_back({settingsShadow,box(x,y,x+149*sx,y+152*sy),{99/512.f,0,248/512.f,152/256.f},
                       {41/128.f,10/128.f,5/128.f,70/128.f}});
    }else out.push_back({feather,box(b.left-32,b.top+2,b.left-4,b.top+30),{0,0,.5f,.91f},{1,1,1,1}});
    return out;
}
std::vector<scene::CanvasSprite> NativeMenuArtwork::choice(const std::array<std::string,2>& labels,unsigned selected)const{
    std::vector<scene::CanvasSprite> out{
        {solid,box(167,154,485,302),{0,0,1,1},{0,0,0,.52f}},
        {paper,box(160,148,478,296),{0,0,1,1},{.98f,.96f,.87f,1}}};
    for(unsigned i=0;i<labels.size();++i){
        auto r=choiceBounds(i);
        font.append(out,labels[i],r.left+36,r.top+8,.8f,r.right-r.left-36,{.23f,.16f,.08f,1});
        if(i==selected)out.push_back({feather,box(r.left,r.top+6,r.left+28,r.top+34),{0,0,.5f,.91f},{1,1,1,1}});
    }
    return out;
}
std::vector<scene::CanvasSprite> NativeMenuArtwork::confirmation(const CutsceneSkip& menu,std::string_view update)const{
    if(!menu.active())return {};
    std::vector<scene::CanvasSprite> out{
        {solid,{0,0,1,1},{0,0,1,1},{0,0,0,.72f},true},
        {solid,box(146,149,498,307),{0,0,1,1},{0,0,0,.6f}},
        {paper,box(140,143,492,301),{0,0,1,1},{.98f,.96f,.87f,1}}};
    const scene::Vec4 ink{.23f,.16f,.08f,1};
    if(update.empty())font.append(out,"Skip this scene?",194,173,.9f,300,ink);
    else{
        font.append(out,"Update available",174,161,.85f,302,ink);
        font.append(out,std::string(update),176,190,.60f,292,ink);
        font.append(out,"Open GitHub release?",176,211,.61f,292,ink);
    }
    font.append(out,"Yes",200,242,.85f,100,ink);font.append(out,"No",350,242,.85f,100,ink);
    const auto b=CutsceneSkip::bounds(menu.yes()?0:1);
    out.push_back({feather,box(b.left-30,b.top+2,b.left-2,b.top+30),{0,0,.5f,.91f},{1,1,1,1}});
    return out;
}
}
