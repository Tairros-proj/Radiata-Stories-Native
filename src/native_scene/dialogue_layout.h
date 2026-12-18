#pragma once
#include "dialogue.h"

namespace radiata::scene {
struct DialogueGlyph {uint32_t code=0,endByte=0;Vec4 bounds{},color{};}; // pixel x/y/width/height, 640x448 canvas
struct DialogueWindow {DialogueActor actor;uint32_t style=0;int32_t y=0;uint32_t nameId=0;};
struct DialogueLayout {uint32_t id=0;DialogueWindow window;std::string text;std::vector<DialogueGlyph> glyphs;};
class DialogueLayouts {
public:
    DialogueLayouts(const std::filesystem::path& path,const DialogueCatalog& catalog);
    const DialogueLayout& page(uint32_t id)const{return pages.at(id);}
    std::map<uint32_t,DialogueLayout> pages;
};
}
