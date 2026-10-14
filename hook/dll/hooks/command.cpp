// Command channel: lets tools drive the original client without its GUI.
//
// The game's main thread pumps window messages through user32!PeekMessageA every frame.
// The detour checks (at most every 200 ms) for `ow-cmd.lua` in the working directory
// (the overlay dir); if present, it is read, deleted and executed as Lua with
// FrameScript_Execute on the main thread — the same thing /run does in game.
// tools/orig-lua.sh writes the file atomically.
//
// Results come back over a console-command bridge rather than by registering a new Lua
// C function: `ConsoleExec` is a console command the client already exposes to Lua
// (`Script_ConsoleExec` @ 0x00608270 pushes its argument and calls ConsoleExec), so Lua
// code can hand us a string with `ConsoleExec("OWRES " .. tostring(v))`. We detour
// ConsoleExec (FUN_007658A0), and any line starting with the marker is appended to
// `ow-result.txt` and *not* passed on — swallowing it keeps the console from printing an
// "unknown command" error to the chat frame. Registering a native function instead would
// mean locating lua_pushcclosure/lua_setfield, which is not needed for this (see
// docs/re/hook.md for how the client's own registration table is laid out).
//
// The same bridge reads memory: `ConsoleExec("OWPEEK 0xD25220 16")` appends 16 dwords from
// that address to `ow-result.txt`, one per line as `address hex float`. It is how static RE
// gets checked against live values (e.g. shader constants) without a debugger: Yama
// (ptrace_scope 1) stops other processes from reading the client's memory.

#include "hooks.hpp"
#include "log.hpp"

#include <windows.h>

#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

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
constexpr const char* kResultFile = "ow-result.txt";
// Marker a Lua snippet uses to hand a string back to the shell. Kept in sync with
// tools/orig-lua.sh, which wraps the snippet and defines the OwPrint() helper.
constexpr std::string_view kResultMarker = "OWRES ";
constexpr std::string_view kPeekMarker = "OWPEEK ";
constexpr unsigned long kMaxPeekDwords = 1024;
constexpr DWORD kPollIntervalMs = 200;

using PeekMessageAFn = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);
PeekMessageAFn s_peekMessageA = nullptr;
DWORD s_mainThread = 0;
DWORD s_lastPoll = 0;

// ConsoleExec(const char* command) @ 0x007658A0 (cdecl). Reached from Lua through
// Script_ConsoleExec (0x00608270).
using ConsoleExecFn = void(__cdecl*)(const char* command);
ConsoleExecFn s_consoleExec = nullptr;

void appendResult(std::string_view body) {
    if (std::ofstream out(kResultFile, std::ios::binary | std::ios::app); out) out << body << '\n';
}

// True if [address, address + size) lies in committed, readable pages.
bool readable(std::uintptr_t address, std::size_t size) {
    constexpr DWORD kReadable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                                PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    const std::uintptr_t end = address + size;
    while (address < end) {
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof info) == 0) return false;
        if (info.State != MEM_COMMIT || (info.Protect & kReadable) == 0 || (info.Protect & PAGE_GUARD) != 0)
            return false;
        address = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
    }
    return true;
}

// "OWPEEK <address> [count]": address in any strtoul base (0x… for hex), count in dwords.
void peek(std::string_view args) {
    const std::string text(args);
    char* rest = nullptr;
    const std::uintptr_t address = std::strtoul(text.c_str(), &rest, 0);
    unsigned long count = std::strtoul(rest, nullptr, 0);
    if (count == 0) count = 1;
    if (count > kMaxPeekDwords || !readable(address, count * 4)) {
        appendResult(std::format("ERROR: cannot read {} dwords at {:#010x}", count, address));
        return;
    }
    for (unsigned long i = 0; i < count; ++i) {
        const std::uintptr_t at = address + i * 4;
        std::uint32_t raw = 0;
        std::memcpy(&raw, reinterpret_cast<const void*>(at), sizeof raw);
        appendResult(std::format("{:#010x}\t{:08x}\t{}", at, raw, std::bit_cast<float>(raw)));
    }
}

void __cdecl consoleExec(const char* command) {
    if (command == nullptr) {
        s_consoleExec(command);
        return;
    }
    const std::string_view line(command);
    if (line.starts_with(kResultMarker)) {
        const std::string_view body = line.substr(kResultMarker.size());
        appendResult(body);
        log::print("command: result {}", body);
        return; // swallowed: the client would report an unknown console command
    }
    if (line.starts_with(kPeekMarker)) {
        peek(line.substr(kPeekMarker.size()));
        return;
    }
    s_consoleExec(command);
}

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
    std::remove(kResultFile); // never report a result from a previous command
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
    std::remove(kResultFile);  // never report a stale result
    if (!hooks::attach("ConsoleExec", 0x007658A0, &consoleExec, &s_consoleExec)) return false;
    LoadLibraryW(L"user32.dll"); // imported by Wow.exe anyway; make sure it is mapped before hooking
    return hooks::attachApi("user32!PeekMessageA", L"user32", "PeekMessageA", &peekMessageA, &s_peekMessageA);
}

} // namespace owhook
