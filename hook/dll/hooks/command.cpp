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
// (ptrace_scope 1) stops other processes from reading the client's memory. T-0374 adds
// `OWPOKE <addr> <u64>` (set a global), `OWUSE <guid>` (call a game object's use path) and
// `OWCTM <guid> <range>` (start its action-7 walk) so right-clicks can be reproduced without
// driving the pointer. T-0543 adds `OWUNIT <guid> <offset> [count]`: OWPEEK relative to a unit.
// T-0497 adds `OWNAMECOLOR <guid>`: call that unit's name-colour method and print its CImVector.
// T-0356 adds `OWGO <guid> [<offset> <count>]`: the transport's time base (GO+0x200), the last
// time MoTransport_Place used (type handler +0x30) and the world matrix at GO+0x1A8. Its
// `OWGOAT <guid> <time>` calls TransportPath_Evaluate (0x007F82B0) on the handler's path directly,
// so a pose can be sampled at an exact time without waiting for the client's frame clock.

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

// T-0374: the original's game-object right-click path. ObjectManager_FindByGuid (0x004D4DB0)
// reads the low/high guid dwords and a type mask (0x20 = GAMEOBJECT); the file/line arguments
// at the call site are ignored by the function. CGGameObject_C_Use (0x0070F680) is fastcall:
// the object pointer arrives in ECX.
using FindByGuidFn = void*(__cdecl*)(std::uint32_t low, std::uint32_t high, std::uint32_t type, const char* file,
                                     int line);
using GameObjectUseFn = void(__fastcall*)(void* object);
using PlayerGetActiveFn = void*(__cdecl*)();
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes" // thiscall on a free function typedef: the client's calling convention
using ClickToGameObjectFn = bool(__thiscall*)(void* self, const std::uint64_t* guid, float range);
// CGUnit_C::GetNameColor (0x00718AC0), reached through vtable +0x78. The one stack argument is a CImVector out.
using GetNameColorFn = void(__thiscall*)(void* self, std::uint32_t* out);
#pragma GCC diagnostic pop
const auto kFindByGuid = reinterpret_cast<FindByGuidFn>(0x004D4DB0);
const auto kGameObjectUse = reinterpret_cast<GameObjectUseFn>(0x0070F680);
const auto kPlayerGetActive = reinterpret_cast<PlayerGetActiveFn>(0x004038F0);
const auto kClickToGameObject = reinterpret_cast<ClickToGameObjectFn>(0x0072B730);
const auto kGetNameColor = reinterpret_cast<GetNameColorFn>(0x00718AC0);
// TransportPath_Evaluate @ 0x007F82B0 (thiscall): time, stop window, out map/anim/xyz/facing/segment/roll/pitch, flag.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes"
using TransportPathEvaluateFn = void(__thiscall*)(void*, std::uint32_t, std::int32_t, std::int32_t*, std::int32_t*,
                                                  float*, float*, std::uint32_t*, float*, float*, std::int32_t);
#pragma GCC diagnostic pop
const auto kTransportPathEvaluate = reinterpret_cast<TransportPathEvaluateFn>(0x007F82B0);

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
constexpr std::string_view kPokeMarker = "OWPOKE ";
constexpr std::string_view kUseMarker = "OWUSE ";
constexpr std::string_view kWalkMarker = "OWCTM ";
constexpr std::string_view kUnitPeekMarker = "OWUNIT ";
constexpr std::string_view kNameColorMarker = "OWNAMECOLOR ";
constexpr std::string_view kGameObjectPeekMarker = "OWGO ";
constexpr std::string_view kGameObjectAtMarker = "OWGOAT ";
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

// "OWPEEK <address> [count]": address in any strtoul base (0x… for hex), count in dwords.
void peek(std::string_view args) {
    const std::string text(args);
    char* rest = nullptr;
    const std::uintptr_t address = std::strtoul(text.c_str(), &rest, 0);
    unsigned long count = std::strtoul(rest, nullptr, 0);
    if (count == 0) count = 1;
    if (count > kMaxPeekDwords || !hooks::readableMemory(address, count * 4)) {
        appendResult(std::format("ERROR: cannot read {} dwords at {:#010x}", count, address));
        return;
    }
    // One open around the loop: appendResult opens (and flushes) the file per line, which made
    // a 1024-dword peek do the work 1024 times.
    std::ofstream out(kResultFile, std::ios::binary | std::ios::app);
    if (!out) return;
    for (unsigned long i = 0; i < count; ++i) {
        const std::uintptr_t at = address + i * 4;
        std::uint32_t raw = 0;
        std::memcpy(&raw, reinterpret_cast<const void*>(at), sizeof raw);
        out << std::format("{:#010x}\t{:08x}\t{}", at, raw, std::bit_cast<float>(raw)) << '\n';
    }
}

// T-0543 test tooling: "OWUNIT <guid> <offset> [count]" peeks `count` dwords at `offset` into the unit with this
// GUID (ObjectManager_FindByGuid, type mask 8), so a script can sample a unit's fields every frame.
void peekUnit(std::string_view args) {
    const std::string text(args);
    char* rest = nullptr;
    const std::uint64_t guid = std::strtoull(text.c_str(), &rest, 0);
    if (rest == text.c_str()) {
        appendResult("ERROR: OWUNIT needs a numeric guid");
        return;
    }
    const std::uintptr_t offset = std::strtoul(rest, &rest, 0);
    void* unit = kFindByGuid(static_cast<std::uint32_t>(guid), static_cast<std::uint32_t>(guid >> 32), 8,
                             ".\\Unit_C.cpp", 0x4C74);
    if (unit == nullptr) {
        appendResult(std::format("ERROR: unit {:#018x} not found", guid));
        return;
    }
    peek(std::format("{} {}", reinterpret_cast<std::uintptr_t>(unit) + offset, rest));
}

// T-0497 test tooling: "OWNAMECOLOR <guid>" calls the original unit's name-colour method (vtable +0x78,
// 0x00718AC0 -> 0x00521BF0 with its name flag 1) and prints the CImVector dword it writes. Nameplate
// FontStrings read white in 3.3.5, so this is the only live observation of the party/friend colours.
void nameColor(std::string_view args) {
    const std::string text(args);
    char* rest = nullptr;
    const std::uint64_t guid = std::strtoull(text.c_str(), &rest, 0);
    if (rest == text.c_str()) {
        appendResult("ERROR: OWNAMECOLOR needs a numeric guid");
        return;
    }
    void* unit = kFindByGuid(static_cast<std::uint32_t>(guid), static_cast<std::uint32_t>(guid >> 32), 8,
                             ".\\Unit_C.cpp", 0x4C74);
    if (unit == nullptr) {
        appendResult(std::format("ERROR: unit {:#018x} not found", guid));
        return;
    }
    std::uint32_t color = 0;
    kGetNameColor(unit, &color);
    appendResult(std::format("namecolor\t{:#018x}\targb={:08x}\tr={}\tg={}\tb={}\ta={}", guid, color,
                             (color >> 16) & 0xFFU, (color >> 8) & 0xFFU, color & 0xFFU, (color >> 24) & 0xFFU));
}

// T-0356 test tooling: "OWGO <guid> [<offset> <count>]" reads a game object the same way OWUNIT reads
// a unit (ObjectManager_FindByGuid, type mask 0x20). Every read reports the clock a transport pose is
// evaluated at: GO+0x200 is the time base the constructor stored (create time - receive time), and the
// type handler's +0x30 is the exact `GO+0x200 + now` MoTransport_Place (0x007134A0) used on its last
// frame. With no range, dump the 16 dwords of the world matrix at GO+0x1A8 (translation at +0x30..+0x38).
void peekGameObject(std::string_view args) {
    const std::string text(args);
    char* rest = nullptr;
    const std::uint64_t guid = std::strtoull(text.c_str(), &rest, 0);
    if (rest == text.c_str()) {
        appendResult("ERROR: OWGO needs a numeric guid");
        return;
    }
    void* object = kFindByGuid(static_cast<std::uint32_t>(guid), static_cast<std::uint32_t>(guid >> 32), 0x20,
                               ".\\GameObject_C.cpp", 0x75c);
    const auto address = reinterpret_cast<std::uintptr_t>(object);
    if (object == nullptr || !hooks::readableMemory(address, 0x204)) {
        appendResult(std::format("ERROR: game object {:#018x} not found", guid));
        return;
    }
    std::uint32_t base = 0;
    std::memcpy(&base, reinterpret_cast<const void*>(address + 0x200), sizeof base);
    std::uint32_t handler = 0, used = 0xffffffff;
    std::memcpy(&handler, reinterpret_cast<const void*>(address + 0x1a0), sizeof handler);
    if (hooks::readableMemory(handler, 0x34)) {
        std::memcpy(&used, reinterpret_cast<const void*>(handler + 0x30), sizeof used);
    }
    const auto now = kOsGetAsyncTimeMs();
    appendResult(std::format("go\t{:#018x}\tptr={:#010x}\thandler={:#010x}\tnow={}\tbase={}\ttime={}\tused={}", guid,
                             address, handler, now, static_cast<std::int32_t>(base),
                             static_cast<std::int32_t>(base + now), static_cast<std::int32_t>(used)));
    char* at = rest;
    const std::uintptr_t offset = std::strtoul(at, &at, 0);
    if (at == rest) {
        peek(std::format("{} 16", address + 0x1a8));
    } else {
        peek(std::format("{} {}", address + offset, at));
    }
}

// T-0356 test tooling: `OWGOAT <guid> <time>` samples the original client's TransportPath at an exact
// time. The type handler embeds the path at +0x40 (0x007134F6: LEA ECX,[EDI+0x40]); calling
// TransportPath_Evaluate directly avoids both the frame clock and the on-another-map early return in
// MoTransport_Place. map=0 only feeds the stoppable-transport pause, which the paths sampled here
// do not use.
void gameObjectPoseAt(std::string_view args) {
    const std::string text(args);
    char* rest = nullptr;
    const std::uint64_t guid = std::strtoull(text.c_str(), &rest, 0);
    if (rest == text.c_str()) {
        appendResult("ERROR: OWGOAT needs a numeric guid");
        return;
    }
    const std::uint32_t time = std::strtoul(rest, &rest, 0);
    if (rest == text.c_str()) {
        appendResult("ERROR: OWGOAT needs a time");
        return;
    }
    void* object = kFindByGuid(static_cast<std::uint32_t>(guid), static_cast<std::uint32_t>(guid >> 32), 0x20,
                               ".\\GameObject_C.cpp", 0x75c);
    const auto address = reinterpret_cast<std::uintptr_t>(object);
    if (object == nullptr || !hooks::readableMemory(address, 0x204)) {
        appendResult(std::format("ERROR: game object {:#018x} not found", guid));
        return;
    }
    std::uint32_t handler = 0, period = 0;
    std::memcpy(&handler, reinterpret_cast<const void*>(address + 0x1a0), sizeof handler);
    const auto path = handler + 0x40;
    if (!hooks::readableMemory(path, 0x3e)) return;
    std::memcpy(&period, reinterpret_cast<const void*>(path + 0x2c), sizeof period);
    std::int32_t map = 0, anim = 0;
    float xyz[3] = {0.0f, 0.0f, 0.0f}, facing = 0.0f, pitch = 0.0f, roll = 0.0f;
    std::uint32_t segment = 0;
    // The ninth argument is the x rotation (roll), the tenth the y rotation (pitch): MoTransport_Place turns by them
    // through 0x004C3300 and 0x004C3340 (T-0360; before it these two were printed under each other's names).
    kTransportPathEvaluate(reinterpret_cast<void*>(path), time, 0, &map, &anim, xyz, &facing, &segment, &roll, &pitch,
                           0); // this = handler+0x40, by 0x007134F6
    appendResult(std::format("goat\t{:#018x}\tt={}\tmap={}\tanim={}\tx={:.4f}\ty={:.4f}\tz={:.4f}\t"
                             "facing={:.6f}\tseg={}\tpitch={:.4f}\troll={:.4f}\tperiod={}",
                             guid, time, map, anim, xyz[0], xyz[1], xyz[2], facing, segment, pitch, roll, period));
}

// T-0374 test tooling: set a 64-bit global such as g_mouseoverGuid (0x00BD07A0) so a script can call
// InteractUnit("mouseover") on a game object without driving the pointer.
void poke(std::string_view args) {
    const std::string text(args);
    char* rest = nullptr;
    const std::uintptr_t address = std::strtoul(text.c_str(), &rest, 0);
    const std::uint64_t value = std::strtoull(rest, nullptr, 0);
    if (!hooks::readableMemory(address, sizeof value)) {
        appendResult(std::format("ERROR: cannot write 8 bytes at {:#010x}", address));
        return;
    }
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof value);
    appendResult(std::format("poked {:#010x} = {:#018x}", address, value));
}

// T-0374 test tooling: call CGGameObject_C_Use on the object with this GUID, exactly where the
// client's right-click/click-to-move arrival path calls it. This avoids GUI picking; the
// pointer is left alone.
void useGameObject(std::string_view args) {
    const std::string text(args);
    char* rest = nullptr;
    const std::uint64_t guid = std::strtoull(text.c_str(), &rest, 0);
    if (rest == text.c_str()) {
        appendResult("ERROR: OWUSE needs a numeric guid");
        return;
    }
    void* object = kFindByGuid(static_cast<std::uint32_t>(guid), static_cast<std::uint32_t>(guid >> 32), 0x20,
                               ".\\Unit_C.cpp", 0x4C74);
    if (object == nullptr) {
        appendResult(std::format("ERROR: game object {:#018x} not found", guid));
        return;
    }
    kGameObjectUse(object);
    appendResult(std::format("used {:#018x}", guid));
}

// T-0374 test tooling: start the original's action-7 walk to a game object directly, bypassing
// the use-range check. The player pointer is ECX; guid and range are stack arguments.
void walkToGameObject(std::string_view args) {
    const std::string text(args);
    char* rest = nullptr;
    const std::uint64_t guid = std::strtoull(text.c_str(), &rest, 0);
    if (rest == text.c_str()) {
        appendResult("ERROR: OWCTM needs a numeric guid");
        return;
    }
    const float range = std::strtof(rest, &rest);
    void* player = kPlayerGetActive();
    if (player == nullptr) {
        appendResult("ERROR: no active player");
        return;
    }
    const bool started = kClickToGameObject(player, &guid, range);
    appendResult(std::format("walk {} range {} -> {}", guid, range, started));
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
    if (line.starts_with(kPokeMarker)) {
        poke(line.substr(kPokeMarker.size()));
        return;
    }
    if (line.starts_with(kUseMarker)) {
        useGameObject(line.substr(kUseMarker.size()));
        return;
    }
    if (line.starts_with(kUnitPeekMarker)) {
        peekUnit(line.substr(kUnitPeekMarker.size()));
        return;
    }
    if (line.starts_with(kNameColorMarker)) {
        nameColor(line.substr(kNameColorMarker.size()));
        return;
    }
    if (line.starts_with(kGameObjectPeekMarker)) {
        peekGameObject(line.substr(kGameObjectPeekMarker.size()));
        return;
    }
    if (line.starts_with(kGameObjectAtMarker)) {
        gameObjectPoseAt(line.substr(kGameObjectAtMarker.size()));
        return;
    }
    if (line.starts_with(kWalkMarker)) {
        walkToGameObject(line.substr(kWalkMarker.size()));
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
