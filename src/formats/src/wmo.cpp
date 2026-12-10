#include "ow/formats/wmo.hpp"

#include "chunks.hpp"

#include "ow/core/bytes.hpp"

#include <cmath>
#include <cstring>
#include <format>

namespace ow::formats {
namespace {

// orig: MLIQ is read in CMapObjGroup's optional-chunk reader @ 0x7D7C30 (flag 0x1000)
std::expected<WmoLiquid, std::string> parseMliq(std::span<const std::uint8_t> s) {
    constexpr std::size_t kHeader = 0x1E;
    constexpr std::uint32_t kMaxSide = 1024;
    if (s.size() < kHeader) {
        return std::unexpected("truncated MLIQ header");
    }
    WmoLiquid l;
    l.xVerts = core::readAt<std::uint32_t>(s, 0);
    l.yVerts = core::readAt<std::uint32_t>(s, 4);
    l.xTiles = core::readAt<std::uint32_t>(s, 8);
    l.yTiles = core::readAt<std::uint32_t>(s, 12);
    for (std::size_t k = 0; k < 3; ++k) {
        l.corner[k] = core::readAt<float>(s, 16 + k * 4);
    }
    l.material = core::readAt<std::uint16_t>(s, 28);
    if (l.xVerts > kMaxSide || l.yVerts > kMaxSide || l.xTiles > kMaxSide || l.yTiles > kMaxSide) {
        return std::unexpected("MLIQ grid too large");
    }
    if (l.xTiles + 1 != l.xVerts || l.yTiles + 1 != l.yVerts) {
        return std::unexpected(
            std::format("MLIQ grid mismatch ({}x{} vertices for {}x{} tiles)", l.xVerts, l.yVerts, l.xTiles, l.yTiles));
    }
    const std::size_t vertexCount = std::size_t{l.xVerts} * l.yVerts;
    const std::size_t tileCount = std::size_t{l.xTiles} * l.yTiles;
    if (s.size() < kHeader + vertexCount * 8 + tileCount) {
        return std::unexpected("truncated MLIQ data");
    }
    l.data.resize(vertexCount);
    l.heights.resize(vertexCount);
    for (std::size_t i = 0; i < vertexCount; ++i) {
        const std::size_t o = kHeader + i * 8;
        std::memcpy(l.data[i].data(), s.subspan(o, 4).data(), 4);
        l.heights[i] = core::readAt<float>(s, o + 4);
    }
    const auto tiles = s.subspan(kHeader + vertexCount * 8, tileCount);
    l.tiles.assign(tiles.begin(), tiles.end());
    return l;
}

} // namespace

std::array<float, 2> WmoLiquid::uv(std::size_t i) const {
    std::int16_t u = 0;
    std::int16_t v = 0;
    std::memcpy(&u, data[i].data(), 2);
    std::memcpy(&v, &data[i][2], 2);
    return {
        static_cast<float>(u) / 256.0f,
        static_cast<float>(v) / 256.0f,
    }; // orig: 0x7A7B00 scales by 1/256 (0x00A3FDC8)
}

std::uint32_t wmoLiquidType(std::uint16_t rootFlags, const WmoGroup& group) {
    std::uint32_t id = group.groupLiquid;
    if ((rootFlags & 0x4) == 0) {
        id = id == 15 ? 0 : id + 1; // old files store kind + 1 (15 = none)
    }
    // With no type in the header, the first cell that has liquid decides (its kind + 1).
    if (id == 0 && group.liquid) {
        for (const auto t : group.liquid->tiles) {
            if ((t & 0x0F) != 0x0F) {
                id = (t & 0x0F) + 1u;
                break;
            }
        }
    }
    // The basic ids 1..20 (water, ocean, magma, slime and their slow/fast/WMO variants) become the
    // WMO liquid types; wmoGroupFlag::kOceanLiquid turns water into WMO ocean.
    if (id != 0 && id < 21) {
        switch ((id - 1) & 3) {
        case 0: return (group.flags & wmoGroupFlag::kOceanLiquid) != 0 ? 14 : 13; // WMO Water / WMO Ocean
        case 1: return 14;                                                        // WMO Ocean
        case 2: return 19;                                                        // WMO Magma
        default: return 20;                                                       // 3: WMO Slime
        }
    }
    return id;
}

namespace {

// MFOG (48 bytes each, orig: CMapObj+0x158, count = size / 0x30).
void readFogs(WmoRoot& root, std::span<const std::uint8_t> d) {
    for (std::size_t o = 0; o + 48 <= d.size(); o += 48) {
        WmoFog f;
        f.flags = core::readAt<std::uint32_t>(d, o);
        for (std::size_t k = 0; k < 3; ++k) {
            f.position[k] = core::readAt<float>(d, o + 4 + k * 4);
        }
        f.innerRadius = core::readAt<float>(d, o + 16);
        f.outerRadius = core::readAt<float>(d, o + 20);
        f.fog = {
            .end = core::readAt<float>(d, o + 24),
            .startScalar = core::readAt<float>(d, o + 28),
            .color = core::readAt<std::uint32_t>(d, o + 32),
        };
        f.underwater = {
            .end = core::readAt<float>(d, o + 36),
            .startScalar = core::readAt<float>(d, o + 40),
            .color = core::readAt<std::uint32_t>(d, o + 44),
        };
        root.fogs.push_back(f);
    }
}

} // namespace

namespace {

// MOGI: 32 bytes per group, its flags and bounds.
void readGroupInfos(WmoRoot& root, std::span<const std::uint8_t> d) {
    for (std::size_t o = 0; o + 32 <= d.size(); o += 32) {
        WmoGroupInfo g;
        g.flags = core::readAt<std::uint32_t>(d, o);
        for (std::size_t k = 0; k < 6; ++k) {
            g.bounds[k] = core::readAt<float>(d, o + 4 + k * 4);
        }
        root.groups.push_back(g);
    }
}

// MOPR: 8 bytes per portal reference.
void readPortalRefs(WmoRoot& root, std::span<const std::uint8_t> d) {
    for (std::size_t o = 0; o + 8 <= d.size(); o += 8) {
        root.portalRefs.push_back({
            .portal = core::readAt<std::uint16_t>(d, o),
            .group = core::readAt<std::uint16_t>(d, o + 2),
            .side = core::readAt<std::int16_t>(d, o + 4),
        });
    }
}

// MOPT: 20 bytes per portal, its vertex range and plane.
void readPortals(WmoRoot& root, std::span<const std::uint8_t> d) {
    for (std::size_t o = 0; o + 20 <= d.size(); o += 20) {
        WmoPortal p;
        p.startVertex = core::readAt<std::uint16_t>(d, o);
        p.vertexCount = core::readAt<std::uint16_t>(d, o + 2);
        for (std::size_t k = 0; k < 4; ++k) {
            p.plane[k] = core::readAt<float>(d, o + 4 + k * 4);
        }
        root.portals.push_back(p);
    }
}

// MOPV: the portal vertices.
void readPortalVertices(WmoRoot& root, std::span<const std::uint8_t> d) {
    for (std::size_t o = 0; o + 12 <= d.size(); o += 12) {
        root.portalVertices.push_back({
            core::readAt<float>(d, o),
            core::readAt<float>(d, o + 4),
            core::readAt<float>(d, o + 8),
        });
    }
}

// MCVP: the convex volume planes.
void readConvexVolumePlanes(WmoRoot& root, std::span<const std::uint8_t> d) {
    for (std::size_t o = 0; o + 16 <= d.size(); o += 16) {
        root.convexVolumePlanes.push_back({
            core::readAt<float>(d, o),
            core::readAt<float>(d, o + 4),
            core::readAt<float>(d, o + 8),
            core::readAt<float>(d, o + 12),
        });
    }
}

// MODD: 40 bytes per doodad placement.
void readDoodadDefs(WmoRoot& root, std::span<const std::uint8_t> d) {
    for (std::size_t o = 0; o + 40 <= d.size(); o += 40) {
        WmoDoodadDef def;
        def.nameOffset = core::readAt<std::uint32_t>(d, o) & 0x00FFFFFF;
        for (std::size_t k = 0; k < 3; ++k) {
            def.position[k] = core::readAt<float>(d, o + 4 + k * 4);
        }
        for (std::size_t k = 0; k < 4; ++k) {
            def.rotation[k] = core::readAt<float>(d, o + 16 + k * 4);
        }
        def.scale = core::readAt<float>(d, o + 32);
        def.color = core::readAt<std::uint32_t>(d, o + 36);
        root.doodads.push_back(def);
    }
}

// MOMT: 64 bytes per material; its texture names are offsets into MOTX.
void readMaterials(WmoRoot& root, std::span<const std::uint8_t> d, std::span<const std::uint8_t> motx) {
    for (std::size_t o = 0; o + 64 <= d.size(); o += 64) {
        WmoMaterial m;
        m.flags = core::readAt<std::uint32_t>(d, o);
        m.shader = core::readAt<std::uint32_t>(d, o + 4);
        m.blendMode = core::readAt<std::uint32_t>(d, o + 8);
        m.texture1 = stringAt(motx, core::readAt<std::uint32_t>(d, o + 12));
        m.color1 = core::readAt<std::uint32_t>(d, o + 16);
        m.texture2 = stringAt(motx, core::readAt<std::uint32_t>(d, o + 24));
        m.color2 = core::readAt<std::uint32_t>(d, o + 28);
        root.materials.push_back(std::move(m));
    }
}

// MODS: 32 bytes per doodad set, its name and range of MODD entries.
void readDoodadSets(WmoRoot& root, std::span<const std::uint8_t> d) {
    for (std::size_t o = 0; o + 32 <= d.size(); o += 32) {
        WmoDoodadSet set;
        set.name = stringAt(d.subspan(o, 20), 0);
        set.first = core::readAt<std::uint32_t>(d, o + 20);
        set.count = core::readAt<std::uint32_t>(d, o + 24);
        root.doodadSets.push_back(std::move(set));
    }
}

} // namespace

std::expected<WmoRoot, std::string> parseWmoRoot(std::span<const std::uint8_t> bytes) {
    WmoRoot root;
    std::span<const std::uint8_t> motx;
    std::span<const std::uint8_t> modn;
    bool sawHeader = false;
    std::vector<Chunk> momt;
    std::vector<Chunk> mods;
    for (const auto& c : topLevelChunks(bytes)) {
        if (c.magic == fourcc("MVER")) {
            if (core::readAt<std::uint32_t>(c.data, 0) != 17) {
                return std::unexpected("unsupported WMO version");
            }
        } else if (c.magic == fourcc("MOHD")) {
            root.groupCount = core::readAt<std::uint32_t>(c.data, 4);
            root.ambientColor = core::readAt<std::uint32_t>(c.data, 28);
            root.wmoId = core::readAt<std::uint32_t>(c.data, 32);
            for (std::size_t k = 0; k < root.bounds.size(); ++k) {
                root.bounds.at(k) = core::readAt<float>(c.data, 36 + (k * 4));
            }
            root.flags = core::readAt<std::uint16_t>(c.data, 60);
            sawHeader = true;
        } else if (c.magic == fourcc("MOTX")) {
            motx = c.data;
        } else if (c.magic == fourcc("MOMT")) {
            momt.push_back(c);
        } else if (c.magic == fourcc("MOGI")) {
            readGroupInfos(root, c.data);
        } else if (c.magic == fourcc("MODS")) {
            mods.push_back(c);
        } else if (c.magic == fourcc("MODN")) {
            modn = c.data;
        } else if (c.magic == fourcc("MOPR")) {
            readPortalRefs(root, c.data);
        } else if (c.magic == fourcc("MOPT")) {
            readPortals(root, c.data);
        } else if (c.magic == fourcc("MOPV")) {
            readPortalVertices(root, c.data);
        } else if (c.magic == fourcc("MFOG")) {
            readFogs(root, c.data);
        } else if (c.magic == fourcc("MCVP")) {
            readConvexVolumePlanes(root, c.data);
        } else if (c.magic == fourcc("MODD")) {
            readDoodadDefs(root, c.data);
        }
    }
    if (!sawHeader) {
        return std::unexpected("WMO root has no MOHD");
    }
    for (const auto& c : momt) { // texture names are offsets into MOTX, so resolve after the loop
        readMaterials(root, c.data, motx);
    }
    for (const auto& c : mods) {
        readDoodadSets(root, c.data);
    }
    root.doodadNames.assign(modn.begin(), modn.end());
    return root;
}

namespace {

// A chunk of fixed-size records copied as they are (`size` bytes each; a partial last one is dropped).
template <typename T> void copyRecords(std::vector<T>& out, std::span<const std::uint8_t> s, std::size_t size) {
    out.resize(s.size() / size);
    std::memcpy(out.data(), s.data(), out.size() * size);
}

// MOGP's header: flags, bounds, batch counts, portals, fogs, the group liquid.
void readGroupHeader(WmoGroup& g, std::span<const std::uint8_t> d) {
    g.flags = core::readAt<std::uint32_t>(d, 8);
    for (std::size_t k = 0; k < 6; ++k) {
        g.bounds[k] = core::readAt<float>(d, 12 + k * 4);
    }
    g.transBatchCount = core::readAt<std::uint16_t>(d, 40);
    g.intBatchCount = core::readAt<std::uint16_t>(d, 42);
    g.extBatchCount = core::readAt<std::uint16_t>(d, 44);
    g.portalStart = core::readAt<std::uint16_t>(d, 36);
    g.portalCount = core::readAt<std::uint16_t>(d, 38);
    for (std::size_t k = 0; k < 4; ++k) {
        g.fogIds[k] = core::readAt<std::uint8_t>(d, 48 + k);
    }
    g.groupLiquid = core::readAt<std::uint32_t>(d, 52);
    g.wmoGroupId = core::readAt<std::int32_t>(d, 56);
}

// MOBN: 16 bytes per BSP node.
void readBspNodes(WmoGroup& g, std::span<const std::uint8_t> s) {
    for (std::size_t o = 0; o + 16 <= s.size(); o += 16) {
        g.bspNodes.push_back({
            .flags = core::readAt<std::uint16_t>(s, o),
            .negative = core::readAt<std::int16_t>(s, o + 2),
            .positive = core::readAt<std::int16_t>(s, o + 4),
            .faceCount = core::readAt<std::uint16_t>(s, o + 6),
            .firstFace = core::readAt<std::uint32_t>(s, o + 8),
            .distance = core::readAt<float>(s, o + 12),
        });
    }
}

// MOBA: 24 bytes per render batch.
void readBatches(WmoGroup& g, std::span<const std::uint8_t> s) {
    for (std::size_t o = 0; o + 24 <= s.size(); o += 24) {
        WmoBatch b;
        b.startIndex = core::readAt<std::uint32_t>(s, o + 12);
        b.indexCount = core::readAt<std::uint16_t>(s, o + 16);
        b.minVertex = core::readAt<std::uint16_t>(s, o + 18);
        b.maxVertex = core::readAt<std::uint16_t>(s, o + 20);
        b.flags = core::readAt<std::uint8_t>(s, o + 22);
        b.material = core::readAt<std::uint8_t>(s, o + 23);
        g.batches.push_back(b);
    }
}

// The vertex streams agree and every batch stays inside MOVI.
std::expected<void, std::string> checkGroupStreams(const WmoGroup& g) {
    if (g.positions.empty()) {
        return std::unexpected("WMO group has no vertices");
    }
    if (g.normals.size() != g.positions.size() || g.uvs.size() != g.positions.size()) {
        return std::unexpected(std::format("WMO group vertex streams disagree ({} pos, {} nrm, {} uv)",
                                           g.positions.size(), g.normals.size(), g.uvs.size()));
    }
    for (const auto& b : g.batches) {
        if (b.startIndex + b.indexCount > g.indices.size()) {
            return std::unexpected("WMO batch indexes past MOVI");
        }
    }
    return {};
}

// One of MOGP's subchunks into the group (the first MOTV and MOCV only; `firstColors` says whether one was read).
std::expected<void, std::string> readGroupChunk(WmoGroup& g, const Chunk& c, bool& firstColors) {
    const auto s = c.data;
    if (c.magic == fourcc("MOVI")) {
        copyRecords(g.indices, s, 2);
    } else if (c.magic == fourcc("MOVT")) {
        copyRecords(g.positions, s, 12);
    } else if (c.magic == fourcc("MONR")) {
        copyRecords(g.normals, s, 12);
    } else if (c.magic == fourcc("MOTV") && g.uvs.empty()) { // first UV set only for now
        copyRecords(g.uvs, s, 8);
    } else if (c.magic == fourcc("MOCV") && firstColors) {
        copyRecords(g.colors, s, 4);
        firstColors = false;
    } else if (c.magic == fourcc("MOBN")) {
        readBspNodes(g, s);
    } else if (c.magic == fourcc("MOPY")) {
        g.faceFlags.resize(s.size() / 2);
        for (std::size_t i = 0; i < g.faceFlags.size(); ++i) {
            g.faceFlags[i] = s[i * 2];
        }
    } else if (c.magic == fourcc("MODR")) {
        copyRecords(g.doodadRefs, s, 2);
    } else if (c.magic == fourcc("MOBR")) {
        copyRecords(g.bspFaces, s, 2);
    } else if (c.magic == fourcc("MLIQ")) {
        auto liquid = parseMliq(s);
        if (!liquid) {
            return std::unexpected(liquid.error());
        }
        g.liquid = std::move(*liquid);
    } else if (c.magic == fourcc("MOBA")) {
        readBatches(g, s);
    }
    return {};
}

} // namespace

std::expected<WmoGroup, std::string> parseWmoGroup(std::span<const std::uint8_t> bytes) {
    std::optional<Chunk> mogp;
    for (const auto& c : topLevelChunks(bytes)) {
        if (c.magic == fourcc("MVER") && core::readAt<std::uint32_t>(c.data, 0) != 17) {
            return std::unexpected("unsupported WMO version");
        }
        if (c.magic == fourcc("MOGP")) {
            mogp = c;
        }
    }
    if (!mogp) {
        return std::unexpected("WMO group has no MOGP");
    }
    const auto d = mogp->data;
    constexpr std::size_t kHeader = 0x44;
    if (d.size() < kHeader) {
        return std::unexpected("truncated MOGP header");
    }

    WmoGroup g;
    readGroupHeader(g, d);
    bool firstColors = true;
    for (const auto& c : topLevelChunks(d.subspan(kHeader))) {
        if (auto read = readGroupChunk(g, c, firstColors); !read) {
            return std::unexpected(std::move(read.error()));
        }
    }
    if (auto streams = checkGroupStreams(g); !streams) {
        return std::unexpected(std::move(streams.error()));
    }
    return g;
}

namespace {

// The height of `face` under p (its xy projection holds p and it is not above p), or nothing.
std::optional<float> faceHeightBelow(const WmoGroup& g, std::uint32_t face, const std::array<float, 3>& p) {
    const std::size_t i = std::size_t{face} * 3;
    if (i + 2 >= g.indices.size()) {
        return std::nullopt;
    }
    const auto& a = g.positions[g.indices[i]];
    const auto& b = g.positions[g.indices[i + 1]];
    const auto& c = g.positions[g.indices[i + 2]];
    // Barycentric coordinates of p in the triangle's xy projection.
    const float d = (b[1] - c[1]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[1] - c[1]);
    if (std::abs(d) < 1e-6f) {
        return std::nullopt; // vertical face
    }
    const float u = ((b[1] - c[1]) * (p[0] - c[0]) + (c[0] - b[0]) * (p[1] - c[1])) / d;
    const float v = ((c[1] - a[1]) * (p[0] - c[0]) + (a[0] - c[0]) * (p[1] - c[1])) / d;
    if (u < 0.0f || v < 0.0f || u + v > 1.0f) {
        return std::nullopt;
    }
    const float z = u * a[2] + v * b[2] + (1.0f - u - v) * c[2];
    return z <= p[2] ? std::optional<float>(z) : std::nullopt;
}

} // namespace

namespace {

// The BSP leaves a vertical ray down from p can reach, each leaf's faces given to `testFace`: a vertical ray only
// crosses z planes; for x/y planes it stays on p's side.
constexpr int kMaxBspDepth = 64;
// NOLINTBEGIN(misc-no-recursion) BSP traversal stops past the depth bound kMaxBspDepth.
template <typename TestFace>
void walkBspDown(const WmoGroup& g, const std::array<float, 3>& p, std::int16_t index, int depth,
                 const TestFace& testFace) {
    if (index < 0 || static_cast<std::size_t>(index) >= g.bspNodes.size() || depth > kMaxBspDepth) {
        return;
    }
    const auto& n = g.bspNodes[static_cast<std::size_t>(index)];
    if (n.leaf()) {
        for (std::uint32_t k = 0; k < n.faceCount; ++k) {
            if (const std::size_t f = std::size_t{n.firstFace} + k; f < g.bspFaces.size()) {
                testFace(g.bspFaces[f]);
            }
        }
        return;
    }
    const int axis = n.flags & 0x3;
    if (axis > 2) {
        return;
    }
    const float c = p[static_cast<std::size_t>(axis)];
    // Downwards from c (z), or the side(s) of an x/y plane p is on.
    if (axis == 2 || c <= n.distance) {
        walkBspDown(g, p, n.negative, depth + 1, testFace);
    }
    if (c >= n.distance) {
        walkBspDown(g, p, n.positive, depth + 1, testFace);
    }
}
// NOLINTEND(misc-no-recursion)

} // namespace

std::optional<float> WmoGroup::floorBelow(const std::array<float, 3>& p) const {
    const auto below = faceBelow(p);
    return below ? std::optional<float>(below->z) : std::nullopt;
}

std::optional<WmoGroup::FaceBelow> WmoGroup::faceBelow(const std::array<float, 3>& p, std::uint8_t skipFlags) const {
    std::optional<FaceBelow> best;
    const auto testFace = [&](std::uint32_t face) {
        if (skipFlags != 0 && face < faceFlags.size() && (faceFlags[face] & skipFlags) != 0) {
            return;
        }
        if (const auto z = faceHeightBelow(*this, face, p); z && (!best || *z > best->z)) {
            best = FaceBelow{.face = face, .z = *z};
        }
    };
    if (bspNodes.empty()) {
        for (std::uint32_t f = 0; f < indices.size() / 3; ++f) {
            testFace(f);
        }
    } else {
        walkBspDown(*this, p, 0, 0, testFace);
    }
    return best;
}

std::string wmoGroupPath(std::string_view rootPath, std::uint32_t index) {
    std::string base(rootPath);
    if (base.size() > 4) {
        base.resize(base.size() - 4); // ".wmo"
    }
    return std::format("{}_{:03}.wmo", base, index);
}

} // namespace ow::formats
