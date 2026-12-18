#include "menu_input.h"
#include "../native_renderer/presentation.h"
#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <utility>

namespace radiata::frontend {
namespace {
std::optional<std::pair<float,float>> point(int x,int y,int w,int h,float aspect){
    if(w<=0||h<=0)return {};
    const auto rect=gpu::DisplayRect::fit(float(w),float(h),aspect);
    const float px=(x-rect.left)*640/rect.width,py=(y-rect.top)*448/rect.height;
    if(px<0||py<0||px>=640||py>=448)return {};return {{px,py}};
}
}
void MenuPointer::gameAspect(float ratio){
    gpu::DisplayRect::validateAspect(ratio);
    if(aspect_!=ratio){cancel();aspect_=ratio;}
}
void MenuPointer::layout(uint64_t context,std::vector<MenuItem> items,bool back,bool wheel){
    if(items.size()>4096)throw std::runtime_error("Menu item budget exceeded");
    std::set<uint32_t> ids;
    for(const auto& item:items){const auto& r=item.bounds;
        if(item.id>0x7fffffff||!ids.insert(item.id).second||!std::isfinite(r.left)||!std::isfinite(r.top)||!std::isfinite(r.right)||!std::isfinite(r.bottom)||r.left>=r.right||r.top>=r.bottom)throw std::runtime_error("Invalid/duplicate menu item");}
    if(context!=context_){cancel();context_=context;}
    items_=std::move(items);back_=back;wheel_=wheel;
    if(armed_&&std::none_of(items_.begin(),items_.end(),[&](const auto& i){return i.id==*armed_&&i.enabled;}))armed_.reset();
}
int MenuPointer::hit(int x,int y,int w,int h)const{
    const auto p=point(x,y,w,h,aspect_);if(!p)return -1;
    // Last item is topmost, matching ordinary painter order for overlay UI.
    for(auto i=items_.rbegin();i!=items_.rend();++i){const auto& r=i->bounds;
        if(i->enabled&&p->first>=r.left&&p->first<r.right&&p->second>=r.top&&p->second<r.bottom)return int(i->id);}
    return -1;
}
bool MenuPointer::inside(int x,int y,int w,int h)const{return point(x,y,w,h,aspect_).has_value();}
void MenuPointer::move(int x,int y,int w,int h){
    if(positionKnown_&&x==lastX_&&y==lastY_)return;
    lastX_=x;lastY_=y;positionKnown_=true;const auto id=hit(x,y,w,h);
    if(id>=0)pending_.focus=uint32_t(id);else pending_.focus.reset();
}
void MenuPointer::down(int x,int y,int w,int h,bool right){
    if(right){rightArmed_=back_&&inside(x,y,w,h);return;}
    const auto id=hit(x,y,w,h);armed_.reset();if(id>=0){armed_=uint32_t(id);pending_.focus=*armed_;}
}
void MenuPointer::up(int x,int y,int w,int h,bool right){
    if(right){if(rightArmed_&&back_&&inside(x,y,w,h))pending_.back=true;rightArmed_=false;return;}
    const auto id=hit(x,y,w,h);if(id>=0&&armed_&&uint32_t(id)==*armed_){pending_.focus=*armed_;pending_.activate=*armed_;}armed_.reset();
}
void MenuPointer::wheel(int delta,int x,int y,int w,int h){
    if(!wheel_||!inside(x,y,w,h))return;
    wheelRemainder_=std::clamp(wheelRemainder_+std::clamp(delta,-960,960),-1080,1080);
    pending_.steps=std::clamp(pending_.steps-wheelRemainder_/120,-8,8);wheelRemainder_%=120;
    pending_.focus.reset();pending_.activate.reset();armed_.reset();
}
void MenuPointer::leave(){armed_.reset();rightArmed_=false;pending_.focus.reset();positionKnown_=false;}
void MenuPointer::cancel(){pending_={};pending_.cancelled=true;armed_.reset();rightArmed_=false;wheelRemainder_=0;positionKnown_=false;}
void MenuPointer::keyboard(){pending_={};armed_.reset();rightArmed_=false;wheelRemainder_=0;}
MenuActions MenuPointer::take(){auto result=pending_;pending_={};return result;}
}
