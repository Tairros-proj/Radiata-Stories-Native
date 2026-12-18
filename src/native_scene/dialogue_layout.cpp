#include "dialogue_layout.h"
#include <fstream>
#include <cmath>
#include <stdexcept>

namespace radiata::scene {
namespace {void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}}
DialogueLayouts::DialogueLayouts(const std::filesystem::path& path,const DialogueCatalog& catalog){
    check(std::filesystem::file_size(path)<=16*1024*1024,"Dialogue layout exceeds budget");std::ifstream in(path,std::ios::binary);
    auto read=[&](auto& n){check(bool(in.read(reinterpret_cast<char*>(&n),sizeof(n))),"Truncated dialogue layout");};
    auto word=[&]{uint32_t n;read(n);return n;};
    char magic[8];check(bool(in.read(magic,8))&&std::string_view(magic,8)=="RNDLAY01","Invalid dialogue layout signature");
    const auto count=word();check(count&&count<=65536,"Invalid layout count");
    for(uint32_t i=0;i<count;++i){DialogueLayout p;p.id=word();p.window.actor={word(),word()};p.window.style=word();read(p.window.y);p.window.nameId=word();
        const auto bytes=word(),glyphs=word();check(bytes&&bytes<=65536&&glyphs&&glyphs<=bytes,"Invalid layout text/glyph count");
        check(p.window.style>=1&&p.window.style<=2&&p.window.y>=-32768&&p.window.y<=32767&&p.window.nameId<=65535,"Invalid speaker window");
        p.text.resize(bytes);check(bool(in.read(p.text.data(),bytes)),"Truncated layout text");
        const auto found=catalog.pages.find(p.id);check(found!=catalog.pages.end()&&found->second.text==p.text&&
            found->second.speaker.character==p.window.actor.character&&found->second.speaker.variant==p.window.actor.variant,"Layout differs from native dialogue page/speaker");
        uint32_t end=0;
        for(uint32_t j=0;j<glyphs;++j){DialogueGlyph g;g.code=word();g.endByte=word();read(g.bounds);read(g.color);
            check(g.endByte>end&&g.endByte<=bytes&&g.endByte-end<=4,"Invalid layout UTF-8 range");
            // Catalog already validates UTF-8; decode the exact interval to bind geometry to a character.
            uint32_t code=uint8_t(p.text[end]);const auto n=g.endByte-end;
            check(n==(code<128?1u:code<224?2u:code<240?3u:4u),"Layout splits a UTF-8 character");
            if(n>1){check(code>=0xc2,"Layout splits a UTF-8 character");code&=(1u<<(7-n))-1;
                for(uint32_t k=end+1;k<g.endByte;++k){check((uint8_t(p.text[k])&0xc0)==0x80,"Layout character boundary invalid");code=(code<<6)|(uint8_t(p.text[k])&63);}}
            check(code==g.code&&(g.code>=32||g.code==10),"Layout glyph differs from text");end=g.endByte;
            for(auto value:g.bounds)check(std::isfinite(value)&&std::abs(value)<=65536,"Invalid layout coordinate");
            check(g.bounds[2]>0&&g.bounds[3]>0&&g.bounds[2]<=512&&g.bounds[3]<=512,"Invalid layout glyph size");
            for(auto value:g.color)check(std::isfinite(value)&&value>=0&&value<=1,"Invalid layout color");
            p.glyphs.push_back(g);
        }
        check(end==bytes&&pages.emplace(p.id,std::move(p)).second,"Incomplete/duplicate layout page");
    }
    check(in.peek()==std::char_traits<char>::eof(),"Trailing dialogue layout data");
}
}
