#include "script_menu.h"
#include "native_menu.h"
#include "camera.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <set>
#include <stdexcept>

namespace radiata::frontend {
namespace {
std::optional<MenuRect> project(const scene::Scene& scene,const scene::Frame& frame,const scene::CameraMatrices& camera,size_t node,const scene::Vec4& padding){
    using namespace DirectX;const auto& pose=frame.nodes.at(node);const auto mesh=scene.nodes.at(node).mesh;
    if(!pose.visible||pose.color[3]<=.01f||mesh<0)return {};
    const auto world=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(pose.world.data()));
    const auto view=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(camera.view.data()));
    const auto projection=XMLoadFloat4x4(reinterpret_cast<const XMFLOAT4X4*>(camera.projection.data()));
    const auto transform=world*view*projection;MenuRect r{640,448,0,0};
    for(const auto& v:scene.meshes.at(mesh).vertices){XMFLOAT4 p;
        XMStoreFloat4(&p,XMVector4Transform(XMVectorSet(v.position[0],v.position[1],v.position[2],1),transform));
        if(!std::isfinite(p.w)||p.w<=0||p.z<0||p.z>p.w)return {}; // Not a visible clickable panel.
        const float x=(p.x/p.w+1)*320,y=(1-p.y/p.w)*224;
        r.left=std::min(r.left,x);r.top=std::min(r.top,y);r.right=std::max(r.right,x);r.bottom=std::max(r.bottom,y);
    }
    r.left=std::clamp(r.left-padding[0],0.f,640.f);r.top=std::clamp(r.top-padding[1],0.f,448.f);
    r.right=std::clamp(r.right+padding[2],0.f,640.f);r.bottom=std::clamp(r.bottom+padding[3],0.f,448.f);
    if(r.left>=r.right||r.top>=r.bottom)return {};return r;
}
bool flagSpan(uint32_t first,uint32_t width){return first<8192&&width>0&&width<=16&&first+width<=8192;}
}
ScriptMenu::ScriptMenu(const scene::Scene& scene,const std::filesystem::path& path):scene_(scene){
    std::ifstream in(path);std::string magic,name,cursor;size_t count=0;unsigned back;
    if(!(in>>magic>>name>>selectionFlag_>>selectionWidth_>>stateFlag_>>stateWidth_>>stateValue_>>activeVariable_>>activeValue_>>std::quoted(cursor)>>previous_>>next_>>confirm_>>back_>>back>>count)||magic!="RADIATA_SCRIPT_MENU_V1"||name.empty()||count==0||count>256||back>1||!flagSpan(selectionFlag_,selectionWidth_)||!flagSpan(stateFlag_,stateWidth_)||stateValue_>=(1u<<stateWidth_)||activeVariable_>=4096)throw std::runtime_error("Invalid native menu binding");
    for(auto button:{previous_,next_,confirm_,back_})if(!button||button>65535||(button&(button-1)))throw std::runtime_error("Menu button must be a single native action");
    if(std::set<uint32_t>{previous_,next_,confirm_,back_}.size()!=4)throw std::runtime_error("Overlapping menu action bindings");
    cursor_=scene.find(cursor);allowBack_=back!=0;std::set<uint32_t> ids;
    for(size_t i=0;i<count;++i){Binding b{};std::string actor;
        if(!(in>>b.id>>std::quoted(actor))||b.id>=(1u<<selectionWidth_)||!ids.insert(b.id).second)throw std::runtime_error("Invalid native menu item");
        b.node=scene.find(actor);if(scene.nodes[b.node].mesh<0)throw std::runtime_error("Menu item has no visual mesh");
        for(auto& p:b.padding)if(!(in>>p)||!std::isfinite(p)||p<0||p>64)throw std::runtime_error("Invalid menu item padding");bindings_.push_back(b);
    }
    if(in>>name)throw std::runtime_error("Trailing native menu binding");
}
void addSettingsCaption(scene::Scene& data,const BitmapFont& font,gpu::TextureAssets& textures){
    // The US title has all five authored cursor stops (1,2,3,2,1) but
    // only two English caption quads. Build the missing one in scene space,
    // so the native fade, highlight, projection and pointer all see it.
    using scene::Property;
    const auto first=data.find("TitleCaption1"),second=data.find("TitleCaption2");
    const auto cursor=data.find("EVA_CuMove");
    const auto added=int32_t(data.nodes.size());
    auto node=data.nodes[second];
    const auto& source=data.meshes.at(node.mesh);
    const auto& verts=source.vertices;
    if(verts.size()!=4||node.parent!=int32_t(data.find("EVA_TitleCursol")))
        throw std::runtime_error("Unexpected title label geometry");
    const float spacing=node.position[1]-data.nodes[first].position[1];
    data.nodes[node.parent].position[1]-=spacing;
    node.name="TitleCaption3";
    node.position[1]+=spacing;
    node.mesh=int32_t(data.meshes.size());
    std::vector<scene::Channel> extra;
    for(auto& ch:data.channels){
        if(ch.node==cursor&&ch.property==Property::Position&&ch.keys.size()==5){
            // Keep the third row clear of the credits.
            if(ch.dimensions==3)ch.keys[2].value[1]=ch.keys[0].value[1]+2*spacing;
            else if(ch.axis==1)ch.keys[2].value[0]=ch.keys[0].value[0]+2*spacing;
        }
        if(ch.node!=second)continue;
        auto copy=ch;
        copy.node=added;
        if(ch.property==Property::Color&&ch.keys.size()==5){
            ch.keys[2].value=ch.keys[0].value;
            copy.keys[1].value=copy.keys[3].value=copy.keys[0].value;
        }
        extra.push_back(std::move(copy));
    }
    data.channels.insert(data.channels.end(),extra.begin(),extra.end());
    scene::Mesh label;
    label.id="pc-settings-caption";label.texture="pc-title-font";
    label.material=source.material;
    std::vector<scene::CanvasSprite> cells;
    font.append(cells,"Settings",0,0,1,640,{1,1,1,1});
    textures.bindShared(label.texture,cells.front().texture);
    const float length=cells.back().bounds[2];
    for(const auto& cell:cells){
        const auto base=uint32_t(label.vertices.size());
        for(const auto& v:verts){
            const bool right=v.uv[0]>verts[2].uv[0],bottom=v.uv[1]>verts[1].uv[1];
            auto point=v;
            const auto u=cell.bounds[right?2:0]/length;
            point.position[2]=std::lerp(verts[2].position[2],verts[0].position[2],.03f+.92f*u);
            point.position[1]=v.position[1]*1.25f-1.2f;
            point.uv={cell.uv[right?2:0],cell.uv[bottom?3:1]};
            label.vertices.push_back(point);
        }
        for(auto i:source.indices)label.indices.push_back(base+i);
    }
    data.meshes.push_back(std::move(label));
    data.nodes.push_back(std::move(node));
}
void ScriptMenu::bindSettingsCaption(){
    if(bindings_.size()!=2||bindings_[0].id!=0||bindings_[1].id!=1)
        throw std::runtime_error("Incompatible title caption layout");
    bindings_.push_back({2,scene_.find("TitleCaption3"),bindings_.back().padding});
}
void ScriptMenu::clear(){target_.reset();activate_=backPending_=false;button_=sent_=0;}
void ScriptMenu::reset(){clear();entered_=active_=false;++context_;pointer.layout(context_,{},false,false);}
bool ScriptMenu::refresh(const scene::SceneScript& script,float tick,size_t camera){
    if(script.variable(activeVariable_)==activeValue_)entered_=true;
    const bool active=entered_&&!script.stopped()&&script.flags(stateFlag_,stateWidth_)==stateValue_;
    if(active!=active_){clear();pointer.cancel();active_=active;}
    if(!active)return false;
    const auto frame=script.animation().evaluate(tick);const auto projection=scene::cameraMatrices(scene_,frame,camera,640,448);
    std::vector<MenuItem> items;
    for(const auto& binding:bindings_)if(const auto rect=project(scene_,frame,projection,binding.node,binding.padding))items.push_back({binding.id,*rect,true});
    if(target_&&std::none_of(items.begin(),items.end(),[&](const auto& i){return i.enabled&&i.id==*target_;}))clear();
    pointer.layout(context_,std::move(items),allowBack_);return true;
}
void ScriptMenu::submit(MenuActions action,const scene::SceneScript& script){
    if(action.cancelled)clear();if(!active_)return;
    auto valid=[&](uint32_t id){return std::any_of(pointer.items().begin(),pointer.items().end(),[&](const auto& i){return i.enabled&&i.id==id;});};
    // A completed click is committed to its item. Incidental motion while the
    // cursor animates must not turn it back into a hover or confirm a neighbor.
    // A newer click, physical key or focus/context cancellation can supersede it.
    if(action.focus&&!activate_&&valid(*action.focus)){target_=action.focus;backPending_=false;}
    if(action.steps&&!activate_){const auto selected=target_.value_or(script.flags(selectionFlag_,selectionWidth_));
        auto at=std::find_if(bindings_.begin(),bindings_.end(),[&](const auto& i){return i.id==selected;});
        if(at!=bindings_.end()){const int index=std::clamp(int(at-bindings_.begin())+action.steps,0,int(bindings_.size())-1);if(valid(bindings_[index].id)){target_=bindings_[index].id;activate_=false;}}}
    if(action.activate&&valid(*action.activate)){target_=action.activate;activate_=true;backPending_=false;}
    if(action.back&&allowBack_){target_.reset();activate_=false;backPending_=true;}
}
scene::ScriptInput ScriptMenu::sample(const scene::SceneScript& script,double tick,scene::ScriptInput physical){
    sent_=0;if(physical.pressed||physical.held){
        clear();
        // Title task 256 reads held directions (0x32c/33c) and waits for
        // its own cursor motion. Don't repeat confirm or modify other tasks.
        if(active_&&!physical.pressed&&script.animation().complete(cursor_,tick))
            physical.pressed=physical.held&(previous_|next_);
        return physical;
    }
    if(!active_){sent_=button_;return {sent_,sent_};}
    if(script.stopped()||script.flags(stateFlag_,stateWidth_)!=stateValue_)return {};
    // Preserve intents through yields and cursor animation; only the script's
    // real input branch acknowledges them. Never confirm the old selection.
    if(script.variable(activeVariable_)!=activeValue_||!script.animation().complete(cursor_,tick))return {};
    const auto selection=script.flags(selectionFlag_,selectionWidth_);
    if(backPending_)sent_=back_;
    else if(target_&&selection!=*target_){
        const auto current=std::find_if(bindings_.begin(),bindings_.end(),[&](const auto& i){return i.id==selection;});
        const auto target=std::find_if(bindings_.begin(),bindings_.end(),[&](const auto& i){return i.id==*target_;});
        if(current==bindings_.end()||target==bindings_.end()){clear();return {};}
        sent_=target<current?previous_:next_;
    }else if(target_&&activate_)sent_=confirm_;
    else target_.reset();
    return {sent_,sent_};
}
void ScriptMenu::observed(const scene::SceneScript& script){
    if(!(script.consumedInput()&sent_))return;
    if(!active_){button_=0;return;}
    if(sent_==confirm_){++confirmations;clear();}
    else if(sent_==back_){++backs;clear();}
    else if(sent_==previous_||sent_==next_){++navigations;if(target_&&script.flags(selectionFlag_,selectionWidth_)==*target_&&!activate_)target_.reset();}
}
}
