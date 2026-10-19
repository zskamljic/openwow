#pragma once
/// @file script_vm.hpp
/// The Lua state a UI runs in: stock Lua 5.1 plus the client's additions (third_party/lua51 ow_*.c),
/// its base globals (setglobal, seterrorhandler, debugstack, ...; orig table 0x00A443A8) and the
/// compat shim.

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

    /// lua_pcall with the client's error path: a failure is recorded in errors() and handed to the
    /// handler Lua installed with seterrorhandler (orig: the securecall error handler, 0x00819730).
    /// The function and its `nargs` arguments are on the stack; `nresults` values replace them on
    /// success, nothing on failure.
    bool call(int nargs, int nresults);

    /// Lua errors so far, oldest first ("chunk:line: message").
    [[nodiscard]] const std::vector<std::string>& errors() const noexcept { return m_shared->errors; }

private:
    ScriptVm() = default;

    struct Closer {
        void operator()(lua_State* L) const noexcept;
    };
    /// What the Lua callbacks reach through an upvalue, so it stays put when the ScriptVm moves.
    struct Shared {
        std::vector<std::string> errors;
    };
    // Declared before the state: Lua's callbacks point into it, so it is destroyed after lua_close.
    std::unique_ptr<Shared> m_shared;
    std::unique_ptr<lua_State, Closer> m_state;
};

} // namespace ow::ui
