#include "ow/core/log.hpp"

#include <atomic>
#include <cstdio>
#include <mutex>
#include <print>

namespace ow::log {
namespace {

std::atomic<Level> g_level{Level::Info};
std::mutex g_writeMutex;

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
