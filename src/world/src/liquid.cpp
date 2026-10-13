#include "ow/world/liquid.hpp"

#include "ow/core/log.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/db/dbc_store.hpp"
#include "ow/gx/device.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/pipelines.hpp"

#include "shaders/liquid_frag.hpp"
#include "shaders/liquid_vert.hpp"

#include <algorithm>
#include <cmath>
#include <map>

namespace ow::world {
namespace {

constexpr std::uint32_t kMaxFrames = 64;
constexpr float kCellsPerRepeat = 4.0f; // TODO(T-0047): RE the client's ADT texture matrix base
constexpr float kAdtUvPerYard = 1.0f / (formats::kUnitSize * kCellsPerRepeat);
constexpr float kWmoUvPerYard = 0.12f; // TODO(T-0047): the client base is 0.24 (0x7A7B00), before its texture matrix

struct PushConstants {
    glm::vec4 offset;  // xyz: mesh origin - camera
    glm::ivec4 params; // x: texture slot, y: lit/coloured (water, ocean) or plain (magma, slime), z: WMO
    glm::vec4 close;   // rgb: close colour, a: shallow alpha
    glm::vec4 far;     // rgb: far colour, a: deep alpha
};
static_assert(sizeof(PushConstants) <= 128);

template <typename Schema> std::optional<db::DbcStore<Schema>> loadStore(const vfs::FileSystem& fs) {
    auto bytes = fs.read(std::string("DBFilesClient\\") + Schema::kDbcFile);
    if (!bytes) return std::nullopt;
    db::DbcStore<Schema> store;
    if (!store.load(std::move(*bytes))) return std::nullopt;
    return store;
}

const LiquidTypes::Type kDefaultWater{LiquidTypes::Kind::Water, "XTextures\\river\\lake_a.%d.blp", 1.0f, 0.0f, 1250};

} // namespace

std::optional<LiquidTypes> LiquidTypes::load(const vfs::FileSystem& fs) {
    using T = db::schema::LiquidType;
    auto store = loadStore<T>(fs);
    if (!store) return std::nullopt;
    LiquidTypes out;
    for (auto row : *store) {
        Type t;
        t.kind = static_cast<Kind>(std::min<std::uint32_t>(row.getUInt32(T::kKind), 3));
        t.texture = std::string(row.getString(T::kTexture0));
        t.textureScale = row.getFloat(T::kFloat0);
        t.textureRotation = row.getFloat(T::kFloat0 + 4);
        t.periodMs = row.getUInt32(T::kInt0 + 4);
        out.types.emplace(row.getUInt32(T::kId), std::move(t));
    }
    return out;
}

const LiquidTypes::Type& LiquidTypes::find(std::uint32_t id) const {
    auto it = types.find(id);
    return it != types.end() ? it->second : kDefaultWater;
}

struct LiquidRenderer::Vertex {
    float pos[3]; // relative to the mesh origin
    float uv[2];
    float depth; // MH2O depth byte / MLIQ data byte 0 (0..255)
};

namespace {

// Water texture coordinates from a position in yards: `perYard` repeats per yard, then LiquidType's
// texture rotation and scale.
glm::vec2 waterUv(glm::vec2 yards, const LiquidTypes::Type& type, float perYard) {
    const glm::vec2 uv = yards * perYard;
    const float angle = glm::radians(type.textureRotation);
    const float scale = type.textureScale != 0.0f ? type.textureScale : 1.0f;
    return glm::vec2(std::cos(angle) * uv.x - std::sin(angle) * uv.y, std::sin(angle) * uv.x + std::cos(angle) * uv.y) /
           scale;
}

} // namespace

struct LiquidRenderer::Mesh {
    struct Draw {
        std::uint32_t type = 0;
        std::uint32_t firstIndex = 0, indexCount = 0;
    };
    glm::dvec3 origin{0.0};
    bool wmo = false;        // drawn as WMO water (see liquid.frag)
    std::uint32_t owner = 0; // tile (ty * 64 + tx) for ADT meshes, WMO uniqueId for WMO meshes
    gx::Buffer vertices, indices;
    std::vector<Draw> draws;
};

LiquidRenderer::LiquidRenderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                               const FrameUniforms& uniforms, vk::Format colorFormat, vk::Format depthFormat,
                               LiquidTypes types)
    : m_device(device), m_fs(fs), m_textures(textures), m_uniforms(uniforms), m_types(std::move(types)) {
    const vk::PushConstantRange push{.stageFlags =
                                         vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
                                     .offset = 0,
                                     .size = sizeof(PushConstants)};
    const std::array setLayouts = {m_uniforms.layout(), m_textures.layout()};
    m_layout =
        vk::raii::PipelineLayout(device.device(), {.setLayoutCount = static_cast<std::uint32_t>(setLayouts.size()),
                                                   .pSetLayouts = setLayouts.data(),
                                                   .pushConstantRangeCount = 1,
                                                   .pPushConstantRanges = &push});
    const std::array bindings = {vk::VertexInputBindingDescription{0, sizeof(Vertex), vk::VertexInputRate::eVertex}};
    const std::array attributes = {
        vk::VertexInputAttributeDescription{0, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, pos)},
        vk::VertexInputAttributeDescription{1, 0, vk::Format::eR32G32Sfloat, offsetof(Vertex, uv)},
        vk::VertexInputAttributeDescription{2, 0, vk::Format::eR32Sfloat, offsetof(Vertex, depth)},
    };
    m_pipeline = createMeshPipeline(device.device(), {.vertexShader = kLiquidVert,
                                                      .fragmentShader = kLiquidFrag,
                                                      .bindings = bindings,
                                                      .attributes = attributes,
                                                      .layout = *m_layout,
                                                      .colorFormat = colorFormat,
                                                      .depthFormat = depthFormat,
                                                      .blend = BlendKind::Alpha});
}

LiquidRenderer::~LiquidRenderer() { m_device.device().waitIdle(); }

const LiquidRenderer::Animation& LiquidRenderer::animation(std::uint32_t typeId, gx::Uploader& uploader) {
    if (auto it = m_animations.find(typeId); it != m_animations.end()) return it->second;
    const auto& type = m_types.find(typeId);
    Animation a;
    a.periodMs = std::max<std::uint32_t>(type.periodMs, 1);
    // Frames are numbered from 1; load until one is missing (fast water has 16, most have 30).
    const auto percent = type.texture.find("%d");
    for (std::uint32_t i = 1; i <= kMaxFrames && percent != std::string::npos; ++i) {
        std::string path = type.texture;
        path.replace(percent, 2, std::to_string(i));
        if (!m_fs.exists(path)) break;
        a.frames.push_back(m_textures.slot(path, uploader, SamplerMode::Repeat));
    }
    if (a.frames.empty()) {
        if (percent == std::string::npos && !type.texture.empty())
            a.frames.push_back(m_textures.slot(type.texture, uploader, SamplerMode::Repeat));
        else
            a.frames.push_back(TextureCache::kFallbackSlot);
    }
    return m_animations.emplace(typeId, std::move(a)).first->second;
}

void LiquidRenderer::addTile(const formats::AdtFile& adt, int tx, int ty, gx::Uploader& uploader) {
    if (adt.liquids.empty()) return;
    const formats::TileCoord coord{tx, ty};
    auto mesh = std::make_unique<Mesh>();
    const auto [ox, oy] = coord.origin(); // TileCoord carries the tx-from-y transposition
    mesh->origin = {ox, oy, 0.0};
    mesh->owner = static_cast<std::uint32_t>(coord.key()); // ADT meshes key by tile

    // Group by type so each tile needs one draw per liquid type.
    std::map<std::uint32_t, std::vector<const formats::AdtLiquid*>> byType;
    for (const auto& l : adt.liquids) byType[l.type].push_back(&l);

    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    for (const auto& [typeId, liquids] : byType) {
        animation(typeId, uploader);
        const auto& type = m_types.find(typeId);
        Mesh::Draw draw{typeId, static_cast<std::uint32_t>(indices.size()), 0};
        for (const auto* l : liquids) {
            if (l->chunk >= adt.chunks.size()) continue;
            const auto& chunk = adt.chunks[l->chunk];
            const auto base = static_cast<std::uint32_t>(vertices.size());
            const int columns = l->width + 1;
            for (int r = 0; r <= l->height; ++r) {
                for (int c = 0; c <= l->width; ++c) {
                    const auto i = static_cast<std::size_t>(r * columns + c);
                    // Cell (column, row) of the chunk: columns run towards -y, rows towards -x.
                    const double wx = chunk.position[0] - (l->y + r) * formats::kUnitSize;
                    const double wy = chunk.position[1] - (l->x + c) * formats::kUnitSize;
                    const float h = i < l->heights.size() ? l->heights[i] : l->minHeight;
                    Vertex v{};
                    v.pos[0] = static_cast<float>(wx - mesh->origin.x);
                    v.pos[1] = static_cast<float>(wy - mesh->origin.y);
                    v.pos[2] = h;
                    // Tile-relative, so the pattern repeats seamlessly (a whole number of repeats per
                    // tile). One repeat per kCellsPerRepeat cells matches the original's ripple size by eye.
                    glm::vec2 uv = i < l->uvs.size() // magma/slime carry their own flow coordinates
                                       ? glm::vec2(l->uvs[i][0], l->uvs[i][1]) / 256.0f
                                       : waterUv({-v.pos[1], -v.pos[0]}, type, kAdtUvPerYard);
                    v.uv[0] = uv.x;
                    v.uv[1] = uv.y;
                    v.depth = i < l->depths.size() ? static_cast<float>(l->depths[i]) : 0.0f;
                    vertices.push_back(v);
                }
            }
            for (int r = 0; r < l->height; ++r) {
                for (int c = 0; c < l->width; ++c) {
                    if (!l->hasCell(l->x + c, l->y + r)) continue;
                    const auto i0 = base + static_cast<std::uint32_t>(r * columns + c);
                    const auto i1 = i0 + 1, i2 = i0 + static_cast<std::uint32_t>(columns), i3 = i2 + 1;
                    indices.insert(indices.end(), {i0, i2, i1, i1, i2, i3});
                }
            }
        }
        draw.indexCount = static_cast<std::uint32_t>(indices.size()) - draw.firstIndex;
        if (draw.indexCount > 0) mesh->draws.push_back(draw);
    }
    if (!addMesh(std::move(mesh), vertices, indices, uploader)) return;
}

// orig: CMapObjGroup liquid geometry @ 0x7A7CC0 (vertices) and 0x7A7920 (cells); see
// docs/re/liquids.md#wmo-liquids-mliq. Cells flagged 0x80 are clipped against portals there
// (0x7A7F60); we draw them whole.
void LiquidRenderer::removeTile(int tx, int ty) {
    const auto owner = static_cast<std::uint32_t>(formats::TileCoord{tx, ty}.key());
    std::erase_if(m_meshes, [&](const std::unique_ptr<Mesh>& m) { return !m->wmo && m->owner == owner; });
}

void LiquidRenderer::removeWmo(std::uint32_t owner) {
    std::erase_if(m_meshes, [&](const std::unique_ptr<Mesh>& m) { return m->wmo && m->owner == owner; });
}

void LiquidRenderer::addWmoLiquid(const formats::WmoLiquid& liquid, std::uint32_t typeId, const glm::dvec3& position,
                                  const glm::mat3& rotation, std::uint32_t owner, gx::Uploader& uploader) {
    if (liquid.tiles.empty()) return;
    animation(typeId, uploader);
    const auto& type = m_types.find(typeId);
    const bool flowUvs = type.kind == LiquidTypes::Kind::Magma || type.kind == LiquidTypes::Kind::Slime;
    auto mesh = std::make_unique<Mesh>();
    mesh->origin = position;
    mesh->wmo = true;
    mesh->owner = owner;

    std::vector<Vertex> vertices;
    vertices.reserve(liquid.heights.size());
    for (std::uint32_t y = 0; y < liquid.yVerts; ++y) {
        for (std::uint32_t x = 0; x < liquid.xVerts; ++x) {
            const std::size_t i = std::size_t{y} * liquid.xVerts + x;
            // The grid runs along +x and +y of the model from `corner`.
            const glm::vec2 offset(static_cast<float>(x) * formats::kUnitSize,
                                   static_cast<float>(y) * formats::kUnitSize);
            const glm::vec3 model(liquid.corner[0] + offset.x, liquid.corner[1] + offset.y, liquid.heights[i]);
            const glm::vec3 p = rotation * model;
            const glm::vec2 uv =
                flowUvs ? glm::vec2(liquid.uv(i)[0], liquid.uv(i)[1]) : waterUv(offset, type, kWmoUvPerYard);
            vertices.push_back({{p.x, p.y, p.z}, {uv.x, uv.y}, static_cast<float>(liquid.data[i][0])});
        }
    }
    std::vector<std::uint32_t> indices;
    for (std::uint32_t y = 0; y < liquid.yTiles; ++y) {
        for (std::uint32_t x = 0; x < liquid.xTiles; ++x) {
            if (!liquid.hasTile(x, y)) continue;
            const auto i0 = y * liquid.xVerts + x;
            const auto i1 = i0 + 1, i2 = i0 + liquid.xVerts, i3 = i2 + 1;
            indices.insert(indices.end(), {i0, i2, i1, i1, i2, i3});
        }
    }
    if (indices.empty()) return;
    const auto& first = vertices[indices.front()].pos;
    log::debug("liquid: WMO liquid type {}, {} cells, first at ({:.0f}, {:.0f}, {:.1f})", typeId, indices.size() / 6,
               position.x + first[0], position.y + first[1], position.z + first[2]);
    mesh->draws.push_back({typeId, 0, static_cast<std::uint32_t>(indices.size())});
    if (!addMesh(std::move(mesh), vertices, indices, uploader)) return;
}

bool LiquidRenderer::addMesh(std::unique_ptr<Mesh> mesh, std::span<const Vertex> vertices,
                             std::span<const std::uint32_t> indices, gx::Uploader& uploader) {
    static_assert(sizeof(Vertex) == 24);
    if (indices.empty()) return true;
    const auto vbytes = std::as_bytes(vertices);
    const auto ibytes = std::as_bytes(indices);
    auto vb = gx::Buffer::create(m_device, vbytes.size(),
                                 vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eTransferDst, false);
    auto ib = gx::Buffer::create(m_device, ibytes.size(),
                                 vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eTransferDst, false);
    if (!vb || !ib) {
        log::error("liquid: mesh buffer allocation failed: {}", vb ? ib.error() : vb.error());
        return false;
    }
    mesh->vertices = std::move(*vb);
    mesh->indices = std::move(*ib);
    uploader.upload(mesh->vertices, {reinterpret_cast<const std::uint8_t*>(vbytes.data()), vbytes.size()});
    uploader.upload(mesh->indices, {reinterpret_cast<const std::uint8_t*>(ibytes.data()), ibytes.size()});
    if (!uploader.ok()) {
        log::error("liquid: upload failed: {}", uploader.error());
        return false;
    }
    m_meshes.push_back(std::move(mesh));
    return true;
}

void LiquidRenderer::draw(const gx::FrameContext& frame, const Camera& camera, const LightState& light,
                          std::uint64_t timeMs, bool outdoor) const {
    if (m_meshes.empty()) return;
    const auto& cmd = frame.cmd;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipeline);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                           {m_uniforms.set(frame.frameSlot), m_textures.set()}, {});
    PushConstants pc{};
    for (const auto& mesh : m_meshes) {
        if (!mesh->wmo && !outdoor) continue;
        pc.offset = glm::vec4(glm::vec3(mesh->origin - camera.position), 0.0f);
        cmd.bindVertexBuffers(0, {mesh->vertices.handle()}, {0});
        cmd.bindIndexBuffer(mesh->indices.handle(), 0, vk::IndexType::eUint32);
        for (const auto& d : mesh->draws) {
            const auto& type = m_types.find(d.type);
            const auto& anim = m_animations.at(d.type);
            // orig: Liquid::CMaterialSettings frame pick @ 0x8A1D60
            const double phase = static_cast<double>(timeMs % anim.periodMs) / anim.periodMs;
            const auto frameIndex = std::min<std::size_t>(
                static_cast<std::size_t>(std::max(0.0, std::nearbyint(anim.frames.size() * phase - 0.5))),
                anim.frames.size() - 1);
            const bool ocean = type.kind == LiquidTypes::Kind::Ocean;
            const bool coloured = type.kind == LiquidTypes::Kind::Water || ocean;
            pc.params = glm::ivec4(static_cast<int>(anim.frames[frameIndex]), coloured ? 1 : 0, mesh->wmo ? 1 : 0, 0);
            pc.close = glm::vec4(light.color(ocean ? LightColor::OceanClose : LightColor::RiverClose),
                                 light.waterAlpha[ocean ? 2 : 0]);
            pc.far = glm::vec4(light.color(ocean ? LightColor::OceanFar : LightColor::RiverFar),
                               light.waterAlpha[ocean ? 3 : 1]);
            cmd.pushConstants<PushConstants>(
                *m_layout, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0, pc);
            cmd.drawIndexed(d.indexCount, 1, d.firstIndex, 0, 0);
        }
    }
}

} // namespace ow::world
