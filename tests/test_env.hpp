#pragma once

#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>

namespace ow::test {

// Path of the original client install, or nullopt when OPENWOW_CLIENT_DIR is unset.
inline std::optional<std::filesystem::path> clientDir() {
    const char* dir = std::getenv("OPENWOW_CLIENT_DIR");
    if (!dir || !*dir) return std::nullopt;
    return std::filesystem::path(dir);
}

// A scratch directory for tests that write files. Keyed on the test name so parallel runs and
// repeated runs do not collide, and created on demand.
inline std::filesystem::path tempDir(const std::string& name) {
    auto dir = std::filesystem::temp_directory_path() / ("openwow-test-" + name);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

} // namespace ow::test
