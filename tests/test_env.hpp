#pragma once

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <unistd.h>

namespace ow::test {

template <class T> T requireValue(std::optional<T> value) {
    if (!value) {
        throw std::runtime_error("expected optional value in test");
    }
    return std::move(*value);
}

// Path of the original client install, or nullopt when OPENWOW_CLIENT_DIR is unset.
inline std::optional<std::filesystem::path> clientDir() {
    const char* dir =
        std::getenv("OPENWOW_CLIENT_DIR"); // NOLINT(concurrency-mt-unsafe) nothing in the process calls setenv
    if ((dir == nullptr) || *dir == '\0') {
        return std::nullopt;
    }
    return std::filesystem::path(dir);
}

// A scratch directory for tests that write files. Keyed on the test name and process id so parallel
// processes (worktrees running check.sh together) do not collide. The first call for a name clears a
// stale directory left by a recycled pid; repeated calls in one process keep the same files. Every
// directory registered here is removed when the process exits.
inline std::filesystem::path tempDir(const std::string& name) {
    struct Registry {
        std::mutex mutex;
        std::vector<std::filesystem::path> dirs;

        Registry() = default;
        Registry(const Registry&) = delete;
        Registry& operator=(const Registry&) = delete;
        Registry(Registry&&) = delete;
        Registry& operator=(Registry&&) = delete;

        ~Registry() {
            std::error_code ec;
            for (const auto& dir : dirs) {
                std::filesystem::remove_all(dir, ec);
            }
        }
    };
    static Registry registry;

    const auto dir =
        std::filesystem::temp_directory_path() / ("openwow-test-" + name + "-" + std::to_string(::getpid()));

    const std::scoped_lock lock(registry.mutex);
    if (std::ranges::find(registry.dirs, dir) == registry.dirs.end()) {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        registry.dirs.push_back(dir);
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

} // namespace ow::test
