// owtool wmo — inspect a WMO's groups from the client archives.
//
//   owtool [--client DIR] wmo groups <root.wmo>           one line per group: flags, bounds, batches, portals
//   owtool [--client DIR] wmo near <root.wmo> X Y Z [R]   the triangles within R yards (default 3) of a model-space
//                                                          point, counted by group, MOPY flags, batch and material
//
// `near` is how T-0277 found the outward-facing column around the camera in Undercity's Trade Quarter. Model space
// is the WMO's own: a world point minus the placement's position, rotated back (Placement::toModel).

#include "wmo_cmd.hpp"
#include "ow/core/strings.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/vfs/filesystem.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>
#include <map>
#include <print>
#include <span>
#include <string>
#include <vector>

namespace {

namespace fmt = ow::formats;

using Vec = std::array<float, 3>;

std::string groupPath(const std::string& root, std::uint32_t index) {
    return std::format("{}_{:03}.wmo", root.substr(0, root.size() - 4), index);
}

std::uint32_t u32At(std::span<const std::uint8_t> bytes, std::size_t at) {
    return static_cast<std::uint32_t>(bytes[at]) | (static_cast<std::uint32_t>(bytes[at + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[at + 2]) << 16) | (static_cast<std::uint32_t>(bytes[at + 3]) << 24);
}

Vec sub(const Vec& a, const Vec& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }

float dot(const Vec& a, const Vec& b) { return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]); }

// Distance from p to triangle abc: the closest point by Voronoi region (Ericson, Real-Time Collision Detection 5.1.5).
float pointTriangle(const Vec& p, const Vec& a, const Vec& b, const Vec& c) {
    const Vec ab = sub(b, a);
    const Vec ac = sub(c, a);
    const auto at = [&](float u, float v) {
        const Vec q{
            a[0] + (ab[0] * u) + (ac[0] * v),
            a[1] + (ab[1] * u) + (ac[1] * v),
            a[2] + (ab[2] * u) + (ac[2] * v),
        };
        const Vec d = sub(p, q);
        return std::sqrt(dot(d, d));
    };
    const Vec ap = sub(p, a);
    const float d1 = dot(ab, ap);
    const float d2 = dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) {
        return at(0, 0);
    }
    const Vec bp = sub(p, b);
    const float d3 = dot(ab, bp);
    const float d4 = dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) {
        return at(1, 0);
    }
    const float vc = (d1 * d4) - (d3 * d2);
    if (vc <= 0 && d1 >= 0 && d3 <= 0) {
        return at(d1 / (d1 - d3), 0);
    }
    const Vec cp = sub(p, c);
    const float d5 = dot(ab, cp);
    const float d6 = dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) {
        return at(0, 1);
    }
    const float vb = (d5 * d2) - (d1 * d6);
    if (vb <= 0 && d2 >= 0 && d6 <= 0) {
        return at(0, d2 / (d2 - d6));
    }
    const float va = (d3 * d6) - (d5 * d4);
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) {
        const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return at(1 - w, w);
    }
    const float denom = 1.0f / (va + vb + vc);
    return at(vb * denom, vc * denom);
}

// The batch that draws index `first` of a triangle, or -1 (collision-only faces are in no batch).
int batchOf(const fmt::WmoGroup& g, std::size_t first) {
    for (std::size_t bi = 0; bi < g.batches.size(); ++bi) {
        const auto& bt = g.batches[bi];
        if (first >= bt.startIndex && first < bt.startIndex + bt.indexCount) {
            return static_cast<int>(bi);
        }
    }
    return -1;
}

std::string materialOf(const fmt::WmoRoot& root, const fmt::WmoGroup& g, int batch) {
    if (batch < 0) {
        return "-";
    }
    const auto m = g.batches[static_cast<std::size_t>(batch)].material;
    if (m >= root.materials.size()) {
        return std::format("mat {} (out of range)", m);
    }
    const auto& mm = root.materials[m];
    return std::format("mat {} flags {:#x} shader {} blend {} {}", m, mm.flags, mm.shader, mm.blendMode, mm.texture1);
}

// Adds the triangles of group `gi` within `radius` of `p` to `hits`.
void nearFaces(const fmt::WmoRoot& root, const fmt::WmoGroup& g, std::uint32_t gi, const Vec& p, float radius,
               std::map<std::string, int>& hits) {
    const auto info = gi < root.groups.size() ? root.groups[gi].flags : 0U;
    for (std::size_t t = 0; t + 2 < g.indices.size(); t += 3) {
        const std::array<std::uint16_t, 3> idx{g.indices[t], g.indices[t + 1], g.indices[t + 2]};
        if (idx[0] >= g.positions.size() || idx[1] >= g.positions.size() || idx[2] >= g.positions.size()) {
            continue;
        }
        if (pointTriangle(p, g.positions[idx[0]], g.positions[idx[1]], g.positions[idx[2]]) > radius) {
            continue;
        }
        const int batch = batchOf(g, t);
        const auto face = t / 3 < g.faceFlags.size() ? g.faceFlags[t / 3] : 0;
        ++hits[std::format("g{} flags {:#x} (MOGI {:#x}) face {:#x} batch {} {}", gi, g.flags, info, face, batch,
                           materialOf(root, g, batch))];
    }
}

// `near`'s X Y Z [R] (args[2..5]) into p and radius; false (and a message) when one is not a number.
bool parsePoint(const std::vector<std::string>& args, Vec& p, float& radius) {
    for (std::size_t i = 0; i < 4 && 2 + i < args.size(); ++i) {
        const auto v = ow::core::parseNumber<float>(args[2 + i]);
        if (!v) {
            std::println(stderr, "not a number: {}", args[2 + i]);
            return false;
        }
        (i < 3 ? p[i] : radius) = *v;
    }
    return true;
}

// `materials` prints the parsed MOMT and the raw 64-byte words (T-0278 used them to read the Great Forge group's
// batch colour); the raw dump stays separate so runWmo remains a dispatcher.
void dumpMaterials(const ow::vfs::FileSystem& fs, const std::string& rootPath, const fmt::WmoRoot& root) {
    const auto raw = fs.read(rootPath);
    std::vector<std::array<std::uint32_t, 16>> rawMats;
    if (raw) {
        const auto sz = raw->size();
        for (std::size_t o = 12; o + 8 <= sz;) {
            const auto magic = u32At(*raw, o);
            const auto csz = u32At(*raw, o + 4);
            if (magic == 0x544D4F4Du) { // 'TMOM' on disk
                for (std::size_t m = o + 8; m + 64 <= o + 8 + csz && m + 64 <= sz; m += 64) {
                    std::array<std::uint32_t, 16> v{};
                    for (int k = 0; k < 16; ++k) {
                        v[static_cast<std::size_t>(k)] = u32At(*raw, m + static_cast<std::size_t>(k) * 4);
                    }
                    rawMats.push_back(v);
                }
            }
            o += 8 + static_cast<std::size_t>(csz);
            if (csz == 0) {
                break;
            }
        }
    }
    for (std::size_t i = 0; i < root.materials.size(); ++i) {
        const auto& m = root.materials[i];
        std::println("mat {} flags {:#x} shader {} blend {} c1 {:#010x} c2 {:#010x} t1 {} t2 {}", i, m.flags, m.shader,
                     m.blendMode, m.color1, m.color2, m.texture1, m.texture2);
        if (i < rawMats.size()) {
            const auto& v = rawMats[i];
            std::print("  raw");
            for (int k = 0; k < 16; ++k) {
                std::print(" [{}]={:#x}", k, v[k]);
            }
            std::println("");
        }
    }
}

void dumpBatches(const ow::vfs::FileSystem& fs, const std::string& rootPath, const fmt::WmoRoot& root,
                 std::size_t mat) {
    for (std::uint32_t gi = 0; gi < root.groupCount; ++gi) {
        const auto bytes = fs.read(groupPath(rootPath, gi));
        if (!bytes) {
            continue;
        }
        const auto g = fmt::parseWmoGroup(*bytes);
        if (!g) {
            continue;
        }
        for (std::size_t bi = 0; bi < g->batches.size(); ++bi) {
            const auto& b = g->batches[bi];
            if (b.material != mat) {
                continue;
            }
            std::println("g{} flags {:#x} batch {} start {} count {} minV {} maxV {}", gi, g->flags, bi, b.startIndex,
                         b.indexCount, b.minVertex, b.maxVertex);
        }
    }
}

void dumpColors(const ow::vfs::FileSystem& fs, const std::string& rootPath, std::uint32_t gi, std::size_t mat) {
    const auto bytes = fs.read(groupPath(rootPath, gi));
    if (!bytes) {
        std::println(stderr, "cannot read group");
        return;
    }
    const auto g = fmt::parseWmoGroup(*bytes);
    if (!g) {
        std::println(stderr, "{}", g.error());
        return;
    }
    std::uint64_t sr = 0;
    std::uint64_t sg = 0;
    std::uint64_t sb = 0;
    std::uint64_t sa = 0;
    std::uint64_t n = 0;
    for (const auto& b : g->batches) {
        if (b.material != mat) {
            continue;
        }
        const std::size_t end = std::min<std::size_t>(b.startIndex + b.indexCount, g->indices.size());
        for (std::size_t i = b.startIndex; i < end; ++i) {
            const auto vi = g->indices[i];
            if (vi >= g->colors.size()) {
                continue;
            }
            const auto c = g->colors[vi];
            sb += c & 0xFF;
            sg += (c >> 8) & 0xFF;
            sr += (c >> 16) & 0xFF;
            sa += (c >> 24) & 0xFF;
            ++n;
        }
    }
    if (n == 0) {
        std::println("no samples");
    } else {
        const auto count = static_cast<double>(n);
        std::println("samples {} avg rgba {:.1f} {:.1f} {:.1f} {:.1f}", n, static_cast<double>(sr) / count,
                     static_cast<double>(sg) / count, static_cast<double>(sb) / count, static_cast<double>(sa) / count);
    }
}

void dumpGroups(const ow::vfs::FileSystem& fs, const std::string& rootPath, const fmt::WmoRoot& root, const Vec& p,
                float radius, bool near, std::map<std::string, int>& hits) {
    for (std::uint32_t gi = 0; gi < root.groupCount; ++gi) {
        const auto bytes = fs.read(groupPath(rootPath, gi));
        if (!bytes) {
            std::println("g{}: cannot read", gi);
            continue;
        }
        const auto g = fmt::parseWmoGroup(*bytes);
        if (!g) {
            std::println("g{}: {}", gi, g.error());
            continue;
        }
        if (near) {
            nearFaces(root, *g, gi, p, radius, hits);
            continue;
        }
        const auto info = gi < root.groups.size() ? root.groups[gi].flags : 0U;
        std::println("g{} flags {:#x} (MOGI {:#x}) b {:.1f} {:.1f} {:.1f} .. {:.1f} {:.1f} {:.1f} batches {} tris {} "
                     "portals {}+{}",
                     gi, g->flags, info, g->bounds[0], g->bounds[1], g->bounds[2], g->bounds[3], g->bounds[4],
                     g->bounds[5], g->batches.size(), g->indices.size() / 3, g->portalStart, g->portalCount);
        if (const auto& l = g->liquid; l && !l->heights.empty()) {
            const auto [lo, hi] = std::ranges::minmax(l->heights);
            std::println("    liquid {}x{} cells from {:.1f} {:.1f}, height {:.1f} .. {:.1f}", l->xTiles, l->yTiles,
                         l->corner[0], l->corner[1], lo, hi);
        }
    }
}

} // namespace

int ow::tools::runWmo(const ow::vfs::FileSystem& fs, const std::vector<std::string>& args) {
    const bool near = !args.empty() && args[0] == "near";
    const bool mats = !args.empty() && args[0] == "materials";
    const bool batches = !args.empty() && args[0] == "batches";
    const bool colors = !args.empty() && args[0] == "colors";
    if (args.size() < 2 || (args[0] != "groups" && !near && !mats && !batches && !colors) ||
        (near && args.size() < 5) || (batches && args.size() < 3) || (colors && args.size() < 4)) {
        std::println(stderr,
                     "usage: owtool wmo (groups <root.wmo> | near <root.wmo> X Y Z [R] | materials <root.wmo> | "
                     "batches <root.wmo> <mat> | colors <root.wmo> <group> <mat>)");
        return 2;
    }
    const std::string& rootPath = args[1];
    const auto rootBytes = fs.read(rootPath);
    if (!rootBytes) {
        std::println(stderr, "cannot read {}", rootPath);
        return 1;
    }
    const auto root = fmt::parseWmoRoot(*rootBytes);
    if (!root) {
        std::println(stderr, "{}: {}", rootPath, root.error());
        return 1;
    }
    if (mats) {
        dumpMaterials(fs, rootPath, *root);
        return 0;
    }
    if (batches) {
        const auto mat = ow::core::parseNumber<std::size_t>(args[2]);
        if (!mat) {
            std::println(stderr, "not a number: {}", args[2]);
            return 2;
        }
        dumpBatches(fs, rootPath, *root, *mat);
        return 0;
    }
    if (colors) {
        const auto gi = ow::core::parseNumber<std::uint32_t>(args[2]);
        const auto mat = ow::core::parseNumber<std::size_t>(args[3]);
        if (!gi || !mat) {
            std::println(stderr, "bad args");
            return 2;
        }
        dumpColors(fs, rootPath, *gi, *mat);
        return 0;
    }
    Vec p{};
    float radius = 3.0f;
    if (near && !parsePoint(args, p, radius)) {
        return 2;
    }
    std::map<std::string, int> hits; // group/face/batch/material line -> triangles
    dumpGroups(fs, rootPath, *root, p, radius, near, hits);
    for (const auto& [line, n] : hits) {
        std::println("{:5} {}", n, line);
    }
    return 0;
}
