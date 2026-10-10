#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ow::vfs {

class Archive;

enum class ReadError { NotFound, Corrupt };

// Read-only virtual file system over an ordered chain of MPQ archives.
//
// Lookups go from the highest-priority archive (mounted last) to the lowest,
// mirroring how the original client overlays patch MPQs over base MPQs.
// Paths are case-insensitive and accept either '/' or '\\'.
//
// Thread-safety: read()/exists() may be called concurrently; mounting may not.
class FileSystem {
public:
    FileSystem();
    ~FileSystem();
    FileSystem(FileSystem&&) noexcept;
    FileSystem& operator=(FileSystem&&) noexcept;

    // Mounts one archive on top of the current chain. Returns false (and logs) on failure.
    bool mount(const std::filesystem::path& mpqPath);

    // Mounts the standard 3.3.5a archive set from a client install directory
    // (the directory containing Wow.exe). Returns the number of archives mounted.
    std::size_t mountClient(const std::filesystem::path& clientDir, std::string_view locale = "enUS");

    [[nodiscard]] bool exists(std::string_view path) const;
    [[nodiscard]] std::expected<std::vector<std::uint8_t>, ReadError> read(std::string_view path) const;

    // Calls `fn` once per unique file name matching `mask` (wildcards * and ?)
    // across all archives' internal listfiles. Order is unspecified.
    void list(std::string_view mask, const std::function<void(std::string_view)>& fn) const;

    [[nodiscard]] std::vector<std::filesystem::path> mountedArchives() const;

    // Normalises a path to the MPQ convention (backslashes).
    static std::string normalize(std::string_view path);

private:
    std::vector<std::unique_ptr<Archive>> m_archives; // index 0 = lowest priority
};

// The archive names, relative to Data/, in mount order (lowest priority first)
// that the 3.3.5a client loads for `locale`.
// TODO(re): verify against the client's own list (see docs/re/vfs.md).
std::vector<std::string> clientArchiveOrder(std::string_view locale);

} // namespace ow::vfs
