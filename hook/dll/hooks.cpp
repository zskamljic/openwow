#include "hooks.hpp"

#include "log.hpp"

#include <MinHook.h>
#include <windows.h>

#include <string>
#include <vector>

namespace owhook::hooks {
namespace {

struct Entry {
    std::string name;
    void* target;
};

std::vector<Entry> g_entries;

bool check(MH_STATUS status, std::string_view what, std::string_view name) {
    if (status == MH_OK) return true;
    log::print("hooks: {} failed for {}: {}", what, name, MH_StatusToString(status));
    return false;
}

} // namespace

bool initialize() { return check(MH_Initialize(), "MH_Initialize", "minhook"); }

void shutdown() {
    MH_DisableHook(MH_ALL_HOOKS);
    MH_Uninitialize();
    g_entries.clear();
}

bool attachRaw(std::string_view name, void* target, void* detour, void** original) {
    if (!check(MH_CreateHook(target, detour, original), "MH_CreateHook", name)) return false;
    g_entries.push_back({std::string(name), target});
    log::print("hooks: attached {} @ {}", name, target);
    return true;
}

bool attachApiRaw(std::string_view name, const wchar_t* module, const char* proc, void* detour, void** original) {
    void* target = nullptr;
    if (!check(MH_CreateHookApiEx(module, proc, detour, original, &target), "MH_CreateHookApiEx", name)) return false;
    g_entries.push_back({std::string(name), target});
    log::print("hooks: attached {} @ {}", name, target);
    return true;
}

bool readableMemory(std::uintptr_t address, std::size_t size) {
    constexpr DWORD kReadable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                                PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if (size == 0 || address + size < address) return false; // would wrap past the end of memory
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

bool enableAll() {
    const bool ok = check(MH_EnableHook(MH_ALL_HOOKS), "MH_EnableHook", "all");
    if (ok) log::print("hooks: enabled {} detours", g_entries.size());
    return ok;
}

} // namespace owhook::hooks
