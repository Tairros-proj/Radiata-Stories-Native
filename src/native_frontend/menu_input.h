#pragma once
#include "menu_scroll.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace radiata::frontend {
struct MenuRect {float left=0,top=0,right=0,bottom=0;};
struct MenuItem {uint32_t id=0;MenuRect bounds;bool enabled=true;};
struct MenuActions {
    std::optional<uint32_t> focus,activate;
    int steps=0;bool back=false,cancelled=false;
};
// One window-local pointer handler for native menus. Items can be a vertical
// list, grid, projected scene labels, etc. No OS hooks, capture or cursor warp.
// A context change invalidates presses so releases cannot cross screen edges.
class MenuPointer {
public:
    void gameAspect(float ratio);
    void layout(uint64_t context,std::vector<MenuItem> items,bool back=false,bool wheel=true);
    int hit(int x,int y,int width,int height)const;
    void move(int x,int y,int width,int height);
    void down(int x,int y,int width,int height,bool right=false);
    void up(int x,int y,int width,int height,bool right=false);
    void wheel(int delta,int x,int y,int width,int height);
    void leave();
    void cancel();
    void keyboard(); // Stationary mouse must not undo keyboard/controller focus.
    MenuActions take();
    const std::vector<MenuItem>& items()const{return items_;}
private:
    bool inside(int x,int y,int width,int height)const;
    uint64_t context_=0;
    float aspect_=0;
    std::vector<MenuItem> items_;
    MenuActions pending_;
    std::optional<uint32_t> armed_;
    bool rightArmed_=false,back_=false,wheel_=false,positionKnown_=false;
    int lastX_=0,lastY_=0,wheelRemainder_=0;
};
}
