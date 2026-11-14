// owtool adt — questions about every ADT tile in the client archives.
//
//   owtool [--client DIR] adt textures <mask>   the MTEX textures that have no "<name>_s.blp" sibling,
//                                                with how many tiles use each, and the MTXF flags
//
// `textures` answers T-0116: with the specular CVar on, the client loads only the `_s` sibling of a
// layer texture (CMapArea_LoadTileTexture 0x007D6980) unless MTXF[i] & 1, so a missing sibling is a
// missing layer.

#include "commands.hpp"
#include "ow/core/strings.hpp"
#include "ow/formats/adt.hpp"
#include "ow/vfs/filesystem.hpp"

#include <cstdint>
#include <cstring>
#include <map>
#include <print>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace {

namespace fmt = ow::formats;

// "X.blp" -> "X_s.blp", the name the client builds (it cuts at the last '.').
std::string specularSibling(const std::string& path) {
    const auto dot = path.rfind('.');
    return dot == std::string::npos ? path + "_s.blp" : path.substr(0, dot) + "_s.blp";
}

// The MTXF entries of a tile (one u32 per MTEX texture), or empty when it has none. Top-level chunks
// only; the magic is stored reversed on disk, so "MTXF" reads as 'FXTM'.
std::vector<std::uint32_t> textureFlags(std::span<const std::uint8_t> bytes) {
    constexpr std::uint32_t kMtxf = 0x4D545846;
    std::size_t at = 0;
    while (at <= bytes.size() && bytes.size() - at >= 8) {
        std::uint32_t magic = 0;
        std::uint32_t size = 0;
        std::memcpy(&magic, bytes.subspan(at, 4).data(), 4);
        std::memcpy(&size, bytes.subspan(at + 4, 4).data(), 4);
        if (size > bytes.size() - at - 8) {
            break;
        }
        if (magic == kMtxf) {
            std::vector<std::uint32_t> flags(size / 4);
            std::memcpy(flags.data(), bytes.subspan(at + 8, flags.size() * 4).data(), flags.size() * 4);
            return flags;
        }
        at += 8 + size;
    }
    return {};
}

struct Use {
    std::size_t tiles = 0;
    std::set<std::string> maps; // the World\Maps\<dir> of each tile, lower-cased

    void add(std::string_view tile) {
        ++tiles;
        const auto end = tile.rfind('\\');
        const auto start = tile.rfind('\\', end - 1);
        maps.insert(ow::core::toLowerAscii(tile.substr(start + 1, end - start - 1)));
    }
    [[nodiscard]] std::string mapList() const {
        std::string out;
        for (const auto& m : maps) {
            out += (out.empty() ? "" : ", ") + m;
        }
        return out;
    }
};

void processTile(const ow::vfs::FileSystem& fs, std::string_view name, std::size_t& tiles, std::size_t& failed,
                 std::size_t& withMtxf, std::size_t& skipFlags, std::map<std::string, Use>& missing,
                 std::map<std::string, Use>& flagged, std::map<std::string, bool>& known) {
    const auto data = fs.read(name);
    if (!data) {
        return;
    }
    ++tiles;
    const auto adt = fmt::parseAdt(*data, false);
    if (!adt) {
        ++failed;
        std::println("parse failed: {}: {}", name, adt.error());
        return;
    }
    const auto flags = textureFlags(*data);
    if (!flags.empty()) {
        ++withMtxf;
    }
    for (std::size_t i = 0; i < adt->textures.size(); ++i) {
        const bool skipped = i < flags.size() && (flags[i] & 1) != 0;
        if (skipped) {
            ++skipFlags;
        }
        const auto& texture = adt->textures[i];
        auto [it, fresh] = known.try_emplace(texture, false);
        if (fresh) {
            it->second = fs.exists(specularSibling(texture));
        }
        if (it->second && skipped) {
            flagged[texture].add(name);
        }
        if (it->second || skipped) {
            continue;
        }
        missing[texture].add(name);
    }
}

int runTextures(const ow::vfs::FileSystem& fs, const std::string& mask) {
    std::size_t tiles = 0;
    std::size_t failed = 0;
    std::size_t withMtxf = 0;
    std::size_t skipFlags = 0;
    std::map<std::string, Use> missing; // texture without an _s sibling -> its use
    std::map<std::string, Use> flagged; // MTXF & 1 on a texture that has an _s sibling (would be substituted)
    std::map<std::string, bool> known;  // texture -> has an _s sibling (each looked up once)
    fs.list(
        mask,
        [&](std::string_view name) {
            processTile(fs, name, tiles, failed, withMtxf, skipFlags, missing, flagged, known);
        },
        0);
    std::println("{} tiles ({} failed to parse), {} distinct textures, {} without an _s sibling", tiles, failed,
                 known.size(), missing.size());
    std::println("{} tiles have MTXF, {} texture entries with flag 1 (no _s substitution)", withMtxf, skipFlags);
    for (const auto& [texture, use] : missing) {
        std::println("  {:4} tiles  {}  (maps: {})", use.tiles, texture, use.mapList());
    }
    std::println("{} textures with MTXF flag 1 that do have an _s sibling (the client keeps the plain one)",
                 flagged.size());
    for (const auto& [texture, use] : flagged) {
        std::println("  {:4} tiles  {}  (maps: {})", use.tiles, texture, use.mapList());
    }
    return failed == 0 ? 0 : 1;
}

} // namespace

// NOLINTNEXTLINE(misc-use-internal-linkage) main.cpp dispatches this command across translation units.
int runAdt(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    if (args.size() == 2 && args[0] == "textures") {
        return runTextures(fs, args[1]);
    }
    std::println(stderr, "usage: owtool adt textures <mask>");
    return 2;
}
