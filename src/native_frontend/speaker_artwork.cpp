#include "speaker_artwork.h"
#include <algorithm>
#include <stdexcept>
namespace radiata::frontend {
SpeakerArtwork::SpeakerArtwork(const BitmapFont& font,const gpu::TextureAssets& textures,Frame frame):font_(font),strip_(textures.find("dialogue/speaker-strip")),
    outline_(textures.find("dialogue/outline")),corner_(textures.find("dialogue/page-corner")),
    symbols_(textures.find("dialogue/field-symbols")),
    safeInset_(frame==Frame::Cinematic?8.f:0.f){
    if(!strip_)throw std::runtime_error("Missing native speaker strip");
}
void SpeakerArtwork::ink(std::vector<scene::CanvasSprite>& out,size_t start)const{
    BitmapFont::outline(out,start,outline_,symbols_);
}
void SpeakerArtwork::appendLine(std::vector<scene::CanvasSprite>& out,const scene::DialogueLayout& page,std::string_view visible,
                                std::optional<uint64_t> promptAge)const{
    const auto start=out.size();
    font_.appendLayout(out,page,visible,symbols_);
    // Keep the second baseline clear of the lower cinematic matte.
    for(auto i=start;i<out.size();++i){
        out[i].bounds[1]-=safeInset_/448;out[i].bounds[3]-=safeInset_/448;
    }
    ink(out,start);
    if(corner_&&promptAge&&!visible.empty()){
        // 2ee570: (300,220) relative to the UI center, pivot (12,12).
        // 203/2/2's 30-tick stepped track uses mode 2 (309b68): rewind
        // through the keys, not an abrupt jump back to the initial pose.
        const auto phase=*promptAge%60;
        const auto step=phase<=30?std::min<uint64_t>(phase/5,5)+(phase>=29):
                                  std::min<uint64_t>((60-phase+4)/5,6);
        const float top=448.f-2.f*float(step);
        out.push_back({corner_,{608.f/640,top/480,632.f/640,(top+24)/480},{0,0,1,1},{1,1,1,1}});
    }
}
void SpeakerArtwork::append(std::vector<scene::CanvasSprite>& out,const scene::SpeakerWindows& windows,const scene::SpeakerNames& names)const{
    auto box=[](float x,float y,float w,float h){return scene::Vec4{x/640,y/448,(x+w)/640,(y+h)/448};};
    // Fixed slot order is the original layer order, even while alternating.
    for(const auto& panel:windows.panels())if(panel){const auto& p=*panel;const auto& name=names.at(p.request.key);
        const bool right=p.request.side==scene::WindowSide::Right;
        const float width=std::max(256.f,name.width+60),x=320+p.request.x,y=224+p.request.y-safeInset_;
        if(p.reveal>0&&(p.leftAlpha>0||p.rightAlpha>0)){
            scene::CanvasSprite strip{strip_,box(x-(right?width:0),y,width*p.reveal,30),{0,0,p.reveal,1},{1,1,1,1}};
            strip.edgeAlpha={p.leftAlpha,p.rightAlpha};out.push_back(std::move(strip));
        }
        const float textX=x+(right?-20-name.width:20),textY=y-6;
        if(p.shadowAlpha>0)font_.appendPositioned(out,name.glyphs,textX+2,textY+2,{1.f/128,1.f/128,1.f/128,p.shadowAlpha});
        if(p.nameAlpha>0){
            const auto start=out.size();
            font_.appendPositioned(out,name.glyphs,textX,textY,{1,90.f/128,33.f/128,p.nameAlpha});
            ink(out,start);
        }
    }
}
}
