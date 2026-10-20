// Logs every file the client opens through kernel32!CreateFileA: shows the MPQ load
// order, config/cache files and anything else read from disk.
//
// With OW_TRACE_FILE=<substring> it also reports which MPQ archive serves a matching file:
// SFileOpenFileEx (0x004609B0) resolves names through FUN_0045FA10, which hands back the
// archive it picked; the detour logs that archive's path (docs/re/vfs.md, T-0026).

#include "hooks.hpp"
#include "log.hpp"
#include "text.hpp"

#include <windows.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <mutex>
#include <string>
#include <string_view>

namespace owhook {
namespace {

using CreateFileAFn = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
CreateFileAFn s_createFileA = nullptr;

HANDLE WINAPI createFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disposition,
                          DWORD flags, HANDLE templ) {
    HANDLE h = s_createFileA(name, access, share, sa, disposition, flags, templ);
    log::print("file: open {}{} -> {}", name ? name : "(null)", (access & GENERIC_WRITE) ? " [w]" : "",
               h == INVALID_HANDLE_VALUE ? "FAILED" : "ok");
    return h;
}

// SFile lookup (FUN_0045FA10, cdecl, 9 arguments; both callers pop 13 dwords including a
// 4-argument profiling call). Returns 1 when found; `archiveOut` receives the archive.
using SFileLookupFn = int(__cdecl*)(void* mpq, const char* name, int a3, std::uint32_t a4, int a5, void** archiveOut,
                                    void* entryOut, int a8, char* scratch);
SFileLookupFn s_sfileLookup = nullptr;
std::string s_traceFile; // lower case; empty = off

// The archive object's path: a ".mpq" string stored inline or behind a pointer in its first 1 KB.
std::string resolveArchivePath(const void* archive) {
    constexpr std::size_t kScan = 1024, kMaxPath = 260;
    const auto base = reinterpret_cast<std::uintptr_t>(archive);
    if (base == 0 || !hooks::readableMemory(base, kScan)) return "?";
    const auto* bytes = static_cast<const char*>(archive);
    const auto pathAt = [](const char* p, std::size_t room) -> std::string {
        const std::size_t n = strnlen(p, room);
        const std::string s(p, n);
        return n < room && lower(s).find(".mpq") != std::string::npos ? s : std::string();
    };
    for (std::size_t off = 0; off + 4 <= kScan; off += 4) {
        if (auto s = pathAt(bytes + off, kScan - off); !s.empty()) return std::format("{} (inline +{:#x})", s, off);
        std::uint32_t ptr = 0;
        std::memcpy(&ptr, bytes + off, sizeof ptr);
        if (ptr > 0x10000 && hooks::readableMemory(ptr, kMaxPath)) {
            if (auto s = pathAt(reinterpret_cast<const char*>(ptr), kMaxPath); !s.empty())
                return std::format("{} (via +{:#x})", s, off);
        }
    }
    return "?";
}

// Matching lookups usually hit the same archive (the client reads one MPQ over and over), and every
// resolve walks 1 KB of the archive object with up to three VirtualQuery allocations per candidate,
// so memoize the walk on the pointer. The archives live for the process, so the one-slot cache
// cannot go stale on a freed pointer; the detours run on the client's file threads too, hence the lock.
// The `valid` flag matters: an unset cache would otherwise match the first nullptr archive and
// report "" instead of "?" for it.
const void* s_cachedArchive = nullptr;
std::string s_cachedPath;
bool s_cachedPathValid = false;
std::mutex s_pathMutex;

std::string archivePath(const void* archive) {
    std::lock_guard lock(s_pathMutex);
    if (s_cachedPathValid && archive == s_cachedArchive) return s_cachedPath;
    s_cachedPath = resolveArchivePath(archive);
    s_cachedArchive = archive;
    s_cachedPathValid = true;
    return s_cachedPath;
}

int __cdecl sfileLookup(void* mpq, const char* name, int a3, std::uint32_t a4, int a5, void** archiveOut,
                        void* entryOut, int a8, char* scratch) {
    const int result = s_sfileLookup(mpq, name, a3, a4, a5, archiveOut, entryOut, a8, scratch);
    constexpr std::size_t kMaxName = 260;
    // Some callers (FUN_00461180) pass a non-pointer such as -1 for `name`: check before reading.
    const auto nameAt = reinterpret_cast<std::uintptr_t>(name);
    if (nameAt < 0x10000 || !hooks::readableMemory(nameAt, 1)) return result;
    // The `archiveOut` slot gets the same guard: "some callers" pass non-pointers here as well,
    // and a readable check beats a crash when they do.
    const auto outAt = reinterpret_cast<std::uintptr_t>(archiveOut);
    const bool outReadable = outAt >= 0x10000 && hooks::readableMemory(outAt, sizeof(void*));
    const std::size_t room = hooks::readableMemory(nameAt, kMaxName) ? kMaxName : 0x1000 - (nameAt & 0xFFF);
    const std::string_view text(name, strnlen(name, room));
    if (lower(text).find(s_traceFile) != std::string::npos) {
        void* archive = outReadable ? *archiveOut : nullptr;
        log::print("file: lookup {} -> {} archive {} {}", text, result, archive, archivePath(archive));
    }
    return result;
}

} // namespace

bool installFileIoHooks() {
    if (const char* env = std::getenv("OW_TRACE_FILE"); env != nullptr && *env != '\0') {
        s_traceFile = lower(env);
        if (!hooks::attach("SFile_LookupFile", 0x0045FA10, &sfileLookup, &s_sfileLookup)) return false;
    }
    return hooks::attachApi("kernel32!CreateFileA", L"kernel32", "CreateFileA", &createFileA, &s_createFileA);
}

} // namespace owhook
