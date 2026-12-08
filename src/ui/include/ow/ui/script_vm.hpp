#pragma once
/// @file script_vm.hpp
/// The Lua state a UI runs in: stock Lua 5.1 plus the client's additions (third_party/lua51 ow_*.c),
/// its base globals (setglobal, seterrorhandler, debugstack, ...; orig table 0x00A443A8) and the
/// compat shim.

#include <cstddef>
#include <deque>
#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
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

    /// While an add-on's files load (orig: 0x005F80B0 around FrameXML_LoadToc): every chunk run() runs gets the
    /// add-on's name and its own table as `...` (FrameScript_RunBuffer 0x00818E50's add-on argument), and starts
    /// in the add-on's taint (`taintName`, empty for a secure add-on) where a script otherwise starts secure.
    /// LoadAddOn from inside a load nests; endAddOn returns to the one before.
    void beginAddOn(std::string_view name, std::string_view taintName);
    void endAddOn();

    /// lua_pcall with the client's error path: a failure is recorded in errors() and handed to the
    /// handler Lua installed with seterrorhandler (orig: the securecall error handler, 0x00819730).
    /// The function and its `nargs` arguments are on the stack; `nresults` values replace them on
    /// success, nothing on failure.
    bool call(int nargs, int nresults);

    /// The last kKeptErrors Lua errors, oldest first ("chunk:line: message"). The client keeps none in
    /// C (0x00819730 only hands the message to the Lua handler); this is for the caller and the log,
    /// bounded because a script that fails every frame would otherwise grow it for the session (T-0400).
    [[nodiscard]] const std::deque<std::string>& errors() const noexcept { return m_shared->errors; }
    /// Every Lua error recorded so far, including those errors() no longer keeps.
    [[nodiscard]] std::size_t errorCount() const noexcept { return m_shared->errorCount; }

    static constexpr std::size_t kKeptErrors = 64;

    /// What the Lua callbacks reach through an upvalue, so it stays put when the ScriptVm moves
    /// (public only for those callbacks).
    struct Shared {
        std::deque<std::string> errors;
        std::size_t errorCount = 0;
        void record(std::string message);
    };

private:
    ScriptVm() = default;

    struct Closer {
        void operator()(lua_State* L) const noexcept;
    };
    // Declared before the state: Lua's callbacks point into it, so it is destroyed after lua_close.
    std::unique_ptr<Shared> m_shared;
    std::unique_ptr<lua_State, Closer> m_state;
    struct AddOnScope {
        std::string name;
        int table = 0; // a registry reference
        int taint = 0;
    };
    std::vector<AddOnScope> m_addOns; // the add-ons loading, innermost last
};

/// Logs the Lua errors a ScriptVm recorded since the last drain, each distinct message once: a
/// script failing every frame is logged the first time only (FrameXML's ScriptErrorsFrame counts
/// such repeats instead of showing them again).
class ScriptErrorLog {
public:
    /// Logs the new errors as warnings, "<prefix>: lua: <message>".
    void drain(const ScriptVm& vm, std::string_view prefix);

private:
    static constexpr std::size_t kMaxSeen = 256; // forgotten all at once when full; a repeat is then logged again
    std::size_t m_drained = 0;
    std::unordered_set<std::string> m_seen;
};

} // namespace ow::ui
