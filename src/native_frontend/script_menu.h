#pragma once
#include "menu_input.h"
#include "script.h"

namespace radiata::gpu {class TextureAssets;}
namespace radiata::frontend {
class BitmapFont;
// Enable the title task's optional third slot, populated from the menu font.
void addSettingsCaption(scene::Scene&,const BitmapFont&,gpu::TextureAssets&);
// Binding data connects semantic menu items to an existing native script.
// Selection, animation, sound and confirmation remain owned by that script.
class ScriptMenu {
public:
    ScriptMenu(const scene::Scene& scene,const std::filesystem::path& binding);
    void bindSettingsCaption();
    MenuPointer pointer;
    bool refresh(const scene::SceneScript& script,float tick,size_t camera);
    bool active()const{return active_;}
    void submit(MenuActions actions,const scene::SceneScript& script);
    void queueButton(uint32_t button){button_=button;}
    scene::ScriptInput sample(const scene::SceneScript& script,double tick,scene::ScriptInput physical);
    void observed(const scene::SceneScript& script);
    void clear();
    void reset();
    uint64_t navigations=0,confirmations=0,backs=0;
private:
    struct Binding {uint32_t id;size_t node;scene::Vec4 padding;};
    const scene::Scene& scene_;
    std::vector<Binding> bindings_;
    uint32_t selectionFlag_=0,selectionWidth_=0,stateFlag_=0,stateWidth_=0,stateValue_=0,activeVariable_=0;
    int32_t activeValue_=0;
    uint32_t previous_=16,next_=64,confirm_=0x4000,back_=0x2000;
    size_t cursor_=0;bool allowBack_=false,entered_=false,active_=false;
    std::optional<uint32_t> target_;
    bool activate_=false,backPending_=false;
    uint32_t button_=0,sent_=0;uint64_t context_=100;
};
}
