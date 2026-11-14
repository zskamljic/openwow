#include "ow/core/log.hpp"

#include <atomic>
#include <cstdio>
#include <mutex>
#include <print>

namespace ow::log {
namespace {

// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables) the process-wide logger: atomic level, one lock
std::atomic<Level> g_level{Level::Info};
std::mutex g_writeMutex;
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

const char* levelTag(Level level) {
    switch (level) {
    case Level::Trace: return "TRACE";
    case Level::Debug: return "DEBUG";
    case Level::Info: return "INFO ";
    case Level::Warn: return "WARN ";
    case Level::Error: return "ERROR";
    }
    return "?????";
}

} // namespace

void setLevel(Level level) { g_level.store(level, std::memory_order_relaxed); }
Level level() { return g_level.load(std::memory_order_relaxed); }

void write(Level level, std::string_view message) {
    std::scoped_lock const lock(g_writeMutex);
    std::println(stderr, "[{}] {}", levelTag(level), message);
}

} // namespace ow::log
