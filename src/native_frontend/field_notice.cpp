#include "field_notice.h"
#include "asset_profiles.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <stdexcept>

namespace radiata::frontend {
namespace {
using Sprites=std::vector<scene::CanvasSprite>;
using scene::Vec4;
void check(bool ok){if(!ok)throw std::runtime_error("Invalid native field notice catalog");}
Vec4 box(float x,float y,float width,float height){
    // UI tracks are designed at 640x480; layout coordinates are independent
    // of the 640x448 world render target and of any texture override size.
    return {x/640,y/480,(x+width)/640,(y+height)/480};
}
constexpr Vec4 full{0,0,1,1};
constexpr float digitWidth=20*.8125f,crestSize=26,crestGap=4;
void clip(Sprites& out,size_t first){
    // The whole strip may be offscreen during a slide. Crop the UV by the
    // same fraction as the quad; never squeeze an entering or exiting glyph.
    auto write=first;
    for(size_t i=first;i<out.size();++i){
        auto& s=out[i];
        auto& b=s.bounds;
        if(b[2]<=0||b[3]<=0||b[0]>=1||b[1]>=1)continue;
        for(int a=0;a<2;++a){
            auto& uv=s.uv;
            const float slope=(uv[a+2]-uv[a])/(b[a+2]-b[a]);
            if(b[a]<0){uv[a]-=b[a]*slope;b[a]=0;}
            if(b[a+2]>1){uv[a+2]-=(b[a+2]-1)*slope;b[a+2]=1;}
        }
        if(s.uv[0]>=s.uv[2]||s.uv[1]>=s.uv[3])continue;
        if(write!=i)out[write]=std::move(s);
        ++write;
    }
    out.resize(write);
}
}

void FieldHelp::load(std::istream& in,unsigned lineCount,const BitmapFont& font,
                     const gpu::TextureAssets& paper,const gpu::TextureAssets& icons){
    check(lineCount&&lineCount<=13);
    Sprites text;
    constexpr float pitch=28,iconAdvance=22;
    const float height=std::max(154.f,44+pitch*lineCount);
    float longest=0;
    for(unsigned i=0;i<lineCount;++i){
        unsigned runs;
        check(bool(in>>runs)&&runs&&runs<=64);
        float pen=0;
        const float y=(float(i)-.5f*(lineCount-1))*pitch;
        for(unsigned j=0;j<runs;++j){
            Vec4 color;
            for(auto& v:color){
                unsigned c;
                check(bool(in>>c)&&c<=128);v=c/128.f;
            }
            int button;std::string label;
            check(bool(in>>button>>std::quoted(label))&&label.size()<=512);
            if(button>=0){
                auto image=icons.find("icon/["+std::to_string(button)+"]");
                check(label.empty()&&bool(image));
                text.push_back({image,box(pen,y-22,iconAdvance,44),full,color});
                pen+=iconAdvance;
            }else{
                check(button==-1&&!label.empty()&&label.find_first_of("\r\n")==label.npos);
                // Measure trailing spaces as advances, not visible glyphs.
                auto glyphs=font.typeset(label+"_",2867,4096);
                const float advance=glyphs.back().bounds[0];
                glyphs.pop_back();
                // Same tall letter cells as the interactive flag menu. Only
                // the ink inside the cell is visible; rows advance by 28.
                for(auto& g:glyphs){g.bounds[1]=0;g.bounds[3]=44*448.f/480;}
                font.appendPositioned(text,glyphs,pen,(y-22)*448.f/480,color);
                pen+=advance;
            }
        }
        longest=std::max(longest,pen);
    }
    check(longest>0&&longest<=520);
    const float width=longest+122,left=320-width/2,top=240-height/2;
    sprites_.clear();
    sprites_.push_back({paper.find("flag/shadow"),box(left-6,top-6,width,height)});
    sprites_.push_back({paper.find("flag/paper"),box(left,top,width,height)});
    sprites_.push_back({paper.find("flag/mark"),box(left+22,176,64,128)});
    for(auto& s:sprites_)check(bool(s.texture));
    for(auto& s:text){
        for(int j:{0,2}){s.bounds[j]+=(left+92)/640;s.bounds[j+1]+=.5f;}
        sprites_.push_back(std::move(s));
    }
}

void FieldHelp::append(Sprites& out,double age)const{
    const auto first=out.size();
    const float dx=-.5f*(1-std::clamp(float(age)/8,0.f,1.f));
    for(auto s:sprites_){
        s.bounds[0]+=dx;s.bounds[2]+=dx;
        out.push_back(std::move(s));
    }
    clip(out,first);
}

void FieldNotice::load(const AssetProfiles& assets){
    gpu::TextureAssets bank(assets.resolve("Config/field-notice-textures.txt").path,
        [&assets](const auto& path){
            const auto file=assets.resolve(path);
            return gpu::TextureAssets::File{file.path,file.original};
        });
    auto texture=[&](const std::string& id){
        auto image=bank.find("notice/"+id);check(bool(image));return image;
    };
    FieldNotice next;
    next.banner_.paper=texture("paper");next.banner_.shadow=texture("shadow");
    next.wallet_.paper=texture("wallet-paper");next.wallet_.shadow=texture("wallet-shadow");
    next.wallet_.coin=texture("coin");next.wallet_.digits=texture("digits");
    for(size_t i=0;i<next.icons_.size();++i)next.icons_[i]=texture("items-"+std::to_string(i));
    std::ifstream in(assets.resolve("Config/field-notice.txt").path);
    std::string tag;
    uint32_t items,strip,wallet;
    check(bool(in>>tag>>items>>strip>>wallet)&&tag=="RADIATA_FIELD_NOTICE_V1"&&
          items==next.items_.size()&&strip==21&&wallet==17);
    for(auto& icon:next.items_)
        check(bool(in>>icon.tile>>icon.palette)&&icon.tile<128&&icon.palette<next.icons_.size());
    auto read=[&](Sheet& sheet,uint32_t count){
        for(uint32_t i=0;i<count;++i){
            int x,a;
            check(bool(in>>x>>a)&&x>=-2048&&x<=2048&&a>=0&&a<=128);
            sheet.poses.push_back({float(x),a/128.f});
        }
        check(sheet.poses.back().alpha==0);
    };
    read(next.banner_,strip);read(next.wallet_,wallet);check(!(in>>tag));
    *this=std::move(next);
}

FieldNotice::Pose FieldNotice::sample(const Sheet& sheet,double age){
    check(std::isfinite(age)&&!sheet.poses.empty());
    const auto last=sheet.poses.size()-1;
    const double frame=std::clamp(age,0.,double(last));
    const size_t i=size_t(frame);
    const auto& a=sheet.poses[i];
    const auto& b=sheet.poses[std::min(i+1,last)];
    const float t=float(frame-double(i));
    return {a.x+(b.x-a.x)*t,a.alpha+(b.alpha-a.alpha)*t};
}

void FieldNotice::append(Sprites& out,const BitmapFont& font,std::string_view text,
                         uint32_t item,double age)const{
    if(text.empty()||age<0||age>=timeout(item))return;
    const auto first=out.size();
    const auto pose=sample(banner_,std::min(10.,age)+std::max(0.,age-(timeout(item)-closing(item))));
    const Vec4 white{1,1,1,pose.alpha};
    // The two offset paper layers and the emblem follow the same PAF slide.
    // The common paper atlas has transparent edges. Match the visible
    // 486-pixel strip, not the opaque width of a full rectangular texture.
    const float left=320-808+pose.x,band=504;
    out.push_back({banner_.shadow,box(left-6,211,band,60),full,white});
    out.push_back({banner_.paper,box(left,217,band,60),full,white});
    if(item==0){
        // PAF 180: child 6 (localized acquisition label), then 3 and 4
        // (wallet figures and coin). Measure the trailing space by the
        // first digit's origin; the label itself uses the dialogue atlas.
        const auto split=text.find_last_not_of("0123456789");
        check(split!=text.npos&&split+1<text.size());
        const auto digits=text.substr(split+1);
        auto label=font.typeset(std::string(text.substr(0,split+2)),4096,4096);
        const float advance=label.back().bounds[0]*.70f;
        label.pop_back();
        const float width=advance+digitWidth*float(digits.size())+crestGap+crestSize;
        const float x=left+.5f*(band-width);
        for(auto& g:label){
            g.bounds[0]*=.70f;g.bounds[2]*=.70f;
            g.bounds[1]*=1.40f*448/480;g.bounds[3]*=1.40f*448/480;
        }
        font.appendPositioned(out,label,x,269*448.f/480,{30/128.f,22/128.f,17/128.f,pose.alpha});
        amount(out,digits,x+width-crestSize,247,pose.alpha);
        clip(out,first);
        return;
    }
    const float iconWidth=item<items_.size()?30.f:0.f;
    // BitmapFont rounds every glyph's advance to whole pixels. Accumulate
    // the source fractional advance before rounding the complete line so
    // that long names such as the Charter retain their full width.
    auto line=font.typeset(std::string(text),4096,6144);
    if(!line.empty()){
        const float length=line.back().bounds[0]+line.back().bounds[2];
        const float scale=std::min(.70f,(band-iconWidth-20)/length);
        const float x=left+6+.5f*(band-iconWidth-length*scale);
        if(item<items_.size()){
            const auto icon=items_[item];
            const float u=(icon.tile%16)/16.f,v=(icon.tile/16)/8.f;
            out.push_back({icons_[icon.palette],box(x,227,32,34),{u,v,u+1/16.f,v+1/8.f},white});
        }
        // This font's glyphs are positioned relative to the baseline.
        // Convert from source canvas units only once, after centering.
        for(auto& g:line){
            g.bounds[0]*=scale;g.bounds[2]*=scale;
            g.bounds[1]*=448.f/480;g.bounds[3]*=448.f/480;
        }
        font.appendPositioned(out,line,x+iconWidth,271*448.f/480,
                              {20/128.f,12/128.f,7/128.f,pose.alpha});
    }
    clip(out,first);
}

void FieldNotice::wallet(Sprites& out,const BitmapFont&,uint32_t balance,double age)const{
    if(age<0||age>=1008)return;
    const auto first=out.size();
    const auto pose=sample(wallet_,std::min(8.,age)+std::max(0.,age-1000.));
    const float x=320-620+pose.x,a=pose.alpha;
    const Vec4 white{1,1,1,a};
    out.push_back({wallet_.shadow,box(x-6,8,299.52f,50),full,white});
    out.push_back({wallet_.paper,box(x,12,299.52f,50),full,white});
    // The numeric strip is right aligned immediately before the coin crest.
    amount(out,std::to_string(balance),x+259,36,a);
    clip(out,first);
}

void FieldNotice::amount(Sprites& out,std::string_view digits,float crestX,float centerY,float alpha)const{
    check(!digits.empty()&&digits.size()<=10&&digits.find_first_not_of("0123456789")==digits.npos);
    float pen=crestX-crestGap-digitWidth*float(digits.size());
    for(char digit:digits){
        const float u=float(digit-'0')/10;
        out.push_back({wallet_.digits,box(pen,centerY-15,digitWidth,29),{u,0,std::min(1.f,u+.1f),1},
                       {20/128.f,12/128.f,7/128.f,alpha}});
        pen+=digitWidth;
    }
    out.push_back({wallet_.coin,box(crestX,centerY-crestSize/2,crestSize,crestSize),full,{1,1,1,alpha}});
}
}
