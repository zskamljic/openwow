#include "ow/vfs/filesystem.hpp"

#include "ow/core/log.hpp"

#include <StormLib.h>

#include <algorithm>
#include <cctype>
#include <mutex>
#include <ranges>
#include <unordered_set>

namespace ow::vfs {
namespace {

// RAII owners for StormLib handles (HANDLE is void*).
struct ArchiveCloser { void operator()(void* h) const { SFileCloseArchive(h); } };
struct FileCloser    { void operator()(void* h) const { SFileCloseFile(h); } };
struct FindCloser    { void operator()(void* h) const { SFileFindClose(h); } };

using ArchiveHandle = std::unique_ptr<void, ArchiveCloser>;
using FileHandle    = std::unique_ptr<void, FileCloser>;
using FindHandle    = std::unique_ptr<void, FindCloser>;

std::string lowercase(std::string_view s) {
    return s | std::views::transform([](unsigned char c) { return static_cast<char>(std::tolower(c)); })
             | std::ranges::to<std::string>();
}

} // namespace

// One open MPQ. StormLib handles are not safe for concurrent use, so each
// archive serialises its own access.
class Archive {
public:
    static std::expected<std::unique_ptr<Archive>, std::string> open(const std::filesystem::path& path) {
        HANDLE raw = nullptr;
        if (!SFileOpenArchive(path.c_str(), 0, MPQ_OPEN_READ_ONLY, &raw))
            return std::unexpected(std::format("SFileOpenArchive failed (error {})", SErrGetLastError()));
        return std::unique_ptr<Archive>(new Archive(path, ArchiveHandle(raw)));
    }

    bool has(const std::string& path) const {
        std::lock_guard lock(m_mutex);
        return SFileHasFile(m_handle.get(), path.c_str());
    }

    std::expected<std::vector<std::uint8_t>, ReadError> read(const std::string& path) const {
        std::lock_guard lock(m_mutex);
        HANDLE raw = nullptr;
        if (!SFileOpenFileEx(m_handle.get(), path.c_str(), SFILE_OPEN_FROM_MPQ, &raw))
            return std::unexpected(ReadError::NotFound);
        FileHandle file(raw);

        DWORD high = 0;
        const DWORD size = SFileGetFileSize(file.get(), &high);
        if (size == SFILE_INVALID_SIZE || high != 0) return std::unexpected(ReadError::Corrupt);

        std::vector<std::uint8_t> data(size);
        DWORD read = 0;
        if (size != 0 && (!SFileReadFile(file.get(), data.data(), size, &read, nullptr) || read != size)) {
            log::warn("vfs: short read of {} from {} ({} of {} bytes, error {})", path, m_path.string(), read,
                      size, SErrGetLastError());
            return std::unexpected(ReadError::Corrupt);
        }
        return data;
    }

    void list(const std::string& mask, const std::function<void(std::string_view)>& fn) const {
        std::lock_guard lock(m_mutex);
        SFILE_FIND_DATA found{};
        FindHandle find(SFileFindFirstFile(m_handle.get(), mask.c_str(), &found, nullptr));
        if (!find) return;
        do {
            fn(found.cFileName);
        } while (SFileFindNextFile(find.get(), &found));
    }

    const std::filesystem::path& path() const { return m_path; }

private:
    Archive(std::filesystem::path path, ArchiveHandle handle) : m_path(std::move(path)), m_handle(std::move(handle)) {}

    std::filesystem::path m_path;
    ArchiveHandle m_handle;
    mutable std::mutex m_mutex;
};

FileSystem::FileSystem() = default;
FileSystem::~FileSystem() = default;
FileSystem::FileSystem(FileSystem&&) noexcept = default;
FileSystem& FileSystem::operator=(FileSystem&&) noexcept = default;

std::string FileSystem::normalize(std::string_view path) {
    std::string out(path);
    std::ranges::replace(out, '/', '\\');
    return out;
}

bool FileSystem::mount(const std::filesystem::path& mpqPath) {
    auto archive = Archive::open(mpqPath);
    if (!archive) {
        log::error("vfs: cannot mount {}: {}", mpqPath.string(), archive.error());
        return false;
    }
    log::debug("vfs: mounted {}", mpqPath.string());
    m_archives.push_back(std::move(*archive));
    return true;
}

std::size_t FileSystem::mountClient(const std::filesystem::path& clientDir, std::string_view locale) {
    std::size_t mounted = 0;
    for (const auto& rel : clientArchiveOrder(locale)) {
        const auto full = clientDir / "Data" / rel;
        if (!std::filesystem::exists(full)) continue;
        if (mount(full)) ++mounted;
    }
    log::info("vfs: mounted {} archives from {}", mounted, clientDir.string());
    return mounted;
}

bool FileSystem::exists(std::string_view path) const {
    const auto name = normalize(path);
    return std::ranges::any_of(m_archives, [&](const auto& a) { return a->has(name); });
}

std::expected<std::vector<std::uint8_t>, ReadError> FileSystem::read(std::string_view path) const {
    const auto name = normalize(path);
    for (const auto& archive : m_archives | std::views::reverse) {
        if (archive->has(name)) return archive->read(name);
    }
    return std::unexpected(ReadError::NotFound);
}

void FileSystem::list(std::string_view mask, const std::function<void(std::string_view)>& fn) const {
    std::unordered_set<std::string> seen;
    const auto m = normalize(mask);
    for (const auto& archive : m_archives | std::views::reverse) {
        archive->list(m, [&](std::string_view name) {
            if (seen.insert(lowercase(name)).second) fn(name);
        });
    }
}

std::vector<std::filesystem::path> FileSystem::mountedArchives() const {
    return m_archives | std::views::transform([](const auto& a) { return a->path(); })
                      | std::ranges::to<std::vector>();
}

std::vector<std::string> clientArchiveOrder(std::string_view locale) {
    const std::string loc(locale);
    return {
        "common.MPQ",
        "common-2.MPQ",
        "expansion.MPQ",
        "lichking.MPQ",
        loc + "/locale-" + loc + ".MPQ",
        loc + "/speech-" + loc + ".MPQ",
        loc + "/expansion-locale-" + loc + ".MPQ",
        loc + "/lichking-locale-" + loc + ".MPQ",
        loc + "/expansion-speech-" + loc + ".MPQ",
        loc + "/lichking-speech-" + loc + ".MPQ",
        "patch.MPQ",
        "patch-2.MPQ",
        "patch-3.MPQ",
        loc + "/patch-" + loc + ".MPQ",
        loc + "/patch-" + loc + "-2.MPQ",
        loc + "/patch-" + loc + "-3.MPQ",
    };
}

} // namespace ow::vfs
