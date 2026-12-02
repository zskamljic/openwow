#include "ow/formats/adt.hpp"

#include "chunks.hpp"

#include "ow/core/bytes.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <iterator>
#include <utility>

namespace ow::formats {
namespace {

using AlphaMap = std::array<std::uint8_t, 64UZ * 64>;

// An RLE-compressed 8-bit alpha map: a count byte, its top bit set for a fill of the next byte, else a copy.
void decodeAlphaRle(std::span<const std::uint8_t> src, AlphaMap& out) {
    std::size_t o = 0;
    std::size_t i = 0;
    while (o < out.size() && i < src.size()) {
        const std::uint8_t info = src[i++];
        const std::size_t count = info & 0x7F;
        if ((info & 0x80) != 0) { // fill
            const std::uint8_t v = i < src.size() ? src[i++] : 0;
            for (std::size_t k = 0; k < count && o < out.size(); ++k) {
                out[o++] = v;
            }
        } else { // copy
            for (std::size_t k = 0; k < count && o < out.size() && i < src.size(); ++k) {
                out[o++] = src[i++];
            }
        }
    }
}

// A 4-bit alpha map, low nibble first.
void decodeAlpha4(std::span<const std::uint8_t> src, bool fixAlpha, AlphaMap& out) {
    for (std::size_t i = 0; i < 2048 && i < src.size(); ++i) {
        out[i * 2] = static_cast<std::uint8_t>((src[i] & 0x0F) * 17);
        out[i * 2 + 1] = static_cast<std::uint8_t>((src[i] >> 4) * 17);
    }
    if (fixAlpha) { // only 63x63 texels are meaningful: replicate the last row and column
        for (int y = 0; y < 64; ++y) {
            out[y * 64 + 63] = out[y * 64 + 62];
        }
        for (int x = 0; x < 64; ++x) {
            out[63 * 64 + x] = out[62 * 64 + x];
        }
    }
}

// Decodes one layer's alpha map into 64x64 8-bit values.
void decodeAlpha(std::span<const std::uint8_t> mcal, const AdtLayer& layer, bool bigAlpha, bool fixAlpha,
                 AlphaMap& out) {
    out.fill(0);
    if (layer.alphaOffset >= mcal.size()) {
        return;
    }
    const auto src = mcal.subspan(layer.alphaOffset);
    if ((layer.flags & 0x200) != 0u) {
        decodeAlphaRle(src, out);
    } else if (bigAlpha) {
        std::memcpy(out.data(), src.data(), std::min(src.size(), out.size()));
    } else {
        decodeAlpha4(src, fixAlpha, out);
    }
}

} // namespace

std::optional<float> terrainHeight(const std::array<float, 3>& position,
                                   const std::array<float, kChunkVertices>& heights, std::uint16_t holes, float x,
                                   float y) {
    constexpr float kEdge = 1e-3f; // points on the shared edge belong to both chunks despite rounding
    float row = (position[0] - x) / kUnitSize;
    float col = (position[1] - y) / kUnitSize;
    if (row < -kEdge || row > 8.0f + kEdge || col < -kEdge || col > 8.0f + kEdge) {
        return std::nullopt;
    }
    row = std::clamp(row, 0.0f, 8.0f);
    col = std::clamp(col, 0.0f, 8.0f);
    const int r = std::min(static_cast<int>(row), 7);
    const int q = std::min(static_cast<int>(col), 7);
    if ((holes & (1u << ((r / 2) * 4 + (q / 2)))) != 0u) {
        return std::nullopt;
    }
    const float u = row - static_cast<float>(r);
    const float v = col - static_cast<float>(q); // 0..1 within the cell
    const auto outer = [&](int rr, int qq) {
        return heights[(static_cast<std::size_t>(rr) * 17) + static_cast<std::size_t>(qq)];
    };
    const float centre = heights[(static_cast<std::size_t>(r) * 17) + 9 + static_cast<std::size_t>(q)];
    // The cell is split into 4 triangles meeting at the inner vertex (0.5, 0.5); the point lies in
    // the one whose outer edge is nearest. Barycentric weights: the edge corners share
    // d = 2 * distance from the centre across the edge, split by the offset along the edge.
    float a = 0.0f;
    float b = 0.0f;
    float s = 0.0f;
    float t = 0.0f;
    if (std::abs(u - 0.5f) >= std::abs(v - 0.5f)) {
        const int rr = u < 0.5f ? r : r + 1;
        a = outer(rr, q);
        b = outer(rr, q + 1);
        const float d = std::abs(u - 0.5f) * 2.0f;
        s = d * 0.5f - (v - 0.5f);
        t = d * 0.5f + (v - 0.5f);
    } else {
        const int qq = v < 0.5f ? q : q + 1;
        a = outer(r, qq);
        b = outer(r + 1, qq);
        const float d = std::abs(v - 0.5f) * 2.0f;
        s = d * 0.5f - (u - 0.5f);
        t = d * 0.5f + (u - 0.5f);
    }
    return position[2] + a * s + b * t + centre * (1.0f - s - t);
}

std::optional<std::array<float, 3>> terrainNormal(const std::array<float, 3>& position,
                                                  const std::array<std::array<std::int8_t, 3>, kChunkVertices>& normals,
                                                  std::uint16_t holes, float x, float y) {
    constexpr float kEdge = 1e-3f;
    float row = (position[0] - x) / kUnitSize;
    float col = (position[1] - y) / kUnitSize;
    if (row < -kEdge || row > 8.0f + kEdge || col < -kEdge || col > 8.0f + kEdge) {
        return std::nullopt;
    }
    row = std::clamp(row, 0.0f, 8.0f);
    col = std::clamp(col, 0.0f, 8.0f);
    const int r = std::min(static_cast<int>(row), 7);
    const int q = std::min(static_cast<int>(col), 7);
    if ((holes & (1u << ((r / 2) * 4 + (q / 2)))) != 0u) {
        return std::nullopt;
    }
    const float u = row - static_cast<float>(r);
    const float v = col - static_cast<float>(q);
    const auto at = [&](int rr, int qq) {
        return normals[(static_cast<std::size_t>(rr) * 17) + static_cast<std::size_t>(qq)];
    };
    std::array<std::int8_t, 3> a{};
    std::array<std::int8_t, 3> b{};
    float s = 0.0f;
    float t = 0.0f;
    if (std::abs(u - 0.5f) >= std::abs(v - 0.5f)) {
        const int rr = u < 0.5f ? r : r + 1;
        a = at(rr, q);
        b = at(rr, q + 1);
        const float d = std::abs(u - 0.5f) * 2.0f;
        s = d * 0.5f - (v - 0.5f);
        t = d * 0.5f + (v - 0.5f);
    } else {
        const int qq = v < 0.5f ? q : q + 1;
        a = at(r, qq);
        b = at(r + 1, qq);
        const float d = std::abs(v - 0.5f) * 2.0f;
        s = d * 0.5f - (u - 0.5f);
        t = d * 0.5f + (u - 0.5f);
    }
    const auto middle = normals[(static_cast<std::size_t>(r) * 17) + 9 + static_cast<std::size_t>(q)];
    std::array<float, 3> out{};
    float length = 0.0f;
    for (std::size_t k = 0; k < 3; ++k) {
        const float value = (static_cast<float>(a[k]) / 127.0f) * s + (static_cast<float>(b[k]) / 127.0f) * t +
                            (static_cast<float>(middle[k]) / 127.0f) * (1.0f - s - t);
        out[k] = value;
        length += value * value;
    }
    if (length <= 1e-12f) {
        return std::nullopt;
    }
    const float scale = 1.0f / std::sqrt(length);
    for (float& value : out) {
        value *= scale;
    }
    return out;
}

std::array<float, 3> AdtChunk::vertexPosition(int i) const {
    const int row2 = i / 17; // pair of (outer, inner) rows
    const int rem = i % 17;  // 0..8 outer, 9..16 inner
    const bool inner = rem >= 9;
    const float row = static_cast<float>(row2) + (inner ? 0.5f : 0.0f);
    const float col = static_cast<float>(inner ? rem - 9 : rem) + (inner ? 0.5f : 0.0f);
    return {
        position[0] - row * kUnitSize,
        position[1] - col * kUnitSize,
        position[2] + heights[static_cast<std::size_t>(i)],
    };
}

std::expected<WdtFile, std::string> parseWdt(std::span<const std::uint8_t> bytes) {
    WdtFile wdt;
    bool sawMain = false;
    for (const auto& c : topLevelChunks(bytes)) {
        if (c.magic == fourcc("MPHD")) {
            wdt.flags = core::readAt<std::uint32_t>(c.data, 0);
        } else if (c.magic == fourcc("MAIN")) {
            if (c.data.size() < 64UZ * 64 * 8) {
                return std::unexpected("WDT MAIN chunk too small");
            }
            for (std::size_t i = 0; i < 64UZ * 64; ++i) {
                wdt.tiles[i] = core::readAt<std::uint32_t>(c.data, i * 8);
            }
            sawMain = true;
        } else if (c.magic == fourcc("MWMO")) {
            auto names = splitStrings(c.data);
            if (!names.empty()) {
                wdt.globalWmo = names.front();
            }
        }
    }
    if (!sawMain) {
        return std::unexpected("WDT has no MAIN chunk");
    }
    return wdt;
}

namespace {

// An MH2O instance's exists mask: width * height cells, LSB first; no mask (offset 0) = all cells.
std::expected<void, std::string> readMh2oMask(std::span<const std::uint8_t> d, std::uint32_t c, std::uint32_t ofsMask,
                                              AdtLiquid& liquid) {
    const std::size_t cellCount = std::size_t{liquid.width} * liquid.height;
    liquid.cells = 0;
    if (ofsMask != 0 && ofsMask + (cellCount + 7) / 8 > d.size()) {
        return std::unexpected(std::format("MH2O chunk {}: truncated mask", c));
    }
    for (std::size_t i = 0; i < cellCount; ++i) {
        const bool present = ofsMask == 0 || (((d[ofsMask + i / 8] >> (i % 8)) & 1) != 0);
        const std::size_t col = liquid.x + i % liquid.width;
        const std::size_t row = liquid.y + i / liquid.width;
        if (present) {
            liquid.cells |= 1ull << (row * 8 + col);
        }
    }
    return {};
}

// orig: the MH2O vertex accessors @ 0x8A3130 (height), 0x8A3160 (depth), 0x8A31B0 (uv):
// format 0 = height + depth, 1 = height + uv, 2 = depth only (no data: 255, i.e. deep);
// 3.3.5 has no format 3.
std::expected<void, std::string> readMh2oVertices(std::span<const std::uint8_t> d, std::uint32_t c,
                                                  std::uint32_t ofsVertices, AdtLiquid& liquid) {
    const std::size_t n = std::size_t{liquid.width + 1u} * (liquid.height + 1u);
    const bool hasHeight = liquid.vertexFormat < 2;
    const bool hasUv = liquid.vertexFormat == 1;
    const bool hasDepth = liquid.vertexFormat == 0 || liquid.vertexFormat == 2;
    if (ofsVertices == 0) {
        if (liquid.vertexFormat == 2) {
            liquid.depths.assign(n, 255);
        }
        return {};
    }
    const std::size_t size = n * ((hasHeight ? 4 : 0) + (hasUv ? 4 : 0) + (hasDepth ? 1 : 0));
    if (ofsVertices + size > d.size()) {
        return std::unexpected(std::format("MH2O chunk {}: truncated vertices", c));
    }
    std::size_t p = ofsVertices;
    if (hasHeight) {
        liquid.heights.resize(n);
        for (auto& h : liquid.heights) {
            h = core::readAt<float>(d, std::exchange(p, p + 4));
        }
    }
    if (hasUv) {
        liquid.uvs.resize(n);
        for (auto& uv : liquid.uvs) {
            uv = {core::readAt<std::uint16_t>(d, p), core::readAt<std::uint16_t>(d, p + 2)};
            p += 4;
        }
    }
    if (hasDepth) {
        const auto depths = d.subspan(p, n);
        liquid.depths.assign(depths.begin(), depths.end());
    }
    return {};
}

// One 24-byte MH2O instance record at `o`, with its mask and vertex data.
std::expected<AdtLiquid, std::string> readMh2oInstance(std::span<const std::uint8_t> d, std::uint32_t c,
                                                       std::size_t o) {
    AdtLiquid liquid;
    liquid.chunk = c;
    liquid.type = core::readAt<std::uint16_t>(d, o);
    liquid.vertexFormat = core::readAt<std::uint16_t>(d, o + 2);
    liquid.minHeight = core::readAt<float>(d, o + 4);
    liquid.maxHeight = core::readAt<float>(d, o + 8);
    liquid.x = core::readAt<std::uint8_t>(d, o + 12);
    liquid.y = core::readAt<std::uint8_t>(d, o + 13);
    liquid.width = core::readAt<std::uint8_t>(d, o + 14);
    liquid.height = core::readAt<std::uint8_t>(d, o + 15);
    const auto ofsMask = core::readAt<std::uint32_t>(d, o + 16);
    const auto ofsVertices = core::readAt<std::uint32_t>(d, o + 20);
    if (liquid.x + liquid.width > 8 || liquid.y + liquid.height > 8 || liquid.vertexFormat > 2) {
        return std::unexpected(std::format("MH2O chunk {}: bad instance", c));
    }
    if (auto mask = readMh2oMask(d, c, ofsMask, liquid); !mask) {
        return std::unexpected(std::move(mask.error()));
    }
    if (auto vertices = readMh2oVertices(d, c, ofsVertices, liquid); !vertices) {
        return std::unexpected(std::move(vertices.error()));
    }
    return liquid;
}

// MH2O: 256 chunk headers {ofsInstances, layerCount, ofsAttributes}, then instance records and
// their data, all addressed from the start of the chunk's data.
std::expected<std::vector<AdtLiquid>, std::string> parseMh2o(std::span<const std::uint8_t> d) {
    std::vector<AdtLiquid> out;
    if (d.size() < 256UZ * 12) {
        return std::unexpected("truncated MH2O header");
    }
    for (std::uint32_t c = 0; c < 256; ++c) {
        const auto ofsInstances = core::readAt<std::uint32_t>(d, std::size_t{c} * 12);
        const auto layers = core::readAt<std::uint32_t>(d, std::size_t{c} * 12 + 4);
        if (layers == 0) {
            continue;
        }
        if (layers > 16 || ofsInstances + std::size_t{layers} * 24 > d.size()) {
            return std::unexpected(std::format("MH2O chunk {}: bad instance table", c));
        }
        for (std::uint32_t l = 0; l < layers; ++l) {
            auto liquid = readMh2oInstance(d, c, ofsInstances + std::size_t{l} * 24);
            if (!liquid) {
                return std::unexpected(std::move(liquid.error()));
            }
            out.push_back(std::move(*liquid));
        }
    }
    return out;
}

// The texture layers' alpha maps (layer 0 is opaque; a layer without its 0x100 flag has none).
void readAlphaMaps(AdtChunk& chunk, std::span<const std::uint8_t> mcal, bool bigAlpha) {
    const bool fixAlpha = (chunk.flags & 0x8000) == 0;
    chunk.alpha.resize(chunk.layers.size());
    for (std::size_t l = 0; l < chunk.layers.size(); ++l) {
        if (l == 0 || ((chunk.layers[l].flags & 0x100) == 0u)) {
            chunk.alpha[l].fill(l == 0 ? 255 : 0);
        } else {
            decodeAlpha(mcal, chunk.layers[l], bigAlpha, fixAlpha, chunk.alpha[l]);
        }
    }
}

// MCSH: one bit per texel of the 64x64 shadow map, present when the chunk's flag 0x1 is set.
std::optional<std::array<std::uint8_t, 64UZ * 64>> readShadow(const std::optional<Chunk>& mcsh) {
    if (!mcsh || mcsh->magic != fourcc("MCSH") || mcsh->data.size() < 512) {
        return std::nullopt;
    }
    std::array<std::uint8_t, 64UZ * 64> sh{};
    for (std::size_t i = 0; i < 64UZ * 64; ++i) {
        sh[i] = ((mcsh->data[i / 8] >> (i % 8)) & 1) != 0 ? 255 : 0;
    }
    return sh;
}

// MCLQ, the pre-WotLK liquid of one MCNK (`data` after its 8-byte header, `flags` the MCNK flags): one 0x324-byte
// layer per flag 0x4 (water), 0x8 (ocean), 0x10 (magma), 0x20 (slime), in that order, each covering the whole 8x8
// cells: f32 min and max height, 9x9 vertices of 8 bytes (water: u8 depth at +0; magma/slime: u16 s, t at +0;
// f32 height at +4), then 8x8 cell bytes. A cell has liquid when its low nibble is not 0xF and its kind
// (nibble & 3) is the layer's.
// orig: CMapChunk_CreateLiquids @ 0x7C5690 (layer type = bit + 1), CMclqVertices @ 0xA594A8, cell test @ 0x7CE180
std::vector<AdtLiquid> parseMclq(std::span<const std::uint8_t> data, std::uint32_t flags, std::uint32_t chunkIndex,
                                 std::uint32_t mapId) {
    constexpr std::uint32_t kOutland = 530;
    constexpr std::uint16_t kGreenLava = 15;
    constexpr std::size_t kLayerSize = 0x324;
    constexpr std::size_t kVerticesAt = 8;
    constexpr std::size_t kCellsAt = 0x290;
    std::vector<AdtLiquid> out;
    std::size_t at = 0;
    for (std::uint16_t kind = 0; kind < 4; ++kind) {
        if ((flags & (0x4u << kind)) == 0) {
            continue;
        }
        if (at + kLayerSize > data.size()) {
            break; // truncated: keep the layers that fit
        }
        const auto layer = data.subspan(at, kLayerSize);
        at += kLayerSize;
        AdtLiquid l;
        l.chunk = chunkIndex;
        l.type = static_cast<std::uint16_t>(kind + 1); // 1 Water, 2 Ocean, 3 Magma, 4 Slime
        if (mapId == kOutland && kind == 2) {
            l.type = kGreenLava; // orig: the map id 0x212 test in 0x7C5690
        }
        // LiquidMaterial's vertex format: water and ocean keep a depth byte, magma and slime flow coordinates.
        l.vertexFormat = kind < 2 ? 0 : 1;
        l.minHeight = core::readAt<float>(layer, 0);
        l.maxHeight = core::readAt<float>(layer, 4);
        l.cells = 0;
        for (std::uint32_t i = 0; i < 64; ++i) {
            const std::uint8_t nibble = layer[kCellsAt + i] & 0x0F;
            if (nibble != 0x0F && ((nibble ^ kind) & 3) == 0) {
                l.cells |= std::uint64_t{1} << i;
            }
        }
        for (std::size_t i = 0; i < 81; ++i) {
            const std::size_t v = kVerticesAt + i * 8;
            l.heights.push_back(core::readAt<float>(layer, v + 4));
            if (l.vertexFormat == 0) {
                l.depths.push_back(layer[v]);
            } else {
                l.uvs.push_back({core::readAt<std::uint16_t>(layer, v), core::readAt<std::uint16_t>(layer, v + 2)});
            }
        }
        if (l.cells != 0) {
            out.push_back(std::move(l));
        }
    }
    return out;
}

// MCNR: three signed bytes per vertex.
void readNormals(std::span<const std::uint8_t> data, AdtChunk& chunk) {
    for (std::size_t i = 0; i < chunk.normals.size(); ++i) {
        for (std::size_t k = 0; k < 3; ++k) {
            chunk.normals[i][k] = core::readAt<std::int8_t>(data, i * 3 + k);
        }
    }
}

// MCCV: four bytes (BGRA) per vertex; the caller checked the size.
void readVertexColors(std::span<const std::uint8_t> data, AdtChunk& chunk) {
    auto& colors = chunk.vertexColors.emplace();
    for (std::size_t i = 0; i < colors.size(); ++i) {
        for (std::size_t k = 0; k < 4; ++k) {
            colors[i][k] = data[i * 4 + k];
        }
    }
}

// The MCLQ of one MCNK through the header's offset and size (MCLQ's own size field is not reliable in old files).
void appendMclq(std::span<const std::uint8_t> whole, std::uint32_t ofsLiquid, std::uint32_t sizeLiquid,
                std::uint32_t flags, std::uint32_t chunkIndex, std::uint32_t mapId, std::vector<AdtLiquid>& mclq) {
    if ((flags & 0x3C) == 0 || ofsLiquid == 0 || sizeLiquid <= 8 || std::size_t{ofsLiquid} + 8 > whole.size()) {
        return;
    }
    const auto data = whole.subspan(ofsLiquid + 8);
    std::ranges::move(
        parseMclq(data.first(std::min<std::size_t>(sizeLiquid - 8, data.size())), flags, chunkIndex, mapId),
        std::back_inserter(mclq));
}

// One MCNK: a 0x80-byte header, then sub-chunks addressed by offsets from the MCNK header start. Its MCLQ layers,
// if any, are appended to `mclq`.
std::expected<AdtChunk, std::string> parseMcnk(std::span<const std::uint8_t> bytes, const Chunk& c, bool bigAlpha,
                                               std::uint32_t chunkIndex, std::uint32_t mapId,
                                               std::vector<AdtLiquid>& mclq) {
    const auto d = c.data;
    if (d.size() < 0x80) {
        return std::unexpected("truncated MCNK header");
    }
    const auto whole = bytes.subspan(c.offset, 8 + d.size());
    AdtChunk chunk;
    chunk.flags = core::readAt<std::uint32_t>(d, 0x00);
    chunk.indexX = core::readAt<std::uint32_t>(d, 0x04);
    chunk.indexY = core::readAt<std::uint32_t>(d, 0x08);
    const auto layerCount = core::readAt<std::uint32_t>(d, 0x0C);
    const auto ofsHeight = core::readAt<std::uint32_t>(d, 0x14);
    const auto ofsNormal = core::readAt<std::uint32_t>(d, 0x18);
    const auto ofsLayer = core::readAt<std::uint32_t>(d, 0x1C);
    const auto ofsAlpha = core::readAt<std::uint32_t>(d, 0x24);
    const auto ofsShadow = core::readAt<std::uint32_t>(d, 0x2C);
    chunk.areaId = core::readAt<std::uint32_t>(d, 0x34);
    chunk.holes = core::readAt<std::uint16_t>(d, 0x3C);
    for (std::size_t y = 0; y < 8; ++y) {
        chunk.lowQualityLayer[y] = core::readAt<std::uint16_t>(d, 0x40 + y * 2);
        chunk.noEffect[y] = core::readAt<std::uint8_t>(d, 0x50 + y);
    }
    const auto ofsVertexColor = core::readAt<std::uint32_t>(d, 0x74);
    chunk.position = {core::readAt<float>(d, 0x68), core::readAt<float>(d, 0x6C), core::readAt<float>(d, 0x70)};

    const auto mcvt = chunkAt(whole, ofsHeight);
    if (!mcvt || mcvt->magic != fourcc("MCVT")) {
        return std::unexpected(std::format("MCNK {},{}: missing MCVT", chunk.indexX, chunk.indexY));
    }
    for (int i = 0; i < kChunkVertices; ++i) {
        chunk.heights[static_cast<std::size_t>(i)] = core::readAt<float>(mcvt->data, static_cast<std::size_t>(i) * 4);
    }
    if (auto mcnr = chunkAt(whole, ofsNormal); mcnr && mcnr->magic == fourcc("MCNR")) {
        readNormals(mcnr->data, chunk);
    }
    if (auto mccv = chunkAt(whole, ofsVertexColor);
        ofsVertexColor != 0 && mccv && mccv->magic == fourcc("MCCV") && mccv->data.size() >= kChunkVertices * 4UZ) {
        readVertexColors(mccv->data, chunk);
    }
    if (auto mcly = chunkAt(whole, ofsLayer); mcly && mcly->magic == fourcc("MCLY")) {
        for (std::uint32_t l = 0; l < layerCount && l < 4; ++l) {
            const std::size_t o = std::size_t{l} * 16;
            chunk.layers.push_back({
                .textureId = core::readAt<std::uint32_t>(mcly->data, o),
                .flags = core::readAt<std::uint32_t>(mcly->data, o + 4),
                .alphaOffset = core::readAt<std::uint32_t>(mcly->data, o + 8),
                .effectId = core::readAt<std::uint32_t>(mcly->data, o + 12),
            });
        }
    }
    std::span<const std::uint8_t> mcalData;
    if (auto mcal = chunkAt(whole, ofsAlpha); (ofsAlpha != 0u) && mcal && mcal->magic == fourcc("MCAL")) {
        mcalData = mcal->data;
    }
    readAlphaMaps(chunk, mcalData, bigAlpha);
    if ((chunk.flags & 0x1) != 0u) {
        chunk.shadow = readShadow(chunkAt(whole, ofsShadow));
    }
    appendMclq(whole, core::readAt<std::uint32_t>(d, 0x60), core::readAt<std::uint32_t>(d, 0x64), chunk.flags,
               chunkIndex, mapId, mclq);
    return chunk;
}

// The header both placement records start with (MODF and MDDF lay it out identically): nameId
// into the name-id table (MWID/MMID), the unique id, then position and rotation. `modelOut` is
// the path the name-id entry points at. Returns false when nameId points past the end of the
// table, so the caller can name its own record (MODF/MDDF) in the error.
bool readPlacementHeader(std::span<const std::uint8_t> data, std::size_t offset,
                         std::span<const std::uint8_t> nameIdTable, std::span<const std::uint8_t> nameData,
                         std::string& modelOut, std::uint32_t& uniqueIdOut, std::span<float, 3> positionOut,
                         std::span<float, 3> rotationOut) {
    const std::size_t nameId = core::readAt<std::uint32_t>(data, offset); // size_t: nameId * 4 must not wrap
    if (nameId * 4 + 4 > nameIdTable.size()) {
        return false;
    }
    modelOut = stringAt(nameData, core::readAt<std::uint32_t>(nameIdTable, nameId * 4));
    uniqueIdOut = core::readAt<std::uint32_t>(data, offset + 4);
    for (std::size_t k = 0; k < 3; ++k) {
        positionOut[k] = core::readAt<float>(data, offset + 8 + k * 4);
    }
    for (std::size_t k = 0; k < 3; ++k) {
        rotationOut[k] = core::readAt<float>(data, offset + 20 + k * 4);
    }
    return true;
}

// MODF placements, their names through MWID into MWMO.
std::expected<std::vector<AdtWmoPlacement>, std::string> readWmoPlacements(std::span<const std::uint8_t> modf,
                                                                           std::span<const std::uint8_t> mwid,
                                                                           std::span<const std::uint8_t> mwmo) {
    std::vector<AdtWmoPlacement> out;
    for (std::size_t o = 0; o + 64 <= modf.size(); o += 64) {
        AdtWmoPlacement p;
        if (!readPlacementHeader(modf, o, mwid, mwmo, p.model, p.uniqueId, p.position, p.rotation)) {
            return std::unexpected("MODF references a missing MWID entry");
        }
        for (std::size_t k = 0; k < 6; ++k) {
            p.bounds[k] = core::readAt<float>(modf, o + 32 + k * 4);
        }
        p.flags = core::readAt<std::uint16_t>(modf, o + 56);
        p.doodadSet = core::readAt<std::uint16_t>(modf, o + 58);
        p.nameSet = core::readAt<std::uint16_t>(modf, o + 60);
        out.push_back(std::move(p));
    }
    return out;
}

// MDDF placements, their names through MMID into MMDX.
std::expected<std::vector<AdtDoodadPlacement>, std::string> readDoodadPlacements(std::span<const std::uint8_t> mddf,
                                                                                 std::span<const std::uint8_t> mmid,
                                                                                 std::span<const std::uint8_t> mmdx) {
    std::vector<AdtDoodadPlacement> out;
    for (std::size_t o = 0; o + 36 <= mddf.size(); o += 36) {
        AdtDoodadPlacement p;
        if (!readPlacementHeader(mddf, o, mmid, mmdx, p.model, p.uniqueId, p.position, p.rotation)) {
            return std::unexpected("MDDF references a missing MMID entry");
        }
        p.scale = static_cast<float>(core::readAt<std::uint16_t>(mddf, o + 32)) / 1024.0f;
        p.flags = core::readAt<std::uint16_t>(mddf, o + 34);
        out.push_back(std::move(p));
    }
    return out;
}

// orig: 0x007D6EF0 (the tile's chunk pointers from MHDR): with MHDR flags 0x1 the MFBO data is at MHDR's data plus
// its offset at 0x24 plus the 8-byte chunk header, whatever the magic there says. The client reads 36 bytes there
// unchecked; an offset past the file has nothing for us to read, so that tile has no bounds.
std::optional<AdtFile::FlightBounds> readFlightBounds(std::span<const std::uint8_t> file,
                                                      std::span<const std::uint8_t> mhdr) {
    constexpr std::size_t kOffset = 0x24;
    constexpr std::size_t kSize = 2UZ * 9UZ * sizeof(std::int16_t);
    if (mhdr.size() < kOffset + 4 || (core::readAt<std::uint32_t>(mhdr, 0) & 1) == 0) {
        return std::nullopt;
    }
    const auto base = static_cast<std::size_t>(mhdr.data() - file.data());
    const std::size_t at = base + core::readAt<std::uint32_t>(mhdr, kOffset) + 8;
    if (at < base || at > file.size() || file.size() - at < kSize) {
        return std::nullopt;
    }
    AdtFile::FlightBounds b;
    for (std::size_t i = 0; i < 9; ++i) {
        b.max[i] = core::readAt<std::int16_t>(file, at + (i * 2));
        b.min[i] = core::readAt<std::int16_t>(file, at + 18 + (i * 2));
    }
    return b;
}

} // namespace

std::expected<AdtFile, std::string> parseAdt(std::span<const std::uint8_t> bytes, bool bigAlpha, std::uint32_t mapId) {
    AdtFile adt;
    std::span<const std::uint8_t> mwmo;
    std::span<const std::uint8_t> mwid;
    std::span<const std::uint8_t> modf;
    std::span<const std::uint8_t> mmdx;
    std::span<const std::uint8_t> mmid;
    std::span<const std::uint8_t> mddf;
    std::span<const std::uint8_t> mh2o;
    std::vector<AdtLiquid> mclq;
    for (const auto& c : topLevelChunks(bytes)) {
        if (c.magic == fourcc("MHDR")) {
            adt.flightBounds = readFlightBounds(bytes, c.data);
        } else if (c.magic == fourcc("MMDX")) {
            mmdx = c.data;
        } else if (c.magic == fourcc("MMID")) {
            mmid = c.data;
        } else if (c.magic == fourcc("MDDF")) {
            mddf = c.data;
        } else if (c.magic == fourcc("MWMO")) {
            mwmo = c.data;
        } else if (c.magic == fourcc("MWID")) {
            mwid = c.data;
        } else if (c.magic == fourcc("MODF")) {
            modf = c.data;
        } else if (c.magic == fourcc("MH2O")) {
            mh2o = c.data;
        } else if (c.magic == fourcc("MTEX")) {
            adt.textures = splitStrings(c.data);
        } else if (c.magic == fourcc("MCNK")) {
            auto chunk = parseMcnk(bytes, c, bigAlpha, static_cast<std::uint32_t>(adt.chunks.size()), mapId, mclq);
            if (!chunk) {
                return std::unexpected(chunk.error());
            }
            adt.chunks.push_back(std::move(*chunk));
        }
    }
    if (adt.chunks.size() != 256) {
        return std::unexpected(std::format("ADT has {} MCNK chunks, expected 256", adt.chunks.size()));
    }
    if (!mh2o.empty()) {
        auto liquids = parseMh2o(mh2o);
        if (!liquids) {
            return std::unexpected(liquids.error());
        }
        adt.liquids = std::move(*liquids);
    }
    // The client builds both kinds per chunk (0x7C5690); 3.3.5a tiles carry one or the other.
    std::ranges::move(mclq, std::back_inserter(adt.liquids));
    auto wmos = readWmoPlacements(modf, mwid, mwmo);
    if (!wmos) {
        return std::unexpected(wmos.error());
    }
    adt.wmos = std::move(*wmos);
    auto doodads = readDoodadPlacements(mddf, mmid, mmdx);
    if (!doodads) {
        return std::unexpected(doodads.error());
    }
    adt.doodads = std::move(*doodads);
    return adt;
}

std::string wdtPath(std::string_view dir) { return std::format(R"(World\Maps\{}\{}.wdt)", dir, dir); }
std::string adtPath(std::string_view dir, int tx, int ty) {
    return std::format(R"(World\Maps\{}\{}_{}_{}.adt)", dir, dir, tx, ty);
}

} // namespace ow::formats
