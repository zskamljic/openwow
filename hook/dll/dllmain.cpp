// openwow_hook.dll: instrumentation injected into the original Wow.exe by owlaunch.
// DllMain does nothing but bookkeeping; owlaunch calls OwHookInit from a remote thread
// after LoadLibrary returns and before the game's main thread is resumed.

#include "hooks.hpp"
#include "log.hpp"
#include "module_check.hpp"

#include <windows.h>

#include <cstdint>

namespace owhook {
bool installFileIoHooks();
bool installPacketHooks();
bool installCommandHooks(DWORD mainThreadId);
} // namespace owhook

namespace {

// Hook groups installed at startup. Each returns false on failure.
using InstallFn = bool (*)();
constexpr InstallFn kInstallers[] = {
    owhook::installFileIoHooks,
    owhook::installPacketHooks,
};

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
    for (auto install : kInstallers) {
        if (!install()) return 4;
    }
    if (!installCommandHooks(mainThreadId)) return 4;
    if (!hooks::enableAll()) return 5;
    log::print("init complete, resuming game");
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(instance);
    return TRUE;
}
