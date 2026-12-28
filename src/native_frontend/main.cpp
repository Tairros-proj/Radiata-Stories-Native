#include "audio.h"
#include "media.h"
#include "session.h"
#include "card.h"
#include "save_menu.h"
#include "field_store.h"
#include "field_menu.h"
#include "asset_profiles.h"

#include "script_menu.h"
#include "native_menu.h"
#include "story_scene.h"
#include "story_preload.h"
#include "story_routes.h"
#include "combat_resources.h"
#include "combat_player.h"
#include "training_player.h"
#include "road_battle.h"
#include "combat_entry.h"
#include <future>
#include "debug_menu.h"
#include "release_check.h"
#include "progressive_install.h"
#include "combat_lifecycle.h"
#include "gamepad_sdl.h"
#include "gamepad_routing.h"
#include "gpu_scene.h"
#include "frame_cadence.h"
#include "window_size.h"
#include <Windows.h>
#include <shellapi.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>

namespace {
using namespace radiata;
using Clock=std::chrono::steady_clock;
struct ClosedDuringLoad {};
constexpr uint32_t debugKey=1u<<17;
uint32_t key(WPARAM k){switch(k){case VK_UP:case 'W':return 16;case VK_DOWN:case 'S':return 64;case VK_LEFT:case 'A':return 128;
    case VK_F8:return debugKey;
    case VK_ESCAPE:return frontend::EscapeKey;
    case 'Z':return frontend::PadButton::Square;
    case 'T':return frontend::PadButton::Triangle;
    case 'V':return frontend::PadButton::L2;
    case 'B':return frontend::PadButton::R2;
    case VK_TAB:return frontend::PadButton::Select;
    case 'F':return frontend::PadButton::L3;
    case VK_RIGHT:case 'D':return 32;case VK_RETURN:case VK_SPACE:return 0x4008;case 'X':return 0x4000;case 'C':case 'O':return 0x2000;default:return 0;}}
uint32_t orbitKey(WPARAM k){
    switch(k){
    case 'Q':return frontend::PadButton::L2;
    case 'E':return frontend::PadButton::R2;
    case 'R':return frontend::PadButton::R3;
    default:return 0;
    }
}
struct Input {uint32_t pressed=0,held=0,orbitHeld=0,orbitPressed=0;frontend::MenuPointer* pointer=nullptr;bool borderless=false;};
bool fillMonitor(HWND window){
    MONITORINFO monitor{sizeof(monitor)};
    if(!GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor))return false;
    const auto& r=monitor.rcMonitor;
    return SetWindowPos(window,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,
        SWP_NOACTIVATE|SWP_NOZORDER|SWP_FRAMECHANGED)!=0;
}
LRESULT CALLBACK messages(HWND w,UINT m,WPARAM a,LPARAM b){
    auto* input=reinterpret_cast<Input*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(input&&m==WM_DPICHANGED){
        const auto& r=*reinterpret_cast<RECT*>(b);
        if(input->borderless)fillMonitor(w);
        else SetWindowPos(w,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
        return 0;
    }
    if(input&&input->borderless&&m==WM_DISPLAYCHANGE)fillMonitor(w);
    if(input&&input->pointer){auto& pointer=*input->pointer;RECT area{};GetClientRect(w,&area);
        const int x=int(short(LOWORD(b))),y=int(short(HIWORD(b)));
        if(m==WM_PAINT){PAINTSTRUCT ps{};BeginPaint(w,&ps);EndPaint(w,&ps);return 0;}
        if(m==WM_ERASEBKGND)return 1;
        if(m==WM_MOUSEMOVE){pointer.move(x,y,area.right,area.bottom);TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,w,0};TrackMouseEvent(&track);}
        if(m==WM_LBUTTONDOWN||m==WM_RBUTTONDOWN)pointer.down(x,y,area.right,area.bottom,m==WM_RBUTTONDOWN);
        if(m==WM_LBUTTONUP||m==WM_RBUTTONUP)pointer.up(x,y,area.right,area.bottom,m==WM_RBUTTONUP);
        if(m==WM_MOUSELEAVE)pointer.leave();
        if(m==WM_MOUSEWHEEL){POINT point{x,y};ScreenToClient(w,&point);pointer.wheel(short(HIWORD(a)),point.x,point.y,area.right,area.bottom);}
        if(m==WM_KILLFOCUS||m==WM_CANCELMODE||m==WM_SIZE)pointer.cancel();

    }
    if(input){if(m==WM_KEYDOWN){
            if(!(b&(1L<<30))){input->pressed|=key(a);input->orbitPressed|=orbitKey(a);}
            input->held|=key(a);input->orbitHeld|=orbitKey(a);}
        else if(m==WM_KEYUP){input->held&=~key(a);input->orbitHeld&=~orbitKey(a);}
        else if(m==WM_KILLFOCUS)input->pressed=input->held=input->orbitHeld=input->orbitPressed=0;}
    if(m==WM_CLOSE){DestroyWindow(w);return 0;}
    if(m==WM_DESTROY){PostQuitMessage(0);return 0;}return DefWindowProcW(w,m,a,b);
}
struct Window {
    HWND handle=nullptr;Input input;frontend::GamepadService controller;frontend::GamepadFrame pad;
    WINDOWPLACEMENT placement{sizeof(placement)};
    RECT windowed{};
    explicit Window(bool hidden,uint32_t width,uint32_t height,const RECT* centerIn){
        if(!controller.available())std::cout<<"controller_unavailable reason="<<std::quoted(controller.error())<<'\n';
        WNDCLASSW c{};c.lpfnWndProc=messages;c.hInstance=GetModuleHandleW(nullptr);c.lpszClassName=L"RadiataNativeFrontend";c.hCursor=LoadCursor(nullptr,IDC_ARROW);RegisterClassW(&c);
        RECT r{0,0,LONG(width),LONG(height)};
        if(!AdjustWindowRectExForDpi(&r,WS_OVERLAPPEDWINDOW,FALSE,0,GetDpiForSystem()))
            throw std::runtime_error("Cannot calculate game window frame");
        const auto w=r.right-r.left,h=r.bottom-r.top;
        const int x=centerIn?centerIn->left+(centerIn->right-centerIn->left-w)/2:CW_USEDEFAULT;
        const int y=centerIn?centerIn->top+(centerIn->bottom-centerIn->top-h)/2:CW_USEDEFAULT;
        handle=CreateWindowW(c.lpszClassName,L"Radiata Stories",WS_OVERLAPPEDWINDOW,x,y,w,h,nullptr,nullptr,c.hInstance,nullptr);
        if(!handle)throw std::runtime_error("Cannot create native game window");SetWindowLongPtrW(handle,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(&input));
        if(!hidden)ShowWindow(handle,SW_SHOWNORMAL);
    }
    ~Window(){if(IsWindow(handle))DestroyWindow(handle);}
    // Borderless is local to this window. Never change the desktop mode,
    // acquire exclusive fullscreen, or force focus on a background launch.
    void fullscreen(bool enabled){
        if(enabled==input.borderless)return;
        if(enabled&&(!GetWindowPlacement(handle,&placement)||!GetWindowRect(handle,&windowed)))
            throw std::runtime_error("Cannot save window placement");
        const bool visible=IsWindowVisible(handle)!=0;
        if(enabled&&IsZoomed(handle)&&visible)ShowWindow(handle,SW_SHOWNOACTIVATE);
        input.borderless=enabled;
        auto style=GetWindowLongPtrW(handle,GWL_STYLE);
        style&=~LONG_PTR(WS_OVERLAPPEDWINDOW|WS_POPUP|WS_MAXIMIZE);
        style|=enabled?WS_POPUP:WS_OVERLAPPEDWINDOW;
        if(!SetWindowLongPtrW(handle,GWL_STYLE,style))throw std::runtime_error("Cannot apply display mode");
        if(enabled){
            if(!fillMonitor(handle))throw std::runtime_error("Cannot size fullscreen window");
        }else{
            const auto& r=windowed;
            if(!SetWindowPos(handle,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_FRAMECHANGED|SWP_NOZORDER|SWP_NOACTIVATE)
                ||(visible&&!SetWindowPlacement(handle,&placement)))throw std::runtime_error("Cannot restore game window");
        }
    }
    frontend::RenderQuality quality;
    bool updateSize(int preset){
        RECT client{};
        return !IsIconic(handle)&&GetClientRect(handle,&client)&&quality.configure(client.right,client.bottom,preset);
    }
    template<class World>void viewport(World& world,gpu::DirectPresenter& display)const{
        const auto before=world.statistics().targetResizes;
        const float aspect=quality.viewAspect();
        const auto size=quality.extent(aspect);
        world.qualityTarget(size,aspect);
        display.gameAspect(aspect);
        if(world.statistics().targetResizes!=before)
            std::cout<<"world_target width="<<size.width<<" height="<<size.height<<" aspect="<<aspect<<" resize_count="<<world.statistics().targetResizes<<'\n';
    }
    scene::ScriptInput sample(){
        auto next=controller.sample(GetForegroundWindow()==handle);
        if(next.connected!=pad.connected||next.id!=pad.id)
            std::cout<<"controller connected="<<next.connected<<" id="<<next.id<<" type="<<frontend::gamepadTypeName(next.type)
                <<" name="<<std::quoted(next.name)<<'\n';
        pad=std::move(next);
        return {input.pressed|pad.menuPressed,input.held|pad.menuButtons};
    }
};
struct Deadline {
    HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_MODIFY_STATE|SYNCHRONIZE);
    Deadline(){if(!timer)timer=CreateWaitableTimerW(nullptr,FALSE,nullptr);if(!timer)throw std::runtime_error("Cannot create frame timer");}
    ~Deadline(){CloseHandle(timer);}
    void until(Clock::time_point at){const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(at-Clock::now()).count();if(ns<=0)return;
        LARGE_INTEGER due{};due.QuadPart=-std::max<int64_t>(1,(ns+99)/100);
        if(!SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE)||MsgWaitForMultipleObjectsEx(1,&timer,1000,QS_ALLINPUT,MWMO_INPUTAVAILABLE)==WAIT_FAILED)throw std::runtime_error("Native frame timer failed");}
};
struct Catalog {
    std::map<uint32_t,std::filesystem::path> music,movies,effects;
    explicit Catalog(const frontend::AssetProfiles& assets){
        std::ifstream in(assets.resolve("Config/media.txt").path);std::string magic,type,name;uint32_t id;
        if(!std::getline(in,magic)||magic!="RADIATA_FRONTEND_V1")throw std::runtime_error("Invalid native frontend catalog");
        while(in>>type>>id>>std::quoted(name)){
            const std::filesystem::path relative(name);if(relative.is_absolute()||relative.empty())throw std::runtime_error("Invalid native media path");
            for(const auto& part:relative)if(part=="..")throw std::runtime_error("Native media escapes package");
            auto& map=type=="music"?music:type=="effect"?effects:movies;if(type!="music"&&type!="movie"&&type!="effect")throw std::runtime_error("Unknown media catalog kind");
            // Movies can be installed after the title. Resolve the logical
            // name (including Custom variants) only at the movie boundary.
            if(!map.emplace(id,type=="movie"?relative:assets.resolve(relative).path).second)throw std::runtime_error("Duplicate native media identifier");
        }
        if(!in.eof()||music.empty()||movies.empty())throw std::runtime_error("Incomplete native media catalog");
    }
};
struct Services final : frontend::Playback {
    frontend::AudioDevice& device;gpu::DirectPresenter& display;Catalog catalog;
    const frontend::AssetProfiles& profiles;
    std::function<void(uint32_t)> beforeMovie;
    std::map<uint32_t,std::shared_ptr<frontend::WaveClip>> clips;
    std::vector<std::shared_ptr<const frontend::WaveClip>> effects;
    std::map<uint32_t,size_t> effectIndex;
    std::shared_ptr<frontend::AudioMixer> mixer;
    std::shared_ptr<frontend::ClipVoice> music;std::unique_ptr<frontend::Movie> movie;
    uint32_t prepared=0,current=0;uint64_t starts=0,completions=0,cancellations=0,musicStarts=0,effectRequests=0;
    Services(frontend::AudioDevice& d,gpu::DirectPresenter& p,const frontend::AssetProfiles& assets):device(d),display(p),catalog(assets),profiles(assets){
        for(const auto& [id,path]:catalog.music){auto clip=frontend::WaveClip::load(path);
            if(!clip->looping)throw std::runtime_error("Music requires its authored loop");clips.emplace(id,std::move(clip));}
        for(const auto& [id,path]:catalog.effects){auto clip=frontend::WaveClip::load(path);
            if(clip->looping)throw std::runtime_error("Menu effects must be one-shot assets");effectIndex[id]=effects.size();effects.push_back(std::move(clip));}
    }
    void prepareMusic(uint32_t id,uint32_t volume)override{
        if(!clips.contains(id)||volume!=25000)throw std::runtime_error("Music request is not extracted at the authored gain");prepared=id;
    }
    void startMusic()override{
        if(movie)throw std::runtime_error("Music cannot own audio during a movie");
        if(music&&music->playing()&&current==prepared)return;
        music=std::make_shared<frontend::ClipVoice>(clips.at(prepared));mixer=std::make_shared<frontend::AudioMixer>(music,effects);
        device.source(mixer);current=prepared;++musicStarts;
        std::cout<<"music_start id="<<current<<" source=extracted_WAV gain=12402\n";
    }
    void stopMusic(uint32_t ticks)override{if(music){music->stop(uint64_t(ticks)*800);std::cout<<"music_fade ticks="<<ticks<<'\n';}}
    bool musicBusy()const override{return music&&music->playing();}
    void startMovie(uint32_t id)override{
        if(movie||musicBusy())throw std::runtime_error("Movie requested before exclusive audio ownership");
        const auto& logical=catalog.movies.at(id);
        if(beforeMovie)beforeMovie(id);
        movie=std::make_unique<frontend::Movie>(profiles.resolveMovie(logical).path,device,display);++starts;std::cout<<"movie_start id="<<id<<" cycle="<<starts<<'\n';
    }
    bool movieBusy()const override{return movie!=nullptr;}
    void soundEffect(std::span<const int32_t> args)override{
        if(args.size()!=4||args[2]<0||args[2]>127||args[3]<0||args[3]>127)throw std::runtime_error("Invalid native effect request");
        if((args[0]!=0&&args[0]!=0x200000)||args[1]<0||!effectIndex.contains(uint32_t(args[1]))){
            std::cout<<"unsupported_sound_effect flags="<<args[0]<<" id="<<args[1]<<'\n';return;}
        if(movie)throw std::runtime_error("Menu effect requested during exclusive movie playback");
        if(!mixer){mixer=std::make_shared<frontend::AudioMixer>(music,effects);device.source(mixer);}
        const bool queued=mixer->play(effectIndex.at(uint32_t(args[1])),uint8_t(args[2]),uint8_t(args[3]));
        ++effectRequests;std::cout<<"sound_effect id="<<args[1]<<" volume="<<args[2]<<" pan="<<args[3]<<" queued="<<queued<<" source=extracted_SEQW_WAV\n";
    }
    void finishMovie(bool cancelled){movie->report(cancelled?"cancelled":"eof");movie.reset();if(cancelled)++cancellations;else ++completions;}
    void reset(){if(movie)throw std::runtime_error("Cannot restart intro while movie owns audio");
        if(music)std::cout<<"music_release samples="<<music->consumed()<<" loops="<<music->loops()<<'\n';
        device.clear();if(mixer)std::cout<<"effect_mixer started="<<mixer->triggered()<<" dropped="<<mixer->rejected()<<'\n';
        mixer.reset();music.reset();current=prepared=0;}
};
void captureImage(const gpu::Image& image,const std::filesystem::path& directory,const std::string& name){
    if(directory.empty())return;std::filesystem::create_directories(directory);const auto path=directory/(name+".ppm");
    if(std::filesystem::exists(path))throw std::runtime_error("Refusing to overwrite diagnostic image");
    std::ofstream out(path,std::ios::binary);out<<"P6\n"<<image.width<<' '<<image.height<<"\n255\n";
    std::vector<char> rgb;rgb.reserve(image.pixels.size()*3);
    for(auto pixel:image.pixels){rgb.push_back(char(pixel));rgb.push_back(char(pixel>>8));rgb.push_back(char(pixel>>16));}
    out.write(rgb.data(),std::streamsize(rgb.size()));if(!out)throw std::runtime_error("Capture write failed");
}
void capture(gpu::DirectPresenter& display,const std::filesystem::path& directory,const std::string& name){if(!directory.empty())captureImage(display.capture(),directory,name);}

}
int wmain(int argc,wchar_t** argv){
    std::filesystem::path routeFile;
    std::wstring installToken;
    bool explicitSize=false;
    bool hidden=false,mute=false;double duration=0;uint32_t clientWidth=640,clientHeight=448;std::filesystem::path root,logPath,captures;std::string test;std::optional<frontend::AssetProfile> requestedProfile;
    std::ofstream log;auto* oldOut=std::cout.rdbuf();auto* oldError=std::cerr.rdbuf();int result=0;
    try{
        wchar_t path[32768];const auto length=GetModuleFileNameW(nullptr,path,32768);if(!length||length>=32768)throw std::runtime_error("Cannot locate executable");root=std::filesystem::path(path).parent_path().parent_path();
        for(int i=1;i<argc;++i){std::wstring option=argv[i];auto next=[&](){if(++i==argc)throw std::runtime_error("Missing option value");return argv[i];};
            if(option==L"--root")root=next();else if(option==L"--log")logPath=next();else if(option==L"--capture")captures=next();
            else if(option==L"--progressive"){
                if(!installToken.empty())throw std::invalid_argument("Duplicate setup session");
                installToken=next();
                if(installToken.empty())throw std::invalid_argument("Empty setup session");
            }
            else if(option==L"--seconds")duration=std::stod(next());else if(option==L"--hidden")hidden=true;else if(option==L"--mute")mute=true;
            else if(option==L"--client-size"){const std::wstring value=next();const auto split=value.find(L'x');size_t usedWidth=0,usedHeight=0;
                if(split==std::wstring::npos)throw std::runtime_error("Client size must be WIDTHxHEIGHT");
                const auto width=std::stoul(value.substr(0,split),&usedWidth),height=std::stoul(value.substr(split+1),&usedHeight);
                if(usedWidth!=split||usedHeight!=value.size()-split-1||width<1||height<1||width>8192||height>8192)throw std::runtime_error("Invalid native client size");
                clientWidth=uint32_t(width);clientHeight=uint32_t(height);explicitSize=true;}
            else if(option==L"--profile"){const std::wstring value=next();std::string name;for(auto c:value){if(c>127)throw std::runtime_error("Invalid profile name");name+=char(c);}requestedProfile=frontend::parseProfile(name);}
            else if(option==L"--field-route")routeFile=next();
            else if(option==L"--test-update-prompt")test="update-prompt";
            else if(option==L"--test-debug-menu")test="debug-menu";
            else if(option==L"--test-menu-scroll")test="menu-scroll";
            else if(option==L"--test-debug-field")test="debug-field";
            else if(option==L"--test-debug-grants")test="debug-grants";
            else if(option==L"--test-debug-previews")test="debug-previews";
            else if(option==L"--test"){const std::wstring value=next();if(value==L"field-pacing")test="field-pacing";else if(value==L"settings")test="settings";else if(value==L"triangle-load")test="triangle-load";else if(value==L"triangle")test="triangle";else if(value==L"reload")test="reload";else if(value==L"save")test="save";else if(value==L"tour")test="tour";else if(value==L"field")test="field";else if(value==L"trainee")test="trainee";else if(value==L"normal-ko")test="normal-ko";else if(value==L"postcombat-skip")test="postcombat-skip";else if(value==L"battle")test="battle";else if(value==L"cancel")test="cancel";else if(value==L"menu")test="menu";else if(value==L"textures")test="textures";else if(value==L"mouse")test="mouse";else if(value==L"mouse-cancel")test="mouse-cancel";else if(value==L"newgame")test="newgame";else if(value==L"newgame-cancel")test="newgame-cancel";else if(value==L"cutscene")test="cutscene";else if(value==L"story")test="story";else if(value==L"precombat")test="precombat";else if(value==L"story-skip")test="story-skip";else if(value==L"story-audio-skip")test="story-audio-skip";else throw std::runtime_error("Unknown diagnostic scenario");}
            else throw std::runtime_error("Unknown native option");}
        const bool district=!routeFile.empty();
        const bool testUpdate=test=="update-prompt";
        const bool testPreviews=test=="debug-previews";
        const bool testGrants=test=="debug-grants";
        const bool testScroll=test=="menu-scroll";
        const bool testDebug=test=="debug-menu"||test=="debug-field"||testPreviews||testGrants||testScroll;
        if(testDebug&&!hidden)throw std::invalid_argument("Debug diagnostic must run hidden");
        if(testUpdate&&!hidden)throw std::invalid_argument("Update diagnostic must run hidden");
        const bool timeField=test=="field-pacing";
        if(timeField&&!hidden)throw std::invalid_argument("Field timing must run hidden");
        if(district&&(!hidden||!test.empty()))throw std::invalid_argument("Field route is a hidden diagnostic");
        struct Waypoint {unsigned map;float x,z;unsigned action;};
        std::vector<Waypoint> route;
        size_t waypoint=0;unsigned traded=0,storeCapture=0;double routeDelay=0;
        std::set<unsigned> visited;
        if(district){
            test="district";std::ifstream in(routeFile);Waypoint w;
            while(in>>w.map>>w.x>>w.z>>w.action){
                if(route.size()>=10000||!std::isfinite(w.x)||!std::isfinite(w.z))throw std::invalid_argument("Invalid field waypoint");
                route.push_back(w);
            }
            if(route.empty()||(route.back().action!=2&&route.back().action!=3))throw std::invalid_argument("Invalid field route");
        }
        const bool eventRoute=district&&route.back().action==3;
        const bool normalKo=test=="normal-ko";
        const bool testReturn=test=="postcombat-skip"||normalKo;
        if(!std::isfinite(duration)||duration<0||duration>900)throw std::runtime_error("Invalid run duration");
        if(!logPath.empty()){if(std::filesystem::exists(logPath))throw std::runtime_error("Refusing to overwrite run log");log.open(logPath);if(!log)throw std::runtime_error("Cannot create run log");std::cout.rdbuf(log.rdbuf());std::cerr.rdbuf(log.rdbuf());}
        std::cout<<std::unitbuf<<"native_frontend runtime=independent scene=GPU music=WAV movie=native_MPEG_CSI iso=false guest_execution=false\n";
        if(test=="settings"&&!hidden)throw std::invalid_argument("Settings diagnostic must be hidden");
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        RECT work{},frame{};
        const bool automatic=!explicitSize&&(!hidden||test=="settings")&&
            SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0)&&
            AdjustWindowRectExForDpi(&frame,WS_OVERLAPPEDWINDOW,FALSE,0,GetDpiForSystem());
        if(automatic){
            const auto size=frontend::initialWindowSize(work.right-work.left,work.bottom-work.top,
                                                       frame.right-frame.left,frame.bottom-frame.top);
            clientWidth=size.width;clientHeight=size.height;
        }
        Window window(hidden,clientWidth,clientHeight,automatic?&work:nullptr);
        std::cout<<"launch_client="<<clientWidth<<'x'<<clientHeight<<" automatic="<<automatic<<'\n';
        if(automatic&&test=="settings"){
            RECT r{};
            if(!GetWindowRect(window.handle,&r)||r.left<work.left||r.top<work.top||
               r.right>work.right||r.bottom>work.bottom||
               std::abs((r.left-work.left)-(work.right-r.right))>1||
               std::abs((r.top-work.top)-(work.bottom-r.bottom))>1)
                throw std::runtime_error("Default window does not fit or is off center");
        }
        frontend::ReleaseCheck updates;
        frontend::ProgressiveInstall install(root,installToken);
        if(install.active()){
            // Normally the launcher has already waited for boot. Also
            // tolerate a short publication race when invoked directly.
            const auto requested=Clock::now();
            if(install.wait("boot",[&](unsigned percent){
                MSG message;
                while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){
                    if(message.message==WM_QUIT)throw ClosedDuringLoad{};
                    TranslateMessage(&message);DispatchMessageW(&message);
                }
                if(duration&&std::chrono::duration<double>(Clock::now()-requested).count()>=duration)
                    throw ClosedDuringLoad{};
                window.sample();
                window.input.pressed=window.input.orbitPressed=0;
                const auto title=L"Radiata Stories - Preparing game data "+std::to_wstring(percent)+L"%";
                SetWindowTextW(window.handle,title.c_str());
            }))SetWindowTextW(window.handle,L"Radiata Stories");
        }
        std::cout<<"build="<<frontend::ReleaseCheck::current<<'\n';
        auto preferences=test.empty()?frontend::GameSettings::load(root/"settings.txt"):frontend::GameSettings{};
        if(requestedProfile)preferences.set("textures",*requestedProfile==frontend::AssetProfile::Custom);
        bool resumeTextures=false;double elapsedBeforeReload=0;
        unsigned textureStep=0;
        // Reload only at an idle settings boundary. All caches and deferred
        // asset readers belong to one lifetime, never a mixture of two roots.
        for(;;){
        const auto selected=preferences.get("textures")?frontend::AssetProfile::Custom:frontend::AssetProfile::Original;
        bool reloadTextures=false;
        frontend::AssetProfiles assets(root,selected);
        const auto storyRoutes=frontend::StoryRoutes::optional(assets);
        std::optional<frontend::CombatResources> combatCatalog;
        if(!install.active())combatCatalog=frontend::CombatResources::optional(assets);
        std::unique_ptr<frontend::PreparedCombatResources> preparedCombat;
        std::unique_ptr<frontend::CombatArenaCollision> battleCollision;
        std::unique_ptr<frontend::CombatPlayer> battlePlayer;
        std::shared_ptr<frontend::SceneAudio> battleAudio;
        uint64_t battleStarts=0,battleCompletions=0,battleFrames=0,battleReadbacks=0,battleLastDiagnosticAttack=0;
        double battleCompletedAt=-1;
        scene::CombatSetupState campaign;
        uint64_t completedSpecialHits=0,battleStoryRoutes=0;
        uint32_t battleCaptures=0;
        // Event variable 0 is cached across script reads. Native sessions
        // don't inherit the console's pre-boot draw history; seed once.
        scene::CombatRandom scriptRandom(test.empty()?uint32_t(GetTickCount64()):12345u);
        uint32_t scriptWord=test.empty()?scriptRandom.next():3u;
        uint64_t preparedCombats=0;
        std::cout<<"asset_profile selected="<<frontend::profileName(selected)<<" fallback=Original\n";
        scene::Scene scene(assets.resolve("Scenes/Intro/intro.rscene").path);scene::ScriptProgram program(assets.resolve("Scripts/Title/title.rscript").path);
        gpu::TextureAssets textures(assets.resolve("Config/textures.txt").path,[&](const auto& logical){const auto file=assets.resolve(logical);return gpu::TextureAssets::File{file.path,file.original};},gpu::TextureAssets::Storage::Streamed);
        gpu::TextureAssets menuTextures(assets.resolve("Config/newgame-textures.txt").path,[&](const auto& logical){const auto file=assets.resolve(logical);return gpu::TextureAssets::File{file.path,file.original};},gpu::TextureAssets::Storage::Streamed);
        frontend::addSettingsCaption(scene,frontend::BitmapFont(assets.resolve("Config/menu-font.txt").path,menuTextures),textures);
        auto mailbox=std::make_shared<gpu::PresentationMailbox>();
        scene::GpuScene renderer(scene,textures,root/"bin/Shaders/scene.hlsl",640,448,mailbox);gpu::DirectPresenter display(window.handle,mailbox);
        display.gameAspect(frontend::authoredAspect);
        display.overlayAspect(frontend::authoredAspect);
        auto graphics=[&](const frontend::GameSettings& settings){
            window.fullscreen(settings.get("fullscreen")!=0);
            display.vsync(settings.get("vsync")!=0);
        };
        graphics(preferences);
        window.updateSize(preferences.get("resolution"));
        renderer.setRemastered(true);
        auto sizeIntro=[&](){const auto size=window.quality.extent();renderer.resize(size.width,size.height,frontend::authoredAspect);
            std::cout<<"native_quality target="<<size.width<<"x"<<size.height
                <<" adapter="<<std::quoted(display.adapter())<<" profile="<<frontend::profileName(selected)<<'\n';};
        sizeIntro();
        frontend::AudioDevice device(mute);Services services(device,display,assets);std::unique_ptr<frontend::Session> session;
        frontend::NativeMenu nativeMenu(assets.resolve("Config/newgame-menu.txt").path,preferences,root/"Mods");
        frontend::NativeMenuArtwork menuArtwork(assets.resolve("Config/menu-font.txt").path,menuTextures);
        using SaveMenu=frontend::SaveMenu;
        const bool testSave=test=="save";
        const bool testTriangle=test=="triangle"||test=="triangle-load";
        unsigned menuStep=0;double menuAt=0,menuTick=0;
        using FieldMenu=frontend::FieldMenu;

        // The slot picker has its own small bundle. Shop and inventory catalogs are
        // available with the castle, before the road and combat assets.
        std::optional<SaveMenu> files;
        std::optional<gpu::TextureAssets> storeTextures;
        std::optional<frontend::FieldStore> shop;
        std::optional<FieldMenu> fieldMenu;
        auto active=[](const auto& menu){return menu&&menu->active();};
        auto makeSaveMenu=[&]{
            if(files)return;
            files.emplace(root/(test.empty()?"saves":"diagnostic-saves"),assets.resolve("Config/dialogue-font.txt").path,menuTextures,assets);
        };
        auto makeFieldMenus=[&]{
            if(fieldMenu)return;
            makeSaveMenu();
            storeTextures.emplace(assets.resolve("Config/field-store-textures.txt").path,[&](const auto& logical){const auto file=assets.resolve(logical);return gpu::TextureAssets::File{file.path,file.original};},gpu::TextureAssets::Storage::Streamed);
            shop.emplace(assets,*storeTextures);
            fieldMenu.emplace(assets,menuTextures,nativeMenu,menuArtwork,shop->itemPanel());
        };
        if(!install.active())makeFieldMenus();
        using Debug=frontend::DebugMenu;
        std::unique_ptr<Debug> debug;
        std::unique_ptr<frontend::RoadBattle> practice;
        scene::CombatSetupState previewCampaign;
        std::unique_ptr<frontend::StoryScene> replay;
        unsigned debugStep=0,debugFrames=0;
        unsigned saveStep=0,saveCaptures=0;double nextSave=0;
        uint64_t campaignTicks=0;double campaignRemainder=0;
        unsigned rewardStep=0;double rewardTick=0;bool aligned=false;
        uint32_t openingMovie=0;std::string openingBoundary;
        {std::ifstream entry(assets.resolve("Config/newgame-flow.txt").path);std::string magic,extra;
            if(!(entry>>magic>>openingMovie>>std::quoted(openingBoundary))||magic!="RADIATA_STORY_ENTRY_V1"||!services.catalog.movies.contains(openingMovie)||(entry>>extra))throw std::runtime_error("Invalid native story entry");
            nativeMenu.open(openingBoundary);nativeMenu.open("settings");}
        device.mono(nativeMenu.settings().get("sound")==0);
        enum class NativeFlow {None,Menu,Continue,Opening,Story,Field,Battle,Training,RoadEntry,RoadBattle,Returning};NativeFlow flow=NativeFlow::None;
        std::unique_ptr<frontend::TrainingPlayer> training;
        std::unique_ptr<frontend::RoadBattle> roadBattle;
        std::future<std::unique_ptr<frontend::RoadBattle>> preparingRoad;
        Clock::time_point roadStart{};
        uint32_t roadSeed=0;
        bool entryCue=false;
        unsigned trainingStep=0;bool trainingDeclined=false;
        std::unique_ptr<frontend::StoryScene> story;uint64_t storyFrames=0,storyReadbacks=0,completedStoryPages=0,storyCompletions=0;uint32_t storyCaptures=0,storySkipStep=0;
        uint64_t storyTransitions=0,battleBoundaries=0,openingStoryCompletions=0,openingStoryPages=0,precombatCompletions=0,precombatPages=0;
        uint32_t fieldStep=0,fieldCaptures=0;double fieldCueAt=-1;
        bool fieldTalked=false,fieldPaused=false,fieldWalked=false;
        std::optional<uint32_t> noticeCaptured;
        uint64_t settingsEntries=0,openingStarts=0,storyBoundaries=0,menuCaptureContext=0,pendingMenuCapture=0;double menuCaptureAfter=0;
        uint32_t newgameStep=0;double nextNewgameInput=0;
        frontend::CutsceneSkip skip;uint64_t skipPrompts=0,skipDeclines=0,skipConfirms=0;
        frontend::CutsceneSkip updatePrompt;
        std::string offered;
        unsigned updateStep=0;
        double updateTick=0;
        bool skipCommitted=false,sceneSkipPending=false;
        double skipOpenedAt=0,pausedStoryTick=0;uint64_t pausedPicture=0,pausedStoryAudio=0;bool testedOpeningNo=false,testedIgnoredMovieInput=false;
        frontend::StartupCard card(assets.resolve("Config/startup-card.txt").path);
        const auto cardTexture=textures.find(card.texture());if(!cardTexture)throw std::runtime_error("Missing startup card texture");
        frontend::ScriptMenu navigation(scene,assets.resolve("Config/title-menu.txt").path);window.input.pointer=&navigation.pointer;
        navigation.bindSettingsCaption();
        navigation.pointer.gameAspect(frontend::authoredAspect);
        struct PointerLifetime {Input& input;~PointerLifetime(){input.pointer=nullptr;}} pointerLifetime{window.input};
        enum class PointerScreen {None,Card,Intro,Title,Movie,NativeMenu,Confirmation};PointerScreen pointerScreen=PointerScreen::None;
        std::cout<<"asset_resolution original="<<assets.originalLoads()<<" overrides="<<assets.overrideLoads()<<" textures="<<textures.size()
            <<" cpu_texture_bytes="<<textures.statistics().liveBytes<<" peak_cpu_texture_bytes="<<textures.statistics().peakBytes<<'\n';
        bool showingCard=true,cardCaptured=false;
        uint64_t restarts=0,selections=0,frames=0,menuEntries=0;bool movieTail=false,menuSeen=false,releasedInput=true;
        double sessionTick=0;uint32_t diagnostics=0;const auto camera=scene.find("RailCam02");
        auto clearBattle=[&](){device.clear();if(battlePlayer){battleFrames+=battlePlayer->statistics().frames;battleReadbacks+=battlePlayer->statistics().readbacks;}battlePlayer.reset();battleCollision.reset();battleAudio.reset();preparedCombat.reset();};
        auto reset=[&](bool menu=false,uint32_t selection=0){services.reset();story.reset();training.reset();roadBattle.reset();campaign={};clearBattle();skip.reset();skipCommitted=sceneSkipPending=false;display.overlay({});navigation.reset();flow=NativeFlow::None;display.movieAspect(0);pointerScreen=PointerScreen::None;session=std::make_unique<frontend::Session>(scene,program,services,menu,selection);sessionTick=0;movieTail=false;menuSeen=false;releasedInput=false;window.input.pressed=0;mailbox->invalidate();
            session->script.setFlags(413,1,1); // Title task 256: enable the third cursor stop.
            showingCard=!menu;cardCaptured=false;card.reset();if(fieldMenu)fieldMenu->highlightItem(0);
            if(!menu){SetWindowTextW(window.handle,L"Radiata Stories");std::cout<<"startup_card source=extracted_square_enix cycle="<<restarts<<'\n';}};
        bool titleSettings=resumeTextures;
        reset(resumeTextures);
        if(resumeTextures){nativeMenu.openSetting("textures");flow=NativeFlow::Menu;}
        if(test=="settings"){showingCard=false;flow=NativeFlow::Menu;releasedInput=true;}
        const auto begin=Clock::now();auto last=begin,previousPresent=begin;scene::FrameCadence cadence(begin);Deadline deadline;std::vector<double> intervals;
        auto render=[&](double tick){renderer.render(session->frame(float(tick)),session->script.camera().value_or(camera),[&](float at){return session->frame(at);},&session->effects);};
        auto drawNativeMenu=[&](){renderer.renderCanvas(menuArtwork.sprites(nativeMenu));display.selectScene();};
        auto menuSound=[&](int cue){
            if(story)story->menuSound(cue);
            else{const int32_t request[]={0,cue,100,64};services.soundEffect(request);}
        };
        frontend::StoryPreload upcoming(assets,root/"bin/Shaders/scene.hlsl",mailbox);
        auto pumpLoad=[&]{
                // Very early skips and cold storage still need an active window.
                MSG msg;
                while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){
                    if(msg.message==WM_QUIT)throw ClosedDuringLoad{};
                    TranslateMessage(&msg);DispatchMessageW(&msg);
                }
                window.input.pressed=window.input.orbitPressed=0;
                navigation.pointer.cancel();
        };
        // A paused boundary has no advancing clocks. Never wait in the
        // renderer, sound callback, active combat or a speculative preload.
        auto requireGroup=[&](std::string_view group){
            if(!install.active())return;
            const auto start=Clock::now();
            bool first=true;
            if(!install.wait(group,[&](unsigned progress){
                if(first){
                    std::cout<<"install_wait group="<<group<<" percent="<<progress<<'\n';
                    first=false;device.pause(true);
                    navigation.reset();releasedInput=false;
                }
                pumpLoad();window.sample();
                if(duration&&elapsedBeforeReload+std::chrono::duration<double>(Clock::now()-begin).count()>=duration)
                    throw ClosedDuringLoad{};
                display.overlay(menuArtwork.installation(progress));
                display.present();
            }))return;
            pumpLoad();window.sample();
            display.overlay({});device.pause(false);last=Clock::now();
            std::cout<<"install_ready group="<<group<<" wait_ms="
                     <<std::chrono::duration_cast<std::chrono::milliseconds>(last-start).count()<<'\n';
        };
        auto requireField=[&]{
            requireGroup("field");
            makeFieldMenus();
        };
        services.beforeMovie=[&](uint32_t id){requireGroup(id==openingMovie?"opening_movie":"idle_movie");};
        auto prepareScene=[&](std::string_view component){
            if(!component.empty()&&install.available(frontend::ProgressiveInstall::sceneGroup(component)))
                upcoming.prepare(component,nativeMenu.settings());
        };
        auto loadScene=[&](std::string_view component){
            const auto group=frontend::ProgressiveInstall::sceneGroup(component);
            requireGroup(group);
            if(group=="castle"||group=="field")makeFieldMenus();
            const auto start=Clock::now();
            const auto next=upcoming.isReadyFor(component,nativeMenu.settings());
            auto result=upcoming.take(component,nativeMenu.settings(),campaign,pumpLoad);
            std::cout<<"scene_load component="<<component<<" prepared_ready="<<next
                <<" wait_ms="<<std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-start).count()<<'\n';
            return result;
        };
        auto enterStory=[&](std::string_view component="opening",const frontend::FieldSave* origin=nullptr){services.reset();clearBattle();display.movieAspect(0);skip.reset();skipCommitted=sceneSkipPending=false;navigation.reset();
            story=loadScene(component);storyCaptures=0;
            if(origin)story->continueFromField(*origin);
            window.viewport(*story,display);story->advance(0);story->draw();display.selectScene();
            display.antialiasing(nativeMenu.settings().get("antialiasing")!=0);display.present();device.source(story->audio());flow=NativeFlow::Story;
            prepareScene(frontend::StoryPreload::destination(*story,storyRoutes));
            releasedInput=false;showingCard=false;last=Clock::now();SetWindowTextW(window.handle,L"Radiata Stories");
            std::cout<<"story_start component="<<component<<" renderer=native_GPU actors=native audio=resident_PCM\n";};
        if(test=="reload"||testUpdate||test=="debug-menu"||testPreviews||testScroll){reset(true,1);session->advance(0,{},render);render(0);display.selectScene();}
        if(testReturn||test=="story"||test=="story-skip"||test=="story-audio-skip")enterStory();
        if(test=="precombat"||test=="battle")enterStory("precombat");
        if(district||testTriangle||testSave||testGrants||test=="tour"||test=="field"||test=="trainee")enterStory("trainee");
        if(timeField||test=="debug-field"){
            requireField();
            frontend::FieldSave state{};
            state.map=20;state.point=1;state.progress.clock={1,12,0,0,0};
            frontend::FieldStore::initialize(assets,state.progress);
            FieldMenu::seedItems(assets,state.progress);
            story=loadScene("escort");
            story->beginField(assets,state,false);
            device.source(story->audio());showingCard=false;flow=NativeFlow::Field;last=Clock::now();
        }
        uint64_t fieldFrames=0,fieldMissed=0;
        unsigned fieldChoice=0;
        frontend::MenuScroll menuScroll;
        auto scrollLane=[&](uint32_t held){
            using Scroll=frontend::MenuScroll;
            using Lesson=frontend::LessonSession::State;
            if(!releasedInput||skip.active()||updatePrompt.active()||replay)return Scroll::Off;
            if(debug){
                if(!practice)return debug->scrolling(held);
                if(active(fieldMenu))return fieldMenu->scrolling(held);
                return practice->scrolling(held);
            }
            if(active(files))return files->scrolling(held);
            if(active(fieldMenu))return fieldMenu->scrolling(held);
            if(active(shop))return shop->scrolling(held);
            if(flow==NativeFlow::Menu)return Scroll::Row;
            if(flow==NativeFlow::RoadBattle)return roadBattle->scrolling(held);
            if(flow==NativeFlow::Training){
                const auto lesson=training->lessons().state;
                if(lesson==Lesson::Menu||lesson==Lesson::Question||
                   training->bag()!=frontend::TrainingPlayer::Bag::Closed)return Scroll::Row;
            }
            return Scroll::Off;
        };
        auto pointerLayout=[&](){
            auto screen=[&](PointerScreen mode,uint64_t context,bool clickable){pointerScreen=mode;navigation.pointer.layout(context,clickable?std::vector<frontend::MenuItem>{{0,{0,0,640,448},true}}:std::vector<frontend::MenuItem>{},clickable,false);};
            if(!releasedInput){screen(PointerScreen::None,10,false);return;}
            if(debug){
                pointerScreen=PointerScreen::NativeMenu;
                if(practice&&active(fieldMenu))fieldMenu->layout(navigation.pointer);
                else if(practice&&practice->itemsOpen())practice->layout(navigation.pointer);
                else if(practice||replay)screen(PointerScreen::None,19,false);
                else debug->layout(navigation.pointer);
                return;
            }
            if(updatePrompt.active()){pointerScreen=PointerScreen::Confirmation;updatePrompt.layout(navigation.pointer);return;}
            if(skip.active()){pointerScreen=PointerScreen::Confirmation;skip.layout(navigation.pointer);return;}
            if(active(files)){pointerScreen=PointerScreen::NativeMenu;files->layout(navigation.pointer);return;}
            if(active(fieldMenu)){pointerScreen=PointerScreen::NativeMenu;fieldMenu->layout(navigation.pointer);return;}
            if(active(shop)){pointerScreen=PointerScreen::NativeMenu;shop->layout(navigation.pointer);return;}
            if(flow==NativeFlow::Field&&story->field().choosing()){
                pointerScreen=PointerScreen::NativeMenu;
                navigation.pointer.layout(18001,{{0,menuArtwork.choiceBounds(0),true},
                                               {1,menuArtwork.choiceBounds(1),true}},true,true);
                return;
            }
            if(flow==NativeFlow::Menu){pointerScreen=PointerScreen::NativeMenu;nativeMenu.layout(navigation.pointer);return;}
            if(flow==NativeFlow::RoadBattle&&roadBattle->itemsOpen()){pointerScreen=PointerScreen::NativeMenu;roadBattle->layout(navigation.pointer);return;}
            if(flow==NativeFlow::Training){pointerScreen=PointerScreen::NativeMenu;training->layout(navigation.pointer);return;}
            if(flow==NativeFlow::Battle&&battlePlayer->outcome()&&!battlePlayer->returning()){pointerScreen=PointerScreen::NativeMenu;navigation.pointer.layout(17000,{{0,{200,278,450,325},true}},true,false);return;}
            if(flow==NativeFlow::Story||flow==NativeFlow::Field||flow==NativeFlow::Battle||flow==NativeFlow::RoadEntry||flow==NativeFlow::RoadBattle){screen(PointerScreen::None,16,false);return;}
            if(flow==NativeFlow::Returning){screen(PointerScreen::None,15,false);return;}
            if(showingCard){screen(PointerScreen::Card,11,false);return;}
            if(services.movie){navigation.clear();screen(PointerScreen::Movie,12,false);return;}
            if(movieTail||session->script.stopped()||session->effects.busy(sessionTick)){navigation.clear();screen(PointerScreen::None,13,false);return;}
            if(navigation.refresh(session->script,float(sessionTick),session->script.camera().value_or(camera)))pointerScreen=PointerScreen::Title;
            else screen(PointerScreen::Intro,14,false);
        };
        bool running=true,movedField=false;double movieTick=0;uint64_t framesAtMovie=0;uint32_t movieCaptures=0,cutsceneStep=0;
        while(running){MSG message;while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){if(message.message==WM_QUIT)running=false;TranslateMessage(&message);DispatchMessageW(&message);}if(!running)break;
            if(!active(files)&&flow!=NativeFlow::Story&&flow!=NativeFlow::Opening&&
               flow!=NativeFlow::Battle&&flow!=NativeFlow::Training)upcoming.discardIfReady();
            const auto now=Clock::now();const auto elapsed=std::chrono::duration<double>(now-begin).count();if(duration&&elapsed+elapsedBeforeReload>=duration)break;
            if(reloadTextures&&(!services.mixer||!services.mixer->busy()))break;
            if(test=="newgame"&&battleCompletedAt>=0&&elapsed-battleCompletedAt>=1)break;
            if(test=="story-skip"&&battleStoryRoutes==1&&flow==NativeFlow::Story&&story->component()=="postcombat")break;
            if(eventRoute&&flow==NativeFlow::Field&&story->component()=="escort"&&story->tick()>=60)break;
            if((testReturn||test=="field"||test=="trainee")&&flow==NativeFlow::Field&&story->tick()>=530)break;
            if(test=="tour"&&flow==NativeFlow::Field&&story->tick()>=1820)break;
            if(timeField&&flow==NativeFlow::Field&&story->tick()>=900)break;
            if(now<cadence.deadline()){deadline.until(cadence.deadline());continue;}
            const bool consecutiveField=movedField;
            movedField=false;
            const double delta=std::chrono::duration<double>(now-last).count();last=now;
            if(flow==NativeFlow::Story||flow==NativeFlow::Battle||flow==NativeFlow::Training||flow==NativeFlow::RoadEntry||flow==NativeFlow::RoadBattle||flow==NativeFlow::Opening){
                campaignRemainder+=std::min(delta,.25)*60;
                campaignTicks+=uint64_t(campaignRemainder);campaignRemainder-=std::floor(campaignRemainder);
            }
            const bool resized=window.updateSize(nativeMenu.settings().get("resolution"));
            const bool downscale=!showingCard&&!skip.active()&&!services.movie&&!IsIconic(window.handle)&&
                !debug&&!active(fieldMenu)&&!active(files)&&!active(shop)&&
                (flow==NativeFlow::Story||flow==NativeFlow::Field||flow==NativeFlow::Battle||flow==NativeFlow::Training||flow==NativeFlow::RoadBattle||flow==NativeFlow::None)&&window.quality.sample(delta);
            if(resized||downscale){
                sizeIntro();
                // Frozen gameplay still needs a new projection after a resize.
                // Redraw the same tick; do not advance the event or its audio.
                if(debug&&!practice&&!replay){
                    if(story){window.viewport(*story,display);story->draw();}
                    else render(sessionTick);
                    display.selectScene();
                }else if((flow==NativeFlow::Story&&skip.active())||
                   (flow==NativeFlow::Field&&(skip.active()||active(fieldMenu)||active(files)||active(shop)))){
                    window.viewport(*story,display);story->draw();display.selectScene();
                }else if(flow==NativeFlow::RoadBattle&&active(fieldMenu)){
                    window.viewport(*roadBattle,display);roadBattle->draw();display.selectScene();
                }
            }
            auto input=window.sample();if(!releasedInput){if(!input.held)releasedInput=true;input={};}
            if(releasedInput&&(flow==NativeFlow::Menu||(fieldMenu&&fieldMenu->page()==FieldMenu::Settings))){
                if(window.input.orbitPressed&frontend::PadButton::L2)input.pressed|=frontend::PadButton::L1;
                if(window.input.orbitPressed&frontend::PadButton::R2)input.pressed|=frontend::PadButton::R1;
            }
            if(testScroll&&releasedInput&&debug&&debug->page()==Debug::Page::Items){
                // Feed one edge followed by held samples, before menu routing.
                const auto dir=debugStep==4?frontend::PadButton::Down:frontend::PadButton::Up;
                input={debugFrames==0?dir:0u,dir};
            }
            // Poll the merged keyboard/D-pad/stick view once. Only menus
            // receive repeat edges; battle movement and attacks stay physical.
            const auto scroll=menuScroll.poll(scrollLane(input.held),input.pressed|window.input.orbitPressed,input.held,delta);
            input.pressed|=scroll;
            if(test=="mouse"&&pointerScreen==PointerScreen::Title){
                auto point=[&](uint32_t id){for(const auto& item:navigation.pointer.items())if(item.id==id)return std::pair{int(320+((item.bounds.left+item.bounds.right)/2-320)*14.f/15),int((item.bounds.top+item.bounds.bottom)/2)};throw std::runtime_error("Diagnostic menu item not visible");};
                if(elapsed>=53&&!(diagnostics&256)){const auto [x,y]=point(1);navigation.pointer.move(x,y,640,448);diagnostics|=256;}
                else if(elapsed>=54&&!(diagnostics&512)){const auto [x,y]=point(2);navigation.pointer.down(x,y,640,448);navigation.pointer.up(x,y,640,448);diagnostics|=512;}
                else if(elapsed>=57&&!(diagnostics&1024)){const auto [x,y]=point(1);navigation.pointer.wheel(120,x,y,640,448);diagnostics|=1024;}
                else if(elapsed>=58&&!(diagnostics&2048)){const auto [x,y]=point(1);navigation.pointer.down(x,y,640,448);navigation.pointer.up(x,y,640,448);diagnostics|=2048;}
                else if(elapsed>=61&&!(diagnostics&4096)){input={16,16};diagnostics|=4096;}
                else if(elapsed>=62&&!(diagnostics&8192)){input={0x4000,0x4000};diagnostics|=8192;}
            }
            if(test=="mouse-cancel"&&pointerScreen==PointerScreen::Movie&&services.cancellations==0&&services.movie->picture()>=60){
                navigation.pointer.down(320,224,640,448,true);navigation.pointer.up(320,224,640,448,true);
                if(services.movie->picture()>=90)input={frontend::EscapeKey,frontend::EscapeKey};
            }
            // Exercise Settings, Back, Continue without sending desktop input.
            if((test=="menu"||test=="mouse")&&flow==NativeFlow::Menu&&releasedInput&&elapsed>=56.2)input={0x2000,0x2000};
            if(input.pressed||input.held){navigation.pointer.keyboard();navigation.clear();}
            auto mouse=navigation.pointer.take();if(mouse.cancelled)navigation.clear();
            if(!releasedInput)mouse={};
            // Fetch only at an interactive title. If the response arrives
            // during play it stays queued until the next visit to the title.
            const bool titleReady=flow==NativeFlow::None&&menuSeen&&pointerScreen==PointerScreen::Title&&
                releasedInput&&!services.movie&&!movieTail&&!session->script.stopped();
            const bool fieldReady=flow==NativeFlow::Field&&story&&story->field().menuAvailable()&&
                !fieldPaused&&!active(shop)&&!active(files)&&!active(fieldMenu)&&!story->field().encounter();
            if(testDebug&&releasedInput){
                using namespace frontend::PadButton;
                if(!debug&&!debugStep&&(titleReady||fieldReady)){
                    input={debugKey,0};menuTick=story?story->tick():sessionTick;++debugStep;
                }else if(testScroll&&debug){
                    if(debugStep<4){
                        input={debugStep==3?Cross:Down,0};++debugStep;
                    }else{
                        if(debug->page()!=Debug::Page::Items||debug->lastGranted())
                            throw std::runtime_error("Scroll changed page or granted an item");
                        ++debugFrames;
                        if(debugStep==4&&debug->cursor()==12){
                            std::cout<<"scroll_hold down=12\n";
                            debugStep=5;debugFrames=0;input={};
                        }else if(debugStep==5&&!debug->cursor()){
                            debugStep=6;debugFrames=1; // Still holding, not a second press.
                        }else if(debugStep==6){
                            if(debug->cursor())throw std::runtime_error("Held scroll wrapped at "+std::to_string(debugFrames));
                            if(debugFrames==46){
                                std::cout<<"scroll_hold up=0 limit=45 grants=0\n";
                                input={debugKey,0};++debugStep;
                            }
                        }
                    }
                }else if(testGrants&&debugStep){
                    // Grant an Analysis Ball and five Air Blades, leave the
                    // item list directly with F8 and open Triangle > Items.
                    constexpr uint32_t grant[]={Down,Down,Cross,R1,Down,Down,Down,Right,Left,Right,L1,Down,Down,Down,Down,Down,Square,Cross,Left,Right,debugKey};
                    if(debugStep<=std::size(grant)){
                        if(!debug||debug->dirty()||story->tick()!=menuTick)
                            throw std::runtime_error("Item grant staged or field advanced");
                        if(debugStep==std::size(grant)){
                            if(story->field().progress().inventory.at(97)!=5||story->field().progress().inventory.at(867)!=2)
                                throw std::runtime_error("Missing immediate grant");
                            if(!captures.empty())capture(display,captures,"granted");
                        }
                        input={grant[debugStep-1],0};++debugStep;
                    }else if(debug)throw std::runtime_error("F8 failed to exit Give items");
                    else if(debugStep==std::size(grant)+1&&fieldReady){input={Triangle,0};++debugStep;}
                    else if(debugStep==std::size(grant)+2&&active(fieldMenu)){
                        if(fieldMenu->command()=="Items"){input={Cross,0};++debugStep;menuAt=elapsed+.5;}
                        else input={Down,0};
                    }else if(debugStep==std::size(grant)+3&&elapsed>=menuAt){
                        if(fieldMenu->page()!=FieldMenu::Items||fieldMenu->selectedItem()!=97||
                           story->field().progress().inventory.at(97)!=5||story->field().progress().inventory.at(867)!=2)
                            throw std::runtime_error("Missing item after F8 exit");
                        if(!captures.empty())capture(display,captures,"bag");
                        std::cout<<"debug_grants pass=1 map="<<story->field().map()<<" selected=97 quantity=5 ball=2\n";
                        debugStep=100;break;
                    }
                }else if(testPreviews&&debugStep){
                    if(!debug){
                        if(debugStep==15&&!story&&menuSeen&&campaign.actors.empty()){
                            std::cout<<"debug_replays pass=1 total=9\n";
                            debugStep=100;break;
                        }else throw std::runtime_error("Unexpected replay return");
                    }else if(sessionTick!=menuTick)throw std::runtime_error("Title advanced during replay");
                    else if(debugStep<=4)input={debugStep++==4?Cross:Down,0};
                    else if(replay){
                        if(++debugFrames>720)throw std::runtime_error("Replay stalled: "+debug->component());
                    }else if(debugStep==14) {input={debugKey,0};++debugStep;}
                    else if(debug->page()!=Debug::Page::Scenes)throw std::runtime_error("Missing replay page");
                    else if(debug->cursor()!=debugStep-5)input={Down,0};
                    else{debugFrames=0;input={Cross,0};++debugStep;}
                }else if(debug){
                    if((story?story->tick():sessionTick)!=menuTick)throw std::runtime_error("Background advanced in debug");
                    // Edit the draft, start a fight, escape, preview a scene,
                    // return, then explicitly commit changes in the field only.
                    constexpr uint32_t script[]={Down,Cross,Cross,Cross,Circle,Down,Cross,Square,Cross,Circle,
                        Up,Up,Cross,Cross,debugKey,Circle,Down,Down,Down,Cross,Cross,debugKey,Circle,
                        Down,Down,Cross,Down,Cross};
                    if(debugStep>std::size(script))throw std::runtime_error("Debug flow failed to return");
                    const auto k=script[debugStep-1];
                    if(k==debugKey&&!practice&&!replay)throw std::runtime_error("Failed preview start");
                    if(!captures.empty()&&debugStep==3&&++debugFrames<55){}
                    else if((practice||replay)&&++debugFrames<20){}
                    else{
                        debugFrames=0;
                        if(!captures.empty()&&(debugStep==1||debugStep==3||debugStep==4||debugStep==5||debugStep==8||debugStep==14||debugStep==15||debugStep==22||debugStep==27))
                            capture(display,captures,"debug-"+std::to_string(debugStep));
                        input={k,0};++debugStep;
                    }
                }else if(debugStep){
                    if((test=="debug-field"&&(debugStep!=29||!story||story->snapshot().companions!=std::vector<uint32_t>{238}||
                            story->field().balance()!=100||story->field().progress().inventory.size()!=8))||
                       (testScroll&&(debugStep!=7||story||!menuSeen))||
                       (test=="debug-menu"&&(debugStep!=27||story||!menuSeen||!campaign.actors.empty())))
                        throw std::runtime_error("Debug return mismatch");
                    std::cout<<"debug_roundtrip pass=1 field="<<bool(story)<<" step="<<debugStep<<'\n';
                    debugStep=100;break;
                }
            }
            bool toggleDebug=releasedInput&&bool(input.pressed&debugKey);
            input.pressed&=~debugKey;input.held&=~debugKey;
            bool debugModal=bool(debug);
            if(!debug&&toggleDebug&&(titleReady||fieldReady)&&!updatePrompt.active()&&!skip.active()){
                requireField();
                try{
                    auto next=std::make_unique<Debug>(assets,storyRoutes);
                    if(fieldReady){auto state=story->snapshot();next->open(&state);}
                    else next->open(nullptr);
                    debug=std::move(next);debugModal=true;toggleDebug=false;
                    std::cout<<"debug_open field="<<fieldReady<<'\n';
                }catch(const std::exception& e){
                    if(testDebug)throw;
                    std::cerr<<"debug_unavailable "<<e.what()<<'\n';
                }
                input={};mouse={};navigation.reset();releasedInput=false;
            }
            if(debugModal){
                using namespace frontend::PadButton;
                const bool cancel=toggleDebug||(input.pressed&frontend::EscapeKey)||(window.pad.pressed&Start);
                auto switchInput=[&]{navigation.reset();releasedInput=false;last=Clock::now();};
                auto resumeDebug=[&]{
                    device.clear();practice.reset();replay.reset();fieldMenu->close();
                    if(story){window.viewport(*story,display);story->draw();device.source(story->audio());}
                    else{
                        display.gameAspect(frontend::authoredAspect);
                        render(sessionTick);if(services.mixer)device.source(services.mixer);
                    }
                    display.selectScene();switchInput();
                    std::cout<<"debug_preview_return\n";
                };
                try{
                    if(replay){
                        if(!cancel)replay->advance(testPreviews?1.:std::min(delta,1.),testPreviews||(input.pressed&Cross));
                        if(cancel||replay->finished())resumeDebug();
                        else{window.viewport(*replay,display);replay->draw();display.selectScene();}
                    }else if(practice){
                        if(toggleDebug||(cancel&&!active(fieldMenu)&&!practice->itemsOpen()))resumeDebug();
                        else if(active(fieldMenu)){
                            const auto page=fieldMenu->page();
                            auto result=fieldMenu->input(cancel?Circle:input.pressed,mouse);
                            if(result.item)practice->heal(result.item,result.actor);
                            if(result.sound>=0)practice->menuSound(result.sound);
                            if(fieldMenu->page()!=page||result.item)switchInput();
                        }else if((input.pressed&Triangle)&&practice->menuAvailable()){
                            fieldMenu->open(practice->beginMenu(),true);switchInput();
                        }else{
                            auto pressed=(window.input.pressed&All)|scroll;
                            if(window.input.orbitPressed&L2)pressed|=L1;
                            if(window.input.orbitPressed&R2)pressed|=R1;
                            if(cancel)pressed|=Circle;
                            practice->advance(delta,window.pad,window.input.held&All,pressed,releasedInput,mouse);
                            if(practice->done())resumeDebug();
                            else{window.viewport(*practice,display);practice->draw();display.selectScene();}
                        }
                    }else{
                        const auto old=debug->page();
                        const auto before=debug->cursor();
                        auto menuPressed=input.pressed;
                        if(old==Debug::Page::Party||old==Debug::Page::Items){
                            if(window.input.orbitPressed&L2)menuPressed|=L1;
                            if(window.input.orbitPressed&R2)menuPressed|=R1;
                        }
                        const auto action=toggleDebug?Debug::Action::Close:debug->input(cancel?Circle:menuPressed,mouse,story.get());
                        if(action==Debug::Action::Granted){
                            const auto id=debug->lastGranted();
                            fieldMenu->highlightItem(id);menuSound(1);
                            std::cout<<"debug_item id="<<id<<" loose="<<story->field().progress().inventory.at(id)<<'\n';
                        }else if(action==Debug::Action::Fight){
                            auto trial=debug->battle();
                            if(!trial)debug->notify("Restore party HP before starting.");
                            else{
                                requireField();
                                practice=std::make_unique<frontend::RoadBattle>(assets,root/"bin/Shaders/scene.hlsl",
                                    mailbox,debug->encounter(),std::move(*trial),nativeMenu.settings(),debug->seed());
                                practice->enableLinkPractice();
                                window.viewport(*practice,display);practice->draw();display.selectScene();
                                device.source(practice->audio());switchInput();
                                std::cout<<"debug_fight id="<<debug->encounter().formation<<" seed="<<debug->seed()<<'\n';
                            }
                        }else if(action==Debug::Action::Replay){
                            previewCampaign=debug->replayCast();
                            replay=upcoming.take(debug->component(),nativeMenu.settings(),previewCampaign,pumpLoad);
                            replay->advance(0);window.viewport(*replay,display);replay->draw();display.selectScene();
                            device.source(replay->audio());switchInput();
                            std::cout<<"debug_replay name="<<debug->component()<<'\n';
                        }else if(action==Debug::Action::Close||action==Debug::Action::Apply){
                            const bool apply=action==Debug::Action::Apply;
                            if(apply&&(!story||!debug->commit(*story)))debug->notify("Cannot apply here.");
                            else{
                                std::cout<<"debug_close applied="<<apply<<" last_item="<<debug->lastGranted()<<'\n';
                                debug.reset();switchInput();
                            }
                        }else if(debug->page()!=old){menuSound(1);switchInput();}
                        else if(before!=debug->cursor())menuSound(0);
                    }
                }catch(const ClosedDuringLoad&){throw;}
                catch(const std::exception& e){
                    if(testDebug)throw;
                    std::cerr<<"debug_failure "<<e.what()<<'\n';
                    resumeDebug();if(debug)debug->notify("Preview unavailable. See log.");
                }
                input={};mouse={};
            }
            if(!debugModal&&titleReady&&!hidden&&test.empty())updates.start();
            if(!debugModal&&titleReady&&!input.pressed&&!input.held&&!mouse.activate&&!mouse.back&&!mouse.steps&&
               (testUpdate||GetForegroundWindow()==window.handle)){
                auto tag=updates.poll();
                if(testUpdate&&updateStep<2)tag=std::string(frontend::ReleaseCheck::current)+".1";
                if(tag){
                    offered=*tag;updatePrompt.open();updateTick=sessionTick;
                    navigation.clear();navigation.pointer.cancel();mouse={};releasedInput=false;
                    std::cout<<"update_offer tag="<<offered<<'\n';
                }
            }
            if(!debugModal&&!updatePrompt.active()&&pointerScreen==PointerScreen::Title)navigation.submit(mouse,session->script);
            // Diagnostic input stays inside this host; never inject OS keyboard/mouse events.
            if(test=="settings"&&releasedInput&&elapsed>=menuAt){
                using namespace frontend::PadButton;
                // Exercise real menu actions without opening a window, writing
                // user preferences or relying on external input.
                constexpr uint32_t steps[]{
                    Right,Left,Down,Right,Down,Left,Down,Right,
                    R1,Down,Right,Left,R1
                };
                if(IsWindowVisible(window.handle))throw std::runtime_error("Hidden settings window became visible");
                if(menuStep==1&&!window.input.borderless)throw std::runtime_error("Display did not enter borderless mode");
                if(menuStep==2){
                    RECT r{};GetClientRect(window.handle,&r);
                    if(window.input.borderless||r.right!=LONG(clientWidth)||r.bottom!=LONG(clientHeight))
                        throw std::runtime_error("Windowed placement changed");
                }
                if(menuStep==std::size(steps)){
                    const auto& s=nativeMenu.settings();
                    if(nativeMenu.page().id!="mods"||s.get("vsync")||
                        !s.get("antialiasing")||s.get("resolution")!=1||s.get("fullscreen"))
                        throw std::runtime_error("PC settings route did not commit");
                    std::cout<<"settings_test passed steps="<<menuStep<<'\n';++menuStep;break;
                }
                if(!menuStep&&elapsed<.40)menuAt=.40;
                else {input={steps[menuStep++],0};menuAt=elapsed+.32;}
            }
            if(test=="menu"){
                if(elapsed>=54&&!(diagnostics&1)){input={64,64};diagnostics|=1;}
                else if(elapsed>=55&&!(diagnostics&2)){input={64,64};diagnostics|=2;}
                else if(elapsed>=56&&!(diagnostics&4)){input={0x4000,0x4000};diagnostics|=4;}
                else if(elapsed>=58&&!(diagnostics&8)){input={16,16};diagnostics|=8;}
                else if(elapsed>=59&&!(diagnostics&128)){input={0x4000,0x4000};diagnostics|=128;}
            }
            if(test=="textures"||test=="newgame"||test=="newgame-cancel"){
                // Normal title/menu input handlers only; no OS input injection.
                if(newgameStep==0&&releasedInput){
                    if(skip.active())input={skip.yes()?0x4000u:128u,0};
                    else if(!skipCommitted&&(pointerScreen==PointerScreen::Card||pointerScreen==PointerScreen::Intro))input={frontend::PadButton::Cross,0};
                }
                if(newgameStep==0&&menuSeen&&pointerScreen==PointerScreen::Title){
                    if(test=="textures"){
                        if(session->script.flags(928,2)!=2){
                            if(elapsed>=nextNewgameInput){input={64,64};nextNewgameInput=elapsed+.27;}
                        }else if(elapsed>=nextNewgameInput){
                            input={0x4000,0x4000};newgameStep=1;
                        }
                    }else{input={frontend::PadButton::Cross,frontend::PadButton::Cross};newgameStep=1;}
                }else if(test=="textures"&&flow==NativeFlow::Menu&&releasedInput&&!reloadTextures&&elapsed>=nextNewgameInput){
                    using namespace frontend::PadButton;
                    constexpr uint32_t steps[]{Down,Down,Down,Down,Right,Left,Circle};
                    if(textureStep==5||textureStep==6){
                        const auto expected=textureStep==5?frontend::AssetProfile::Custom:frontend::AssetProfile::Original;
                        if(selected!=expected||nativeMenu.page().id!="settings"||nativeMenu.page().rows[nativeMenu.focused()].target!="textures")
                            throw std::runtime_error("Texture reload lost the display row");
                    }
                    if(textureStep>=std::size(steps))throw std::runtime_error("Failed to leave settings");
                    input={steps[textureStep++],0};nextNewgameInput=elapsed+.35;
                }
                if(test=="textures"&&textureStep==7&&pointerScreen==PointerScreen::Title&&menuSeen){
                    if(session->script.flags(928,2)!=2)throw std::runtime_error("Settings cursor was not restored");
                    ++textureStep;break;
                }
                if(test=="newgame-cancel"&&flow==NativeFlow::Opening&&services.movie){
                    if(!testedIgnoredMovieInput&&services.movie->picture()>=60){input={0xffff,0};
                        navigation.pointer.down(320,224,640,448);navigation.pointer.up(320,224,640,448);
                        testedIgnoredMovieInput=true;std::cout<<"skip_test non_escape_movie_input=ignored\n";}
                    else if(services.movie->picture()>=(testedOpeningNo?300:240)&&releasedInput){
                        if(!skip.active())input={frontend::EscapeKey,0};
                        else if(elapsed-skipOpenedAt>=1){
                            if(!testedOpeningNo){input={0x4000,0};testedOpeningNo=true;}
                            else input={skip.yes()?0x4000u:128u,0};
                        }
                    }
                }
                if(storyBoundaries&&flow==NativeFlow::Menu&&releasedInput&&newgameStep<100){newgameStep=100;nextNewgameInput=elapsed+1;}
                else if(newgameStep==100&&flow==NativeFlow::Menu&&elapsed>=nextNewgameInput){input={0x4000,0x4000};newgameStep=101;}
            }
            if(test=="cutscene"&&releasedInput){
                if(cutsceneStep==0&&showingCard&&card.elapsed()>=45){input={frontend::EscapeKey,0};mouse.activate=0;mouse.back=true;++cutsceneStep;}
                else if(cutsceneStep==1&&showingCard&&card.elapsed()>=75){input={frontend::PadButton::Cross,0};++cutsceneStep;}
                else if(cutsceneStep==2&&!showingCard&&sessionTick>=320){input={frontend::EscapeKey,0};mouse.activate=0;mouse.back=true;++cutsceneStep;}
                else if(cutsceneStep==3&&!showingCard&&sessionTick>=420){input={0x4008,0};++cutsceneStep;}
            }
            // Cutscene input is a host policy, not a game-button shortcut.
            // The same confirmation owns native scene and movie pause/resume.
            if((testReturn||test=="story-skip"||test=="story-audio-skip")&&story&&releasedInput){
                const double offset=test=="story-audio-skip"?1300:0;
                if(storySkipStep==0&&story->tick()>=offset+120){input={0xffff,0};mouse.activate=0;mouse.back=true;++storySkipStep;}
                else if(storySkipStep==1&&story->tick()>=offset+150){input={frontend::EscapeKey,0};++storySkipStep;}
                else if(storySkipStep==2&&skip.active()&&elapsed-skipOpenedAt>=.5){input={0x4000,0};++storySkipStep;}
                else if(storySkipStep==3&&story->tick()>=offset+210){input={frontend::EscapeKey,0};++storySkipStep;}
                else if(storySkipStep==4&&skip.active()&&elapsed-skipOpenedAt>=.5){input={skip.yes()?0x4000u:128u,0};if(skip.yes())++storySkipStep;}
                else if(storySkipStep==5&&story->component()=="precombat"&&story->tick()>=60){input={frontend::EscapeKey,0};++storySkipStep;}
                else if(storySkipStep==6&&skip.active()&&elapsed-skipOpenedAt>=.5){input={skip.yes()?0x4000u:128u,0};if(skip.yes())++storySkipStep;}
                else if(testReturn&&storySkipStep==7&&story->component()=="postcombat"&&story->tick()>=650){input={frontend::EscapeKey,0};++storySkipStep;}
                else if(storySkipStep==8&&skip.active()&&elapsed-skipOpenedAt>=.5){input={skip.yes()?0x4000u:128u,0};if(skip.yes())++storySkipStep;}}
            if((district||testTriangle||testSave||testGrants||test=="field"||test=="tour"||testReturn)&&flow==NativeFlow::Story&&story->component()=="trainee"&&releasedInput){
                if(!skip.active()&&story->tick()>=35)input={frontend::EscapeKey,0};
                else if(skip.active()&&elapsed-skipOpenedAt>=.3)input={skip.yes()?0x4000u:128u,0};
            }
            if(eventRoute&&flow==NativeFlow::Story&&releasedInput&&story->tick()>=650){
                if(!skip.active())input={frontend::EscapeKey,0};
                else if(elapsed-skipOpenedAt>=.3)input={skip.yes()?0x4000u:128u,0};
            }
            bool fieldBack=(window.input.pressed&frontend::EscapeKey)||(window.pad.pressed&frontend::PadButton::Start);
            if(test=="reload"&&releasedInput){
                if((pointerScreen==PointerScreen::Title&&menuSeen)||(files&&files->page()==SaveMenu::Load))input={frontend::PadButton::Cross,0};
                if(flow==NativeFlow::Field&&story->tick()>=30){
                    const auto& f=story->field();
                    if(f.map()!=163||f.progress().clock[1]!=12||f.progress().inventory.at(867)!=2||!f.progress().claimed.contains(2878))
                        throw std::runtime_error("Cross-process save mismatch");
                    std::cout<<"save_relaunch passed=1\n";saveStep=16;break;
                }
            }
            if(testSave&&releasedInput&&elapsed>=nextSave){
                using namespace frontend::PadButton;
                auto press=[&](uint32_t mask){input={mask,0};++saveStep;nextSave=elapsed+.22;};
                if(active(files)){
                    if(files->page()==SaveMenu::Error)throw std::runtime_error("Save menu reported error");
                    if(files->page()==SaveMenu::Overwrite){
                        input={files->selection()==1?Up:Cross,0};
                        nextSave=elapsed+.2;
                    }else switch(saveStep){
                    case 1:case 2:case 3:case 6:case 7:case 10:case 12:case 14:press(Cross);break;
                    case 5:case 9:press(Down);break;
                    case 11:press(Up);break;
                    }
                }else if(saveStep==8&&flow==NativeFlow::Field&&!story->field().sleeping()){
                    if(story->field().progress().clock[1]!=7)throw std::runtime_error("Rest did not reach morning");
                    fieldBack=true;press(0);
                }else if(saveStep==13&&pointerScreen==PointerScreen::Title&&menuSeen)press(Cross);
                else if(saveStep==15&&flow==NativeFlow::Field&&rewardStep==4&&story->tick()>=55){
                    auto s=story->snapshot();
                    if(s.progress.claimed!=files->saved().progress.claimed||!s.progress.claimed.contains(0xb3e)||
                       s.progress.inventory!=files->saved().progress.inventory||s.progress.inventory.at(867)!=2||
                       s.progress.clock[1]!=12||!story->field().reward().empty())throw std::runtime_error("Invalid saved reward or clock");
                    if(s.map!=files->saved().map||s.pose.position!=files->saved().pose.position||
                       s.progress.clock!=files->saved().progress.clock||s.itemChanges!=files->saved().itemChanges||
                       s.schedules!=files->saved().schedules||s.campaign.eventVariables!=files->saved().campaign.eventVariables)
                        throw std::runtime_error("Continue changed saved state");
                    std::cout<<"save_roundtrip passed=1 map="<<s.map<<" hour="<<s.progress.clock[1]<<"\n";
                    ++saveStep;break;
                }
            }
            if(testReturn&&flow==NativeFlow::Field&&releasedInput&&elapsed>=menuAt&&menuStep<2&&
               (active(fieldMenu)||(story->tick()>=15&&story->field().menuAvailable()))){
                if(!menuStep){
                    menuTick=story->tick();input={frontend::PadButton::Triangle,0};
                }else{
                    if(!active(fieldMenu)||story->tick()!=menuTick)throw std::runtime_error("Menu after duel failed");
                    if(!captures.empty())capture(display,captures,"post-duel-menu");
                    input={frontend::PadButton::Circle,0};
                }
                ++menuStep;menuAt=elapsed+.55;
            }
            if(test=="triangle-load"&&flow==NativeFlow::Field&&releasedInput&&elapsed>=menuAt){
                using namespace frontend::PadButton;
                constexpr uint32_t actions[]={Triangle,Up,Cross,Cross,Triangle,Down,Down,Cross,Circle,Circle};
                if(menuStep==std::size(actions)){
                    if(active(fieldMenu)||story->field().progress().inventory.at(867)!=2||
                       !story->field().progress().claimed.contains(2878))throw std::runtime_error("Field load verification failed");
                    std::cout<<"field_reload passed=1\n";break;
                }
                if(active(fieldMenu)||story->field().menuAvailable()){
                    if((menuStep==3&&files->page()!=SaveMenu::Load)||(menuStep==4&&active(fieldMenu))||
                       (menuStep==8&&fieldMenu->page()!=FieldMenu::Items))throw std::runtime_error("Field load screen mismatch");
                    if(menuStep&&!captures.empty())capture(display,captures,"load-"+std::to_string(menuStep));
                    input={actions[menuStep++],0};menuAt=elapsed+.5;
                }
            }else if(testTriangle&&flow==NativeFlow::Field&&releasedInput&&elapsed>=menuAt){
                using namespace frontend::PadButton;
                // Game-local input only: no window messages or system pointer events.
                constexpr uint32_t keys[]={Triangle,Cross,Cross,Circle,Circle,Down,Cross,Right,Left,Circle,
                    Down,Down,Cross,R1,L1,Circle,Down,Cross,Circle,Triangle,Triangle,Circle,Triangle,Down,Down,Down,Cross,Cross,Circle,Down,Cross,Right,L1,R1,Circle,Circle,
                    Triangle,Up,Cross,Square,Circle,Right,Down,Square,Circle,Left,Select,L3,Down,Square,Circle,Circle,Circle};
                if(menuStep&&active(fieldMenu)&&story->tick()!=menuTick)throw std::runtime_error("Field advanced behind menu");
                if(menuStep==std::size(keys)){
                    if(active(fieldMenu)||active(files)||story->tick()<=menuTick)throw std::runtime_error("Menu failed to resume");
                    std::cout<<"field_menu_test passed steps="<<menuStep<<'\n';break;
                }
                if(active(fieldMenu)||story->field().menuAvailable()){
                    if(!active(fieldMenu))menuTick=story->tick();
                    using M=frontend::FieldMenu;
                    if((menuStep==1&&fieldMenu->command()!="Status")||(menuStep==2&&fieldMenu->page()!=M::MemberSelect)||
                       (menuStep==3&&fieldMenu->page()!=M::Status)||(menuStep==4&&fieldMenu->page()!=M::MemberSelect)||
                       (menuStep==7&&fieldMenu->page()!=M::Items)||(menuStep==11&&fieldMenu->command()!="Friends")||
                       (menuStep==13&&fieldMenu->page()!=M::Settings)||(menuStep==14&&nativeMenu.page().id!="game")||
                       (menuStep==18&&files->page()!=SaveMenu::Load)||(menuStep==19&&fieldMenu->page()!=M::Root)||
                       (menuStep==21&&fieldMenu->command()!="Load"))throw std::runtime_error("Wrong game menu step "+std::to_string(menuStep));
                    if((menuStep==27&&fieldMenu->page()!=M::Friends)||(menuStep==28&&fieldMenu->page()!=M::Biography)||
                       (menuStep==31&&fieldMenu->page()!=M::Friends))throw std::runtime_error("Friend book masking failed");
                    if((menuStep==40||menuStep==44||menuStep==50)&&fieldMenu->page()!=M::Detail)throw std::runtime_error("Item detail not visible");
                    if(menuStep&&!captures.empty())capture(display,captures,"menu-"+std::to_string(menuStep));
                    input={keys[menuStep++],0};menuAt=elapsed+.48;
                }
            }
            const bool updateModal=updatePrompt.active();
            if(updateModal){
                if(testUpdate&&releasedInput){
                    if(sessionTick!=updateTick||!menuSeen)throw std::runtime_error("Title moved during update prompt");
                    if(!captures.empty()&&updateStep==0)capture(display,captures,"update");
                    input.pressed=updateStep==1?frontend::PadButton::Left:frontend::PadButton::Cross;
                }
                const auto answer=updatePrompt.input(frontend::SkipPolicy::Confirm,input.pressed,mouse);
                if(testUpdate&&releasedInput){
                    const auto expected=updateStep==0?frontend::SkipResult::Declined:
                        updateStep==1?frontend::SkipResult::None:frontend::SkipResult::Confirmed;
                    if(answer!=expected)throw std::runtime_error("Wrong update selection");
                    ++updateStep;
                }
                if(!updatePrompt.active()){
                    const bool accepted=answer==frontend::SkipResult::Confirmed;
                    if(accepted){
                        const auto url=frontend::ReleaseCheck::page(offered);
                        if(!url.empty()&&!testUpdate&&reinterpret_cast<INT_PTR>(
                            ShellExecuteW(window.handle,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32){
                            MessageBoxW(window.handle,url.c_str(),L"Open this release in your browser",MB_OK|MB_ICONINFORMATION);
                        }
                    }
                    std::cout<<"update_answer open_release="<<accepted<<'\n';
                    navigation.clear();navigation.pointer.cancel();releasedInput=false;
                    last=Clock::now();
                }
                input={};mouse={};
            }else if(testUpdate&&updateStep==3&&titleReady&&sessionTick>updateTick){++updateStep;break;}
            auto fileInput=releasedInput?(fieldBack?frontend::PadButton::Circle:input.pressed):0u;
            const bool storyConfirm=flow==NativeFlow::Story&&!skip.active()&&releasedInput&&
                ((input.pressed&frontend::PadButton::Cross)||(test=="trainee"&&story->notice()&&uint64_t(story->tick())%60<2));
            const bool fieldCutscene=flow==NativeFlow::Field&&!fieldPaused&&!debugModal&&
                !active(fieldMenu)&&!active(files)&&!active(shop)&&story->field().canSkipScene();
            const auto policy=(flow==NativeFlow::Story||fieldCutscene)?frontend::SkipPolicy::Confirm:services.movie?(flow==NativeFlow::Opening?frontend::SkipPolicy::Confirm:frontend::SkipPolicy::Immediate):
                (flow==NativeFlow::None&&!menuSeen&&!movieTail&&!skipCommitted?frontend::SkipPolicy::TitleConfirmButton:frontend::SkipPolicy::Unavailable);
            input.pressed=frontend::routeGamepadCutsceneInput(policy,input.pressed,releasedInput?window.pad.menuPressed:0);
            if((test=="cancel")&&services.movie&&services.cancellations==0&&services.movie->picture()>=90)input={frontend::EscapeKey,0};
            const auto skipResult=skip.input(policy,input.pressed,mouse);
            const bool skipNow=skipResult==frontend::SkipResult::Confirmed;
            if(skipResult!=frontend::SkipResult::None){
                navigation.clear();navigation.pointer.cancel();releasedInput=false;
                if(skipResult==frontend::SkipResult::Opened){++skipPrompts;skipOpenedAt=elapsed;pausedPicture=services.movie?services.movie->picture():0;}
                if(skipResult==frontend::SkipResult::Declined)++skipDeclines;
                if(skipNow)++skipConfirms;
                if(skipNow&&!services.movie&&flow==NativeFlow::None){skipCommitted=true;sceneSkipPending=!showingCard;}
                if(services.movie)services.movie->pause(skip.active());else device.pause(skip.active());
                if(skipResult==frontend::SkipResult::Opened&&story){pausedStoryTick=story->tick();pausedStoryAudio=story->audioFrames();}
                std::cout<<"cutscene_skip state="<<(skip.active()?"prompt":skipNow?"confirmed":"declined")<<" source="<<(services.movie?"movie":fieldCutscene?"field":"scene")
                    <<" picture="<<(services.movie?services.movie->picture():0)<<" wall_seconds="<<elapsed<<'\n';
            }
            if(policy==frontend::SkipPolicy::Unavailable&&(input.pressed&frontend::EscapeKey)){
                if(flow==NativeFlow::Menu)input.pressed=0x2000;
                else if(flow==NativeFlow::None&&menuSeen){running=false;break;}
                else input={};
            }else if(policy!=frontend::SkipPolicy::Unavailable)input={skipNow?0x4000u:0u,0};
            if(flow==NativeFlow::Battle&&battlePlayer->outcome()&&!battlePlayer->returning()&&releasedInput&&((input.pressed&0x4000)||(window.input.pressed&frontend::EscapeKey)||(window.pad.pressed&frontend::PadButton::Start)||mouse.activate==0)){
                std::cout<<"battle_preview_return destination=title continuation_executed=false\n";reset(true,0);session->advance(0,{},render);render(0);display.selectScene();input={};
            }
            if(flow==NativeFlow::Battle&&!battlePlayer->entering()&&!battlePlayer->outcome()&&releasedInput&&((window.input.pressed&frontend::EscapeKey)||(window.pad.pressed&frontend::PadButton::Start))){
                battlePlayer->paused(!battlePlayer->paused());device.pause(battlePlayer->paused());releasedInput=false;
            }
            // A committed skip can wait for the authored fade/branch to accept
            // it. The confirmation is unavailable then, but playback is still
            // a cutscene: do not leak ordinary keys into its script meanwhile.
            if(skipCommitted)input={};
            if(debugModal){
                // Debug previews own a separate scene, campaign and input.
            }else if(updateModal){
                // Keep the title and its idle countdown frozen. Consume the
                // dismissal frame too, so Yes/No cannot also pick a save.
                if(resized){render(sessionTick);display.selectScene();}
            }else if(skip.active()||skipResult==frontend::SkipResult::Declined){
                if(services.movie&&services.movie->picture()!=pausedPicture)throw std::runtime_error("Movie advanced under skip confirmation");
                if(story&&(story->tick()!=pausedStoryTick||story->audioFrames()>pausedStoryAudio+512))throw std::runtime_error("Story picture/audio advanced under skip confirmation");
            }else if(flow==NativeFlow::RoadBattle&&active(fieldMenu)){
                const auto before=fieldMenu->page();
                auto action=fieldMenu->input(fileInput,mouse);
                if(action.discard.id){
                    if(!roadBattle->discard(action.discard)){
                        fieldMenu->open(roadBattle->beginMenu(),true);roadBattle->menuSound(2);
                    }else roadBattle->menuSound(1);
                }else if(action.item){
                    if(!roadBattle->canUseItem()||!roadBattle->heal(action.item,action.actor)){
                        fieldMenu->open(roadBattle->beginMenu(),true);roadBattle->menuSound(2);
                    }
                }else if(action.sound>=0)roadBattle->menuSound(action.sound);
                if(fieldMenu->page()!=before||action.item){
                    navigation.reset();releasedInput=false;last=Clock::now();
                }
            }else if(active(fieldMenu)&&!active(files)){
                auto before=fieldMenu->page();const auto context=nativeMenu.context();
                auto action=fieldMenu->input(fileInput,mouse);
                if((action.discard.id&&!story->discard(action.discard))||
                   (!action.combo.empty()&&!story->setChain(fieldMenu->gear(),action.combo))||
                   (action.gearSlot&&!story->equip(fieldMenu->gear(),action.gearSlot-1,action.gearItem))||
                   (action.item&&!story->applyHealing(fieldMenu->medicine(),action.item,action.actor))){
                    // The suspended view is never authoritative over a changed field.
                    fieldMenu->open(story->snapshot());action.sound=2;
                }
                if(action.sound>=0)menuSound(action.sound);
                if(action.changed){
                    story->reloadGuests(assets,nativeMenu.settings());
                    story->applyDialogueSettings(nativeMenu.settings());
                    preferences=nativeMenu.settings();
                    if(test.empty())preferences.save(root/"settings.txt");
                    graphics(preferences);
                    device.mono(preferences.get("sound")==0);
                }
                if(action.readContact)story->field().progress().counters[0x48000000u|action.readContact]=2;
                if(action.load){
                    files->open(SaveMenu::Load);
                    prepareScene(files->highlightedComponent());
                }
                if(fieldMenu->page()!=before||context!=nativeMenu.context()||action.load){
                    navigation.reset();releasedInput=false;last=Clock::now();
                }
            }else if(active(shop)){
                if(district&&releasedInput&&elapsed>=routeDelay){
                    using namespace frontend::PadButton;
                    constexpr uint32_t keys[]={Cross,Square,Square,Cross,Cross,Cross,Circle,Down,Cross,Cross,Cross,Cross,Circle,Circle};
                    if(traded>=std::size(keys))throw std::runtime_error("Shop did not return");
                    fileInput=keys[traded++];routeDelay=elapsed+.4;
                }
                const bool hadPortrait=shop->showPortrait();
                shop->input(fileInput,mouse);
                if(active(shop)&&shop->showPortrait()!=hadPortrait){
                    story->field().shopPortrait(shop->showPortrait());
                    window.viewport(*story,display);story->draw();display.selectScene();
                }
                if((fileInput&frontend::PadButton::Cross)||mouse.activate)menuSound(1);
                else if((fileInput&frontend::PadButton::Directions)||mouse.steps||mouse.focus)menuSound(0);
                if(!active(shop)){
                    story->finishShopping();navigation.reset();releasedInput=false;
                    const auto& inventory=story->field().progress().inventory;
                    if(district){
                        std::cout<<"shop_return wallet="<<inventory.at(0)<<" herbs="<<inventory.at(823)<<'\n';
                        if(inventory.at(0)!=75||inventory.at(823)!=2)throw std::runtime_error("Unexpected shop transaction");
                    }
                }
            }else if(active(files)){
                const auto before=files->page();const auto selection=files->selection();
                const auto result=files->input(fileInput,mouse);
                if(files->page()==SaveMenu::Load&&(before!=files->page()||selection!=files->selection()))
                    prepareScene(files->highlightedComponent());
                if((fileInput&frontend::PadButton::Cross)||mouse.activate)menuSound(files->page()==SaveMenu::Error||files->page()==before?2:1);
                else if(selection!=files->selection())menuSound(0);
                if(before!=files->page()){
                    releasedInput=false;navigation.reset();
                    std::cout<<"save_menu from="<<before<<" to="<<files->page()<<" action="<<result<<'\n';
                }
                if(result==SaveMenu::Restore){
                    auto previousCampaign=campaign;
                    bool committed=false;
                    try{
                        auto next=loadScene(files->savedComponent());
                        next->beginField(assets,files->saved());
                        window.viewport(*next,display);next->draw();display.selectScene();
                        services.reset();device.source(next->audio());device.pause(false);
                        story=std::move(next);committed=true;
                        fieldMenu->close();fieldMenu->highlightItem(0);flow=NativeFlow::Field;fieldPaused=false;last=Clock::now();
                        std::cout<<"save_loaded map="<<story->field().map()<<" play_ticks="<<story->field().progress().playTicks<<'\n';
                    }catch(const std::exception& e){
                        if(committed)throw;
                        campaign=std::move(previousCampaign);
                        std::cerr<<"Could not reopen field: "<<e.what()<<'\n';
                        files->failed();
                    }
                }else if(result==SaveMenu::Title&&active(fieldMenu)){
                    navigation.reset();releasedInput=false;
                }else if(result==SaveMenu::Title){
                    fieldPaused=false;device.pause(false);
                    reset(true,1);session->advance(0,{},render);render(0);display.selectScene();
                    last=Clock::now();
                }else if(result==SaveMenu::Rest||result==SaveMenu::Resume){
                    if(!fieldPaused)story->leaveFlag(result==SaveMenu::Rest);
                    fieldPaused=false;device.pause(false);last=Clock::now();
                }
            }else if(flow==NativeFlow::Battle){
                auto pad=window.pad;auto held=window.input.held&frontend::PadButton::All;auto pressed=window.input.pressed&frontend::PadButton::All;
                if(testReturn||test=="battle"||test=="newgame"||test=="story-skip"||test=="story-audio-skip"){
                    // Internal logical-device fixture only; no OS messages,
                    // focus changes, mouse or attached controller injection.
                    pad={};held=pressed=0;
                    const auto tick=battlePlayer->encounter().ticks();
                    if(!normalKo&&tick>=90&&tick/90>battleLastDiagnosticAttack&&!battlePlayer->cinematic()){
                        held=pressed=frontend::PadButton::Circle;battleLastDiagnosticAttack=tick/90;
                    }
                }
                battlePlayer->sample(pad,held,pressed,releasedInput&&!battlePlayer->paused()&&!battlePlayer->outcome());
                battlePlayer->advance(std::min(delta,1.0));
                if(battlePlayer->outcome()&&!battlePlayer->returning()&&battleCompletions<battleStarts){
                    const auto& out=*battlePlayer->outcome();
                    if(storyRoutes.component(out.eventFile,out.eventScript))battlePlayer->beginReturn();
                }
                if(battlePlayer->outcome()&&(!battlePlayer->returning()||battlePlayer->returnReady())&&battleCompletions<battleStarts){++battleCompletions;battleCompletedAt=elapsed;releasedInput=false;const auto& out=*battlePlayer->outcome();
                    std::cout<<"battle_complete finish_slot="<<out.finishSlot<<" event_file="<<out.eventFile<<" event_script="<<out.eventScript<<" tick="<<battlePlayer->encounter().ticks()<<" special_hits="<<battlePlayer->specialHits()<<" downed_queries="<<battlePlayer->encounter().downedQueries()<<'\n';
                    completedSpecialHits+=battlePlayer->specialHits();
                    if(const auto next=storyRoutes.component(out.eventFile,out.eventScript)){
                        // Copy the live numeric result before destroying the battle, not
                        // the fresh roster or a canned defeat. Activation keys by actor.
                        campaign=preparedCombat->state;
                        for(auto& [actor,state]:campaign.actors){
                            const auto& live=battlePlayer->encounter().battle().actor(actor).numeric;
                            state.hp=live.hp;state.volty=live.volty.meter;
                        }
                        std::cout<<"battle_story_route component="<<*next<<" actors="<<campaign.actors.size()<<'\n';
                        enterStory(*next);++battleStoryRoutes;
                    }
                }
                if(battlePlayer){window.viewport(*battlePlayer,display);battlePlayer->draw();display.selectScene();}
            }else if(flow==NativeFlow::RoadEntry){
                const double ms=std::chrono::duration<double,std::milli>(now-roadStart).count();
                const auto tick=std::min(double(scene::CombatEntry::build),ms*.06);
                if(preparingRoad.wait_for(std::chrono::seconds(0))==std::future_status::ready){
                    roadBattle=preparingRoad.get();
                    roadBattle->takeEntry(*story,tick,roadSeed,!entryCue);
                    if(!entryCue)device.source(roadBattle->audio());
                    window.viewport(*roadBattle,display);roadBattle->draw();
                    std::cout<<"road_entry prepare_ms="<<ms<<" handoff_tick="<<tick<<'\n';
                    flow=NativeFlow::RoadBattle;
                    last=Clock::now();
                }else story->drawRoadTransition(float(tick),roadSeed);
                display.selectScene();
            }else if(flow==NativeFlow::RoadBattle&&roadBattle->menuAvailable()&&(fileInput&frontend::PadButton::Triangle)){
                fieldMenu->open(roadBattle->beginMenu(),true);roadBattle->menuSound(1);
                navigation.reset();releasedInput=false;last=Clock::now();
            }else if(flow==NativeFlow::RoadBattle){
                using namespace frontend::PadButton;
                auto held=window.input.held&All,pressed=window.input.pressed&All;
                if(window.input.orbitPressed&L2)pressed|=L1;
                if(window.input.orbitPressed&R2)pressed|=R1;
                if(roadBattle->itemsOpen())pressed|=fieldBack?Circle:scroll;
                const bool entering=roadBattle->entering();
                roadBattle->advance(delta,window.pad,held,pressed,releasedInput,mouse);
                if(entering&&!roadBattle->entering()&&entryCue){
                    device.source(roadBattle->audio());entryCue=false;
                }
                if(roadBattle->done()){
                    device.clear();
                    battleFrames+=roadBattle->statistics().frames;battleReadbacks+=roadBattle->statistics().readbacks;
                    ++battleCompletions;
                    if(roadBattle->won()||roadBattle->challenge()||roadBattle->fled()){
                        story->settleBattle(roadBattle->rewards(),roadBattle->won(),roadBattle->fled());
                        auto& field=story->field();
                        field.progress().playTicks+=campaignTicks;campaignTicks=0;
                        roadBattle.reset();window.viewport(*story,display);story->draw();display.selectScene();
                        device.source(story->audio());flow=NativeFlow::Field;
                    }else{
                        roadBattle.reset();reset(true,1);session->advance(0,{},render);render(0);display.selectScene();
                    }
                    navigation.reset();releasedInput=false;last=Clock::now();
                }else{window.viewport(*roadBattle,display);roadBattle->draw();display.selectScene();}
            }else if(flow==NativeFlow::Training){
                using namespace frontend::PadButton;
                auto gamepad=window.pad;
                auto held=window.input.held&All,pressed=window.input.pressed&All;
                if(window.input.orbitHeld&L2)held|=L1;
                if(window.input.orbitHeld&R2)held|=R1;
                if(window.input.orbitPressed&L2)pressed|=L1;
                if(window.input.orbitPressed&R2)pressed|=R1;
                const auto& lesson=training->lessons();
                if(lesson.state!=frontend::LessonSession::State::Practice||training->bag()!=frontend::TrainingPlayer::Bag::Closed){
                    pressed|=(gamepad.menuPressed&Directions)|scroll;
                    if(fieldBack)pressed|=Circle;
                }
                if(eventRoute){
                    using State=frontend::LessonSession::State;
                    held=pressed=0;gamepad={};mouse={};
                    if(lesson.age>=6&&lesson.serial!=trainingStep){
                        trainingStep=lesson.serial;
                        if(lesson.state==State::Speaking)pressed=Cross;
                        if(lesson.state==State::Menu)pressed=Circle;
                        if(lesson.state==State::Question){
                            if(!trainingDeclined){pressed=Circle;trainingDeclined=true;}
                            else if(lesson.focus){pressed=Up;trainingStep=0;}
                            else pressed=Cross;
                        }
                    }
                }
                training->sample(gamepad,held,pressed,mouse,releasedInput);
                training->advance(std::min(delta,.25));
                if(training->finished()){
                    const auto file=lesson.program.file,event=lesson.program.event;
                    auto origin=training->origin();
                    campaign=origin.campaign;
                    const auto& player=campaign.actors.at(lesson.program.actors.front().actor);
                    std::cout<<"training_complete lessons="<<lesson.mask<<" event_file="<<file<<" event_script="<<event
                             <<" hp="<<player.hp<<"/"<<player.maxHp<<" volty="<<player.volty<<'\n';
                    device.clear();training.reset();navigation.reset();releasedInput=false;
                    if(const auto next=storyRoutes.component(file,event)){
                        enterStory(*next,&origin);++storyTransitions;
                    }else{flow=NativeFlow::Menu;nativeMenu.open(openingBoundary);++storyBoundaries;drawNativeMenu();}
                }else{window.viewport(*training,display);training->draw();display.selectScene();}
            }else if(flow==NativeFlow::Field){
                if(story->field().choosing()){
                    const auto prior=fieldChoice;
                    if(mouse.focus)fieldChoice=*mouse.focus;
                    if(mouse.steps||(fileInput&frontend::PadButton::Directions))fieldChoice^=1;
                    if(prior!=fieldChoice)menuSound(0);
                    if(mouse.activate||mouse.back||(fileInput&(frontend::PadButton::Cross|frontend::PadButton::Circle))){
                        const bool decline=mouse.back||(fileInput&frontend::PadButton::Circle);
                        story->field().choose(!decline&&mouse.activate.value_or(fieldChoice)==0);
                        fieldChoice=0;navigation.reset();releasedInput=false;menuSound(1);
                    }
                }else if((fileInput&frontend::PadButton::Triangle)&&story->field().menuAvailable()){
                    fieldMenu->open(story->snapshot());navigation.reset();releasedInput=false;
                    menuSound(1);
                }else if(!fieldCutscene&&releasedInput&&fieldBack&&!story->field().sleeping()){
                    files->open(SaveMenu::Pause);
                    fieldPaused=true;device.pause(true);releasedInput=false;
                }
                auto controls=releasedInput?frontend::FieldInput::sample(window.input.held,window.input.pressed,window.pad,story->field().cue()!=0):frontend::FieldInput{};
                if(timeField){
                    auto& f=story->field();const auto p=f.position();
                    const auto a=float(story->tick())*.085f;
                    controls=f.direction(55+220*std::sin(a)-p[0],-3323+220*std::cos(a)-p[2]);
                }
                if(test=="field"||test=="trainee"||testReturn){
                    const auto& f=story->field();
                    const auto nowTick=story->tick();
                    frontend::GamepadFrame synthetic;
                    synthetic.ready=synthetic.connected=true;
                    uint32_t held=0,pressed=0;
                    if(f.cue()){
                        fieldTalked=true;
                        if(nowTick-fieldCueAt>=15){pressed=frontend::PadButton::Cross;fieldCueAt=nowTick;}
                    }else if(nowTick>45&&fieldStep==0){
                        if(f.position()[2]<-124)synthetic.left={-.30f,-.94f};
                        else {fieldStep=1;pressed=frontend::PadButton::Circle;fieldCueAt=nowTick;}
                    }else if(fieldStep==1&&nowTick>170){
                        if(f.visits()==1)synthetic.left={.30f,.94f};
                        else fieldStep=2;
                    }else if(fieldStep==2&&nowTick>222){
                        if(f.visits()==2&&f.doorContact()==4&&nowTick>270)pressed=frontend::PadButton::Circle;
                        else if(f.visits()==2&&nowTick<255)held=frontend::PadButton::Down;
                        else if(f.visits()==2)held=frontend::PadButton::Up;
                        else fieldStep=3;
                    }
                    controls=frontend::FieldInput::sample(held,pressed,synthetic,f.cue()!=0);
                }
                if(test=="tour"){
                    // Closed-loop fixture drives only the same stick transport
                    // as a controller. It cannot change placement or load maps.
                    const auto& f=story->field();const auto p=f.position();
                    auto toward=[&](float x,float z){return f.direction(x-p[0],z-p[2]);};
                    const auto age=story->tick()-f.arrived();
                    controls={};
                    const uint32_t useDoor[]={0,0,1,2,0,1,3,0,0};
                    if(f.visits()<std::size(useDoor)&&useDoor[f.visits()]&&f.doorContact()==useDoor[f.visits()]&&age>22&&!f.openingDoor())
                        controls.confirm=true;
                    else if(f.visits()==2&&age>18&&(age<84||f.cue())){
                        if(f.cue()){
                            fieldTalked=true;
                            if(age>76)controls.confirm=true;
                        }else if(!fieldTalked){
                            if(p[2]<530)controls=toward(90,608);
                            else controls.confirm=true;
                        }
                    }else if(age>20){
                        if(f.visits()==1)controls=toward(-45,-400);
                        else if(f.visits()==2){
                            if(!fieldStep&&p[0]>10)controls=toward(-5,476);
                            else{fieldStep=1;controls=toward(0,850);}
                        }else if(f.visits()==3)controls=p[2]<2420?toward(0,2520):toward(200,2425);
                        else if(f.visits()==4){
                            if(age<45){controls=toward(600,2145);controls.x*=.5f;controls.down*=.5f;}
                            else if(age<60)controls=toward(600,2145);
                            else if(age>85)controls=toward(100,2145);
                        }else if(f.visits()==5)controls=p[0]>8?toward(-10,2425):toward(0,1040);
                        else if(f.visits()==6)controls=p[2]>-272?toward(0,-375):toward(200,-275);
                        else if(f.visits()==7&&age>55)controls=toward(65,-410);
                    }
                }
                auto testButton=[&](uint32_t button){
                    frontend::GamepadFrame pad;
                    pad.ready=pad.connected=true;pad.buttons=pad.pressed=button;
                    return frontend::FieldInput::sample(0,0,pad,story->field().cue()!=0);
                };
                if(testSave){
                    const auto& f=story->field();const auto p=f.position();
                    controls={};
                    if(saveStep==0&&rewardStep<3){
                        if(rewardStep==0){
                            if(!aligned&&std::hypot(-32-p[0],-155-p[2])>8)controls=f.direction(-32-p[0],-155-p[2]);
                            else if(std::hypot(27-p[0],-155-p[2])>8){aligned=true;controls=f.direction(27-p[0],-155-p[2]);}
                            else {controls=testButton(frontend::PadButton::Cross);++rewardStep;}
                        }else if(rewardStep==1&&!f.reward().empty()){
                            capture(display,captures,"loot");rewardTick=story->tick();++rewardStep;
                        }else if(rewardStep==2&&story->tick()>rewardTick+30){
                            if(f.progress().inventory.at(867)!=2)throw std::runtime_error("Wrong initial Analysis Ball count");
                            controls=testButton(frontend::PadButton::Circle);++rewardStep;nextSave=elapsed+.2;
                        }
                    }else if(saveStep==15&&rewardStep==3&&releasedInput){
                        controls=testButton(frontend::PadButton::Cross);++rewardStep;
                    }else if((saveStep==0||saveStep==4)&&releasedInput&&!f.sleeping()&&elapsed>=nextSave){
                        if(std::hypot(27-p[0],-155-p[2])>9)controls=f.direction(27-p[0],-155-p[2]);
                        else {controls=testButton(frontend::PadButton::Circle);++saveStep;nextSave=elapsed+.25;}
                    }
                }
                if(district&&(!eventRoute||waypoint<route.size())){
                    const auto& f=story->field();const auto p=f.position();
                    controls={};
                    if(story->tick()-f.arrived()>14&&visited.insert(f.map()).second)capture(display,captures,"district-"+std::to_string(f.map()));
                    if(f.cue())controls=testButton(frontend::PadButton::Cross);
                    else if(!f.leaving()&&!f.openingDoor()&&releasedInput&&story->tick()-f.arrived()>15){
                        if(waypoint<route.size()&&route[waypoint].map!=f.map())++waypoint;
                        if(waypoint>=route.size()||route[waypoint].map!=f.map())throw std::runtime_error("Unexpected route transition");
                        const auto& w=route[waypoint];const float dx=w.x-p[0],dz=w.z-p[2];
                        if(w.action==3){
                            if(f.doorContact()&&std::hypot(dx,dz)<35){controls=testButton(frontend::PadButton::Circle);++waypoint;}
                            else controls=f.direction(dx,dz);
                        }
                        else if(!w.action&&waypoint+1<route.size()&&route[waypoint+1].map!=w.map&&f.doorContact()&&std::hypot(dx,dz)<35)
                            controls=testButton(frontend::PadButton::Circle);
                        else if(std::hypot(dx,dz)<10&&(w.action||(waypoint+1<route.size()&&route[waypoint+1].map==w.map))){
                            std::cout<<"route_point id="<<waypoint<<" map="<<f.map()<<" x="<<p[0]<<" z="<<p[2]<<"\n";
                            if(w.action==1)controls=testButton(frontend::PadButton::Circle);
                            ++waypoint;
                            if(w.action==2)break;
                        }else controls=f.direction(dx,dz);
                    }
                }
                if(!fieldPaused&&!active(fieldMenu)){
                    // Field placements are integer 60 Hz keys. Raw wake-up
                    // jitter around a deadline can repeat one key, then skip
                    // the next. Keep the existing quarter-second catch-up cap.
                    const auto slots=cadence.elapsedSlots(now,consecutiveField,15);
                    ++fieldFrames;fieldMissed+=slots-1;
                    controls.skipScene=fieldCutscene&&skipNow;
                    story->move(double(slots)/60,controls);
                    movedField=true;
                }
                if(const auto* e=story->field().encounter()){
                    requireField();
                    device.clear();
                    roadSeed=scriptRandom.next();
                    auto cue=story->beginRoadTransition();entryCue=bool(cue);
                    if(cue)device.source(std::move(cue));
                    roadStart=Clock::now();
                    // Only owned data crosses to the worker. The field, input,
                    // audio device and both presentation calls stay on this thread.
                    preparingRoad=std::async(std::launch::async,
                        [a=assets,path=root/"bin/Shaders/scene.hlsl",mailbox,encounter=*e,save=story->snapshot(),
                         settings=nativeMenu.settings(),seed=roadSeed]()mutable{
                            return std::make_unique<frontend::RoadBattle>(a,path,mailbox,encounter,
                                std::move(save),settings,seed,nullptr,true);
                        });
                    flow=NativeFlow::RoadEntry;++battleStarts;navigation.reset();releasedInput=false;last=roadStart;
                    continue;
                }
                if(const auto target=story->field().nextField()){
                    auto origin=story->snapshot();
                    origin.map=target->map;origin.point=target->point;
                    storyFrames+=story->statistics().frames;storyReadbacks+=story->statistics().readbacks;
                    device.clear();story.reset();++storyTransitions;
                    story=loadScene(files->fieldComponent(target->map));
                    story->beginField(assets,origin,false);
                    story->field().resumeWake();
                    device.source(story->audio());releasedInput=false;navigation.reset();last=Clock::now();
                    continue;
                }
                if(const auto event=story->field().storyEvent()){
                    const auto next=storyRoutes.component(event->file,event->script);
                    if(!next)throw std::runtime_error("Missing field story route");
                    const auto origin=story->snapshot();
                    storyFrames+=story->statistics().frames;storyReadbacks+=story->statistics().readbacks;
                    device.clear();story.reset();++storyTransitions;
                    enterStory(*next,&origin);
                    continue;
                }
                if(!fieldPaused&&story->field().shopping()){
                    auto stockSnapshot=story->snapshot();
                    shop->open(story->field().progress(),story->field().shopCue(),&stockSnapshot);story->field().shopPortrait(shop->showPortrait());
                    releasedInput=false;navigation.reset();
                }
                if(!fieldPaused&&story->field().atFlag()&&!story->field().sleeping()){
                    files->open(story->field().saveOnly()?SaveMenu::Save:SaveMenu::Flag,story->snapshot());releasedInput=false;navigation.reset();
                    menuSound(1);
                }
                fieldWalked|=story->field().action()=="walk";
                window.viewport(*story,display);story->draw();display.selectScene();
            }else if(flow==NativeFlow::Story){
                // Mouse actions never advance/skip a cutscene. Escape uses
                // the same pause/confirm policy as opening/attract playback.
                if(!skipNow){story->advance(std::min(delta,1.0),storyConfirm);window.viewport(*story,display);story->draw();display.selectScene();}
                if(skipNow||story->finished()){
                    const auto component=story->component();
                    if(skipNow)story->skipToContinuation();
                    const bool battle=story->battleHandoff().has_value();
                    const auto field=story->fieldHandoff();
                    const auto nextEvent=!battle&&!field?std::optional<uint32_t>(story->nextEvent()):std::nullopt;
                    // Skips and natural endings share the authored destination.
                    const auto nextComponent=nextEvent?storyRoutes.component(story->nextFile(),*nextEvent):std::nullopt;
                    std::cout<<"story_handoff component="<<component<<" reason="<<(skipNow?"confirmed_skip":battle?"battle_ready":"event_complete")<<" next_event="<<(nextEvent?int64_t(*nextEvent):-1)
                        <<" ticks="<<story->tick()<<" pages="<<story->pages()<<'\n';
                    storyFrames+=story->statistics().frames;storyReadbacks+=story->statistics().readbacks;completedStoryPages+=story->pages();
                    if(!skipNow){++storyCompletions;
                        if(component=="opening"){++openingStoryCompletions;openingStoryPages+=story->pages();}
                        if(component=="precombat"){++precombatCompletions;precombatPages+=story->pages();}}
                    // Maps can host multiple encounters. An arena being present
                    // does not imply that the requested roster is playable.
                    if(battle&&frontend::TrainingPlayer::accepts(*story->battleHandoff())){
                        device.clear();
                        training=std::make_unique<frontend::TrainingPlayer>(assets,root/"bin/Shaders/scene.hlsl",mailbox,
                            *story->battleHandoff(),story->snapshot(),nativeMenu.settings());
                        story.reset();trainingStep=0;trainingDeclined=false;
                        window.viewport(*training,display);training->draw();display.selectScene();device.source(training->audio());
                        navigation.reset();skip.reset();flow=NativeFlow::Training;releasedInput=false;last=Clock::now();
                        const auto& lesson=training->lessons().program;
                        if(const auto next=storyRoutes.component(lesson.file,lesson.event))prepareScene(*next);
                        std::cout<<"training_start lessons="<<training->lessons().program.lessons.size()<<'\n';
                        continue;
                    }
                    if(battle&&!combatCatalog){
                        requireGroup("combat");
                        combatCatalog=frontend::CombatResources::optional(assets);
                    }
                    const bool canStart=battle&&combatCatalog&&combatCatalog->coversRoster(*story->battleHandoff());
                    if(battle&&!canStart){
                        const auto& h=*story->battleHandoff();
                        std::cout<<"unconnected_battle map="<<h.map<<" script="<<h.script<<" participants="<<h.participants.size()<<" return_event="<<h.eventScript<<'\n';
                    }
                    if(canStart){const auto& handoff=*story->battleHandoff();++battleBoundaries;
                        if(combatCatalog){preparedCombat=std::make_unique<frontend::PreparedCombatResources>(combatCatalog->prepare(assets,handoff));++preparedCombats;
                            for(const auto& [id,fighter]:preparedCombat->fighters){const auto& s=preparedCombat->state.actors.at(id);
                                std::cout<<"combat_fighter_prepared actor="<<id<<" hp="<<s.hp<<" max_hp="<<s.maxHp<<" volty="<<s.volty
                                    <<" attack="<<fighter.effective.attack<<" defense="<<fighter.effective.defense
                                    <<" order_flags="<<fighter.initialOrderFlags<<" prevents_hp_damage="<<fighter.preventsHpDamage
                                    <<" behavior="<<bool(fighter.behavior)<<" technique_sections="<<fighter.techniques->sectionCount()
                                    <<" selected_actions="<<(fighter.selectedTechniques?fighter.selectedTechniques->actions.size():0)
                                    <<" action_profile_resolved="<<fighter.actionProfile.has_value()
                                    <<" target_radius="<<(fighter.geometry?fighter.geometry->targetRadius:-1)<<'\n';}
                            std::cout<<"combat_resources_ready map="<<handoff.map<<" actors="<<preparedCombat->fighters.size()
                                <<" visual_actors="<<(preparedCombat->visuals?preparedCombat->visuals->actorCount():0)
                                <<" native_motions="<<(preparedCombat->visuals?preparedCombat->visuals->motionCount():0)
                                <<" native_battle_camera="<<(preparedCombat->visuals&&preparedCombat->visuals->battleCamera())
                                <<" native_action_policy="<<bool(preparedCombat->actionPolicy)
                                <<" native_strike_schedules="<<(preparedCombat->strikes?preparedCombat->strikes->size():0)
                                <<" native_contact_geometry="<<(preparedCombat->visuals&&preparedCombat->visuals->contactGeometry())
                                <<" native_finish_conditions="<<bool(preparedCombat->completion)
                                <<" native=true combat_played=false\n";}
                        if(!preparedCombat)throw std::runtime_error("Battle catalog is missing");}
                    device.clear();
                    if(canStart){
                        auto activation=frontend::activateCombat(*preparedCombat,frontend::initialCampaignPlayer(assets));
                        scene::CombatStatsCatalog stats(preparedCombat->statsCatalog);
                        battleCollision=std::make_unique<frontend::CombatArenaCollision>(*preparedCombat);
                        battlePlayer=std::make_unique<frontend::CombatPlayer>(assets,*preparedCombat,stats,std::move(activation.fighters),*battleCollision,test.empty()?uint32_t(GetTickCount()):12345,
                            activation.playerHandle,activation.initialTarget,root/"bin/Shaders/scene.hlsl",mailbox);
                        battleAudio=frontend::SceneAudio::load(assets,"Config/combat-audio.txt");battleAudio->prepare(0,preparedCombat->handoff.bgm,25000);
                        battlePlayer->cameraHoming(nativeMenu.settings().get("camera")==1);
                        battlePlayer->enableLivePresentation(assets,battleAudio,nativeMenu.settings().get("voices"));battleAudio->start(0);device.source(battleAudio);
                        battlePlayer->beginEntry(assets,skipNow?nullptr:story.get(),scriptWord);
                        scriptWord=scriptRandom.next();
                        story.reset();
                        window.viewport(*battlePlayer,display);battlePlayer->draw();display.selectScene();flow=NativeFlow::Battle;++battleStarts;battleCaptures=0;
                        // The handoff carries a return event, not a predicted winner.
                        // Don't read or write the live battle state until completion.
                        const auto& handoff=preparedCombat->handoff;
                        if(const auto next=storyRoutes.component(handoff.eventFile,handoff.eventScript))
                            prepareScene(*next);
                        releasedInput=false;last=Clock::now();navigation.reset();SetWindowTextW(window.handle,L"Radiata Stories");
                        std::cout<<"battle_start map="<<preparedCombat->handoff.map<<" player="<<activation.playerHandle<<" target="<<activation.initialTarget<<" live_ai=true input=true native=true\n";
                    }else if(field){
                        auto next=loadScene(frontend::StoryPreload::fieldComponent(component));
                        next->beginField(assets,*field,*story);story=std::move(next);
                        story->field().progress().playTicks+=campaignTicks;campaignTicks=0;
                        window.viewport(*story,display);story->draw();display.selectScene();device.source(story->audio());
                        flow=NativeFlow::Field;releasedInput=false;last=Clock::now();navigation.reset();skip.reset();
                    }else if(nextComponent){
                        const auto origin=story->snapshot();device.clear();story.reset();++storyTransitions;
                        std::cout<<"story_route next_event="<<*nextEvent<<" component="<<*nextComponent<<'\n';
                        enterStory(*nextComponent,&origin);
                    }
                    else {story.reset();flow=NativeFlow::Menu;nativeMenu.open(openingBoundary);++storyBoundaries;releasedInput=false;drawNativeMenu();}
                }
            }else if(flow==NativeFlow::Menu){
                const auto oldContext=nativeMenu.context();const auto action=reloadTextures?frontend::MenuResult{}:nativeMenu.input(input.pressed,mouse);
                const auto cue=[&](int id){const int32_t args[]{0,id,127,64};services.soundEffect(args);};
                if(action.move)cue(0);if(action.confirm)cue(1);
                if(action.changed){if(test.empty())nativeMenu.settings().save(root/"settings.txt");device.mono(nativeMenu.settings().get("sound")==0);
                    graphics(nativeMenu.settings());
                    const auto& row=nativeMenu.page().rows[nativeMenu.focused()];std::cout<<"setting_changed name="<<row.target<<" value="<<row.value<<'\n';
                    if(row.target=="textures"){preferences=nativeMenu.settings();reloadTextures=true;}
                }
                if(nativeMenu.context()!=oldContext){releasedInput=false;std::cout<<"native_menu_page id="<<nativeMenu.page().id<<'\n';}
                if(action.exit!=frontend::MenuExit::None){flow=NativeFlow::Returning;releasedInput=false;}
                drawNativeMenu();
            }else if(flow==NativeFlow::Returning){
                drawNativeMenu();
                if(!services.mixer||!services.mixer->busy()){
                    reset(true,titleSettings?2:0);titleSettings=false;
                    session->advance(0,{},render);render(0);display.selectScene();
                }
            }else if(showingCard){
                card.advance(delta*60,skipCommitted);
                renderer.renderCard(cardTexture,card.bounds(),card.opacity());display.selectScene();
                if(card.finished()){showingCard=false;skipCommitted=false;sessionTick=0;releasedInput=false;window.input.pressed=0;
                    std::cout<<"startup_card_complete ticks="<<card.elapsed()<<" wall_seconds="<<elapsed<<'\n';}
            }else if(services.movie){
                if(renderer.statistics().frames!=framesAtMovie)throw std::runtime_error("Scene advanced underneath movie");
                if(skipNow||services.movie->pump()){
                    const bool cancelled=skipNow;services.finishMovie(cancelled);releasedInput=false;movieCaptures=0;
                    if(flow==NativeFlow::Opening){std::cout<<"movie_story_handoff reason="<<(cancelled?"movie_cancelled":"movie_complete")<<" intro_advanced=false\n";enterStory();
                    }else{movieTail=true;sessionTick=movieTick;}
                }
            }else{
                // Both intro skip branches accept Circle, but the title's
                // New Game/Continue branch accepts Cross only. A late skip
                // or a multi-tick update must never confirm that next menu.
                constexpr auto introSkip=frontend::PadButton::Circle;
                if(sceneSkipPending)input={introSkip,introSkip};
                sessionTick+=delta*scene.ticksPerSecond;const auto before=session->nextTick;const auto selectionBefore=session->script.flags(928,2);
                session->advance(sessionTick,input,render,&navigation);if(session->nextTick!=before)window.input.pressed=0;
                if(session->script.consumedInput()&introSkip)sceneSkipPending=false;
                const auto selectionAfter=session->script.flags(928,2);
                if(selectionAfter!=selectionBefore)std::cout<<"menu_cursor from="<<selectionBefore<<" to="<<selectionAfter<<'\n';
                if(services.movie){movieTick=double(session->nextTick-1);framesAtMovie=renderer.statistics().frames;movieCaptures=0;}
                else if(session->script.stopped()){
                    const auto reason=session->script.flags(930,2);
                    if(reason==2){++restarts;std::cout<<"intro_restart cause=movie_return cycle="<<restarts<<" wall_seconds="<<elapsed<<'\n';reset();}
                    else if(reason==3&&(services.musicBusy()||(services.mixer&&services.mixer->busy()))){
                        // A future gameplay handoff must inherit or drain audio;
                        // the preview's safe return must not cut off confirmation.
                        render(sessionTick);display.selectScene();
                    }
                    else if(reason==3){const auto choice=session->script.flags(928,2);++selections;
                        if(choice==0){
                            campaignTicks=0;campaignRemainder=0;services.reset();navigation.reset();releasedInput=false;
                            services.startMovie(openingMovie);flow=NativeFlow::Opening;++openingStarts;framesAtMovie=renderer.statistics().frames;movieCaptures=0;
                            prepareScene("opening");
                            std::cout<<"menu_selection choice=0 result=newgame\nstory_entry event=opening movie="<<openingMovie<<" iso=false guest_execution=false\n";
                        }else if(choice==2){
                            services.reset();navigation.reset();nativeMenu.open("settings");titleSettings=true;
                            flow=NativeFlow::Menu;releasedInput=false;++settingsEntries;drawNativeMenu();
                            std::cout<<"menu_selection choice=2 result=settings\nnative_menu_page id=settings\n";
                        }else{
                            services.reset();navigation.reset();requireGroup("saves");makeSaveMenu();files->open(SaveMenu::Load);
                            prepareScene(files->highlightedComponent());
                            flow=NativeFlow::Continue;releasedInput=false;
                            std::cout<<"menu_selection choice="<<choice<<" result=continue\n";
                        }
                    }else throw std::runtime_error("Unsupported native script completion");
                    if(!session->script.stopped()){
                        if(showingCard)renderer.renderCard(cardTexture,card.bounds(),0);
                        else{session->advance(0,{},render);render(0);}display.selectScene();}
                }else if(!movieTail){
                    render(sessionTick);display.selectScene();
                    if(session->script.variable(1100)==1&&!menuSeen){menuSeen=true;skipCommitted=sceneSkipPending=false;++menuEntries;std::cout<<"menu_enter wall_seconds="<<elapsed<<" session_tick="<<sessionTick<<'\n';}
                }
            }
            const bool hasWorld=story||battlePlayer||training||roadBattle||replay||practice;
            if(!hasWorld)display.gameAspect(frontend::authoredAspect);
            display.antialiasing(hasWorld&&nativeMenu.settings().get("antialiasing")!=0);
            if(debug&&!practice&&!replay)display.overlay(debug->sprites(menuArtwork));
            else if(updatePrompt.active())display.overlay(menuArtwork.confirmation(updatePrompt,offered));
            else if(active(shop))display.overlay(shop->sprites());
            else if(active(files))display.overlay(files->sprites(),files->fullPage());
            else if(active(fieldMenu))display.overlay(fieldMenu->sprites(),true);
            else if(flow==NativeFlow::Field&&story->field().choosing())display.overlay(menuArtwork.choice(story->field().options(),fieldChoice));
            else display.overlay(menuArtwork.confirmation(skip));
            pointerLayout();display.present();if(services.movie)services.movie->afterPresent();
            if(district&&active(shop)&&!captures.empty()&&storeCapture!=traded&&elapsed>=routeDelay-.06){
                storeCapture=traded;capture(display,captures,"shop-"+std::to_string(traded));
            }
            if(!captures.empty()){
                if(testSave&&saveStep<16&&!(saveCaptures&(1u<<saveStep))&&elapsed>nextSave-.09){
                    capture(display,captures,"save-"+std::to_string(saveStep));saveCaptures|=1u<<saveStep;
                }
                if(battlePlayer){
                    if(battlePlayer->returnTime()>=30&&!(battleCaptures&(1u<<25))){
                        capture(display,captures,"battle-return");battleCaptures|=1u<<25;
                    }
                    constexpr uint32_t entryTimes[]{30,90,125,138,150,165,240,265,305};
                    for(unsigned i=0;i<std::size(entryTimes);++i)if(battlePlayer->entering()&&!(battleCaptures&(1u<<(16+i)))&&battlePlayer->entryTime()>=entryTimes[i]){
                        capture(display,captures,"entry-"+std::to_string(entryTimes[i]));battleCaptures|=1u<<(16+i);
                    }
                    constexpr uint64_t ticks[]{60,240,540,650,800,1150,1400};
                    for(unsigned i=0;i<std::size(ticks);++i)if(!(battleCaptures&(1u<<i))&&battlePlayer->encounter().ticks()>=ticks[i]){
                        capture(display,captures,"battle-"+std::to_string(ticks[i]));battleCaptures|=1u<<i;
                    }
                    if(const auto cue=battlePlayer->speech();cue&&cue->portrait&&cue->elapsed>=35&&!(battleCaptures&(1u<<12))){
                        capture(display,captures,"battle-speech");battleCaptures|=1u<<12;
                    }
                }
                if(skipResult==frontend::SkipResult::Opened)capture(display,captures,"skip-"+std::to_string(skipPrompts)+(services.movie?"-movie":"-scene"));
                if(flow==NativeFlow::Menu&&nativeMenu.context()!=menuCaptureContext){
                    if(pendingMenuCapture!=nativeMenu.context()){pendingMenuCapture=nativeMenu.context();menuCaptureAfter=elapsed+.1;}
                    else if(elapsed>=menuCaptureAfter){capture(display,captures,"settings-"+std::string(frontend::profileName(selected))+"-"+std::to_string(nativeMenu.context())+"-"+nativeMenu.page().id);menuCaptureContext=nativeMenu.context();}}
                if(showingCard&&!cardCaptured&&card.elapsed()>=90){capture(display,captures,"startup-"+std::to_string(restarts));cardCaptured=true;}
                if(services.movie){constexpr uint64_t milestones[]{180,600,1200,1800};
                    for(unsigned i=0;i<4;++i)if(!(movieCaptures&(1u<<i))&&services.movie->picture()>=milestones[i]){
                        capture(display,captures,"movie-"+std::to_string(services.starts)+"-"+std::to_string(milestones[i]));movieCaptures|=1u<<i;}}
                if(flow==NativeFlow::Field){
                    constexpr unsigned moments[]{10,60,95,110,183,218,246,285,360,410,453,508,580,630,695,772,820,885,905,990};
                    for(size_t j=0;j<std::size(moments);++j)if(!(fieldCaptures&(1u<<j))&&story->tick()>=moments[j]){
                        capture(display,captures,"field-"+std::to_string(moments[j]));fieldCaptures|=1u<<j;}
                }else if(story){constexpr uint64_t ticks[]{120,600,1400,2400,3600,4800,6000,7200,8100,12720,12840,13080,13320,18480};
                    if(story->notice()&&story->notice()!=noticeCaptured){noticeCaptured=story->notice();
                        capture(display,captures,"notice-"+std::to_string(*noticeCaptured));}
                    for(unsigned i=0;i<std::size(ticks);++i)if(!(storyCaptures&(1u<<i))&&story->tick()>=ticks[i]){
                        capture(display,captures,(story->component()=="opening"?"story":story->component())+"-"+std::to_string(ticks[i]));storyCaptures|=1u<<i;}}
                if(flow==NativeFlow::None&&!services.movie&&!movieTail&&sessionTick>=600&&!(diagnostics&16)){capture(display,captures,"intro");diagnostics|=16;}
                if(menuSeen&&!(diagnostics&32)){capture(display,captures,resumeTextures?"menu-return":"menu");diagnostics|=32;}
                if(test=="textures"&&!resumeTextures&&menuSeen&&flow==NativeFlow::None&&
                   session->script.flags(928,2)==2&&elapsed+.03>=nextNewgameInput&&!(diagnostics&512)){
                    capture(display,captures,"menu-settings");diagnostics|=512;
                }
                if(restarts&&sessionTick>=600&&!(diagnostics&64)){capture(display,captures,"restart");diagnostics|=64;}
            }
            if(frames)intervals.push_back(std::chrono::duration<double,std::milli>(now-previousPresent).count());previousPresent=now;++frames;cadence.submitted(now);
            window.input.pressed=window.input.orbitPressed=0;
        }
        const auto seconds=std::chrono::duration<double>(Clock::now()-begin).count();
        if(services.movie){services.movie->report("shutdown");services.movie.reset();}services.reset();
        if(story){storyFrames+=story->statistics().frames;storyReadbacks+=story->statistics().readbacks;}
        if(battlePlayer){battleFrames+=battlePlayer->statistics().frames;battleReadbacks+=battlePlayer->statistics().readbacks;}
        const auto s=renderer.statistics();const auto p=display.statistics();std::sort(intervals.begin(),intervals.end());
        const auto handoff=mailbox->statistics();
        std::cout<<"field_pacing frames="<<fieldFrames<<" missed="<<fieldMissed
            <<" session_published="<<handoff.published<<" session_acquired="<<handoff.acquired
            <<" session_skipped="<<handoff.skipped<<'\n';
        if(timeField&&(flow!=NativeFlow::Field||story->field().map()!=20||story->tick()<900||
                      story->field().distance()<3500||story->tick()!=fieldFrames+fieldMissed))
            throw std::runtime_error("Field timing did not advance during movement");
        std::cout<<"frontend_summary seconds="<<seconds<<" presents="<<frames<<" scene_frames="<<s.frames<<" scene_readbacks="<<s.readbacks
            <<" scene_presents="<<p.scenePresents<<" movie_presents="<<p.moviePresents<<" movie_upload_bytes="<<p.cpuUploadBytes
            <<" music_starts="<<services.musicStarts<<" movie_starts="<<services.starts<<" movie_completions="<<services.completions<<" movie_cancellations="<<services.cancellations
            <<" intro_restarts="<<restarts<<" menu_entries="<<menuEntries<<" safe_selections="<<selections<<" missed_slots="<<cadence.missedSlots()
            <<" startup_card_draws="<<s.cardDraws<<" effect_requests="<<services.effectRequests
            <<" settings_entries="<<settingsEntries<<" opening_starts="<<openingStarts<<" story_boundaries="<<storyBoundaries
            <<" story_frames="<<storyFrames<<" story_readbacks="<<storyReadbacks<<" story_skip_test_steps="<<storySkipStep
            <<" story_completions="<<storyCompletions<<" completed_story_pages="<<completedStoryPages
            <<" story_route_transitions="<<storyTransitions<<" battle_boundaries="<<battleBoundaries
            <<" combat_resource_preparations="<<preparedCombats
            <<" battle_starts="<<battleStarts<<" battle_completions="<<battleCompletions<<" battle_frames="<<battleFrames<<" battle_readbacks="<<battleReadbacks
            <<" opening_story_completions="<<openingStoryCompletions<<" opening_story_pages="<<openingStoryPages
            <<" precombat_completions="<<precombatCompletions<<" precombat_pages="<<precombatPages
            <<" battle_story_routes="<<battleStoryRoutes<<" completed_special_hits="<<completedSpecialHits
            <<" skip_prompts="<<skipPrompts<<" skip_declines="<<skipDeclines<<" skip_confirms="<<skipConfirms<<" overlay_uploads="<<p.overlayTextureUploads
            <<" cutscene_test_steps="<<cutsceneStep
            <<" mouse_navigations="<<navigation.navigations<<" mouse_confirmations="<<navigation.confirmations
            <<" interval_p95_ms="<<(intervals.empty()?0:intervals[size_t(double(intervals.size()-1)*.95)])<<" interval_max_ms="<<(intervals.empty()?0:intervals.back())<<'\n';
        if(s.readbacks||storyReadbacks||battleReadbacks||!frames||(!services.starts&&p.cpuUploadBytes))throw std::runtime_error("GPU scene presentation invariant failed");
        if(reloadTextures&&running&&(!duration||elapsedBeforeReload+seconds<duration)){
            elapsedBeforeReload+=seconds;resumeTextures=true;continue;
        }
        if(test=="textures"&&textureStep!=8)throw std::runtime_error("Texture setting diagnostic incomplete");
        if(testUpdate&&updateStep!=4)throw std::runtime_error("Incomplete update diagnostic");
        if(testDebug&&debugStep!=100)throw std::runtime_error("Incomplete debug diagnostic at "+std::to_string(debugStep));
        if(test=="settings"&&menuStep!=14)throw std::runtime_error("Incomplete settings diagnostic");
        if(test=="battle"&&(battleStarts!=1||battleCompletions!=1||completedSpecialHits!=1))throw std::runtime_error("Live battle diagnostic did not complete through authored special");
        if(eventRoute){
            if(waypoint!=route.size()||flow!=NativeFlow::Field||battleStarts||storyTransitions!=3||
               story->field().map()!=500||story->snapshot().companions!=std::vector<uint32_t>{2,3,68}||
               completedStoryPages<2||storyBoundaries||skipConfirms!=4||!trainingDeclined)
                throw std::runtime_error("Incomplete meeting route at waypoint "+std::to_string(waypoint));
            std::cout<<"meeting_route visited="<<visited.size()<<" steps="<<waypoint<<" confirmed_skips="<<skipConfirms<<'\n';
        }else if(district){
            const auto& f=story->field();const auto p=f.position();
            std::cout<<"route_result visited="<<visited.size()<<" steps="<<waypoint<<" trades="<<traded<<" map="<<f.map()<<" x="<<p[0]<<" z="<<p[2]<<'\n';
            if(waypoint!=route.size()||!traded)throw std::runtime_error("Incomplete field district route");
        }
        if(testTriangle&&menuStep!=(test=="triangle-load"?10:53))throw std::runtime_error("Incomplete field menu step "+std::to_string(menuStep));
        if((testSave||test=="reload")&&saveStep!=16)throw std::runtime_error("Incomplete save fixture at step "+std::to_string(saveStep));
        if(test=="tour"&&(flow!=NativeFlow::Field||story->field().visits()!=8||story->field().map()!=165||!fieldTalked||!fieldWalked))
            throw std::runtime_error("Field navigation tour did not return through every door");
        if(testReturn||test=="field"||test=="trainee"){
            if(flow!=NativeFlow::Field)throw std::runtime_error("Story did not enter gameplay");
            const auto& f=story->field();
            const auto& bag=f.progress().inventory;
            if(bag.at(0)!=100||bag.at(823)!=2||bag.at(832)!=1||bag.at(866)!=1||bag.at(867)!=1||
               bag.at(2)!=1||bag.at(7)!=1)throw std::runtime_error("Missing starting wallet or supplies at first field");
            std::cout<<"field_result map="<<f.map()<<" visits="<<f.visits()<<" distance="<<f.distance()<<" talked="<<fieldTalked<<" tick="<<story->tick()<<'\n';
            if(f.visits()<3||f.distance()<350||!fieldTalked||f.cue()||f.action()!="idle")
                throw std::runtime_error("Field movement, interaction or round trip missing");
        }
        if(testReturn&&(menuStep!=2||storySkipStep!=9||storyBoundaries!=0||storyTransitions!=2||battleStarts!=1||battleCompletions!=1||
            completedSpecialHits!=(normalKo?0u:1u)||battleStoryRoutes!=1||skipDeclines!=1||skipConfirms!=4||
            campaign.actors.at(1).hp!=campaign.actors.at(1).maxHp||campaign.actors.at(3).hp!=campaign.actors.at(3).maxHp||campaign.actors.at(3).volty!=0))
            throw std::runtime_error("Battle return did not reach the next story boundary with recovered actors");
        if(test=="story"){
            const scene::DialogueTimings expected(assets.resolve("Dialogue/opening.rtiming").path);
            if(openingStoryCompletions!=1||openingStoryPages!=expected.pages.size())throw std::runtime_error("Story diagnostic did not complete all opening dialogue and event handoff");
        }
        if(test=="precombat"){
            const scene::DialogueTimings expected(assets.resolve("Dialogue/precombat.rtiming").path);
            if(precombatCompletions!=1||precombatPages!=expected.pages.size()||battleBoundaries!=1)throw std::runtime_error("Precombat diagnostic did not reach battle setup after all dialogue");
            if(combatCatalog&&preparedCombats!=1)throw std::runtime_error("Native battle resources were not prepared");
        }
        if((test=="story-skip"||test=="story-audio-skip")&&(storySkipStep!=7||storyBoundaries!=0||storyTransitions!=1||battleStarts!=1||battleCompletions!=1||skipDeclines!=1||skipConfirms!=2))throw std::runtime_error("Story skips did not route opening to arena to completed battle");
        if(test=="story-skip"&&(battleStoryRoutes!=1||flow!=NativeFlow::Story||!story||story->component()!="postcombat"))
            throw std::runtime_error("Battle did not enter the postcombat scene");
        break;
        }
    }catch(const ClosedDuringLoad&){
        // A timed launch may exit during a wait, but a route diagnostic
        // cannot pass without reaching its normal completion checks.
        if(!test.empty()){std::cerr<<"Diagnostic interrupted during loading\n";result=1;}
    }catch(const std::exception& e){std::cerr<<"native_frontend_failure "<<e.what()<<'\n';if(!hidden)MessageBoxA(nullptr,e.what(),"Radiata Stories",MB_OK|MB_ICONERROR);result=1;}
    std::cout.rdbuf(oldOut);std::cerr.rdbuf(oldError);return result;
}
