#pragma once

#include <cstdlib>
#include <filesystem>
#include <optional>

namespace ow::test {

// Path of the original client install, or nullopt when OPENWOW_CLIENT_DIR is unset.
inline std::optional<std::filesystem::path> clientDir() {
    const char* dir = std::getenv("OPENWOW_CLIENT_DIR");
    if (!dir || !*dir) return std::nullopt;
    return std::filesystem::path(dir);
}

} // namespace ow::test
