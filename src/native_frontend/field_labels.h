#pragma once
#include <cstdint>
#include <iomanip>
#include <istream>
#include <map>
#include <stdexcept>
#include <string>

namespace radiata::frontend {
// Read the common area prefix of district and journey catalogs. Actor rows
// follow the variable-length list of hidden scenery nodes, not fixed lines.
struct FieldLabels {
    std::map<uint32_t,std::string> names;
    std::map<uint32_t,std::string> components;
    const std::string& component(uint32_t map)const{return components.at(map);}
    void read(std::istream& in,const std::string& component){
        std::string magic,node,graph;
        unsigned maps,actors,music,model;
        float walk,run;
        if(!(in>>magic>>maps>>actors>>music>>std::quoted(node)>>model>>std::quoted(graph)>>walk>>run)
            ||(magic!="RADIATA_FIELDS_V2"&&magic!="RADIATA_FIELDS_V3")||!maps||maps>256)
            throw std::runtime_error("Invalid field name catalog");
        for(unsigned i=0;i<maps;++i){
            unsigned id,hidden;std::string label;
            if(!(in>>id>>std::quoted(label)>>std::quoted(node)>>hidden)||label.empty()||hidden>256)
                throw std::runtime_error("Invalid field label");
            if(!components.emplace(id,component).second)
                throw std::runtime_error("Ambiguous saved field location");
            names.emplace(id,label);
            while(hidden--)if(!(in>>std::quoted(node)))throw std::runtime_error("Missing field cutaway");
        }
    }
    std::string location(uint32_t map)const{
        if(map==163)return "Jack's Room";
        if(auto it=names.find(map);it!=names.end())return it->second;
        return "Map "+std::to_string(map);
    }
};
}
