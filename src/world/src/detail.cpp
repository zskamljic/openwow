#include "ow/world/detail.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/formats/m2.hpp"
#include "ow/gx/device.hpp"
#include "ow/gx/pipelines.hpp"
#include "ow/vfs/filesystem.hpp"

#include "shaders/detail_frag.hpp"
#include "shaders/detail_vert.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <unordered_set>

namespace ow::world {
namespace {

// The client's constants, bit-exact (docs/re/detail-doodads.md).
const float kUnit = std::bit_cast<float>(0x40855555u);        // 4.1666665: one of the 8x8 cells
const float kHalfUnit = std::bit_cast<float>(0x40055555u);    // 2.0833333
const float kShadowScale = std::bit_cast<float>(0x3FF5C28Fu); // 1.92 = 64 shadow texels / chunk
const float kPi = std::bit_cast<float>(0x40490FDBu);
const float kScaleRange = std::bit_cast<float>(0x3EA8F5C3u); // 0.33
const float kMinNormalZ = std::bit_cast<float>(0x3ECCCCCDu); // 0.4: steeper ground stays bare
constexpr float kAlphaRef = 128.0f / 255.0f;                 // the client's alpha-ref default (0x80)
constexpr float kFadeStart = 0.85f;                          // fade over the last 15% of groundEffectDist
constexpr std::uint32_t kMaxEffectDensity = 256;
constexpr double kChunkRadius = formats::kChunkSize * 0.70710678;

// NOLINTBEGIN(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays) ground-clutter vertex layout: the arrays are
// the floats detail.vert reads, pinned by the sizeof static_assert.
struct Vertex {
    float pos[3];
    float uv[2];
};
static_assert(sizeof(Vertex) == 20);
// NOLINTEND(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays)

// The skin's vertices as detail.vert reads them; nothing when one indexes past the model's.
std::optional<std::vector<Vertex>> detailVertices(const formats::M2Model& m2, const formats::M2Skin& skin) {
    std::vector<Vertex> vertices;
    vertices.reserve(skin.vertices.size());
    for (auto const vi : skin.vertices) {
        if (vi >= m2.vertices.size()) {
            return std::nullopt;
        }
        const auto& v = m2.vertices[vi];
        vertices.push_back({.pos = {v.position[0], v.position[1], v.position[2]}, .uv = {v.uv0[0], v.uv0[1]}});
    }
    return vertices;
}

// A batch's texture when it names a file (type 0) through the lookup table; null otherwise.
const formats::M2Texture* batchFileTexture(const formats::M2Model& m2, const formats::M2Batch& b) {
    if (b.textureComboIndex >= m2.textureLookup.size()) {
        return nullptr;
    }
    const auto texIndex = m2.textureLookup[b.textureComboIndex];
    if (texIndex < 0 || static_cast<std::size_t>(texIndex) >= m2.textures.size()) {
        return nullptr;
    }
    const auto& tex = m2.textures[static_cast<std::size_t>(texIndex)];
    return tex.type == 0 ? &tex : nullptr;
}

struct PushConstants {
    glm::ivec4 params; // x: texture slot
    glm::vec4 fade;    // x: distance where doodads vanish, y: 1 / fade length
};

// Height-map vertex of outer row r, column c, and the centre of cell (r, c) (9/8 interleaved layout).
constexpr std::size_t outer(std::uint32_t r, std::uint32_t c) { return r * 17 + c; }
constexpr std::size_t centre(std::uint32_t r, std::uint32_t c) { return r * 17 + 9 + c; }

// 16-entry pick table for a cell's effect: each doodad takes `weight` slots, stepping by 13
// (coprime with 16, so 16 steps visit every slot); unclaimed slots cycle through the four doodads.
std::array<std::uint32_t, 16> effectSlots(const GroundEffects::Effect& effect) {
    std::array<std::uint32_t, 16> slots{};
    std::uint32_t k = 0;
    std::uint32_t total = 0;
    for (std::size_t d = 0; d < 4; ++d) {
        for (std::uint32_t w = 0; w < effect.weights[d]; ++w, k += 13) {
            slots[k & 15] = effect.doodads[d];
        }
        total += effect.weights[d];
    }
    for (std::uint32_t n = total; n < 16; ++n, k += 13) {
        slots[k & 15] = effect.doodads[n & 3];
    }
    return slots;
}

// Vertex colour of the triangle's three ground vertices sampled at the doodad's barycentric
// weights: BGRA -> RGB, doubled, half a step towards zero (the client's rounding).
void tintPlacement(DetailPlacement& placement,
                   const std::array<std::array<std::uint8_t, 4>, formats::kChunkVertices>& vc, std::size_t ia,
                   std::size_t ib, std::size_t ic, float wa, float wb, float wc) {
    for (std::size_t ch = 0; ch < 3; ++ch) {
        const std::size_t src = 2 - ch; // BGRA -> RGB
        const float v = ((wa * static_cast<float>(vc[ia][src])) + (wb * static_cast<float>(vc[ib][src])) +
                         (wc * static_cast<float>(vc[ic][src]))) *
                        2.0f;
        placement.color[ch] = static_cast<std::uint8_t>(std::nearbyint(std::min(v, 255.0f) - 0.5f));
    }
}

} // namespace

std::expected<GroundEffects, std::string> GroundEffects::load(const db::Database& db) {
    using T = db::schema::GroundEffectTexture;
    using D = db::schema::GroundEffectDoodad;
    auto t = db.tables<T, D>();
    if (!t) {
        return std::unexpected(t.error());
    }
    const auto& [textures, doodads] = *t;
    GroundEffects out;
    for (auto const row : textures) {
        Effect e;
        for (std::uint32_t i = 0; i < 4; ++i) {
            e.doodads[i] = row.getUInt32(T::kDoodad0 + i * 4);
            // Bounded: they drive the generator's loops (the data tops out at 36 and 123).
            e.weights[i] = std::min(row.getUInt32(T::kWeight0 + i * 4), 16u);
        }
        e.density = std::min(row.getUInt32(T::kDensity), kMaxEffectDensity);
        if (e.density == 0) {
            e.density = 8;
        }
        out.effects.emplace(row.getUInt32(T::kId), e);
    }
    for (auto const row : doodads) {
        const std::string name(row.getString(D::kModel));
        if (name.empty()) {
            continue;
        }
        out.doodads.emplace(row.getUInt32(D::kId), Doodad{
                                                       .model = formats::m2Path(R"(World\NoDXT\Detail\)" + name),
                                                       .flags = row.getUInt32(D::kFlags),
                                                   });
    }
    return out;
}

DetailChunk DetailChunk::from(const formats::AdtChunk& chunk, int tileX, int tileY) {
    DetailChunk d;
    d.origin = glm::dvec3(chunk.position[0], chunk.position[1], chunk.position[2]);
    d.globalX = static_cast<std::uint32_t>(tileX) * 16 + chunk.indexX;
    d.globalY = static_cast<std::uint32_t>(tileY) * 16 + chunk.indexY;
    d.heights = chunk.heights;
    d.holes = chunk.holes;
    d.lowQualityLayer = chunk.lowQualityLayer;
    d.noEffect = chunk.noEffect;
    d.layerCount = static_cast<std::uint32_t>(std::min<std::size_t>(chunk.layers.size(), 4));
    for (std::uint32_t l = 0; l < d.layerCount; ++l) {
        d.layerEffects[l] = chunk.layers[l].effectId;
    }
    d.vertexColors = chunk.vertexColors;
    if (chunk.shadow) {
        auto& bits = d.shadow.emplace();
        for (std::size_t i = 0; i < bits.size(); ++i) {
            bits[i] = (*chunk.shadow)[i] != 0;
        }
    }
    return d;
}

namespace {

// The effect of cell (x, y): none where the chunk says so, in a hole, or for a layer without one.
const GroundEffects::Effect* cellEffect(const DetailChunk& chunk, const GroundEffects& effects, std::uint32_t x,
                                        std::uint32_t y) {
    if (((chunk.noEffect[y] >> x) & 1) != 0) {
        return nullptr;
    }
    if ((chunk.holes & (1u << ((x >> 1) + (y >> 1) * 4))) != 0) {
        return nullptr;
    }
    const std::uint32_t layer = (chunk.lowQualityLayer[y] >> (x * 2)) & 3;
    if (layer >= chunk.layerCount) {
        return nullptr;
    }
    const auto effectIt = effects.effects.find(chunk.layerEffects[layer]);
    return effectIt != effects.effects.end() ? &effectIt->second : nullptr;
}

// Doodad `id` at cell-local (ox, oy) of cell (x, y): on the ground triangle under it, tinted and shadowed; nothing
// on a slope too steep. Its rotation and scale are left to the caller (they come from the random stream after it).
std::optional<DetailPlacement> placeInCell(const DetailChunk& chunk, const GroundEffects& effects, std::uint32_t x,
                                           std::uint32_t y, float ox, float oy, std::uint32_t id) {
    // The cell is a fan of four triangles around its centre vertex; pick the one under the
    // point (the client keys them 0 left, 1 top, 2 bottom, 3 right).
    const int tri = (oy < ox ? 1 : 0) + (ox + oy > kUnit ? 2 : 0);
    static constexpr std::array<std::array<std::array<std::uint32_t, 2>, 2>, 4> kEdges{
        {
            {{{1, 0}, {0, 0}}}, // left: (row+1, col), (row, col)
            {{{0, 0}, {0, 1}}}, // top
            {{{1, 1}, {1, 0}}}, // bottom
            {{{0, 1}, {1, 1}}}, // right
        },
    };
    const auto& edge = kEdges[static_cast<std::size_t>(tri)];
    const std::size_t ia = outer(y + edge[0][0], x + edge[0][1]);
    const std::size_t ib = outer(y + edge[1][0], x + edge[1][1]);
    const std::size_t ic = centre(y, x);
    // Cell-local (ox, oy) of the three vertices.
    const glm::vec2 a(static_cast<float>(edge[0][1]) * kUnit, static_cast<float>(edge[0][0]) * kUnit);
    const glm::vec2 b(static_cast<float>(edge[1][1]) * kUnit, static_cast<float>(edge[1][0]) * kUnit);
    const glm::vec2 c(kHalfUnit, kHalfUnit);
    // World offsets: ox runs along -y, oy along -x.
    const auto world = [&](glm::vec2 p, std::size_t v) { return glm::vec3(-p.y, -p.x, chunk.heights[v]); };
    const glm::vec3 pa = world(a, ia);
    const glm::vec3 pb = world(b, ib);
    const glm::vec3 pc = world(c, ic);
    glm::vec3 normal = glm::cross(pb - pa, pc - pa);
    if (normal.z < 0.0f) {
        normal = -normal;
    }
    normal = glm::normalize(normal);
    if (normal.z < kMinNormalZ) {
        return std::nullopt;
    }

    // Barycentric weights of (ox, oy) in the triangle (for the vertex colour).
    const glm::vec2 p(ox, oy);
    const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
    const float wb = ((p.x - a.x) * (c.y - a.y) - (c.x - a.x) * (p.y - a.y)) / area;
    const float wc = ((b.x - a.x) * (p.y - a.y) - (p.x - a.x) * (b.y - a.y)) / area;
    const float wa = 1.0f - wb - wc;

    DetailPlacement placement;
    placement.doodadId = id;
    placement.normal = normal;
    placement.triangle = static_cast<std::uint16_t>((x + y * 8) * 4 + static_cast<std::uint32_t>(tri));
    const auto doodadIt = effects.doodads.find(id);
    const bool tinted = doodadIt == effects.doodads.end() || (doodadIt->second.flags & 2) == 0;
    if (tinted && chunk.vertexColors) {
        tintPlacement(placement, *chunk.vertexColors, ia, ib, ic, wa, wb, wc);
    }
    if (chunk.shadow) {
        const auto sx = static_cast<int>(std::nearbyint((ox + static_cast<float>(x) * kUnit) * kShadowScale - 0.5f));
        const auto sy = static_cast<int>(std::nearbyint((oy + static_cast<float>(y) * kUnit) * kShadowScale - 0.5f));
        // The client indexes the bitmap linearly, so x = 64 reads the next row's first texel.
        const int bit = sy * 64 + sx;
        if (bit >= 0 && bit < 64 * 64 && (*chunk.shadow)[static_cast<std::size_t>(bit)]) {
            placement.color[3] = 0;
        }
    }
    // The plane is in cell-local world offsets (-oy, -ox); the cell starts at (-y*U, -x*U).
    const float pz = pa.z - (normal.x * (-oy - pa.x) + normal.y * (-ox - pa.y)) / normal.z;
    placement.position = glm::vec3(-(oy + static_cast<float>(y) * kUnit), -(ox + static_cast<float>(x) * kUnit), pz);
    return placement;
}

} // namespace

// orig: CMapChunk::CreateDetailDoodads @ 0x7D3390
void generateDetailDoodads(const DetailChunk& chunk, const GroundEffects& effects, std::uint32_t density,
                           const core::RandomTable& table, std::vector<DetailPlacement>& out) {
    out.clear();
    density = std::min(density, 256u);
    core::LaggedRandom rng(table, 0);
    rng.reseed(chunk.globalY << 16 | chunk.globalX);

    // Pass 1: which cells to populate (repeats allowed; each sample is its own batch below).
    std::array<std::array<std::uint32_t, 2>, 256> samples{};
    for (std::uint32_t i = 0; i < density; ++i) {
        const std::uint32_t x = rng.next() & 7;
        const std::uint32_t y = rng.next() & 7;
        samples[i] = {x, y};
    }

    // Pass 2: scatter the cell's effect over it.
    for (std::uint32_t i = 0; i < density; ++i) {
        const auto [x, y] = samples[i];
        const auto* effect = cellEffect(chunk, effects, x, y);
        if (effect == nullptr) {
            continue;
        }

        // 16-entry pick table: each doodad takes `weight` slots, stepping by 13 (coprime with 16,
        // so 16 steps visit every slot); unclaimed slots cycle through the four doodads.
        const std::array<std::uint32_t, 16> slots = effectSlots(*effect);

        for (std::uint32_t j = 0; j < effect->density; ++j) {
            const float ox = rng.nextSigned() * kHalfUnit + kHalfUnit; // across columns (towards -y)
            const float oy = rng.nextSigned() * kHalfUnit + kHalfUnit; // across rows (towards -x)
            const std::uint32_t id = slots[(j + i) & 15];
            if (id == 0) {
                continue;
            }
            auto placement = placeInCell(chunk, effects, x, y, ox, oy, id);
            if (!placement) {
                continue;
            }
            // Only placed doodads consume these two numbers.
            placement->rotation = (rng.nextSigned() + 1.0f) * kPi;
            placement->scale = rng.nextSigned() * kScaleRange + 1.0f;
            out.push_back(*placement);
        }
    }
}

// The batch key is the handle of the model's first texture: the loaded callback 0x007B1B10 sets it from textures[0]'s
// name. The counts are the skin's (0x007B31E0 reads skin +4 and +0xC).
DetailBatchModel detailBatchModel(const formats::M2Model& m2, const formats::M2Skin& skin, std::uint32_t doodadFlags,
                                  std::unordered_map<std::string, std::uint32_t>& textureKeys) {
    std::uint32_t texture = 0;
    if (!m2.textures.empty() && m2.textures[0].type == 0) {
        const auto next = static_cast<std::uint32_t>(textureKeys.size() + 1);
        texture = textureKeys.try_emplace(core::toLowerAscii(m2.textures[0].filename), next).first->second;
    }
    return {
        .texture = texture,
        .vertexCount = static_cast<std::uint32_t>(skin.vertices.size()),
        .indexCount = static_cast<std::uint32_t>(skin.indices.size()),
        .terrainAligned = (doodadFlags & 1) != 0,
    };
}

// orig: CDetailDoodad_BuildVertices @ 0x007B1B50 builds the basis, CDetailDoodad_BuildTerrainMatrix @ 0x007B1000
// folds in the rotation (docs/re/detail-doodads.md)
glm::mat3 detailTerrainMatrix(glm::vec3 n, float rotation) {
    // t = n x (1, 0, 0), normalised; the client's x term is a 0.0 constant (0x009E418C) times the factor.
    const float f = 1.0f / std::sqrt((n.z * n.z) + (n.y * n.y));
    const glm::vec3 t(0.0f * f, n.z * f, -n.y * f);
    const glm::vec3 b((n.y * t.z) - (n.z * t.y), (n.z * t.x) - (n.x * t.z), (n.x * t.y) - (n.y * t.x)); // n x t
    // The helper's own "normal" argument is a constant (0, 0, 1) in the caller, so its z term is 1 and the
    // rotation acts in the (b, t) plane. (b, t, n) is left-handed: on flat ground this is the plain rotation
    // mirrored in x, as in the client.
    const float c = std::cos(rotation);
    const float s = std::sin(rotation);
    return {(s * t) + (c * b), (c * t) - (s * b), n}; // columns: where model x, y and z go
}

// orig: CDetailDoodad_AddInstance @ 0x007B31E0 (batching) and CDetailDoodad_BuildVertices @ 0x007B1B50 (transform)
void layoutDetailDoodads(std::span<const DetailPlacement> placements,
                         const std::unordered_map<std::uint32_t, DetailBatchModel>& models, std::uint32_t density,
                         std::vector<DetailInstance>& out) {
    out.assign(placements.size(), DetailInstance{});
    // 0x007B2A80: both per-batch limits are groundEffectDensity * 64, capped at 0x1000.
    const std::uint32_t capacity = std::min(density * 64u, 0x1000u);
    struct Batch {
        std::uint32_t texture = 0; // 0 = free, as in the client (a model without a texture shares free batches)
        std::uint32_t vertices = 0, indices = 0;
        // BuildVertices' terrain-matrix cache, rebuilt per batch: four triangles of one cell.
        std::uint16_t group = 0xffff;
        std::uint8_t valid = 0;
        std::array<glm::mat3, 4> matrices{};
        std::array<std::uint32_t, 4> sources{};
    };
    std::array<Batch, 4> batches{};
    for (std::size_t i = 0; i < placements.size(); ++i) {
        const auto& p = placements[i];
        const auto it = models.find(p.doodadId);
        if (it == models.end()) {
            continue;
        }
        const auto& m = it->second;
        // The first batch of this texture with room for the whole model, else the first free one, else none.
        const auto fits = [&](const Batch& b) {
            return b.texture == m.texture && b.vertices + m.vertexCount < capacity &&
                   b.indices + m.indexCount < capacity;
        };
        auto* bi = std::ranges::find_if(batches, fits);
        if (bi == batches.end()) {
            bi = std::ranges::find_if(batches, [](const Batch& b) { return b.texture == 0; });
            if (bi == batches.end()) {
                continue; // all four taken: the client drops the instance
            }
            bi->texture = m.texture;
        }
        bi->vertices += m.vertexCount;
        bi->indices += m.indexCount;
        auto& inst = out[i];
        inst.batch = static_cast<std::uint8_t>(bi - batches.begin());
        inst.source = static_cast<std::uint32_t>(i);
        if (!m.terrainAligned) {
            const float c = std::cos(p.rotation);
            const float s = std::sin(p.rotation);
            inst.transform =
                glm::mat3(glm::vec3(c, s, 0.0f), glm::vec3(-s, c, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f)) * p.scale;
            continue;
        }
        // The cache is keyed by cell (tri & 0xfc) and triangle (tri & 3); a hit reuses the matrix of the first
        // instance on that triangle, its rotation included. Only aligned instances move the cell key.
        const auto group = static_cast<std::uint16_t>(p.triangle & 0xfc);
        if (group != bi->group) {
            bi->group = group;
            bi->valid = 0;
        }
        const auto slot = static_cast<std::uint32_t>(p.triangle & 3);
        if ((bi->valid & (1u << slot)) == 0) {
            bi->matrices[slot] = detailTerrainMatrix(p.normal, p.rotation);
            bi->sources[slot] = static_cast<std::uint32_t>(i);
            bi->valid = static_cast<std::uint8_t>(bi->valid | (1u << slot));
        }
        inst.transform = bi->matrices[slot] * p.scale;
        inst.source = bi->sources[slot];
    }
}

// --- Renderer --------------------------------------------------------------------------

struct DetailDoodadRenderer::Model {
    struct Batch {
        std::uint32_t firstIndex = 0, indexCount = 0;
        int texture = 0;
    };
    gx::Buffer vertices, indices;
    std::vector<Batch> batches;
    std::vector<TextureRef> textures; // what the batches show
    std::uint32_t bucket = 0;
};

DetailDoodadRenderer::DetailDoodadRenderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                                           const FrameUniforms& uniforms, vk::Format colorFormat,
                                           vk::Format depthFormat, GroundEffects effects,
                                           const core::RandomTable& table)
    : m_device(device), m_fs(fs), m_textures(textures), m_uniforms(uniforms), m_effects(std::move(effects)),
      m_table(table) {
    const vk::PushConstantRange push{
        .stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
        .offset = 0,
        .size = sizeof(PushConstants),
    };
    const std::array setLayouts = {m_uniforms.layout(), m_textures.layout()};
    m_layout =
        vk::raii::PipelineLayout(device.device(), {
                                                      .setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
                                                      .pSetLayouts = setLayouts.data(),
                                                      .pushConstantRangeCount = 1,
                                                      .pPushConstantRanges = &push,
                                                  });
    const std::array bindings = {
        vk::VertexInputBindingDescription{
            .binding = 0,
            .stride = sizeof(Vertex),
            .inputRate = vk::VertexInputRate::eVertex,
        },
        vk::VertexInputBindingDescription{
            .binding = 1,
            .stride = sizeof(InstanceData),
            .inputRate = vk::VertexInputRate::eInstance,
        },
    };
    const std::array attributes = {
        vk::VertexInputAttributeDescription{
            .location = 0,
            .binding = 0,
            .format = vk::Format::eR32G32B32Sfloat,
            .offset = offsetof(Vertex, pos),
        },
        vk::VertexInputAttributeDescription{
            .location = 1,
            .binding = 0,
            .format = vk::Format::eR32G32Sfloat,
            .offset = offsetof(Vertex, uv),
        },
        vk::VertexInputAttributeDescription{
            .location = 2,
            .binding = 1,
            .format = vk::Format::eR32G32B32Sfloat,
            .offset = offsetof(InstanceData, position),
        },
        // The mat3 takes three locations, one per column.
        vk::VertexInputAttributeDescription{
            .location = 3,
            .binding = 1,
            .format = vk::Format::eR32G32B32Sfloat,
            .offset = offsetof(InstanceData, transform),
        },
        vk::VertexInputAttributeDescription{
            .location = 4,
            .binding = 1,
            .format = vk::Format::eR32G32B32Sfloat,
            .offset = offsetof(InstanceData, transform) + sizeof(glm::vec3),
        },
        vk::VertexInputAttributeDescription{
            .location = 5,
            .binding = 1,
            .format = vk::Format::eR32G32B32Sfloat,
            .offset = offsetof(InstanceData, transform) + (2 * sizeof(glm::vec3)),
        },
        vk::VertexInputAttributeDescription{
            .location = 6,
            .binding = 1,
            .format = vk::Format::eR32G32B32Sfloat,
            .offset = offsetof(InstanceData, normal),
        },
        vk::VertexInputAttributeDescription{
            .location = 7,
            .binding = 1,
            .format = vk::Format::eR8G8B8A8Unorm,
            .offset = offsetof(InstanceData, color),
        },
    };
    m_pipeline = gx::createMeshPipeline(device.device(), {
                                                             .vertexShader = kDetailVert,
                                                             .fragmentShader = kDetailFrag,
                                                             .bindings = bindings,
                                                             .attributes = attributes,
                                                             .layout = *m_layout,
                                                             .colorFormat = colorFormat,
                                                             .depthFormat = depthFormat,
                                                             .blend = gx::BlendKind::Opaque,
                                                         });
}

// Owned by World, which waits for the GPU (and empties the device's retire queue) before destroying it.
DetailDoodadRenderer::~DetailDoodadRenderer() = default;

void DetailDoodadRenderer::setDensity(std::uint32_t density) {
    if (density == m_density) {
        return;
    }
    m_density = density;
    for (auto& c : m_chunks) {
        c.generated = false;
    }
}

const DetailDoodadRenderer::Model* DetailDoodadRenderer::model(std::uint32_t doodadId, gx::Uploader& uploader) {
    if (auto const it = m_models.find(doodadId); it != m_models.end()) {
        return it->second.get();
    }
    auto& slot = m_models[doodadId];
    const auto doodad = m_effects.doodads.find(doodadId);
    if (doodad == m_effects.doodads.end()) {
        return nullptr;
    }
    const auto& path = doodad->second.model;

    auto bytes = m_fs.read(path);
    auto skinBytes = m_fs.read(formats::m2SkinPath(path, 0));
    if (!bytes || !skinBytes) {
        log::warn("detail: {} (or its skin) not found", path);
        return nullptr;
    }
    auto m2 = formats::parseM2(*bytes);
    auto skin = formats::parseM2Skin(*skinBytes);
    if (!m2 || !skin) {
        log::warn("detail: {}: {}", path, !m2 ? m2.error() : skin.error());
        return nullptr;
    }

    const auto skinned = detailVertices(*m2, *skin);
    if (!skinned) {
        return nullptr;
    }
    const std::vector<Vertex>& vertices = *skinned;
    auto model = std::make_unique<Model>();
    for (const auto& b : skin->batches) {
        if (b.skinSectionIndex >= skin->sections.size()) {
            continue;
        }
        const auto& section = skin->sections[b.skinSectionIndex];
        Model::Batch batch{
            .firstIndex = section.indexStart,
            .indexCount = section.indexCount,
            .texture = static_cast<int>(TextureCache::kFallbackSlot),
        };
        if (const auto* tex = batchFileTexture(*m2, b)) {
            const auto mode =
                static_cast<SamplerMode>((((tex->flags & 1) != 0) ? 0 : 1) | (((tex->flags & 2) != 0) ? 0 : 2));
            model->textures.push_back(m_textures.acquire(tex->filename, uploader, mode));
            batch.texture = static_cast<int>(model->textures.back().slot());
        }
        model->batches.push_back(batch);
    }
    if (vertices.empty() || skin->indices.empty()) {
        return nullptr;
    }
    auto mesh = gx::createMesh(m_device, uploader, std::span<const Vertex>(vertices),
                               std::span<const std::uint16_t>(skin->indices));
    if (!mesh) {
        log::error("detail: {}", mesh.error());
        return nullptr;
    }
    model->vertices = std::move(mesh->vertices);
    model->indices = std::move(mesh->indices);
    m_batchModels[doodadId] = detailBatchModel(*m2, *skin, doodad->second.flags, m_textureKeys);
    model->bucket = static_cast<std::uint32_t>(m_bucketModels.size());
    m_bucketModels.push_back(model.get());
    m_buckets.emplace_back();
    slot = std::move(model);
    return slot.get();
}

void DetailDoodadRenderer::removeTile(int tileX, int tileY) {
    std::erase_if(m_chunks, [&](const Chunk& c) { return c.tileX == tileX && c.tileY == tileY; });
}

void DetailDoodadRenderer::addTile(const formats::AdtFile& adt, int tileX, int tileY, gx::Uploader& uploader,
                                   std::vector<DetailChunk>* prepared) {
    if ((prepared != nullptr) && prepared->size() != adt.chunks.size()) {
        prepared = nullptr;
    }
    std::unordered_set<std::uint32_t> seenEffects;
    for (std::size_t i = 0; i < adt.chunks.size(); ++i) {
        Chunk chunk;
        chunk.tileX = tileX;
        chunk.tileY = tileY;
        chunk.source = (prepared != nullptr) ? (*prepared)[i] : DetailChunk::from(adt.chunks[i], tileX, tileY);
        chunk.centre = chunk.source.origin - glm::dvec3(formats::kChunkSize * 0.5, formats::kChunkSize * 0.5, 0.0);
        for (std::uint32_t l = 0; l < chunk.source.layerCount; ++l) {
            const auto effectId = chunk.source.layerEffects[l];
            if (!seenEffects.insert(effectId).second) {
                continue;
            }
            const auto e = m_effects.effects.find(effectId);
            if (e == m_effects.effects.end()) {
                continue;
            }
            for (auto const d : e->second.doodads) {
                if (d != 0) {
                    model(d, uploader);
                }
            }
        }
        m_chunks.push_back(std::move(chunk));
    }
}

std::size_t DetailDoodadRenderer::gatherChunk(Chunk& chunk, const Camera& camera) {
    const glm::dvec2 d = glm::dvec2(chunk.centre) - glm::dvec2(camera.position);
    const double distance = std::max(0.0, glm::length(d) - kChunkRadius);
    if (distance >= m_distance) {
        if (chunk.generated && distance > m_distance * 1.5) { // keep memory bounded while flying
            chunk.generated = false;
            chunk.placements = {};
            chunk.instances = {};
            chunk.buckets = {};
        }
        return 0;
    }
    if (!chunk.generated) {
        generateDetailDoodads(chunk.source, m_effects, m_density, m_table, chunk.placements);
        layoutDetailDoodads(chunk.placements, m_batchModels, m_density, chunk.instances);
        chunk.buckets.clear();
        for (std::size_t i = 0; i < chunk.placements.size(); ++i) {
            const auto it = m_models.find(chunk.placements[i].doodadId);
            const bool drawn =
                it != m_models.end() && it->second && chunk.instances[i].batch != DetailInstance::kDropped;
            chunk.buckets.push_back(drawn ? it->second->bucket : ~0u);
        }
        chunk.generated = true;
    }
    const glm::vec3 offset(chunk.source.origin - camera.position);
    std::size_t added = 0;
    for (std::size_t i = 0; i < chunk.placements.size(); ++i) {
        if (chunk.buckets[i] == ~0u) {
            continue;
        }
        const auto& p = chunk.placements[i];
        m_buckets[chunk.buckets[i]].push_back({
            .position = offset + p.position,
            .transform = chunk.instances[i].transform,
            .normal = p.normal,
            .color = p.color,
        });
        ++added;
    }
    return added;
}

void DetailDoodadRenderer::draw(const gx::FrameContext& frame, const Camera& camera) {
    if (m_density == 0 || m_distance <= 0.0f) {
        return;
    }
    for (auto& b : m_buckets) {
        b.clear();
    }

    std::size_t total = 0;
    for (auto& chunk : m_chunks) {
        total += gatherChunk(chunk, camera);
    }
    if (total == 0) {
        return;
    }

    auto& buffer = m_instanceBuffers[frame.frameSlot];
    const vk::DeviceSize bytes = total * sizeof(InstanceData);
    if (buffer.size() < bytes) { // this slot's previous frame has finished, so replacing it is safe
        auto grown = gx::Buffer::create(m_device, std::bit_ceil(bytes), vk::BufferUsageFlagBits::eVertexBuffer, true);
        if (!grown) {
            // Out of VRAM mid-frame. Previously a throw from here killed the process; skip this
            // frame's ground clutter instead (see the error policy in docs/ARCHITECTURE.md).
            log::error("detail: instance buffer allocation failed ({} bytes): {}", bytes, grown.error());
            return;
        }
        buffer = std::move(*grown);
    }

    const auto& cmd = frame.cmd;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipeline);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                           {m_uniforms.set(frame.frameSlot), m_textures.set()}, {});
    PushConstants pc{};
    pc.fade = glm::vec4(m_distance, 1.0f / (m_distance * (1.0f - kFadeStart)), kAlphaRef, 0.0f);
    const auto dst = buffer.mappedAs<InstanceData>();
    std::uint32_t first = 0;
    for (std::size_t m = 0; m < m_buckets.size(); ++m) {
        const auto& bucket = m_buckets[m];
        if (bucket.empty()) {
            continue;
        }
        std::ranges::copy(bucket, dst.subspan(first, bucket.size()).begin());
        const Model* model = m_bucketModels[m];
        cmd.bindVertexBuffers(0, {model->vertices.handle(), buffer.handle()}, {0, 0});
        cmd.bindIndexBuffer(model->indices.handle(), 0, vk::IndexType::eUint16);
        for (const auto& b : model->batches) {
            if (b.indexCount == 0) {
                continue;
            }
            pc.params = glm::ivec4(b.texture, 0, 0, 0);
            cmd.pushConstants<PushConstants>(
                *m_layout, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, pc);
            cmd.drawIndexed(b.indexCount, static_cast<std::uint32_t>(bucket.size()), b.firstIndex, 0, first);
        }
        first += static_cast<std::uint32_t>(bucket.size());
    }
}

} // namespace ow::world
