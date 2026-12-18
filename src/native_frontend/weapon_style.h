#pragma once
#include "combat_techniques.h"
#include "player_chain.h"
#include "road_geometry.h"
#include "road_volume.h"
#include <iomanip>
#include <set>
#include <format>

namespace radiata::frontend {
// The resident character's costume uses slot five during the escort. Only
// override clips actually present on a different equipped weapon page.
struct WeaponStyle {
    struct Cue {unsigned age,bank,id,gain;};
    struct Window {unsigned open,close,parameter;};
    struct Move {
        unsigned branch=0;
        std::map<unsigned,unsigned> links;
        unsigned projectile=0,launch=0,parameter=0;
        float releaseLimit=0;
        std::vector<Window> windows;
        std::vector<Cue> cues;
        std::vector<RoadVolume> volumes;
        std::vector<unsigned> payload;
    };
    unsigned slot=0;
    int offset=0;
    std::map<unsigned,Move> moves;
    std::set<unsigned> motions;
    std::vector<unsigned> sequence;
    unsigned branchAfter(unsigned step)const{
        if(step+1>=sequence.size())return 0;
        const auto& links=moves.at(sequence[step]).links;
        if(auto it=links.find(sequence[step+1]-25);it!=links.end())return it->second;
        return links.at(255);
    }
    scene::CombatTechniqueCatalog::Selection techniques;
    static void check(bool valid){
        if(!valid)throw std::runtime_error("Invalid weapon style controls");
    }
    template<class Bind>
    void load(const AssetProfiles& assets,unsigned field,PlayerChain& chain,RoadGeometry& geometry,
              std::vector<unsigned> selected,Bind bind){
        sequence=std::move(selected);
        check(!sequence.empty()&&sequence.size()<=5);
        slot=(field>>7)&15;
        check(slot>=1&&slot<=4);
        constexpr int offsets[]={-20,0,20,0};
        offset=offsets[field>>19&3];
        scene::CombatTechniqueCatalog table(assets.resolve("Combat/Techniques/actor-0001.rtech").path);
        techniques=table.select({0,3,slot});
        std::ifstream in(assets.resolve("Config/weapon-styles.txt").path);
        std::string tag,path;
        unsigned total=0;
        check(bool(in>>tag>>total)&&tag=="RADIATA_WEAPON_STYLES_V3"&&total==4);
        for(unsigned k=1;k<=total;++k){
            unsigned style=0,first=0,second=0,special=0,count=0;
            check(bool(in>>style>>first>>second>>special>>count)&&style==k&&
                  first==25&&second==26&&special==75&&count==11);
            auto attach=[&](unsigned id){
                check(path==std::format("Combat/Motions/actor-0001/model-03/group-03-slot-{:04}/clip-{:03}.rmotion",style==1?5:style,id));
                if(style!=slot||slot==1)return; // already resident in bank five
                check(motions.insert(id).second);
                bind(style,id,path);
            };
            while(count--){
                Move move;
                unsigned id=0,length=0,n=0,cues=0,branches=0;
                check(bool(in>>id>>length>>move.branch>>n>>cues>>branches>>std::quoted(path))
                    &&((id>=25&&id<35)||id==special)&&length&&length<=3600&&
                    move.branch<=length&&n&&n<=32&&cues<=64&&branches<=32);
                attach(id);
                unsigned prev=0;
                move.windows.resize(n);
                for(auto& w:move.windows){
                    check(bool(in>>w.open>>w.close>>w.parameter)&&prev<=w.open&&w.open<w.close&&w.close<=length);
                    if(style==slot)check(w.parameter<techniques.action(id).parameters.size());
                    prev=w.close;
                }
                move.cues.resize(cues);
                for(auto& c:move.cues)check(bool(in>>c.age>>c.bank>>c.id>>c.gain)&&
                    (c.bank==0||c.bank==10001)&&c.age<=length&&c.gain<=255);
                bool linked=false;
                while(branches--){
                    unsigned age=0,cmd=0;
                    check(bool(in>>age>>cmd)&&age<=length&&cmd<=255);
                    linked|=age==move.branch&&(cmd==second-25||cmd==255);
                    // Keep the first matching gate (two-handed 31 has two
                    // different markers for selector 9).
                    move.links.try_emplace(cmd,age);
                }
                if(style!=slot)continue;
                if(id==first){check(linked&&move.branch);chain.branch=move.branch;}
                if(id!=special)for(unsigned j=0;j<10;++j)
                    check(move.links.contains(j)||move.links.contains(255));
                geometry.playerMove(techniques.action(id),0,offset);
                check(moves.emplace(id,std::move(move)).second);
            }
            check(bool(in>>count)&&count<=64);
            while(count--){
                unsigned id=0;
                check(bool(in>>id>>std::quoted(path))&&id<256);
                attach(id);
            }
        }
        unsigned volumes=0;
        check(bool(in>>volumes)&&volumes<=32);
        while(volumes--){
            unsigned style=0,id=0,parameter=0;
            check(bool(in>>style>>id>>parameter)&&style>=2&&style<=4);
            RoadVolume volume;
            volume.read(in);
            check(volume.actor&&volume.radial());
            if(style!=slot)continue;
            check(moves.contains(id)&&parameter<techniques.action(id).parameters.size());
            moves.at(id).volumes.push_back(std::move(volume));
            moves.at(id).payload.push_back(parameter);
        }
        unsigned count=0,style=0,age=0,parameter=0;
        float limit=0;
        check(bool(in>>count>>style>>age>>parameter>>limit)&&count==1&&style==2&&age<3600&&limit>0&&limit<=10000);
        const auto projectile=geometry.playerFlight(in);
        if(style==slot){
            auto& m=moves.at(75);
            check(age>=m.windows.front().open&&age<m.windows.back().close&&parameter<techniques.action(75).parameters.size());
            m.projectile=projectile;m.launch=age;m.parameter=parameter;m.releaseLimit=limit;
        }
        check(moves.size()==11&&!(in>>tag));
        auto link=[&](unsigned i){
            const auto id=sequence.at(i);
            const auto& w=moves.at(id).windows;
            return PlayerChain::Link{id,w.front().open,w.back().close};
        };
        chain.first=link(0);
        chain.second=sequence.size()>1?link(1):chain.first;
        chain.branch=branchAfter(0);
    }
};
}
