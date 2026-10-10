// openwow_hook.dll: instrumentation injected into the original Wow.exe by owlaunch.
// DllMain does nothing but bookkeeping; owlaunch calls OwHookInit from a remote thread
// after LoadLibrary returns and before the game's main thread is resumed.

#include "hooks.hpp"
#include "log.hpp"
#include "module_check.hpp"

#include <windows.h>

#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace owhook {
bool installFileIoHooks();
bool installPacketHooks();
bool installCaptureHooks();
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
    {"file_io", owhook::installFileIoHooks},
    {"packets", owhook::installPacketHooks},
    {"capture", owhook::installCaptureHooks},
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
    log::print("init complete, resuming game");
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(instance);
    return TRUE;
}
