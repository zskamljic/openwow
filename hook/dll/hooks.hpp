#pragma once

#include <cstdint>
#include <string_view>

namespace owhook {

// Registry of named detours (MinHook underneath). Addresses are absolute
// virtual addresses in Wow.exe (image base 0x400000, never relocated).
//
// Usage:
//   using Fn = int(__thiscall*)(void* self, int x);
//   static Fn s_original;
//   static int __fastcall detour(void* self, void* /*edx*/, int x) { ... s_original(self, x) ... }
//   hooks::attach("CFoo::Bar", 0x00412340, &detour, &s_original);
namespace hooks {

bool initialize();
void shutdown();

// Creates (but does not enable) a detour. `original` receives the trampoline.
bool attachRaw(std::string_view name, void* target, void* detour, void** original);
bool attachApiRaw(std::string_view name, const wchar_t* module, const char* proc, void* detour, void** original);

// Enables every attached detour at once (call while the game's threads are suspended).
bool enableAll();

template <typename Fn>
bool attach(std::string_view name, std::uintptr_t address, Fn detour, Fn* original) {
    return attachRaw(name, reinterpret_cast<void*>(address), reinterpret_cast<void*>(detour),
                     reinterpret_cast<void**>(original));
}

template <typename Fn>
bool attachApi(std::string_view name, const wchar_t* module, const char* proc, Fn detour, Fn* original) {
    return attachApiRaw(name, module, proc, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original));
}

} // namespace hooks
} // namespace owhook
