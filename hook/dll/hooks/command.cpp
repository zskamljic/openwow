// Command channel: lets tools drive the original client without its GUI.
//
// The game's main thread pumps window messages through user32!PeekMessageA every frame.
// The detour checks (at most every 200 ms) for `ow-cmd.lua` in the working directory
// (the overlay dir); if present, it is read, deleted and executed as Lua with
// FrameScript_Execute on the main thread — the same thing /run does in game.
// tools/orig-lua.sh writes the file atomically.

#include "hooks.hpp"
#include "log.hpp"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

namespace owhook {
namespace {

// FrameScript_Execute(code, chunkName, taint) @ 0x00819210 (cdecl).
// Called by Script_RunScript (glue 0x004DD490, game 0x00510B30) as (code, code, 0).
using FrameScriptExecuteFn = void(__cdecl*)(const char* code, const char* chunkName, int taint);
const auto kFrameScriptExecute = reinterpret_cast<FrameScriptExecuteFn>(0x00819210);
// lua_State* of the FrameScript VM (null until the UI is initialised).
auto* const kLuaState = reinterpret_cast<void* const*>(0x00D3F78C);

// Idle logout: the game logs out with IDLE_MESSAGE when OsGetAsyncTimeMs() minus the last
// input-event time exceeds 30 minutes (FUN_0052AF40). Input handlers (FUN_004943C0 …)
// store the event time at 0x00B499A4. Automation never produces input, so the first
// frame in the world would already be "idle" (the clock counts from boot). We refresh
// it on every poll unless OW_ALLOW_IDLE=1.
using OsGetAsyncTimeMsFn = std::uint32_t(__cdecl*)();
const auto kOsGetAsyncTimeMs = reinterpret_cast<OsGetAsyncTimeMsFn>(0x0086AE20);
auto* const kLastInputTime = reinterpret_cast<volatile std::uint32_t*>(0x00B499A4);
bool s_preventIdle = true;

constexpr const char* kCommandFile = "ow-cmd.lua";
constexpr DWORD kPollIntervalMs = 200;

using PeekMessageAFn = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);
PeekMessageAFn s_peekMessageA = nullptr;
DWORD s_mainThread = 0;
DWORD s_lastPoll = 0;

void pollCommands() {
    if (s_preventIdle) *kLastInputTime = kOsGetAsyncTimeMs();
    if (*kLuaState == nullptr) return;
    std::string code;
    {
        std::ifstream in(kCommandFile, std::ios::binary);
        if (!in) return;
        code.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    std::remove(kCommandFile);
    log::print("command: executing {} bytes of Lua", code.size());
    kFrameScriptExecute(code.c_str(), "openwow-command", 0);
}

BOOL WINAPI peekMessageA(LPMSG msg, HWND hwnd, UINT min, UINT max, UINT remove) {
    if (GetCurrentThreadId() == s_mainThread) {
        const DWORD now = GetTickCount();
        if (now - s_lastPoll >= kPollIntervalMs) {
            s_lastPoll = now;
            pollCommands();
        }
    }
    return s_peekMessageA(msg, hwnd, min, max, remove);
}

} // namespace

// `mainThreadId` is the game's main thread (still suspended while hooks are installed).
bool installCommandHooks(DWORD mainThreadId) {
    s_mainThread = mainThreadId;
    if (const char* env = std::getenv("OW_ALLOW_IDLE"); env && *env == '1') s_preventIdle = false;
    std::remove(kCommandFile); // never run a stale command from a previous session
    LoadLibraryW(L"user32.dll"); // imported by Wow.exe anyway; make sure it is mapped before hooking
    return hooks::attachApi("user32!PeekMessageA", L"user32", "PeekMessageA", &peekMessageA, &s_peekMessageA);
}

} // namespace owhook
