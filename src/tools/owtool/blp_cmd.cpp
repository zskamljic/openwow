// owtool blp — inspect and convert BLP textures from the client archives.
//
//   owtool [--client DIR] blp info <mpq-path>              print the header of one texture
//   owtool [--client DIR] blp topng <mpq-path> <out.png> [--level N]
//   owtool [--client DIR] blp scan <mask> [--limit N]       histogram over many textures
//
// `scan` exists to answer "which encodings does this client actually ship?", which is
// what decided the decoder's scope; it reads every matching file and reports failures.

#include "ow/core/log.hpp"
#include "ow/formats/blp.hpp"
#include "ow/formats/decode.hpp"
#include "ow/formats/png.hpp"
#include "ow/vfs/filesystem.hpp"

#include <charconv>
#include <cstdio>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <print>
#include <ranges>
#include <span>
#include <string>
#include <vector>

namespace {

namespace fmt = ow::formats;

int readBlp(const ow::vfs::FileSystem& fs, const std::string& path, std::vector<std::uint8_t>& out) {
    auto data = fs.read(path);
    if (!data) {
        std::println(stderr, "cannot read {} from the archives", path);
        return 1;
    }
    out = std::move(*data);
    return 0;
}

int runInfo(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    if (args.size() != 1) return 2;
    std::vector<std::uint8_t> data;
    if (readBlp(fs, args[0], data) != 0) return 1;

    auto parsed = fmt::BlpFile::parse(data);
    if (!parsed) {
        std::println(stderr, "{}: {}", args[0], parsed.error());
        return 1;
    }
    const auto& b = *parsed;
    std::println("{}: {}x{}, version {}, mip flags {:#04x}", args[0], b.width(), b.height(), b.version(), b.mipFlags());
    std::println("  encoding {}  pixel format {}  alpha bits {}  levels {}", b.encoding(), b.pixelFormat(),
                 b.alphaBits(), b.levelCount());
    for (std::size_t i = 0; i < b.levelCount(); ++i) {
        std::println("  level {:2}: {:4}x{:<4} offset {:#8x} stored {:8} expected {:8}{}", i, b.levelWidth(i),
                     b.levelHeight(i), b.levelOffset(i), b.storedLevelSize(i), b.expectedLevelSize(i),
                     b.storedLevelSize(i) == b.expectedLevelSize(i) ? "" : "  <-- size differs");
    }
    return 0;
}

int runTopng(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    if (args.size() < 2) return 2;
    const std::string& path = args[0];
    const std::string& outPath = args[1];
    std::size_t level = 0;
    for (std::size_t i = 2; i < args.size(); ++i) {
        // from_chars, so "--level 99999999999999999999" is a usage error, not std::out_of_range
        // thrown out of main.
        std::uint32_t v = 0;
        const std::string& t = args[i + (i + 1 < args.size() ? 1 : 0)];
        const auto r = std::from_chars(t.data(), t.data() + t.size(), v);
        if (args[i] != "--level" || i + 1 >= args.size() || r.ec != std::errc{} || r.ptr != t.data() + t.size()) {
            ow::log::error("{}: expected --level N", args[i]);
            return 2;
        }
        level = v;
        ++i;
    }

    std::vector<std::uint8_t> data;
    if (readBlp(fs, path, data) != 0) return 1;
    auto parsed = fmt::BlpFile::parse(data);
    if (!parsed) {
        std::println(stderr, "{}: {}", path, parsed.error());
        return 1;
    }
    auto img = fmt::decodeMip(*parsed, level);
    if (!img) {
        std::println(stderr, "{}: level {}: {}", path, level, img.error());
        return 1;
    }
    if (auto written = fmt::writePng(*img, outPath); !written) {
        std::println(stderr, "cannot write {}", outPath);
        return 1;
    }
    std::println("{} -> {} ({}x{}, level {})", path, outPath, img->width, img->height, level);
    return 0;
}

// `--limit N` after the mask; nullopt (and a message) if anything else is there.
std::optional<std::size_t> parseLimit(std::span<const std::string> args) {
    std::size_t limit = 0;
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::uint32_t v = 0;
        const std::string& t = args[i + (i + 1 < args.size() ? 1 : 0)];
        const auto r = std::from_chars(t.data(), t.data() + t.size(), v);
        if (args[i] != "--limit" || i + 1 >= args.size() || r.ec != std::errc{} || r.ptr != t.data() + t.size()) {
            ow::log::error("{}: expected --limit N", args[i]);
            return std::nullopt;
        }
        limit = v;
        ++i;
    }
    return limit;
}

// What `blp scan` counts over the matching files.
struct BlpScan {
    std::map<std::string, std::size_t> combinations, failures;
    std::map<std::string, std::string> examples;
    std::map<std::size_t, std::size_t> levelCounts;
    std::size_t seen = 0, mismatchedSizes = 0, shown = 0;

    void add(std::string_view name, const std::vector<std::uint8_t>& data) {
        ++seen;
        auto parsed = fmt::BlpFile::parse(data);
        if (!parsed) {
            if (shown < 5) {
                const std::string magic =
                    data.size() >= 4 ? std::format("{:02x}{:02x}{:02x}{:02x}", data[0], data[1], data[2], data[3])
                                     : std::string("<none>");
                std::println("  rejected: {} ({} bytes, first bytes {})", name, data.size(), magic);
                ++shown;
            }
            ++failures[std::string(fmt::describe(parsed.error()))];
            return;
        }
        const auto& b = *parsed;
        ++levelCounts[b.levelCount()];
        for (std::size_t i = 0; i < b.levelCount(); ++i) {
            if (b.storedLevelSize(i) == b.expectedLevelSize(i)) continue;
            ++mismatchedSizes;
            if (shown < 5) {
                std::println("  size differs: {} level {} stored {} expected {} ({}x{}, {} levels)", name, i,
                             b.storedLevelSize(i), b.expectedLevelSize(i), b.width(), b.height(), b.levelCount());
                ++shown;
            }
        }
        const auto key = std::format("{} / {} / alpha {} / mip {:#04x} / {} levels", b.encoding(), b.pixelFormat(),
                                     b.alphaBits(), b.mipFlags(), b.levelCount());
        ++combinations[key];
        examples.try_emplace(key, std::string(name));
        // Decode level 0 to catch anything the header scan alone would miss.
        if (auto img = fmt::decodeMip(b, 0); !img) ++failures[std::format("level 0: {}", img.error())];
    }

    void print(const std::string& mask) {
        std::println("scanned {} files matching {}", seen, mask);
        std::println("\nheader combinations:");
        for (const auto& [key, count] : combinations | std::views::reverse)
            std::println("  {:>7}  {:<52} e.g. {}", count, key, examples[key]);
        if (!failures.empty()) {
            std::println("\nfailures:");
            for (const auto& [key, count] : failures) std::println("  {:>7}  {}", count, key);
        }
        std::println("\nlevels per file:");
        for (const auto& [count, files] : levelCounts) std::println("  {:>7} files have {} levels", files, count);
        std::println("\nlevels whose stored size differs from the computed one: {}", mismatchedSizes);
    }
};

int runScan(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    if (args.empty()) return 2;
    const auto limit = parseLimit(std::span(args).subspan(1));
    if (!limit) return 2;
    BlpScan scan;
    fs.list(
        args[0],
        [&](std::string_view name) {
            if (auto data = fs.read(name))
                scan.add(name, *data);
            else
                ++scan.failures["read failed"];
        },
        *limit);
    scan.print(args[0]);
    return 0;
}

} // namespace

int runBlp(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    if (args.empty()) return 2;
    const auto& cmd = args[0];
    const std::vector<std::string> rest{args.begin() + 1, args.end()};
    if (cmd == "info") return runInfo(fs, rest);
    if (cmd == "topng") return runTopng(fs, rest);
    if (cmd == "scan") return runScan(fs, rest);
    return 2;
}