#include "ow/vfs/filesystem.hpp"

#include "ow/core/log.hpp"

#include <StormLib.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <deque>
#include <mutex>
#include <ranges>
#include <unordered_map>

namespace ow::vfs {
namespace {

// RAII owners for StormLib handles (HANDLE is void*).
struct ArchiveCloser {
    void operator()(void* h) const { SFileCloseArchive(h); }
};
struct FileCloser {
    void operator()(void* h) const { SFileCloseFile(h); }
};

using ArchiveHandle = std::unique_ptr<void, ArchiveCloser>;
using FileHandle = std::unique_ptr<void, FileCloser>;

std::string lowercase(std::string_view s) {
    return s | std::views::transform([](unsigned char c) { return static_cast<char>(std::tolower(c)); }) |
           std::ranges::to<std::string>();
}

} // namespace

bool isCustomPatchName(std::string_view filename, std::string_view lowerPrefix) {
    const auto name = lowercase(filename);
    if (name.size() != lowerPrefix.size() + 5 || !name.starts_with(lowerPrefix) || !name.ends_with(".mpq")) return false;
    const char c = name[lowerPrefix.size()];
    return std::isalnum(static_cast<unsigned char>(c)) && c != '2' && c != '3' && c != '4';
}

// One open MPQ. StormLib handles are not safe for concurrent use, so each
// archive serialises its own access.
class Archive {
public:
    static std::expected<std::unique_ptr<Archive>, std::string> open(const std::filesystem::path& path) {
        HANDLE raw = nullptr;
        if (!SFileOpenArchive(path.c_str(), 0, MPQ_OPEN_READ_ONLY | MPQ_OPEN_NO_LISTFILE | MPQ_OPEN_NO_ATTRIBUTES, &raw))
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
            log::warn("vfs: short read of {} from {} ({} of {} bytes, error {})", path, m_path.string(), read, size,
                      SErrGetLastError());
            return std::unexpected(ReadError::Corrupt);
        }
        return data;
    }

    // Names from the archive's internal "(listfile)" (may be incomplete or absent).
    std::vector<std::string> listfile() const {
        std::vector<std::string> names;
        auto data = read("(listfile)");
        if (!data) return names;
        std::string_view text(reinterpret_cast<const char*>(data->data()), data->size());
        for (auto line : text | std::views::split(std::string_view("\n"))) {
            std::string_view name(line.begin(), line.end());
            while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.remove_suffix(1);
            if (const auto semi = name.find(';'); semi != std::string_view::npos) name = name.substr(0, semi);
            if (!name.empty()) names.emplace_back(name);
        }
        return names;
    }

    const std::filesystem::path& path() const { return m_path; }

private:
    Archive(std::filesystem::path path, ArchiveHandle handle) : m_path(std::move(path)), m_handle(std::move(handle)) {}

    std::filesystem::path m_path;
    ArchiveHandle m_handle;
    mutable std::mutex m_mutex;
};

struct FileSystem::Index {
    struct Entry {
        std::string name;        // as spelled in the highest-priority listfile
        std::uint32_t archive;   // index into m_archives of the highest-priority archive listing it
    };
    mutable std::once_flag built;
    mutable std::unordered_map<std::string, Entry> entries; // key: lower-case, backslashes
};

struct FileSystem::Prefetch {
    std::mutex mutex;
    std::unordered_map<std::string, std::vector<std::uint8_t>> files; // key: lower-case, backslashes
    std::deque<std::string> order;                                     // insertion order, for eviction
    std::size_t bytes = 0;
};

FileSystem::FileSystem() : m_index(std::make_unique<Index>()), m_prefetch(std::make_unique<Prefetch>()) {}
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
    m_index = std::make_unique<Index>(); // invalidate
    return true;
}

std::size_t FileSystem::mountClient(const std::filesystem::path& clientDir, std::string_view locale) {
    std::size_t mounted = 0;
    for (const auto& rel : clientArchiveOrder(locale)) {
        const auto full = clientDir / "Data" / rel;
        if (!std::filesystem::exists(full)) continue;
        if (mount(full)) ++mounted;
    }
    // Custom patches matching the client's wildcard entries patch-?.MPQ / patch-<locale>-?.MPQ
    // (any single letter or digit; case-insensitive) sit on top of the chain, alphabetically.
    // The numbered official patches (2, 3, 4) are mounted above and skipped here.
    // UNRESOLVED (T-0026): the original sorts its patch table by archive name in *reverse* string
    // order (qsort with comparator -stricmp, FUN_0047B800 / FUN_00401200, called from
    // FUN_00405AB0), which would put patch.MPQ above patch-?.MPQ above patch-4 > patch-3 > patch-2.
    // The hook's open log instead shows patch, patch-2, patch-3 ascending. The two disagree, so the
    // ascending order used here is left alone rather than flipped on one unconfirmed reading.
    // See docs/re/vfs.md.
    for (const auto& [dir, prefix] : {std::pair{clientDir / "Data", std::string("patch-")},
                                      std::pair{clientDir / "Data" / std::string(locale),
                                                "patch-" + lowercase(locale) + "-"}}) {
        std::vector<std::filesystem::path> custom;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!isCustomPatchName(entry.path().filename().string(), prefix)) continue;
            custom.push_back(entry.path());
        }
        std::ranges::sort(custom, {}, [](const auto& p) { return lowercase(p.filename().string()); });
        for (const auto& path : custom) {
            if (mount(path)) ++mounted;
        }
    }
    log::info("vfs: mounted {} archives from {}", mounted, clientDir.string());
    return mounted;
}

const FileSystem::Index& FileSystem::index() const {
    std::call_once(m_index->built, [this] {
        const auto start = std::chrono::steady_clock::now();
        auto& entries = m_index->entries;
        // Highest priority first, so the first archive to list a name owns it.
        for (std::size_t i = m_archives.size(); i-- > 0;) {
            for (auto& name : m_archives[i]->listfile()) {
                auto normalized = normalize(name);
                auto key = lowercase(normalized); // computed before `normalized` is moved below
                entries.try_emplace(std::move(key), Index::Entry{std::move(normalized), static_cast<std::uint32_t>(i)});
            }
        }
        log::debug("vfs: indexed {} files in {} ms", entries.size(),
                   std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
    });
    return *m_index;
}

std::size_t FileSystem::indexedFileCount() const { return index().entries.size(); }

bool FileSystem::matchMask(std::string_view mask, std::string_view path) {
    auto norm = [](char c) {
        return c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    };
    // Iterative glob with single-star backtracking.
    std::size_t m = 0, p = 0, starM = std::string_view::npos, starP = 0;
    while (p < path.size()) {
        if (m < mask.size() && (mask[m] == '?' || norm(mask[m]) == norm(path[p]))) {
            ++m;
            ++p;
        } else if (m < mask.size() && mask[m] == '*') {
            starM = m++;
            starP = p;
        } else if (starM != std::string_view::npos) {
            m = starM + 1;
            p = ++starP;
        } else {
            return false;
        }
    }
    while (m < mask.size() && mask[m] == '*') ++m;
    return m == mask.size();
}

bool FileSystem::exists(std::string_view path) const {
    const auto name = normalize(path);
    if (index().entries.contains(lowercase(name))) return true;
    return std::ranges::any_of(m_archives, [&](const auto& a) { return a->has(name); });
}

std::expected<std::vector<std::uint8_t>, ReadError> FileSystem::read(std::string_view path) const {
    const auto name = normalize(path);
    {
        std::scoped_lock lock(m_prefetch->mutex);
        if (auto it = m_prefetch->files.find(lowercase(name)); it != m_prefetch->files.end()) {
            auto data = std::move(it->second);
            m_prefetch->bytes -= data.size();
            m_prefetch->files.erase(it); // its `order` entry is skipped when it comes up
            return data;
        }
    }
    return readArchives(name);
}

void FileSystem::prefetch(std::string_view path) const {
    const auto name = normalize(path);
    {
        std::scoped_lock lock(m_prefetch->mutex);
        if (m_prefetch->files.contains(lowercase(name))) return;
    }
    if (auto data = readArchives(name)) keep(name, std::move(*data));
}

void FileSystem::keep(std::string_view path, std::vector<std::uint8_t> bytes) const {
    if (bytes.size() > kPrefetchBudget / 4) return;
    auto key = lowercase(normalize(path));
    std::scoped_lock lock(m_prefetch->mutex);
    if (m_prefetch->files.contains(key)) return;
    auto& p = *m_prefetch;
    while (p.bytes + bytes.size() > kPrefetchBudget && !p.order.empty()) {
        if (auto it = p.files.find(p.order.front()); it != p.files.end()) {
            p.bytes -= it->second.size();
            p.files.erase(it);
        }
        p.order.pop_front();
    }
    p.bytes += bytes.size();
    p.order.push_back(key);
    p.files.try_emplace(std::move(key), std::move(bytes));
}

std::expected<std::vector<std::uint8_t>, ReadError> FileSystem::readArchives(const std::string& name) const {
    const auto& entries = index().entries;
    if (auto it = entries.find(lowercase(name)); it != entries.end()) {
        if (auto data = m_archives[it->second.archive]->read(name)) return data;
    }
    for (const auto& archive : m_archives | std::views::reverse) {
        if (archive->has(name)) return archive->read(name);
    }
    return std::unexpected(ReadError::NotFound);
}

void FileSystem::list(std::string_view mask, const std::function<void(std::string_view)>& fn,
                      std::size_t limit) const {
    std::size_t reported = 0;
    for (const auto& [key, entry] : index().entries) {
        if (!matchMask(mask, key)) continue;
        fn(entry.name);
        if (limit != 0 && ++reported >= limit) break;
    }
}

std::vector<std::filesystem::path> FileSystem::mountedArchives() const {
    return m_archives | std::views::transform([](const auto& a) { return a->path(); }) | std::ranges::to<std::vector>();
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
        "patch-4.MPQ",              // not shipped with 3.3.5a, but in the client's patch table
        loc + "/patch-" + loc + ".MPQ",
        loc + "/patch-" + loc + "-2.MPQ",
        loc + "/patch-" + loc + "-3.MPQ",
        loc + "/patch-" + loc + "-4.MPQ",
    };
}

} // namespace ow::vfs
