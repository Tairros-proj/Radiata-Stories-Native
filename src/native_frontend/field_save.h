#pragma once
#include "combat_setup.h"
#include "field_mesh.h"
#include <algorithm>
#include <array>
#include <set>

namespace radiata::frontend {
struct FieldProgress {
    // Save counter namespaces keep map-task state separate from award IDs.
    static constexpr uint32_t storyKey(uint32_t bit){return 0x53000000u|bit;}
    static constexpr uint32_t ailmentKey(uint32_t actor){return 0x59060000u|actor;}
    unsigned ailment(uint32_t actor)const{
        auto it=counters.find(ailmentKey(actor));
        return it==counters.end()?0u:it->second;
    }
    void setAilment(uint32_t actor,unsigned id){
        if(id||counters.contains(ailmentKey(actor)))counters[ailmentKey(actor)]=id;
    }
    // Permanent gains from food are per actor, not part of the XP curve
    // or the equipment bonus. Channels are STR, DEF, EVA, LCK, max HP.
    static constexpr uint32_t boostKey(uint32_t actor,unsigned channel){
        return 0x59000000u|(channel<<16)|actor;
    }
    unsigned boost(uint32_t actor,unsigned channel)const{
        const auto it=counters.find(boostKey(actor,channel));
        return it==counters.end()?0u:std::min(it->second,channel==4?9999u:999u);
    }
    std::map<uint32_t,uint32_t> counters,inventory;
    std::set<uint32_t> claimed;
    uint64_t playTicks=0;
    std::array<int32_t,5> clock{};
    // Store clock control in the existing counter journal. Earlier saves
    // already have the escort-start flags written by 501/1, including
    // their cleared values after arrival. No save schema change needed.
    static constexpr uint32_t clockKey=0x54000000u;
    void setClockRunning(bool running){counters[clockKey]=running;}
    bool clockRunning()const{
        // 277690/2776dc test the event and transfer flags independently
        // of the explicit counter enable. Do not latch pauses in clockKey.
        for(unsigned bit:{0u,99u}){
            const auto flag=counters.find(storyKey(bit));
            if(flag!=counters.end()&&flag->second)return false;
        }
        if(const auto i=counters.find(clockKey);i!=counters.end())return i->second!=0;
        return counters.contains(storyKey(241))&&counters.contains(storyKey(242));
    }
    void advanceClock(){
        if(!clockRunning())return;
        // The field overlay intervenes before the raw counter wraps.
        // 28:3849a0 clamps at 23:59 and queues 00:01. 384148..384190
        // resets both sub-minute fields and advances the day. Only do
        // this on an active field tick, never on load or a script write.
        if(clock[1]==23&&(clock[2]==59||(clock[2]==58&&clock[3]==59))){
            clock={(clock[0]+1)%365,0,1,0,0};
            return;
        }
        // 2c5100..2c51c8 adds 60 subframes per simulation tick, wrapping
        // after 0x70c81200 subframes. Keep any saved fractional second.
        constexpr int modulus[]={365,24,60,60};
        for(int i=3;i>=0;--i){
            if(++clock[i]<modulus[i])break;
            clock[i]=0;
        }
    }
};
struct FieldSave {
    uint32_t map=0,point=0;
    scene::FieldEntry pose;
    FieldProgress progress;
    std::vector<uint32_t> companions;
    scene::CombatSetupState campaign;
    std::map<std::pair<uint32_t,uint32_t>,int32_t> itemChanges;
    std::map<uint32_t,uint32_t> equippedItems;
    std::map<uint32_t,std::pair<uint32_t,uint32_t>> schedules;
};
struct SaveSlot {
    enum Status {Empty,Valid,Unreadable} status=Empty;
    uint32_t checksum=0;
    FieldSave data;
};
// Each slot is independent. Replacement requires the exact version of the
// record shown in the overwrite prompt; an unreadable slot is never reused.
class FieldStorage {
public:
    static constexpr unsigned count=36;
    explicit FieldStorage(std::filesystem::path directory):directory_(std::move(directory)){}
    SaveSlot read(unsigned slot)const;
    bool write(unsigned slot,const FieldSave&,const SaveSlot& expected)const;
    std::filesystem::path path(unsigned index)const;
private:
    std::filesystem::path directory_;
};
}
