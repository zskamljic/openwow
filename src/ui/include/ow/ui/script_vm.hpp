#pragma once
/// @file script_vm.hpp
/// The Lua state a UI runs in: stock Lua 5.1 plus the client's additions (third_party/lua51 ow_*.c).

#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

struct lua_State;

namespace ow::ui {

class ScriptVm {
public:
    /// A fresh state with the standard libraries, the client's C additions and its Lua shim.
    [[nodiscard]] static std::expected<ScriptVm, std::string> create();

    [[nodiscard]] lua_State* state() const noexcept { return m_state.get(); }

    /// Compile and run a chunk inside the taint bracket every frame script gets (as the client's
    /// FrameScript_Execute does). On failure the message is kept in errors() and false returned.
    bool run(std::string_view code, std::string_view chunkName);

    /// Lua errors so far, oldest first ("chunk:line: message").
    [[nodiscard]] const std::vector<std::string>& errors() const noexcept { return m_errors; }

private:
    ScriptVm() = default;

    struct Closer {
        void operator()(lua_State* L) const noexcept;
    };
    std::unique_ptr<lua_State, Closer> m_state;
    std::vector<std::string> m_errors;
};

} // namespace ow::ui
