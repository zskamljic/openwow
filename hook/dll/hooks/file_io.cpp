// Logs every file the client opens through kernel32!CreateFileA: shows the MPQ load
// order, config/cache files and anything else read from disk.

#include "hooks.hpp"
#include "log.hpp"

#include <windows.h>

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

} // namespace

bool installFileIoHooks() {
    return hooks::attachApi("kernel32!CreateFileA", L"kernel32", "CreateFileA", &createFileA, &s_createFileA);
}

} // namespace owhook
