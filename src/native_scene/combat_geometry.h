#pragma once
#include <cstdint>
#include <filesystem>
#include <map>

namespace radiata::scene {
struct CombatGeometry {
    float targetRadius=0;
    uint32_t movementPolicy=0;
};
// Converted per-model collision data. A targeting radius is not an attack
// contact primitive; callers must not use it as proof that a sword hit.
class CombatGeometryCatalog {
public:
    explicit CombatGeometryCatalog(const std::filesystem::path&);
    const CombatGeometry& geometry(uint32_t actor,uint32_t model)const;
    size_t size()const{return entries_.size();}
private:
    std::map<std::pair<uint32_t,uint32_t>,CombatGeometry> entries_;
};
}
