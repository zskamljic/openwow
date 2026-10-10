#include "module_check.hpp"

#include "log.hpp"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <span>

namespace owhook {
namespace {

// Wow.exe 3.3.5a build 12340 (docs/re/README.md).
constexpr std::uintptr_t kImageBase = 0x00400000;
constexpr DWORD kTimeDateStamp = 0x4C2452FE;
constexpr DWORD kTextSize = 0x005DD3B3;
constexpr std::uint64_t kTextFnv1a64 = 0xAE7982DD29DB4D5AULL;

std::uint64_t fnv1a64(std::span<const std::uint8_t> bytes) {
    std::uint64_t h = 0xCBF29CE484222325ULL;
    for (auto b : bytes) {
        h ^= b;
        h *= 0x100000001B3ULL;
    }
    return h;
}

} // namespace

bool verifyHostModule() {
    auto* base = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
    if (reinterpret_cast<std::uintptr_t>(base) != kImageBase) {
        log::print("module: unexpected image base {}", static_cast<const void*>(base));
        return false;
    }
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != kTimeDateStamp) {
        log::print("module: timestamp {:#x} is not 12340's {:#x}", nt->FileHeader.TimeDateStamp, kTimeDateStamp);
        return false;
    }
    const auto* section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        if (std::memcmp(section->Name, ".text", 6) != 0) continue;
        if (section->Misc.VirtualSize != kTextSize) break;
        const auto hash = fnv1a64({base + section->VirtualAddress, kTextSize});
        if (hash != kTextFnv1a64) {
            log::print("module: .text hash {:#x} != expected {:#x} (modified or wrong build)", hash, kTextFnv1a64);
            return false;
        }
        log::print("module: Wow.exe 3.3.5a (12340) verified");
        return true;
    }
    log::print("module: .text section missing or wrong size");
    return false;
}

} // namespace owhook
