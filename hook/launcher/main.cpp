// owlaunch: start a program suspended, inject a DLL, run its init export, resume.
//
//   owlaunch.exe <exe> <dll> [program args...]
//
// The program runs with the launcher's working directory. Injection is done in two
// remote-thread steps so that the DLL's real initialisation (OwHookInit) runs outside
// the loader lock, before the program's main thread executes a single instruction.
// Exit code: the program's exit code, or 100+ for launcher failures.

#include <windows.h>

#include <cwchar>
#include <memory>
#include <print>
#include <string>

namespace {

struct HandleCloser {
    void operator()(HANDLE h) const {
        if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
};
using Handle = std::unique_ptr<void, HandleCloser>;

struct ModuleFreer {
    void operator()(HMODULE m) const { FreeLibrary(m); }
};
using Module = std::unique_ptr<std::remove_pointer_t<HMODULE>, ModuleFreer>;

std::string narrow(const std::wstring& w) {
    std::string out;
    for (wchar_t c : w) out.push_back(c < 128 ? static_cast<char>(c) : '?');
    return out;
}

std::wstring quoteArg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    for (wchar_t c : arg) {
        if (c == L'"') out += L'\\';
        out += c;
    }
    return out + L"\"";
}

// Runs `fn(param)` in the target process and returns the thread's exit code.
bool callRemote(HANDLE process, LPTHREAD_START_ROUTINE fn, void* param, DWORD& exitCode) {
    Handle thread(CreateRemoteThread(process, nullptr, 0, fn, param, 0, nullptr));
    if (!thread) return false;
    if (WaitForSingleObject(thread.get(), 30000) != WAIT_OBJECT_0) return false;
    return GetExitCodeThread(thread.get(), &exitCode) != 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        std::println(stderr, "usage: owlaunch.exe <exe> <dll> [args...]");
        return 100;
    }
    const std::wstring exe = argv[1];
    wchar_t dllFull[MAX_PATH];
    if (!GetFullPathNameW(argv[2], MAX_PATH, dllFull, nullptr)) return 101;
    const std::wstring dll = dllFull;

    std::wstring cmdline = quoteArg(exe);
    for (int i = 3; i < argc; ++i) cmdline += L" " + quoteArg(argv[i]);

    // Offset of the init export, computed from a local, non-executed mapping of the DLL.
    Module local(LoadLibraryExW(dll.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES));
    if (!local) {
        std::println(stderr, "owlaunch: cannot load {} (error {})", narrow(dll), GetLastError());
        return 102;
    }
    auto* initLocal = reinterpret_cast<char*>(reinterpret_cast<void*>(GetProcAddress(local.get(), "OwHookInit")));
    if (!initLocal) {
        std::println(stderr, "owlaunch: {} has no OwHookInit export", narrow(dll));
        return 103;
    }
    const auto initOffset = initLocal - reinterpret_cast<char*>(local.get());

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmdline.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr,
                        &si, &pi)) {
        std::println(stderr, "owlaunch: cannot start {} (error {})", narrow(exe), GetLastError());
        return 104;
    }
    Handle process(pi.hProcess);
    Handle mainThread(pi.hThread);
    auto fail = [&](const char* what, int code) {
        std::println(stderr, "owlaunch: {} (error {})", what, GetLastError());
        TerminateProcess(process.get(), 1);
        return code;
    };

    // 1) LoadLibraryW(dllPath) in the target. kernel32 is mapped at the same base in every process.
    const std::size_t pathBytes = (dll.size() + 1) * sizeof(wchar_t);
    void* remotePath = VirtualAllocEx(process.get(), nullptr, pathBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remotePath || !WriteProcessMemory(process.get(), remotePath, dll.c_str(), pathBytes, nullptr))
        return fail("cannot write DLL path into target", 105);

    auto* loadLibrary = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW")));
    DWORD remoteModule = 0;
    if (!callRemote(process.get(), loadLibrary, remotePath, remoteModule) || remoteModule == 0)
        return fail("LoadLibraryW in target failed", 106);
    VirtualFreeEx(process.get(), remotePath, 0, MEM_RELEASE);

    // 2) OwHookInit(mainThreadId) in the target; returns 0 on success.
    auto* remoteInit = reinterpret_cast<LPTHREAD_START_ROUTINE>(static_cast<std::uintptr_t>(remoteModule) + initOffset);
    DWORD initResult = 1;
    auto* mainThreadId = reinterpret_cast<void*>(static_cast<std::uintptr_t>(pi.dwThreadId));
    if (!callRemote(process.get(), remoteInit, mainThreadId, initResult))
        return fail("OwHookInit did not complete", 107);
    if (initResult != 0) {
        std::println(stderr, "owlaunch: OwHookInit failed with code {} (see openwow-hook.log)", initResult);
        TerminateProcess(process.get(), 1);
        return 108;
    }

    ResumeThread(mainThread.get());
    WaitForSingleObject(process.get(), INFINITE);
    DWORD exitCode = 0;
    GetExitCodeProcess(process.get(), &exitCode);
    return static_cast<int>(exitCode);
}
