#pragma once

#include "ow/core/function_ref.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ow::vfs {

class Archive;

enum class ReadError : std::uint8_t { NotFound, Corrupt };

// Read-only virtual file system over an ordered chain of MPQ archives.
//
// On first use, a merged case-insensitive index of every archive's (listfile) is built
// (~1 s for the 3.3.5a set, once). list() then never touches StormLib, and exists()/read()
// go straight to the owning archive. Files missing from all listfiles are still found
// through the per-archive hash tables.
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
    FileSystem(const FileSystem&) = delete;
    FileSystem& operator=(const FileSystem&) = delete;

    // Mounts one archive on top of the current chain. Returns false (and logs) on failure.
    bool mount(const std::filesystem::path& mpqPath);

    // Mounts the standard 3.3.5a archive set from a client install directory
    // (the directory containing Wow.exe). Returns the number of archives mounted.
    std::size_t mountClient(const std::filesystem::path& clientDir, std::string_view locale = "enUS");

    [[nodiscard]] bool exists(std::string_view path) const;
    // A loose file of the mounted client: `path` under Data/<locale>/, then Data/, then the client's directory, each
    // part of it matched case-insensitively (the client runs on Windows). The client keeps files there that no
    // archive has (Data/enUS/tos.html, eula.html, Credits*.html: SimpleHTML's file=; Interface/AddOns/*: the
    // add-ons a player installed). nullopt before mountClient.
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> readLoose(std::string_view path) const;
    [[nodiscard]] std::expected<std::vector<std::uint8_t>, ReadError> read(std::string_view path) const;
    // The entries of a loose directory (`directory` found as readLoose finds a file) under each loose root in
    // turn, with whether each is a directory; a name two roots have is reported twice. Nothing before mountClient.
    void listLoose(std::string_view directory,
                   core::FunctionRef<void(std::string_view name, bool isDirectory)> fn) const;

    // Reads (and decompresses) `path` now, typically on a loader thread, and keeps the bytes until
    // the next read() of the same path takes them. The cache is bounded (kPrefetchBudget, oldest
    // dropped first), so prefetching a file nobody reads only costs the work. Thread-safe.
    void prefetch(std::string_view path) const;
    // Same, for bytes the caller already read (e.g. to parse them on the loader thread).
    void keep(std::string_view path, std::vector<std::uint8_t> bytes) const;
    static constexpr std::size_t kPrefetchBudget = 256u << 20;

    // Calls `fn` once per unique file name matching `mask` (wildcards * and ?)
    // across all archives' internal listfiles. Order is unspecified.
    //
    // Stops early once `limit` names have been reported (0 means no limit).
    void list(std::string_view mask, core::FunctionRef<void(std::string_view)> fn, std::size_t limit = 0) const;

    [[nodiscard]] std::vector<std::filesystem::path> mountedArchives() const;

    // Number of unique files known from the archives' listfiles (builds the index).
    [[nodiscard]] std::size_t indexedFileCount() const;

    // Case-insensitive wildcard match supporting '*' and '?' ('/' and '\\' are equivalent).
    static bool matchMask(std::string_view mask, std::string_view path);

    // Normalises a path to the MPQ convention (backslashes).
    static std::string normalize(std::string_view path);

private:
    struct Index;
    struct Prefetch;
    [[nodiscard]] const Index& index() const;
    std::expected<std::vector<std::uint8_t>, ReadError> readArchives(const std::string& name) const;
    // A name no listfile has: the archive that holds it, walking from the highest priority down;
    // nothing when none does or a delete marker comes first.
    [[nodiscard]] std::optional<std::size_t> lookupUnlisted(const std::string& name) const;

    std::vector<std::unique_ptr<Archive>> m_archives; // index 0 = lowest priority
    std::unique_ptr<Index> m_index;                   // built lazily; reset by mount()
    std::unique_ptr<Prefetch> m_prefetch;
    std::vector<std::filesystem::path> m_looseRoots; // mountClient: Data/<locale>, Data, the client directory
};

// The archive names, relative to Data/, in mount order (lowest priority first)
// that the 3.3.5a client loads for `locale`.
// TODO(re): verify against the client's own list (see docs/re/vfs.md).
std::vector<std::string> clientArchiveOrder(std::string_view locale);

// True for custom patch archives the client picks up via its patch-?.MPQ wildcards:
// `<lowerPrefix><one letter or digit>.mpq` (case-insensitive), excluding the official 2/3/4.
// `lowerPrefix` is "patch-" or "patch-<locale>-" in lower case.
bool isCustomPatchName(std::string_view filename, std::string_view lowerPrefix);

} // namespace ow::vfs
