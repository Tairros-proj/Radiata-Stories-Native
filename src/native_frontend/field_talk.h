#pragma once
#include <cstdint>
#include <array>
#include <map>
#include <utility>
#include <vector>

namespace radiata::frontend {
class AssetProfiles;
struct FieldProgress;

// The map catalog identifies a resident. The field interaction catalog
// selects the response, not the renderer, so a repeated conversation, a kick
// and a gate interruption can each resolve a different authored page.
class FieldTalk {
public:
    struct Duty {
        uint32_t map,actor,model,start,end,cue;
        std::array<float,3> lens;
        float reach,low,high,radius;
    };
    const std::vector<Duty>& duties()const{return duties_;}
    void load(const AssetProfiles&);
    bool active(uint32_t residentCue,const FieldProgress&)const;
    bool respondsToKick(uint32_t cue)const{
        const auto it=residents_.find(cue);
        return it!=residents_.end()&&!it->second.actions[1].steps.empty();
    }
    // With deferredDagol, hand ownership of the reward to the field window.
    // It calls grant exactly once at the credit frame, after the first line.
    uint32_t interact(uint32_t residentCue,bool kicked,FieldProgress&,uint32_t* deferredDagol=nullptr)const;
    static uint32_t grant(FieldProgress&,uint32_t amount);
    uint32_t gate(uint32_t map,uint32_t trigger)const;
    // Port cue bindings: only the greeting invokes the store, never its
    // closing line, a kick response, or a second advance on the same page.
    uint32_t shopExit(uint32_t resident,uint32_t greeting)const{
        const auto it=merchants_.find({resident,greeting});
        return it==merchants_.end()?0:it->second;
    }
private:
    struct Step {uint32_t minimum,notice,dagol;};
    struct Sequence {uint32_t key=0,resetSeconds=0,resume=0;std::vector<Step> steps;};
    struct Resident {
        uint32_t start=0,end=0;
        Sequence actions[2];
    };
    std::map<uint32_t,Resident> residents_;
    std::map<std::pair<uint32_t,uint32_t>,uint32_t> merchants_;
    std::vector<Duty> duties_;
    std::map<std::pair<uint32_t,uint32_t>,uint32_t> gates_;
};
}
