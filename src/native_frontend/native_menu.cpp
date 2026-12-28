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
constexpr size_t modsPerPage=6;
constexpr uint32_t tabBase=100,prevBase=200,nextBase=300;
constexpr const char* tabs[]{"settings","game","mods"};
NativeMenuRow endRow(const std::string& help){
    return {"Back",help,"back","",{475,386,588,423}};
}
void arrange(NativeMenuPage& page){
    const float step=page.id=="mods"?33.f:40.f;
    for(size_t i=0;i<page.rows.size();++i){
        const float y=119+step*float(i);
        page.rows[i].bounds={52,y,588,y+step-2};
    }
}
}
void NativeMenu::addPcSettings(){
    // Keep the extracted option tables and the original preference IDs.
    // These are the PC layout and labels, not edits to disc content.
    auto options=[&](std::string id,std::initializer_list<std::string> items){
        NativeMenuPage page{id,id,{}};
        for(const auto& label:items)page.rows.push_back({label,"","set",id,{},int(page.rows.size())});
        pages[id]=std::move(page);
    };
    options("fullscreen",{"Windowed","Borderless"});
    options("resolution",{"Auto","1280 x 720","1920 x 1080","2560 x 1440","3840 x 2160"});
    options("vsync",{"Off","On"});
    options("antialiasing",{"Off","FXAA"});
    auto group=[&](const std::string& id,const std::string& title,std::initializer_list<NativeMenuRow> rows){
        NativeMenuPage page{id,title,rows};
        for(auto& row:page.rows){
            const auto count=limits[GameSettings::field(row.target)];
            const auto& choices=pages.at(row.target).rows;
            require(choices.size()>=size_t(count),"Missing preference values");
            for(int i=0;i<count;++i)
                require(choices[i].action=="set"&&choices[i].target==row.target&&choices[i].value==i,"Invalid option order");
            row.value=preferences.get(row.target);
        }
        arrange(page);
        page.rows.push_back(endRow("Changes are saved automatically."));
        pages[id]=std::move(page);
    };
    group("settings","Display",{
        {"Display Mode","Choose a window or borderless fullscreen.","adjust","fullscreen"},
        {"Render Size","Limit 3D resolution or match the window with Auto.","adjust","resolution"},
        {"VSync","Match the display refresh rate to reduce tearing.","adjust","vsync"},
        {"Anti-Aliasing","Use FXAA to smooth jagged edges in 3D scenes.","adjust","antialiasing"},
        {"Textures","Custom replaces only artwork in your Custom folder.","adjust","textures"}});
    group("game","Game & Sound",{
        {"Sound","Choose audio output. Headphones use stereo.","adjust","sound"},
        {"Dialogue","Play voices, show subtitles, or use both.","adjust","voices"},
        {"Battle Camera","Homing follows the target in supported battles.","adjust","camera"},
        {"Vibration","Preference only. Rumble is not available yet.","adjust","vibration"}});
    pages.erase("screen");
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
    arrange(page);
    if(index>0)page.rows.push_back({"Previous","Show the previous mods.","previous","",{52,386,177,423}});
    if(index+1<count)page.rows.push_back({"Next","Show more mods.","next","",{188,386,306,423}});
    page.rows.push_back(endRow(archives_.empty()?"Put ZIP files in the Mods folder, then reopen this tab.":"Changes are saved automatically."));
}
void NativeMenu::enter(const std::string& id){require(pages.contains(id),"Unknown menu page");
    if(id=="mods")refreshMods();
    current=id;focus=0;++generation;
    for(uint32_t i=0;i<page().rows.size();++i)if(selected(page().rows[i])){focus=i;break;}}
void NativeMenu::open(const std::string& id){stack.clear();enter(id);}
void NativeMenu::openSetting(const std::string& id){
    for(const auto* group:tabs){
        if(id==group){open(id);return;}
        const auto& rows=pages.at(group).rows;
        for(uint32_t i=0;i<rows.size();++i){
            if(rows[i].action=="adjust"&&rows[i].target==id){open(group);focus=i;return;}
        }
    }
    throw std::runtime_error("Missing settings page: "+id);
}
bool NativeMenu::isSettings()const{return current=="settings"||current=="game"||current=="mods";}
unsigned NativeMenu::tab()const{return current=="mods"?2:current=="game"?1:0;}
void NativeMenu::switchTab(unsigned index){enter(tabs[index%tabCount]);}
std::string NativeMenu::valueLabel(const NativeMenuRow& row)const{
    if(row.action=="mod")return row.value?"On":"Off";
    return pages.at(row.target).rows.at(preferences.get(row.target)).label;
}
bool NativeMenu::selected(const NativeMenuRow& row)const{return row.action=="set"&&preferences.get(row.target)==row.value;}
void NativeMenu::layout(MenuPointer& pointer)const{
    std::vector<MenuItem> items;
    if(isSettings())for(unsigned i=0;i<tabCount;i++)items.push_back({tabBase+i,tabBounds(i),true});
    for(uint32_t i=0;i<page().rows.size();++i){
        const auto& row=page().rows[i];
        items.push_back({i,row.bounds,true});
        if(row.action=="adjust"){
            items.push_back({prevBase+i,arrowBounds(row,false),true});
            items.push_back({nextBase+i,arrowBounds(row,true),true});
        }
    }
    pointer.layout(generation,std::move(items),true,true);
}
MenuResult NativeMenu::back(){MenuResult result;result.confirm=true;
    if(stack.empty())result.exit=MenuExit::Title;
    else{auto previous=stack.back();stack.pop_back();enter(previous.first);focus=previous.second;}return result;}
MenuResult NativeMenu::input(uint32_t pressed,const MenuActions& mouse){
    using namespace PadButton;
    if((pressed&Circle)||mouse.back)return back();
    const bool clickTab=mouse.activate&&*mouse.activate>=tabBase&&*mouse.activate<tabBase+tabCount;
    if(isSettings()&&((pressed&(L1|R1|Select))||clickTab)){
        switchTab(clickTab?*mouse.activate-tabBase:tab()+(pressed&L1?tabCount-1:1));
        MenuResult result;result.move=true;return result;
    }
    const auto before=focus;const auto count=uint32_t(page().rows.size());
    auto decode=[&](uint32_t item){
        if(item>=nextBase&&item<nextBase+count)return item-nextBase;
        if(item>=prevBase&&item<prevBase+count)return item-prevBase;
        return item;
    };
    if(mouse.focus&&decode(*mouse.focus)<count)focus=decode(*mouse.focus);
    if(mouse.steps)focus=uint32_t((int(focus)+mouse.steps%int(count)+int(count))%int(count));
    if(pressed&Up)focus=(focus+count-1)%count;else if(pressed&Down)focus=(focus+1)%count;
    const bool click=mouse.activate&&decode(*mouse.activate)<count;if(click)focus=decode(*mouse.activate);
    MenuResult result;result.move=focus!=before;
    const auto row=page().rows[focus];
    const auto direction=pressed&(Left|Right);
    const bool adjust=(row.action=="adjust"||row.action=="mod")&&
        !(pressed&(Up|Down))&&(direction==Left||direction==Right);
    if(!(pressed&Cross)&&!click&&!adjust)return result;
    result.confirm=true;
    if(row.action=="adjust"){
        const auto limit=limits[GameSettings::field(row.target)];
        const bool reverse=click?*mouse.activate==prevBase+focus:direction==Left;
        const auto value=(preferences.get(row.target)+(reverse?limit-1:1))%limit;
        result.changed=preferences.set(row.target,value);
        pages.at(current).rows[focus].value=value;
    }
    else if(row.action=="page"){require(stack.size()<32,"Menu nesting limit exceeded");stack.emplace_back(current,focus);enter(row.target);}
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
std::vector<scene::CanvasSprite> NativeMenuArtwork::sprites(const NativeMenu& menu,bool inField)const{
    std::vector<scene::CanvasSprite> out;
    using Color=scene::Vec4;
    constexpr Color ink{.19f,.105f,.065f,1},wine{.39f,.106f,.051f,1},ivory{1,.94f,.76f,1};
    auto fill=[&](float l,float t,float r,float b,Color tint){
        out.push_back({solid,box(l,t,r,b),{0,0,1,1},tint});
    };
    // Keep the native letter shapes, with one baseline and measured columns.
    auto label=[&](const std::string& text,float x,float center,float size,float width,Color color,float align=0.f){
        const size_t first=out.size();
        font.append(out,text,0,0,1,8192,color);
        if(out.size()==first)return;
        const float length=out.back().bounds[2]*640-6;
        const float sx=std::min(size,width/length),height=32*size*1.39f;
        const float start=x-align*length*sx;
        for(auto i=first;i<out.size();++i){
            auto& b=out[i].bounds;
            const float left=start+b[0]*640*sx;
            b=box(left,center-height*.51f,left+32*sx,center+height*.49f);
        }
    };
    auto quill=[&](float x,float y,float w){
        out.push_back({feather,box(x,y,x+w,y+w),{0,0,.5f,.91f},{1,1,1,1}});
    };
    const auto& focus=menu.page().rows.at(menu.focused());
    if(!menu.isSettings()){
        out.push_back({paper,{0,0,1,1},{0,0,1,1},{1,1,1,1}});
        label(menu.page().title,292,70,.87f,325,ink);
        font.append(out,focus.description,35,125,.62f,220,ink);
        for(const auto& row:menu.page().rows){
            const auto& b=row.bounds;
            label(row.label,b.left,(b.top+b.bottom)*.5f,.77f,b.right-b.left,ink);
        }
        quill(focus.bounds.left-32,focus.bounds.top+2,28);
        return out;
    }
    // The illustrated writing desk is still the original two-sheet spread.
    if(settingsPaper){
        out.push_back({settingsPaper,box(-19,-6,324,450),{0,0,.5f,1},{1,1,1,1}});
        out.push_back({settingsPaper,box(318,-2,661,454),{.5f,0,1,1},{1,.97f,.91f,1}});
        out.push_back({settingsShadow,box(-80,-83,688,634),{.5f,0,1,1},{.29f,.06f,.02f,.32f}});
        out.push_back({settingsShadow,box(192,1,449,91),{0,.625f,.5f,1},{.29f,.06f,0,.15f}});
    }else out.push_back({paper,{0,0,1,1},{0,0,1,1},{1,1,1,1}});
    auto rule=[&](float l,float y,float r,float opacity){
        fill(l,y,r,y+1,{.37f,.17f,.06f,opacity});
        fill(l,y+1,r,y+2,{1,.88f,.57f,opacity*.65f});
    };
    label("Settings",320,42,1.02f,223,ink,.5f);
    rule(62,44,213,.64f);rule(427,44,578,.64f);
    quill(195,15,32);
    constexpr const char* headings[]{"Display","Game & Sound","Mods"};
    for(unsigned i=0;i<NativeMenu::tabCount;++i){
        const auto b=menu.tabBounds(i);
        const bool active=menu.tab()==i;
        fill(b.left,b.top,b.right,b.bottom,active?Color{.31f,.09f,.046f,.89f}:Color{1,.90f,.66f,.36f});
        if(active)fill(b.left,b.bottom-3,b.right,b.bottom,{.93f,.64f,.23f,1});
        label(headings[i],(b.left+b.right)*.5f,90,.59f,158,active?ivory:ink,.5f);
    }
    if(menu.page().id=="mods"&&menu.page().rows.size()==1)
        label("No mods found",320,216,.76f,420,ink,.5f);
    for(uint32_t i=0;i<menu.page().rows.size();++i){
        const auto& row=menu.page().rows[i];const auto& b=row.bounds;
        const bool active=i==menu.focused(),mod=row.action=="mod";
        const float y=(b.top+b.bottom)*.5f;
        const Color tint=active?wine:ink;
        fill(b.left,b.top,b.right,b.bottom,active?Color{1,.94f,.72f,.79f}:Color{1,.91f,.71f,.24f});
        if(active){
            fill(b.left,b.top,b.left+3,b.bottom,{.5f,.14f,.05f,.92f});
            quill(b.left+7,y-12,24);
        }
        if(row.action=="adjust"||mod){
            label(mod?font.archiveLabel(row.label,348,.56f):row.label,b.left+36,y,mod?.56f:.63f,mod?355.f:235.f,tint);
            if(mod){
                label(menu.valueLabel(row),538,y,.57f,76,row.value?Color{.15f,.31f,.12f,1}:tint,.5f);
            }else{
                for(bool next:{false,true}){
                    const auto a=menu.arrowBounds(row,next);
                    label(next?">":"<",(a.left+a.right)*.5f,y,.61f,22,wine,.5f);
                }
                label(menu.valueLabel(row),458,y,.60f,176,tint,.5f);
            }
        }else label(row.label,(b.left+b.right)*.5f+5,y,.56f,b.right-b.left-40,tint,.5f);
    }
    rule(52,325,588,.63f);
    auto help=focus.description;
    if(inField&&focus.target=="textures")help="Relaunch the game to use the selected textures.";
    if(focus.action=="mod")help="Turn this mod on or off for the field.";
    label(help,320,350,.50f,519,ink,.5f);
    rule(52,375,588,.63f);
    if(menu.page().id=="mods"&&menu.page().title!="Mods")
        label(menu.page().title,385,403,.45f,132,ink,.5f);
    else label("Q / E   or   L1 / R1    Change tab",57,403,.45f,395,ink);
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
std::vector<scene::CanvasSprite> NativeMenuArtwork::installation(unsigned verifiedPercent)const{
    // The same parchment and quill used by title choices. This graphic
    // never depends on the scene that is still being installed.
    const scene::Vec4 ink{.23f,.16f,.08f,1},wine{.43f,.13f,.065f,1};
    std::vector<scene::CanvasSprite> out{
        {solid,{0,0,1,1},{0,0,1,1},{.036f,.022f,.016f,.84f},true},
        {solid,box(146,149,506,307),{0,0,1,1},{0,0,0,.52f}},
        {paper,box(140,143,500,301),{0,0,1,1},{.98f,.96f,.87f,1}},
        {solid,box(182,228,458,233),{0,0,1,1},{.33f,.18f,.08f,.32f}}};
    auto center=[&](const std::string& text,float top,float scale,scene::Vec4 color){
        const auto first=out.size();
        font.append(out,text,0,top,scale,640,color);
        const float offset=.5f*(1-out.back().bounds[2]);
        for(size_t i=first;i<out.size();++i){out[i].bounds[0]+=offset;out[i].bounds[2]+=offset;}
    };
    center("Preparing the next scene",178,.65f,ink);
    const unsigned percent=std::min(verifiedPercent,100u);
    const float end=182.f+2.76f*percent;
    if(percent)out.push_back({solid,box(182,228,end,233),{0,0,1,1},wine});
    out.push_back({feather,box(end-5,207,end+24,236),{0,0,.5f,.91f},{1,1,1,1}});
    center("Game data   "+std::to_string(percent)+"%",245,.53f,ink);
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
