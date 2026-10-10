#include "log.hpp"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <print>

namespace owhook::log {
namespace {

struct FileCloser {
    void operator()(std::FILE* f) const { std::fclose(f); }
};

std::unique_ptr<std::FILE, FileCloser> g_file;
std::mutex g_mutex;
DWORD g_startTicks = 0;

} // namespace

bool open() {
    std::lock_guard lock(g_mutex);
    if (g_file) return true;
    const char* path = std::getenv("OW_HOOK_LOG");
    g_file.reset(std::fopen(path && *path ? path : "openwow-hook.log", "w"));
    g_startTicks = GetTickCount();
    return g_file != nullptr;
}

void write(std::string_view message) {
    std::lock_guard lock(g_mutex);
    if (!g_file) return;
    std::println(g_file.get(), "[{:>8}ms t{:<5}] {}", GetTickCount() - g_startTicks, GetCurrentThreadId(), message);
    std::fflush(g_file.get());
}

} // namespace owhook::log
