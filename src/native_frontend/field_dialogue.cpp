#include "field_dialogue.h"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <stdexcept>
namespace radiata::frontend {
namespace {
bool speechGlyphs(const scene::DialogueLayout& page,size_t before,size_t now){
    // 2b92b0 passes the font, bank and decoded glyph to 2f1350. In the
    // field's Latin font, resource 26 slots 0..72 are punctuation; 73+
    // are digits and letters. The two RMF-local glyphs bypass that test.
    // Layout codepoints retain the curly quote (slot 17) and distinguish
    // the local dash from the ordinary hyphen. Don't inspect UTF-8 bytes.
    const auto& glyphs=page.glyphs;
    auto g=std::upper_bound(glyphs.begin(),glyphs.end(),before,
        [](size_t i,const scene::DialogueGlyph& glyph){return i<glyph.endByte;});
    for(;g!=glyphs.end()&&g->endByte<=now;++g){
        const auto c=g->code;
        if((c>='0'&&c<='9')||(c>='A'&&c<='Z')||(c>='a'&&c<='z')||c==0x2014||c==0x266a)return true;
    }
    return false;
}
}
FieldDialogue::FieldDialogue(const AssetProfiles& a,FieldPlayer& field,StoryPlayer& player,SceneAudio& sound,const BitmapFont& font,const gpu::TextureAssets& panels)
:field_(field),audio_(*player.audio()),sound_(sound),faces_(player.fieldFaces()),markers_(player.speechMarkers()),mode_(player.dialogueMode()),
 font_(font),outline_(panels.find("dialogue/outline")),art_(font,panels),
 catalog_(a.resolve("Config/field-pages.rdialogue").path),timing_(a.resolve("Config/field-pages.rtiming").path),
 layout_(a.resolve("Config/field-pages.rlayout").path,catalog_),timeline_(catalog_,timing_,*this){
    timeline_.setMode(mode_);
    std::ifstream in(a.resolve("Config/field-pages.txt").path);
    auto require=[](bool ok){if(!ok)throw std::runtime_error("Invalid field dialogue binding");};
    std::string magic;uint32_t count;
    require(bool(in>>magic>>count)&&magic=="RADIATA_FIELD_PAGES_V2"&&count&&count<=4096);
    for(unsigned i=0;i<count;++i){
        uint32_t id,n;Request r;
        require(bool(in>>id>>n)&&id&&n&&n<=64);
        r.pages.resize(n);
        for(auto& page:r.pages)require(bool(in>>page)&&layout_.pages.contains(page)&&timing_.pages.contains(page)
            &&timing_.pages.at(page).follow==UINT32_MAX);
        const auto first=catalog_.pages.at(r.pages.front()).speaker;
        for(const auto page:r.pages){
            const auto actor=catalog_.pages.at(page).speaker;
            if(first.character!=actor.character||first.variant!=actor.variant)r.paired=true;
        }
        require(bool(in>>std::quoted(r.name))&&!r.name.empty()&&r.name.size()<=128);
        for(unsigned j=0;j<n;++j){
            unsigned value;
            require(bool(in>>value)&&value<=unsigned(Presentation::Offscreen));
            r.presentation.push_back(Presentation(value));
        }
        require(requests_.emplace(id,std::move(r)).second);
    }
    require(!(in>>magic));
    // Field dialogue anchors are relative to the centre of the 480-line
    // display. The story layout compiler emits a 448-line logical canvas.
    for(auto& [id,page]:layout_.pages)for(auto& g:page.glyphs){
        g.bounds[1]=224+(g.bounds[1]-224)*(448.f/480);
        g.bounds[3]*=448.f/480;
    }
}
void FieldDialogue::setMode(scene::DialogueMode mode){
    if(mode==mode_)return;
    timeline_.setMode(mode);
    mode_=mode;
    if(mode==scene::DialogueMode::TextOnly)sound_.stopEffects(callTag,UINT32_MAX);
}
scene::DialogueCue FieldDialogue::resolve(scene::DialogueCue c)const{
    if(c.kind==scene::DialogueCue::Kind::Voice)return c;
    if(c.kind!=scene::DialogueCue::Kind::Expression)throw std::runtime_error("Unassigned field voice");
    auto& a=c.arguments;
    if(!a[0]){
        if(!resident_.starts_with("Actor/"))throw std::runtime_error("No resident for field expression");
        const auto split=resident_.find(':');
        a[0]=std::stoul(resident_.substr(6,split-6));a[1]=std::stoul(resident_.substr(split+1));
    }else if(a[0]==9900){a[0]=1;a[1]=0;}
    return c;
}
void FieldDialogue::validate(const scene::DialoguePage& source){
    auto page=source;
    if(page.speaker.character==9900)page.speaker={1,0};
    voiced_=false;
    for(auto& c:page.cues){
        c=resolve(c);
        if(c.kind!=scene::DialogueCue::Kind::Voice)continue;
        voiced_=mode_!=scene::DialogueMode::TextOnly;
        if(!speaking_.empty()&&!markers_.contains({c.arguments[0],c.arguments[1]}))
            throw std::runtime_error("Missing field voice markers");
    }
    audio_.validate(page);
}
void FieldDialogue::cue(const scene::DialogueCue& source,double tick){
    const auto c=resolve(source);
    audio_.cue(c,tick);
    if(c.kind==scene::DialogueCue::Kind::Expression){
        // One actor can change a preset and hold an eyelid on the same
        // page. A later explicit preset reset must not lose the eye hold.
        const auto mode=c.arguments[2]>>8, value=c.arguments[2]&255;
        const uint32_t neutral[]={0,7,22};
        if(value==255)return;
        auto& active=changed_[{c.arguments[0],c.arguments[1]}];
        if(value==neutral[mode])active&=~(1u<<mode);
        else active|=1u<<mode;
    }
}
bool FieldDialogue::advance(uint64_t tick,bool confirm){
    windows_.update(tick);
    const bool busy=timeline_.busy();
    const auto before=timeline_.visibleText().size();
    // A reply from behind a closed door owns the handoff to the opening
    // motion. Confirm may not truncate that line and release the door.
    if(busy&&voiced_&&field_.waitingForDoorReply()&&audio_.voiceBusy())confirm=false;
    timeline_.update(tick,confirm);
    if(busy&&!timeline_.busy())windows_.close(tick);
    // Unvoiced glyphs latch one pulse per reveal tick (2eb3d0..2eb44c).
    // The model consumes it at its own cadence (2af7e0..2af930), even if
    // the last pulse falls just after the last letter. Stop on page close
    // (2ebf1c); waits and fast reveal cannot generate extra pulses.
    const auto now=timeline_.visibleText();
    if(!speaking_.empty()){
        if(!timeline_.busy())faces_.endSpeech(speaking_);
        else if(voiced_){
            if(const auto speech=audio_.speech())faces_.speech(speaking_,markers_.sample(speech->key,speech->frames)!=0);
        }else if(now.size()>before&&speechGlyphs(layout_.page(timeline_.page()->id),before,now.size()))
            faces_.speech(speaking_,true);
    }
    // Never forward a reveal press to a subsequent page or the world.
    if(busy)return !timeline_.busy();
    return (!field_.cue()||field_.showingWallet())&&confirm;
}
void FieldDialogue::sync(uint64_t tick){
    if(timeline_.busy())return;
    if(!field_.cue()||field_.showingWallet()){
        speaking_.clear();
        field_.pageActor(0,0);
        for(const auto& [actor,active]:changed_)if(active){
            const uint32_t reset[]={0,0x107,0x216};
            for(unsigned i=0;i<3;++i)if(active&(1u<<i))
                audio_.cue({scene::DialogueCue::Kind::Expression,{actor.first,actor.second,reset[i]}},double(tick));
        }
        changed_.clear();
        return;
    }
    const auto& r=requests_.at(field_.cue());
    field_.pages(uint32_t(r.pages.size()));
    resident_=field_.residentActor();
    const auto page=r.pages.at(field_.page());
    const auto speaker=catalog_.pages.at(page).speaker;
    const auto presentation=r.presentation.at(field_.page());
    // A world-only speaker still drives speech and expressions on the
    // live actor. Only an actual inset may borrow an absent actor's rig.
    field_.pageActor(speaker.character,speaker.variant,r.paired,presentation==Presentation::Portrait);
    speaking_=!speaker.character?resident_:speaker.character==9900?"Actor/1:0":
        "Actor/"+std::to_string(speaker.character)+":"+std::to_string(speaker.variant);
    if(presentation==Presentation::Offscreen||(!speaking_.empty()&&!faces_.contains(speaking_)))speaking_.clear();
    timeline_.begin(page,tick);
    // CTalk 0x2f27c0..0x2f2960: no matching bust-up means a left
    // nameplate, or none for a hidden voiced line. Keep the name separate
    // from the model: dictionary speakers can be behind a door.
    if(presentation!=Presentation::Portrait&&r.name!="-"&&!(voiced_&&mode_==scene::DialogueMode::VoiceOnly)){
        const auto& window=layout_.page(page).window;
        const std::string name=window.style==1&&(speaker.character==1||speaker.character==9900)?"Jack":r.name;
        if(!names_.names.contains(name)){
            auto glyphs=font_.typeset(name,2867,5734);
            for(auto& g:glyphs)g.bounds[1]=0;
            const float width=glyphs.empty()?0.f:glyphs.back().bounds[0]+glyphs.back().bounds[2];
            names_.names.emplace(name,scene::SpeakerName{name,std::move(glyphs),width});
        }
        const float y=window.y==-32768?92.f:float(window.y);
        windows_.open(tick,{name,scene::WindowSide::Left,-300.f,y*448/480,speaker.character,speaker.variant});
    }
    // A task-4/5 call accompanies the first window only. It is not an RMF
    // line: it must neither suppress text in voice-only mode nor own a wait.
    // Start here, including cues activated outside move() by a menu or win.
    if(mode_!=scene::DialogueMode::TextOnly&&!field_.page()){
        const auto cue=field_.cue();
        const bool call=sound_.hasEffect(176,cue);
        if(call||voiced_)sound_.stopEffects(callTag,UINT32_MAX);
        if(call&&!voiced_)sound_.effect(176,cue,127,64,callTag);
    }
}
void FieldDialogue::draw(std::vector<scene::CanvasSprite>& out,bool right,float portraitInset)const{
    const auto* page=timeline_.page();
    if(!page||(voiced_&&mode_==scene::DialogueMode::VoiceOnly))return;
    const auto& request=requests_.at(field_.cue());
    if(request.presentation.at(field_.page())!=Presentation::Portrait){
        if(request.name!="-")art_.append(out,windows_,names_);
        art_.appendLine(out,layout_.page(page->id),timeline_.visibleText(),timeline_.promptAge());
        return;
    }
    const auto& name=request.name;
    const bool player=page->speaker.character==1||page->speaker.character==9900;
    // Unattributed notices (e.g. posted business hours) only draw a line.
    auto glyphs=font_.typeset(name=="-"?"":player?"Jack":name,2867,5734);
    if(!glyphs.empty()){
        const auto start=out.size();
        const float width=glyphs.back().bounds[0]+glyphs.back().bounds[2];
        // Name-window offsets differ for one (118), two (96) and three
        // (64) lines. The field font's baseline is 40 below this anchor.
        // Keep the same centre-relative 480-line space as the body.
        const auto y=layout_.page(page->id).window.y;
        const float baseline=224.f+((y==-32768?96.f:float(y))+40)*448/480;
        font_.appendPositioned(out,glyphs,right?40.f:600-width,baseline,{1,90.f/128,33.f/128,1});
        BitmapFont::outline(out,start,outline_);
    }
    const auto& original=layout_.page(page->id);
    const auto draw=[&](const auto& layout){
        art_.appendLine(out,layout,timeline_.visibleText(),timeline_.promptAge());
    };
    if(portraitInset<=0||name=="-"){draw(original);return;}
    // Fit the complete typeset block, not the revealed prefix: neither
    // the first word nor the page prompt may drift during a type-on.
    float left=640,rightmost=0;
    for(const auto& g:original.glyphs)if(g.code!=' '&&g.code!='\n'){
        left=std::min(left,g.bounds[0]);
        rightmost=std::max(rightmost,g.bounds[0]+g.bounds[2]);
    }
    const float low=right?36.f:portraitInset,high=right?640.f-portraitInset:604.f;
    if(rightmost<=left||(left>=low&&rightmost<=high)){draw(original);return;}
    auto adjusted=original;
    const float scale=std::min(1.f,(high-low)/(rightmost-left));
    const float x=std::clamp(left,low,std::max(low,high-(rightmost-left)*scale));
    for(auto& glyph:adjusted.glyphs){
        glyph.bounds[0]=x+(glyph.bounds[0]-left)*scale;
        glyph.bounds[2]*=scale;
    }
    draw(adjusted);
}
}
