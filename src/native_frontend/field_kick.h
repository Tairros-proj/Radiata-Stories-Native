#pragma once
#include "animation.h"
#include "field_effects.h"
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace radiata::frontend {
class AssetProfiles;

// One input owns one hit window. Geometry and event bindings come from
// the active map; durable rewards live in the campaign, not this controller.
class FieldKick {
public:
    std::function<unsigned(unsigned)> freeSpace;
    struct Response {float speed,range,returnRange;};
    using Responses=std::map<std::pair<uint32_t,uint32_t>,Response>;
    const Responses& responses()const{return responses_;}
    // Augment the resident map's marker tracks before any controller caches
    // pointers to its curves. No room or actor-specific animation code.
    static void bind(scene::Scene&,const AssetProfiles&,bool escort=false);
    void restore(scene::AnimationController&,uint64_t tick,uint32_t map,const std::set<uint32_t>& claimed);
    void resumeProps(scene::AnimationController&,uint64_t tick);
    void load(const std::filesystem::path&);
    void loadEffects(const AssetProfiles& assets){effects_.load(assets);}
    bool tick(scene::AnimationController&,uint64_t tick,uint32_t map,
              scene::Vec3 position,float yaw,bool pressed,const std::string& graph,
              std::set<uint32_t>& claimed,std::map<uint32_t,uint32_t>& inventory,
              bool npcContact=false,size_t camera=SIZE_MAX);
    bool active() const {return playing_||!message_.empty();}
    bool impact() const {return impact_;}
    uint32_t fixture()const{return fixture_;}
    bool closing()const{return closing_;}
    uint32_t takeSound(){const auto cue=sound_;sound_=0;return cue;}
    const std::string& message() const {return message_;}
    bool currency()const{return currency_;}
    uint32_t item()const{return item_;}
    void dismiss(){message_.clear();}
    void showItem(uint32_t id,const std::string& name){
        item_=id;currency_=false;message_=obtained_+name;
    }
    void reset();
private:
    struct Triangle {scene::Vec3 a,b,c;};
    struct Clip {std::string node;float first,last;};
    struct Event {
        uint32_t id,flag,item,quantity;
        std::string name;
        std::vector<Clip> open,close;
        std::optional<Clip> idle;
        bool startIdle=false;
        std::vector<Triangle> footprint;
    };
    std::map<uint32_t,std::vector<Event>> maps_;
    Responses responses_;
    std::map<size_t,Clip> interrupted_;
    FieldEffects effects_;
    uint32_t item_=0;
    std::string motion_,obtained_,full_,message_;
    uint32_t blend_=0,first_=0,last_=0;
    uint32_t swing_=0,contact_=0,sound_=0;
    float reach_=0;
    uint64_t start_=0;
    bool currency_=false;
    bool playing_=false,consumed_=false,impact_=false;
    uint32_t fixture_=0;
    bool closing_=false;
    const Event* probe(uint32_t map,scene::Vec3 point)const;
};

}
