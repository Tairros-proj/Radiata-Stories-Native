#pragma once
#include "asset_profiles.h"
#include "battle_results.h"
#include "menu_input.h"
#include "view_layout.h"
#include "../native_renderer/canvas.h"
#include <memory>
#include <span>

namespace radiata::frontend {
class SceneAudio;

struct BattleBag {
    struct Row {unsigned id,count;bool enabled;std::string label{};};
    std::vector<Row> stacks,targets;
    unsigned item=0,first=0,target=0,age=0;
    bool all=false;
    bool hostile=false,report=false,direct=false;
    unsigned orderPage=0;
    std::string heading;
    bool choosing()const{return !targets.empty();}
    const auto& rows()const{return choosing()?targets:stacks;}
    unsigned focus()const{return choosing()?target:item;}
    bool compact()const{return choosing()&&!hostile;}
    unsigned start()const{return compact()?0:first;}
    static constexpr unsigned visible=8;
};

class RoadStatus {
public:
    explicit RoadStatus(const AssetProfiles&);
    ~RoadStatus();
    void setForm(unsigned actor,const std::string& name,gpu::TextureHandle portrait);
    void begin(std::span<const RoadResultRow>,unsigned coins,unsigned xp);
    bool advance(bool pressed,SceneAudio&);
    const std::vector<unsigned>& itemIds()const;
    void layout(MenuPointer&,const BattleBag&)const;
    void appendItems(std::vector<gpu::CanvasSprite>&,const BattleBag&,scene::ViewLayout)const;
    void append(std::vector<gpu::CanvasSprite>&,std::span<const RoadResultRow>,
                scene::ViewLayout,bool results,unsigned coins,unsigned xp,
                std::span<const uint32_t> drops={}) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
