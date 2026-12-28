#include "field_talk.h"
#include "asset_profiles.h"
#include "field_save.h"
#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <string>

namespace radiata::frontend {
void FieldTalk::load(const AssetProfiles& profiles){
    std::ifstream in(profiles.resolve("Config/field-talk.txt").path);
    auto check=[](bool ok){if(!ok)throw std::runtime_error("Invalid field interaction catalog");};
    std::string token;
    uint32_t count,doors;
    check(bool(in>>token>>count>>doors)&&(token=="RADIATA_FIELD_TALK_V1"||token=="RADIATA_FIELD_TALK_V2"||
          token=="RADIATA_FIELD_TALK_V3")&&count<=2048&&doors<=4096);
    FieldTalk next;
    for(uint32_t i=0;i<count;++i){
        Resident resident{};
        uint32_t cue;
        check(bool(in>>cue>>resident.start>>resident.end)&&cue&&resident.start<86400&&resident.end<=86400
            &&resident.end!=resident.start);
        for(auto& seq:resident.actions){
            uint32_t n;
            check(bool(in>>seq.key>>n)&&n<=128&&seq.key<0x10000000&&((seq.key!=0)==(n>1)));
            for(uint32_t j=0;j<n;++j){
                Step step{};
                check(bool(in>>step.minimum>>step.notice>>step.dagol)&&step.notice&&step.dagol<=99999999
                    &&(j?step.minimum>seq.steps.back().minimum:step.minimum==0));
                seq.steps.push_back(step);
            }
            if(token!="RADIATA_FIELD_TALK_V1"){
                check(bool(in>>seq.resetSeconds>>seq.resume)&&seq.resetSeconds<=86400);
                check(!seq.resetSeconds?seq.resume==0:seq.key&&seq.resume<=seq.steps.back().minimum);
            }
            // A money-producing sequence must terminate in an exhausted state.
            check(seq.steps.empty()||seq.steps.back().dagol==0);
        }
        check(!resident.actions[0].steps.empty()&&next.residents_.emplace(cue,std::move(resident)).second);
    }
    for(uint32_t i=0;i<doors;++i){
        uint32_t map,trigger,cue;
        check(bool(in>>map>>trigger>>cue)&&map&&trigger&&cue&&next.gates_.emplace(std::make_pair(map,trigger),cue).second);
    }
    if(token=="RADIATA_FIELD_TALK_V3"){
        std::map<uint32_t,uint32_t> available;
        check(bool(in>>count)&&count<=4096);
        while(count--){
            Duty d{};
            check(bool(in>>d.map>>d.actor>>d.model>>d.start>>d.end>>d.cue>>d.lens[0]>>d.lens[1]>>d.lens[2]
                         >>d.reach>>d.low>>d.high>>d.radius)&&d.map&&d.actor&&d.model&&d.start<d.end&&d.end<=86400&&
                  d.start>=available[d.actor]&&d.reach>0&&d.reach<=32767&&d.low<=d.high&&d.lens[2]>0&&
                  d.radius>=0&&d.radius<=500&&next.residents_.contains(d.cue));
            available[d.actor]=d.end;
            next.duties_.push_back(d);
        }
    }
    check(!(in>>token));
    std::ifstream shops(profiles.resolve("Config/field-merchants.txt").path);
    check(bool(shops>>token>>count)&&token=="RADIATA_FIELD_MERCHANTS_V1"&&count<=next.residents_.size());
    for(uint32_t i=0;i<count;++i){
        uint32_t resident,hello,bye;
        check(bool(shops>>resident>>hello>>bye)&&next.residents_.contains(resident)&&bye&&hello!=bye
              // A first meeting may precede the actual shop invocation.
              &&std::ranges::any_of(next.residents_.at(resident).actions[0].steps,
                                    [hello](const Step& step){return step.notice==hello;})
              &&next.merchants_.emplace(std::make_pair(resident,hello),bye).second);
    }
    check(!(shops>>token));
    *this=std::move(next);
}

bool FieldTalk::active(uint32_t cue,const FieldProgress& progress)const{
    const auto it=residents_.find(cue);
    if(it==residents_.end())return true; // ordinary prop or single-line resident
    const auto& r=it->second;
    const auto& time=progress.clock;
    const uint32_t now=uint32_t((time[1]*60+time[2])*60+time[3]);
    return r.start<r.end ? now>=r.start&&now<r.end : now>=r.start||now<r.end;
}

uint32_t FieldTalk::grant(FieldProgress& progress,uint32_t amount){
    if(!amount)return 0;
    auto& wallet=progress.inventory[0];
    const auto paid=std::min(amount,99999999u-std::min(wallet,99999999u));
    wallet+=paid;
    return paid;
}

uint32_t FieldTalk::interact(uint32_t cue,bool kicked,FieldProgress& progress,uint32_t* deferredDagol)const{
    if(deferredDagol)*deferredDagol=0;
    const auto it=residents_.find(cue);
    if(it==residents_.end())return kicked?0:cue;
    const auto& seq=it->second.actions[kicked?1:0];
    if(seq.steps.empty()||!active(cue,progress))return 0;
    if(!seq.key)return seq.steps.front().notice;
    // A script counter may be shared across map instances. Saturating at
    // the last transition preserves exhausted rewards across save/restore.
    auto& count=progress.counters[0x50000000u|seq.key];
    if(seq.resetSeconds){
        // A timed repeat is separate from a one-time greeting. Use game
        // time, not elapsed wall time or the number of rendered frames.
        constexpr uint32_t year=365u*86400;
        const auto& c=progress.clock;
        const auto now=uint32_t(((c[0]*24+c[1])*60+c[2])*60+c[3]);
        const auto key=0x60000000u|seq.key;
        const auto last=progress.counters.find(key);
        if(count>seq.resume&&last!=progress.counters.end()&&(now+year-last->second)%year>=seq.resetSeconds)
            count=seq.resume;
        progress.counters[key]=now;
    }
    const auto& step=*std::prev(std::upper_bound(seq.steps.begin(),seq.steps.end(),count,
        [](uint32_t value,const Step& row){return value<row.minimum;}));
    if(count<seq.steps.back().minimum)++count;
    if(deferredDagol)*deferredDagol=step.dagol;
    else grant(progress,step.dagol);
    return step.notice;
}

uint32_t FieldTalk::gate(uint32_t map,uint32_t trigger)const{
    const auto it=gates_.find({map,trigger});
    return it==gates_.end()?0:it->second;
}
}
