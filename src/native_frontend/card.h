#pragma once
#include "scene.h"
#include <filesystem>
#include <string>

namespace radiata::frontend {
// Authored 2D startup cards are independent of the 3D scene clock and music.
// This small native handler is data-driven, not a special shader for a logo.
class StartupCard {
public:
    explicit StartupCard(const std::filesystem::path& file);
    void reset();
    void advance(double ticks,bool skip);
    bool finished()const{return tick>=end;}
    float opacity()const;
    const std::string& texture()const{return id;}
    const scene::Vec4& bounds()const{return rect;}
    double elapsed()const{return tick;}
private:
    std::string id;scene::Vec4 rect{};
    double fadeIn=0,hold=0,fadeOut=0,tick=0,outAt=0,end=0;
};
}
