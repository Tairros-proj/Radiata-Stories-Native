#pragma once
#include "gamepad.h"
#include <memory>
#include <vector>

namespace radiata::frontend {
struct GamepadDevice {uint32_t id=0;std::string name;GamepadType type=GamepadType::Other;};
// Main-thread SDL3 gamepad-only service. Owns no window/audio/keyboard/mouse.
// The caller supplies its actual native-window foreground state every sample.
// Keep a single service for the whole game, not one per menu or movie.
class GamepadService {
public:
    explicit GamepadService(GamepadConfig={});
    ~GamepadService();
    GamepadService(const GamepadService&)=delete;
    GamepadService& operator=(const GamepadService&)=delete;
    GamepadFrame sample(bool focused);
    bool available()const;
    const std::string& error()const;
    const std::vector<GamepadDevice>& devices()const;
    // Optional future device-selection UI. Automatic selection otherwise keeps
    // the current device until disconnect; newly added pads cannot steal it.
    bool select(uint32_t id);
private:
    struct Impl;std::unique_ptr<Impl> impl_;
};
}
