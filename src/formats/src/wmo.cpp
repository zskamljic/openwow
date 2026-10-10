#include "ow/formats/wmo.hpp"

#include "chunks.hpp"

#include <format>

namespace ow::formats {

std::expected<WmoRoot, std::string> parseWmoRoot(std::span<const std::uint8_t> bytes) {
    WmoRoot root;
    std::span<const std::uint8_t> motx, modn;
    bool sawHeader = false;
    std::vector<Chunk> momt, mods;
    for (const auto& c : topLevelChunks(bytes)) {
        if (c.magic == fourcc("MVER")) {
            if (read<std::uint32_t>(c.data, 0) != 17) return std::unexpected("unsupported WMO version");
        } else if (c.magic == fourcc("MOHD")) {
            root.groupCount = read<std::uint32_t>(c.data, 4);
            root.ambientColor = read<std::uint32_t>(c.data, 28);
            root.flags = read<std::uint16_t>(c.data, 60);
            sawHeader = true;
        } else if (c.magic == fourcc("MOTX")) {
            motx = c.data;
        } else if (c.magic == fourcc("MOMT")) {
            momt.push_back(c);
        } else if (c.magic == fourcc("MOGI")) {
            for (std::size_t o = 0; o + 32 <= c.data.size(); o += 32) {
                WmoGroupInfo g;
                g.flags = read<std::uint32_t>(c.data, o);
                for (std::size_t k = 0; k < 6; ++k) g.bounds[k] = read<float>(c.data, o + 4 + k * 4);
                root.groups.push_back(g);
            }
        } else if (c.magic == fourcc("MODS")) {
            mods.push_back(c);
        } else if (c.magic == fourcc("MODN")) {
            modn = c.data;
        } else if (c.magic == fourcc("MODD")) {
            for (std::size_t o = 0; o + 40 <= c.data.size(); o += 40) {
                WmoDoodadDef d;
                d.nameOffset = read<std::uint32_t>(c.data, o) & 0x00FFFFFF;
                for (std::size_t k = 0; k < 3; ++k) d.position[k] = read<float>(c.data, o + 4 + k * 4);
                for (std::size_t k = 0; k < 4; ++k) d.rotation[k] = read<float>(c.data, o + 16 + k * 4);
                d.scale = read<float>(c.data, o + 32);
                d.color = read<std::uint32_t>(c.data, o + 36);
                root.doodads.push_back(d);
            }
        }
    }
    if (!sawHeader) return std::unexpected("WMO root has no MOHD");
    for (const auto& c : momt) { // texture names are offsets into MOTX, so resolve after the loop
        for (std::size_t o = 0; o + 64 <= c.data.size(); o += 64) {
            WmoMaterial m;
            m.flags = read<std::uint32_t>(c.data, o);
            m.shader = read<std::uint32_t>(c.data, o + 4);
            m.blendMode = read<std::uint32_t>(c.data, o + 8);
            m.texture1 = stringAt(motx, read<std::uint32_t>(c.data, o + 12));
            m.color1 = read<std::uint32_t>(c.data, o + 16);
            m.texture2 = stringAt(motx, read<std::uint32_t>(c.data, o + 24));
            root.materials.push_back(std::move(m));
        }
    }
    for (const auto& c : mods) {
        for (std::size_t o = 0; o + 32 <= c.data.size(); o += 32) {
            WmoDoodadSet set;
            set.name = stringAt(c.data.subspan(o, 20), 0);
            set.first = read<std::uint32_t>(c.data, o + 20);
            set.count = read<std::uint32_t>(c.data, o + 24);
            root.doodadSets.push_back(std::move(set));
        }
    }
    root.doodadNames.assign(modn.begin(), modn.end());
    return root;
}

std::expected<WmoGroup, std::string> parseWmoGroup(std::span<const std::uint8_t> bytes) {
    std::optional<Chunk> mogp;
    for (const auto& c : topLevelChunks(bytes)) {
        if (c.magic == fourcc("MVER") && read<std::uint32_t>(c.data, 0) != 17) return std::unexpected("unsupported WMO version");
        if (c.magic == fourcc("MOGP")) mogp = c;
    }
    if (!mogp) return std::unexpected("WMO group has no MOGP");
    const auto d = mogp->data;
    constexpr std::size_t kHeader = 0x44;
    if (d.size() < kHeader) return std::unexpected("truncated MOGP header");

    WmoGroup g;
    g.flags = read<std::uint32_t>(d, 8);
    for (std::size_t k = 0; k < 6; ++k) g.bounds[k] = read<float>(d, 12 + k * 4);
    g.transBatchCount = read<std::uint16_t>(d, 40);
    g.intBatchCount = read<std::uint16_t>(d, 42);
    g.extBatchCount = read<std::uint16_t>(d, 44);

    bool firstColors = true;
    for (const auto& c : topLevelChunks(d.subspan(kHeader))) {
        const auto s = c.data;
        if (c.magic == fourcc("MOVI")) {
            g.indices.resize(s.size() / 2);
            std::memcpy(g.indices.data(), s.data(), g.indices.size() * 2);
        } else if (c.magic == fourcc("MOVT")) {
            g.positions.resize(s.size() / 12);
            std::memcpy(g.positions.data(), s.data(), g.positions.size() * 12);
        } else if (c.magic == fourcc("MONR")) {
            g.normals.resize(s.size() / 12);
            std::memcpy(g.normals.data(), s.data(), g.normals.size() * 12);
        } else if (c.magic == fourcc("MOTV") && g.uvs.empty()) { // first UV set only for now
            g.uvs.resize(s.size() / 8);
            std::memcpy(g.uvs.data(), s.data(), g.uvs.size() * 8);
        } else if (c.magic == fourcc("MOCV") && firstColors) {
            g.colors.resize(s.size() / 4);
            std::memcpy(g.colors.data(), s.data(), g.colors.size() * 4);
            firstColors = false;
        } else if (c.magic == fourcc("MOBA")) {
            for (std::size_t o = 0; o + 24 <= s.size(); o += 24) {
                WmoBatch b;
                b.startIndex = read<std::uint32_t>(s, o + 12);
                b.indexCount = read<std::uint16_t>(s, o + 16);
                b.minVertex = read<std::uint16_t>(s, o + 18);
                b.maxVertex = read<std::uint16_t>(s, o + 20);
                b.flags = read<std::uint8_t>(s, o + 22);
                b.material = read<std::uint8_t>(s, o + 23);
                g.batches.push_back(b);
            }
        }
    }
    if (g.positions.empty()) return std::unexpected("WMO group has no vertices");
    if (g.normals.size() != g.positions.size() || g.uvs.size() != g.positions.size())
        return std::unexpected(std::format("WMO group vertex streams disagree ({} pos, {} nrm, {} uv)", g.positions.size(),
                                           g.normals.size(), g.uvs.size()));
    for (const auto& b : g.batches) {
        if (b.startIndex + b.indexCount > g.indices.size()) return std::unexpected("WMO batch indexes past MOVI");
    }
    return g;
}

std::string wmoGroupPath(std::string_view rootPath, std::uint32_t index) {
    std::string base(rootPath);
    if (base.size() > 4) base.resize(base.size() - 4); // ".wmo"
    return std::format("{}_{:03}.wmo", base, index);
}

} // namespace ow::formats
