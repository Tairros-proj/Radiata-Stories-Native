#pragma once
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace radiata::frontend {
// Owned by the application, not any one instance of the title menu.
// Both calls run on the menu thread. Only the worker touches the network.
class ReleaseCheck {
public:
    static constexpr std::string_view current="preview-2026.12.28.1";
    void start()noexcept;
    std::optional<std::string> poll()noexcept;
    static std::wstring page(std::string_view tag);
private:
    struct State;
    std::shared_ptr<State> state_;
    friend struct ReleaseCheckTest;
    void start(std::string_view installed,std::string(*fetch)())noexcept;
    static std::optional<std::string> evaluate(std::string_view installed,std::string_view json)noexcept;
};
}
