#include "ow/formats/adt.hpp"

#include <cmath>
#include <cstring>
#include <format>

namespace ow::formats {
namespace {

// IFF-style chunk: u32 magic (stored byte-reversed, e.g. "REVM" for MVER), u32 size, data.
constexpr std::uint32_t fourcc(const char (&s)[5]) {
    return (std::uint32_t(s[0]) << 24) | (std::uint32_t(s[1]) << 16) | (std::uint32_t(s[2]) << 8) | std::uint32_t(s[3]);
}

struct Chunk {
    std::uint32_t magic;
    std::span<const std::uint8_t> data;
    std::size_t offset; // of the 8-byte header within the parent
};

template <typename T>
T read(std::span<const std::uint8_t> d, std::size_t off) {
    T v{};
    if (off + sizeof(T) <= d.size()) std::memcpy(&v, d.data() + off, sizeof(T));
    return v;
}

std::optional<Chunk> chunkAt(std::span<const std::uint8_t> d, std::size_t off) {
    if (off + 8 > d.size()) return std::nullopt;
    const auto magic = read<std::uint32_t>(d, off);
    auto size = static_cast<std::size_t>(read<std::uint32_t>(d, off + 4));
    if (off + 8 + size > d.size()) size = d.size() - off - 8; // tolerate a short final chunk
    return Chunk{magic, d.subspan(off + 8, size), off};
}

std::vector<Chunk> topLevelChunks(std::span<const std::uint8_t> d) {
    std::vector<Chunk> out;
    for (std::size_t off = 0; off + 8 <= d.size();) {
        auto c = chunkAt(d, off);
        out.push_back(*c);
        off += 8 + c->data.size();
    }
    return out;
}

std::vector<std::string> splitStrings(std::span<const std::uint8_t> d) {
    std::vector<std::string> out;
    std::size_t start = 0;
    for (std::size_t i = 0; i < d.size(); ++i) {
        if (d[i] == 0) {
            if (i > start) out.emplace_back(reinterpret_cast<const char*>(d.data() + start), i - start);
            start = i + 1;
        }
    }
    return out;
}

// Decodes one layer's alpha map into 64x64 8-bit values.
void decodeAlpha(std::span<const std::uint8_t> mcal, const AdtLayer& layer, bool bigAlpha, bool fixAlpha,
                 std::array<std::uint8_t, 64 * 64>& out) {
    out.fill(0);
    if (layer.alphaOffset >= mcal.size()) return;
    const auto src = mcal.subspan(layer.alphaOffset);
    if (layer.flags & 0x200) { // RLE-compressed 8-bit
        std::size_t o = 0, i = 0;
        while (o < out.size() && i < src.size()) {
            const std::uint8_t info = src[i++];
            const std::size_t count = info & 0x7F;
            if (info & 0x80) { // fill
                const std::uint8_t v = i < src.size() ? src[i++] : 0;
                for (std::size_t k = 0; k < count && o < out.size(); ++k) out[o++] = v;
            } else { // copy
                for (std::size_t k = 0; k < count && o < out.size() && i < src.size(); ++k) out[o++] = src[i++];
            }
        }
    } else if (bigAlpha) {
        std::memcpy(out.data(), src.data(), std::min(src.size(), out.size()));
    } else { // 4-bit, low nibble first
        for (std::size_t i = 0; i < 2048 && i < src.size(); ++i) {
            out[i * 2] = static_cast<std::uint8_t>((src[i] & 0x0F) * 17);
            out[i * 2 + 1] = static_cast<std::uint8_t>((src[i] >> 4) * 17);
        }
        if (fixAlpha) { // only 63x63 texels are meaningful: replicate the last row and column
            for (int y = 0; y < 64; ++y) out[y * 64 + 63] = out[y * 64 + 62];
            for (int x = 0; x < 64; ++x) out[63 * 64 + x] = out[62 * 64 + x];
        }
    }
}

} // namespace

std::array<float, 3> AdtChunk::vertexPosition(int i) const {
    const int row2 = i / 17;     // pair of (outer, inner) rows
    const int rem = i % 17;      // 0..8 outer, 9..16 inner
    const bool inner = rem >= 9;
    const float row = static_cast<float>(row2) + (inner ? 0.5f : 0.0f);
    const float col = static_cast<float>(inner ? rem - 9 : rem) + (inner ? 0.5f : 0.0f);
    return {position[0] - row * kUnitSize, position[1] - col * kUnitSize, position[2] + heights[static_cast<std::size_t>(i)]};
}

std::expected<WdtFile, std::string> parseWdt(std::span<const std::uint8_t> bytes) {
    WdtFile wdt;
    bool sawMain = false;
    for (const auto& c : topLevelChunks(bytes)) {
        if (c.magic == fourcc("MPHD")) wdt.flags = read<std::uint32_t>(c.data, 0);
        else if (c.magic == fourcc("MAIN")) {
            if (c.data.size() < 64 * 64 * 8) return std::unexpected("WDT MAIN chunk too small");
            for (std::size_t i = 0; i < 64 * 64; ++i) wdt.tiles[i] = read<std::uint32_t>(c.data, i * 8);
            sawMain = true;
        } else if (c.magic == fourcc("MWMO")) {
            auto names = splitStrings(c.data);
            if (!names.empty()) wdt.globalWmo = names.front();
        }
    }
    if (!sawMain) return std::unexpected("WDT has no MAIN chunk");
    return wdt;
}

std::expected<AdtFile, std::string> parseAdt(std::span<const std::uint8_t> bytes, bool bigAlpha) {
    AdtFile adt;
    for (const auto& c : topLevelChunks(bytes)) {
        if (c.magic == fourcc("MTEX")) {
            adt.textures = splitStrings(c.data);
        } else if (c.magic == fourcc("MCNK")) {
            const auto d = c.data; // 0x80-byte header, sub-chunks addressed by offsets from the MCNK header start
            if (d.size() < 0x80) return std::unexpected("truncated MCNK header");
            const auto whole = bytes.subspan(c.offset, 8 + d.size());
            AdtChunk chunk;
            chunk.flags = read<std::uint32_t>(d, 0x00);
            chunk.indexX = read<std::uint32_t>(d, 0x04);
            chunk.indexY = read<std::uint32_t>(d, 0x08);
            const auto layerCount = read<std::uint32_t>(d, 0x0C);
            const auto ofsHeight = read<std::uint32_t>(d, 0x14);
            const auto ofsNormal = read<std::uint32_t>(d, 0x18);
            const auto ofsLayer = read<std::uint32_t>(d, 0x1C);
            const auto ofsAlpha = read<std::uint32_t>(d, 0x24);
            const auto ofsShadow = read<std::uint32_t>(d, 0x2C);
            chunk.areaId = read<std::uint32_t>(d, 0x34);
            chunk.holes = read<std::uint16_t>(d, 0x3C);
            chunk.position = {read<float>(d, 0x68), read<float>(d, 0x6C), read<float>(d, 0x70)};

            if (auto mcvt = chunkAt(whole, ofsHeight); mcvt && mcvt->magic == fourcc("MCVT")) {
                for (int i = 0; i < kChunkVertices; ++i)
                    chunk.heights[static_cast<std::size_t>(i)] = read<float>(mcvt->data, static_cast<std::size_t>(i) * 4);
            } else {
                return std::unexpected(std::format("MCNK {},{}: missing MCVT", chunk.indexX, chunk.indexY));
            }
            if (auto mcnr = chunkAt(whole, ofsNormal); mcnr && mcnr->magic == fourcc("MCNR")) {
                for (int i = 0; i < kChunkVertices; ++i)
                    for (int k = 0; k < 3; ++k)
                        chunk.normals[static_cast<std::size_t>(i)][static_cast<std::size_t>(k)] =
                            read<std::int8_t>(mcnr->data, static_cast<std::size_t>(i * 3 + k));
            }
            if (auto mcly = chunkAt(whole, ofsLayer); mcly && mcly->magic == fourcc("MCLY")) {
                for (std::uint32_t l = 0; l < layerCount && l < 4; ++l) {
                    const std::size_t o = l * 16;
                    chunk.layers.push_back({read<std::uint32_t>(mcly->data, o), read<std::uint32_t>(mcly->data, o + 4),
                                            read<std::uint32_t>(mcly->data, o + 8), read<std::uint32_t>(mcly->data, o + 12)});
                }
            }
            std::span<const std::uint8_t> mcalData;
            if (auto mcal = chunkAt(whole, ofsAlpha); ofsAlpha && mcal && mcal->magic == fourcc("MCAL"))
                mcalData = mcal->data;
            const bool fixAlpha = (chunk.flags & 0x8000) == 0;
            chunk.alpha.resize(chunk.layers.size());
            for (std::size_t l = 0; l < chunk.layers.size(); ++l) {
                if (l == 0 || !(chunk.layers[l].flags & 0x100)) chunk.alpha[l].fill(l == 0 ? 255 : 0);
                else decodeAlpha(mcalData, chunk.layers[l], bigAlpha, fixAlpha, chunk.alpha[l]);
            }
            if (chunk.flags & 0x1) {
                if (auto mcsh = chunkAt(whole, ofsShadow); mcsh && mcsh->magic == fourcc("MCSH") && mcsh->data.size() >= 512) {
                    std::array<std::uint8_t, 64 * 64> sh{};
                    for (std::size_t i = 0; i < 64 * 64; ++i) sh[i] = (mcsh->data[i / 8] >> (i % 8)) & 1 ? 255 : 0;
                    chunk.shadow = sh;
                }
            }
            adt.chunks.push_back(std::move(chunk));
        }
    }
    if (adt.chunks.size() != 256) return std::unexpected(std::format("ADT has {} MCNK chunks, expected 256", adt.chunks.size()));
    return adt;
}

std::string wdtPath(std::string_view dir) { return std::format("World\\Maps\\{}\\{}.wdt", dir, dir); }
std::string adtPath(std::string_view dir, int tx, int ty) {
    return std::format("World\\Maps\\{}\\{}_{}_{}.adt", dir, dir, tx, ty);
}

std::pair<int, int> tileAt(float x, float y) {
    return {static_cast<int>(std::floor(32.0f - y / kTileSize)), static_cast<int>(std::floor(32.0f - x / kTileSize))};
}

} // namespace ow::formats
