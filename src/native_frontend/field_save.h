#pragma once
#include "combat_setup.h"
#include "field_mesh.h"
#include <algorithm>
#include <array>
#include <istream>
#include <set>
#include <string>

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
    // Resource 184 task 0 remembers the most recently observed date.
    // Distinct from EarthStory's startDay (the day an inn quest began).
    static constexpr uint32_t calendarDay=0x55030000u;
    bool storyBit(uint32_t bit)const{
        const auto it=counters.find(storyKey(bit));
        return it!=counters.end()&&it->second!=0;
    }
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
// The room task, scheduler and sleep script all enter the same event.
// Only the rules live here. The journal is the sole owner of the latches.
struct FieldCalendar {
    enum class Source {Control,Arrival,Sleep};
    uint32_t armed=0,pending=0,room=0,file=0,script=0,first=0,width=0,days=0;
    uint32_t begin=0,end=0,sleepEnd=0,hour=0,fade=0,noSleep=0;
    std::array<uint32_t,3> earlier{};
    bool read(std::istream& in){
        std::string tag;
        if(!(in>>tag>>armed>>pending>>room>>file>>script>>first>>width>>days
               >>begin>>end>>sleepEnd>>hour>>fade>>noSleep>>earlier[0]>>earlier[1]>>earlier[2])
           ||tag!="RADIATA_ROOM_CALENDAR_V1")return false;
        for(auto bit:{armed,pending,first,noSleep,earlier[0],earlier[1],earlier[2]})
            if(!bit||bit>=8000)return false;
        return armed!=pending&&room&&room<1000&&file&&file<=65535&&script&&script<=65535&&
               width&&width<=8&&first+width<=8000&&days&&days<(1u<<width)&&
               begin<end&&end<=sleepEnd&&sleepEnd<=1440&&hour<24&&fade&&fade<=600&&!(in>>tag);
    }
    uint32_t remaining(const FieldProgress& state)const{
        uint32_t n=0;
        for(uint32_t i=0;i<width;++i)if(state.storyBit(first+i))n|=1u<<i;
        return n;
    }
    void write(FieldProgress& state,uint32_t n)const{
        for(uint32_t i=0;i<width;++i)state.counters[FieldProgress::storyKey(first+i)]=(n>>i)&1;
    }
    void observe(FieldProgress& state)const{
        if(!armed||!state.storyBit(armed))return;
        const auto day=uint32_t(state.clock[0]);
        auto [stamp,added]=state.counters.try_emplace(FieldProgress::calendarDay,day);
        if(added){
            // Legacy room saves contain the armed bit but no countdown.
            // Assume the usual one overnight change; preserve explicit zero
            // and any original bit write, including a pending room return.
            for(uint32_t i=0;i<width;++i)
                if(state.counters.contains(FieldProgress::storyKey(first+i)))return;
            write(state,state.storyBit(pending)?0:days-1);
        }else if(stamp->second!=day){
            stamp->second=day;
            if(auto n=remaining(state))write(state,n-1);
        }
    }
    bool dispatch(FieldProgress& state,uint32_t map,Source source)const{
        if(!armed||!state.storyBit(armed))return false;
        const auto minute=uint32_t(state.clock[1]*60+state.clock[2]);
        if(source==Source::Sleep){
            // 800/5 f98..fac invokes actor 265 before advancing the date.
            // Task 10 jumps to 474 *before* testing the countdown at 74.
            if(map!=room||state.storyBit(noSleep)||minute>=sleepEnd)return false;
            state.clock={state.clock[0],int(hour),0,0,0};
        }else{
            if(minute<begin||minute>=end||remaining(state)){
                if(state.storyBit(pending))state.counters[FieldProgress::storyKey(pending)]=0;
                return false;
            }
            if(state.storyBit(0)||state.storyBit(99))return false;
            if(map!=room){
                if(source==Source::Control&&!state.storyBit(pending))
                    state.counters[FieldProgress::storyKey(pending)]=1;
                return false;
            }
            if(source==Source::Arrival&&!state.storyBit(pending))return false;
            for(auto bit:earlier)if(state.storyBit(bit))return false;
        }
        // The handoff commits the trigger exactly once. 502/1 clears both
        // controls, and the scheduled entry consumes the two-bit rest state.
        for(auto bit:{armed,pending,844u,845u})state.counters[FieldProgress::storyKey(bit)]=0;
        return true;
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
