#pragma once
#include "asset_profiles.h"
#include "field_save.h"
#include "../native_renderer/texture_assets.h"
#include <cmath>
#include <format>
#include <fstream>
#include <iomanip>
#include <stdexcept>

namespace radiata::frontend {
// A form changes the rig and worn armor, not the party slot. XP, wounds,
// learned actions and relations always remain on the original actor.
class PartyForms {
    static void check(bool ok){if(!ok)throw std::runtime_error("Invalid party form");}
public:
    struct Form {
        unsigned actor,weapon,inhibit,dawn,dusk,dayModel,dayArmor,model,armor,slot,face;
        std::string name,hurtNode;
        float radius;
        std::array<float,3> center{};
        unsigned victory;
        std::vector<std::pair<unsigned,unsigned>> jumps;
        std::filesystem::path pack()const{
            return std::format("Combat/Forms/{:04}/{:02}",actor,model);
        }
        gpu::TextureHandle portrait(const AssetProfiles& assets)const{
            gpu::TextureAssets images(assets.resolve("Config/party-form-portraits.txt").path,
                [&](const auto& path){
                    auto file=assets.resolve(path);
                    return gpu::TextureAssets::File{file.path,file.original};
                },gpu::TextureAssets::Storage::Streamed);
            auto image=images.find("portrait-"+std::to_string(face));
            check(bool(image));
            return image;
        }
        // 2e5734..2e5948: while inhibited retain the stored appearance,
        // even if game time advances across one of the two boundaries.
        unsigned journal()const{return 0x5a020000u|actor;}
        bool blocked(const FieldProgress& state)const{
            const auto it=state.counters.find(FieldProgress::storyKey(inhibit));
            return it!=state.counters.end()&&it->second;
        }
        bool active(const FieldProgress& state)const{
            if(blocked(state)){
                const auto it=state.counters.find(journal());
                return it!=state.counters.end()&&it->second==model;
            }
            const auto hour=unsigned(state.clock[1]);
            return hour<dawn||hour>=dusk;
        }
    };
private:
    std::map<unsigned,Form> rows_;
public:
    explicit PartyForms(const AssetProfiles& assets){
        std::ifstream in(assets.resolve("Config/party-forms.txt").path);
        unsigned n;
        std::string tag;
        check(bool(in>>tag>>n)&&tag=="RADIATA_PARTY_FORMS_V1"&&n<=304);
        while(n--){
            Form f{};
            check(bool(in>>f.actor>>f.weapon>>f.inhibit>>f.dawn>>f.dusk>>f.dayModel>>f.dayArmor
                    >>f.model>>f.armor>>f.slot>>f.face>>std::quoted(f.name)>>std::quoted(f.hurtNode)>>f.radius)
                    &&f.actor>1&&f.actor<=304&&f.weapon<1024&&f.inhibit<65536&&f.dawn<f.dusk&&f.dusk<24
                    &&f.dayModel!=f.model&&f.model&&f.model<100&&f.dayArmor<1024&&f.armor<1024
                    &&f.slot&&f.slot<256&&f.face&&!f.name.empty()&&!f.hurtNode.empty()&&f.radius>0&&f.radius<=1024);
            for(auto& v:f.center)check(bool(in>>v)&&std::isfinite(v)&&std::abs(v)<10000);
            unsigned k,last=0;
            check(bool(in>>f.victory>>k)&&f.victory<=255&&k&&k<32);
            f.jumps.resize(k);
            for(auto& [from,to]:f.jumps){
                check(bool(in>>from>>to)&&from>last&&from<=65535&&to!=from);
                last=to;
            }
            check(last<f.jumps.back().first&&rows_.emplace(f.actor,std::move(f)).second);
        }
        check(!(in>>tag));
    }
    bool has(unsigned actor)const{return rows_.contains(actor);}
    const Form* selected(const FieldSave& save,unsigned id)const{
        const auto row=rows_.find(id);
        const auto& party=save.companions;
        return row!=rows_.end()&&std::find(party.begin(),party.end(),id)!=party.end()&&
            row->second.active(save.progress)?&row->second:nullptr;
    }
    std::map<unsigned,unsigned> models(const FieldSave& save)const{
        std::map<unsigned,unsigned> result;
        for(auto id:save.companions)if(auto f=selected(save,id))result.emplace(id,f->model);
        return result;
    }
    void remember(FieldProgress& state,const std::vector<uint32_t>& party)const{
        for(auto& [id,f]:rows_){
            if(f.blocked(state)||std::find(party.begin(),party.end(),id)==party.end())continue;
            if(f.active(state))state.counters[f.journal()]=f.model;
            else state.counters.erase(f.journal());
        }
    }
};
}
