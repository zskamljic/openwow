// openwow_hook.dll: instrumentation injected into the original Wow.exe by owlaunch.
// DllMain does nothing but bookkeeping; owlaunch calls OwHookInit from a remote thread
// after LoadLibrary returns and before the game's main thread is resumed.

#include "hooks.hpp"
#include "log.hpp"
#include "module_check.hpp"

#include <windows.h>

#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace owhook {
bool installFileIoHooks();
bool installPacketHooks();
bool installCaptureHooks();
bool installMovementHooks();
bool installTrajectoryHooks();
bool installLightingHooks();
bool installDetailHooks();
bool installAnimHooks();
bool installCommandHooks(DWORD mainThreadId);
} // namespace owhook

namespace {

// Hook groups installed at startup. Each returns false on failure. A group can be
// skipped with OW_HOOK_DISABLE=name[,name...] (e.g. to bisect a misbehaving hook).
struct Installer {
    const char* name;
    bool (*install)();
};
constexpr Installer kInstallers[] = {
    {"file_io", owhook::installFileIoHooks},        {"packets", owhook::installPacketHooks},
    {"capture", owhook::installCaptureHooks},       {"movement", owhook::installMovementHooks},
    {"trajectory", owhook::installTrajectoryHooks}, {"lighting", owhook::installLightingHooks},
    {"detail", owhook::installDetailHooks},         {"anim", owhook::installAnimHooks},
};

bool disabled(const char* name) {
    const char* env = std::getenv("OW_HOOK_DISABLE");
    if (!env) return false;
    std::string_view list(env), want(name);
    while (!list.empty()) {
        const auto comma = list.find(',');
        if (list.substr(0, comma) == want) return true;
        if (comma == std::string_view::npos) break;
        list.remove_prefix(comma + 1);
    }
    return false;
}

// OW_FRAMEXML_DEBUG=<n>: start with the client's FrameXML debug level at n, so Logs/FrameXML.log also
// lists every file, virtual frame and frame of the GlueXML load (the in-game FrameXML_Debug(n) comes
// too late for that). The level lives at 0x00D3F6BC (read by FrameXML_GetDebugLevel 0x008125D0).
void applyFrameXmlDebug() {
    const char* env = std::getenv("OW_FRAMEXML_DEBUG");
    if (env == nullptr || *env == '\0') return;
    constexpr std::uintptr_t kFrameXmlDebugLevel = 0x00D3F6BC;
    const std::string_view text(env);
    int level = 0;
    if (std::from_chars(text.data(), text.data() + text.size(), level).ec != std::errc{}) {
        owhook::log::print("OW_FRAMEXML_DEBUG={} is not a number, ignored", text);
        return;
    }
    *reinterpret_cast<volatile int*>(kFrameXmlDebugLevel) = level;
    owhook::log::print("FrameXML debug level set to {}", level);
}

} // namespace

// `param` carries the game's main thread id (still suspended). Returns 0 on success;
// any other value makes owlaunch abort the game.
extern "C" __declspec(dllexport) DWORD WINAPI OwHookInit(void* param) {
    const auto mainThreadId = static_cast<DWORD>(reinterpret_cast<std::uintptr_t>(param));
    using namespace owhook;
    if (!log::open()) return 1;
    log::print("openwow hook loaded");
    if (!verifyHostModule()) return 2;
    if (!hooks::initialize()) return 3;
    for (const auto& installer : kInstallers) {
        if (disabled(installer.name)) {
            log::print("hook group {} disabled by OW_HOOK_DISABLE", installer.name);
            continue;
        }
        if (!installer.install()) return 4;
    }
    if (!disabled("command") && !installCommandHooks(mainThreadId)) return 4;
    if (!hooks::enableAll()) return 5;
    applyFrameXmlDebug();
    log::print("init complete, resuming game");
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(instance);
    return TRUE;
}
