#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <istream>
#include <map>
#include <stdexcept>
#include <string>

namespace radiata::frontend {
// Offline model data, not guest memory. Selector3a reads the RCAD+0a nibble
// at bits6..9 (286fc0); its gameplay name is not assumed. The script setter
// can change it, so this catalog seeds a separate live battle property.
class CombatActorProperties {
public:
    explicit CombatActorProperties(std::istream& input){load(input);}
    explicit CombatActorProperties(const std::filesystem::path& path){
        if(std::filesystem::file_size(path)>256*1024)throw std::runtime_error("Combat actor properties exceed budget");
        std::ifstream input(path);load(input);
    }
    uint8_t reactionClass(uint32_t actor,uint32_t model)const{
        const auto found=values_.find({actor,model});
        if(found==values_.end())throw std::runtime_error("Missing combat actor/model reaction property");
        return found->second;
    }
private:
    std::map<std::pair<uint32_t,uint32_t>,uint8_t> values_;
    static uint32_t number(std::istream& input,uint32_t maximum){
        uint64_t value=0;input>>std::ws;
        if(input.peek()=='-'||!(input>>value)||value>maximum)throw std::runtime_error("Invalid combat actor property integer");
        return uint32_t(value);
    }
    void load(std::istream& input){
        std::string signature;input>>signature;
        if(signature!="RADIATA_COMBAT_ACTOR_PROPERTIES_V1")throw std::runtime_error("Invalid combat actor property catalog");
        const auto count=number(input,4096);
        if(!count)throw std::runtime_error("Empty combat actor property catalog");
        for(uint32_t i=0;i<count;++i){
            const auto actor=number(input,65535),model=number(input,255),value=number(input,15);
            if(!actor||!model||!values_.emplace(std::pair{actor,model},uint8_t(value)).second)
                throw std::runtime_error("Invalid/duplicate combat actor property owner");
        }
        input>>std::ws;if(!input.eof())throw std::runtime_error("Trailing combat actor property data");
    }
};
}
