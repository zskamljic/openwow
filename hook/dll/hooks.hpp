#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace owhook {

// Registry of named detours (MinHook underneath). Addresses are absolute
// virtual addresses in Wow.exe (image base 0x400000, never relocated).
//
// MSVC __thiscall member functions are hooked with __fastcall functions taking a dummy
// EDX parameter: the stack layout and callee cleanup are identical, and GCC does not
// reliably apply __thiscall to free-function pointer types.
//   using Fn = int(__fastcall*)(void* self, void* edx, int x);   // == __thiscall(self, x)
//   static Fn s_original;
//   static int __fastcall detour(void* self, void* edx, int x) { ... s_original(self, edx, x) ... }
//   hooks::attach("CFoo::Bar", 0x00412340, &detour, &s_original);
namespace hooks {

bool initialize();
void shutdown();

// Creates (but does not enable) a detour. `original` receives the trampoline.
bool attachRaw(std::string_view name, void* target, void* detour, void** original);
bool attachApiRaw(std::string_view name, const wchar_t* module, const char* proc, void* detour, void** original);

// True if [address, address + size) lies in committed, readable, non-guard pages.
bool readableMemory(std::uintptr_t address, std::size_t size);

// Enables every attached detour at once (call while the game's threads are suspended).
bool enableAll();

template <typename Fn> bool attach(std::string_view name, std::uintptr_t address, Fn detour, Fn* original) {
    return attachRaw(name, reinterpret_cast<void*>(address), reinterpret_cast<void*>(detour),
                     reinterpret_cast<void**>(original));
}

template <typename Fn>
bool attachApi(std::string_view name, const wchar_t* module, const char* proc, Fn detour, Fn* original) {
    return attachApiRaw(name, module, proc, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original));
}

} // namespace hooks
} // namespace owhook
