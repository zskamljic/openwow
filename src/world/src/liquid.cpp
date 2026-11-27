#include "ow/world/liquid.hpp"

#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/gx/device.hpp"
#include "ow/gx/pipelines.hpp"
#include "ow/vfs/filesystem.hpp"

#include "shaders/liquid_frag.hpp"
#include "shaders/liquid_vert.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace ow::world {
namespace {

constexpr std::uint32_t kMaxFrames = 64;
// One repeat per 4 cells (0x00A40410 in 0x7CE390), before LiquidType's texture matrix.
constexpr float kAdtUvPerYard = 0.06f;
// Magma/slime vertices carry flow coordinates: ADT ones (u16) scaled by 3/256 (0x00A40414 in 0x7CE390), WMO ones
// by 1/256 (formats::WmoLiquid::uv).
constexpr float kAdtFlowUvScale = 3.0f / 256.0f;
// CMaterialMagma's render (0x8A6090) picks its frame with a fixed period; LiquidType int 1 is 0 for magma.
constexpr std::uint32_t kMagmaPeriodMs = 1250;
constexpr std::uint32_t kWhite = 0xFFFFFFFF;
constexpr float kWmoUvPerYard = 0.12f; // TODO(T-0279): the client base is 0.24 (0x7A7B00), before its texture matrix

struct PushConstants {
    glm::vec4 offset;  // xyz: mesh origin - camera, w: depth scale (LiquidType float 2)
    glm::ivec4 params; // x: texture slot, y: LiquidTypes::Ramp, z: depth table, w: interior (wmoLiquidLook)
    glm::vec4 close;   // rgb: close colour, a: shallow alpha
    glm::vec4 far;     // rgb: far colour, a: deep alpha
    glm::vec4 scroll;  // xy: magma's texture translation (liquidScroll)
};
static_assert(sizeof(PushConstants) <= 128);

// Made on first use: a namespace-scope object with a std::string could throw before main (T-0251).
const LiquidTypes::Type& defaultWater() {
    static const LiquidTypes::Type water{
        .kind = LiquidTypes::Kind::Water,
        .ramp = LiquidTypes::Ramp::River,
        .texture = "XTextures\\river\\lake_a.%d.blp",
    };
    return water;
}

// LiquidType texture 1 names the procedural depth texture (0x8A2E20 registers these three).
LiquidTypes::Ramp rampFor(std::string_view name) {
    if (name == "proceduralRiverDepthTex") {
        return LiquidTypes::Ramp::River;
    }
    if (name == "proceduralOceanDepthTex") {
        return LiquidTypes::Ramp::Ocean;
    }
    if (name == "proceduralWmoWaterTex") {
        return LiquidTypes::Ramp::Wmo;
    }
    return LiquidTypes::Ramp::None;
}

} // namespace

std::expected<LiquidTypes, std::string> LiquidTypes::load(const db::Database& db) {
    using T = db::schema::LiquidType;
    auto store = db.table<T>();
    if (!store) {
        return std::unexpected(store.error());
    }
    LiquidTypes out;
    for (auto const row : store->get()) {
        Type t;
        t.flags = row.getUInt32(T::kFlags);
        t.kind = static_cast<Kind>(std::min<std::uint32_t>(row.getUInt32(T::kKind), 3));
        t.texture = std::string(row.getString(T::kTexture0));
        // Magma and slime have no procedural texture; "Basic Procedural Water" (100) names a file
        // there and is drawn as plain water here.
        t.ramp = t.kind == Kind::Magma || t.kind == Kind::Slime ? Ramp::None : rampFor(row.getString(T::kTexture0 + 4));
        if (t.ramp == Ramp::None && t.kind == Kind::Ocean) {
            t.ramp = Ramp::Ocean;
        }
        if (t.ramp == Ramp::None && t.kind == Kind::Water) {
            t.ramp = Ramp::River;
        }
        t.textureScale = row.getFloat(T::kFloat0);
        t.textureRotation = row.getFloat(T::kFloat0 + 4);
        t.depthScale = row.getFloat(T::kFloat0 + 8);
        t.depthTable = row.getUInt32(T::kInt0);
        t.periodMs = row.getUInt32(T::kInt0 + 4);
        if (t.magma()) {
            // CMaterialMagma reads floats 0 and 1 as scroll speeds (0x8A6090), not as a scale and rotation.
            t.scroll = {t.textureScale, t.textureRotation};
            t.periodMs = kMagmaPeriodMs;
        }
        out.types.emplace(row.getUInt32(T::kId), std::move(t));
    }
    // The area overrides are resolved in the same DBC pass. In the client's in-memory AreaTable row the
    // locstring (disk +0x2C) is a single pointer, so the four fields at disk +0x74..+0x80 land at +0x34..+0x40
    // (0x009905C0 reads row +0x34 + 4 * ((type - 1) & 3); the parent id is still at +0x8).
    using AT = db::schema::AreaTable;
    auto areaStore = db.table<AT>();
    if (!areaStore) {
        return std::unexpected(areaStore.error());
    }
    for (auto const row : areaStore->get()) {
        Area area;
        area.parent = row.getUInt32(AT::kParentAreaId);
        for (std::size_t i = 0; i < area.liquidIds.size(); ++i) {
            area.liquidIds[i] = row.getUInt32(AT::kLiquidTypeId0 + static_cast<std::uint32_t>(i) * 4);
        }
        out.areas.emplace(row.getUInt32(AT::kId), area);
    }
    return out;
}

const LiquidTypes::Type& LiquidTypes::find(std::uint32_t id) const {
    auto const it = types.find(id);
    return it != types.end() ? it->second : defaultWater();
}

std::optional<std::uint32_t> LiquidTypes::areaLiquidType(std::uint32_t areaId, std::uint32_t type) const {
    // orig: FUN_009905C0 @ 0x009905C0 (called from 0x007A1BC0 for a unit's liquid state): only basic ids
    // 1..20 go through AreaTable; other ids and area 0 go straight to the LiquidType table.
    if (areaId == 0 || type == 0 || type >= 21) {
        return std::nullopt;
    }
    auto const it = areas.find(areaId);
    if (it == areas.end()) {
        return std::nullopt;
    }
    const auto index = (type - 1) & 3;
    auto id = it->second.liquidIds[index];
    if (id == 0 && it->second.parent != 0) {
        auto const parent = areas.find(it->second.parent);
        if (parent != areas.end()) {
            id = parent->second.liquidIds[index];
        }
    }
    // The client looks the override id up in LiquidType.dbc and returns no row if it is absent.
    return id != 0 && types.contains(id) ? std::optional<std::uint32_t>{id} : std::nullopt;
}

float liquidDepthCoord(std::uint32_t table, std::uint8_t depth) {
    return std::min(1.0f, static_cast<float>(depth) / (table == 0 ? 42.0f : 255.0f));
}

glm::vec4 liquidRampRow(const glm::vec4& close, const glm::vec4& far, int row, bool ocean) {
    constexpr int kRows = 64;
    const glm::vec4 c = close + (far - close) * (static_cast<float>(row) / kRows);
    // orig: the ocean's last row goes through RGB -> HSV, V * 0.9 (0x00A02A34), back to RGB, and
    // C3Vector -> CImVector (0x9851A0) sets alpha 0xFF.
    if (ocean && row == kRows - 1) {
        return {glm::vec3(c) * 0.9f, 1.0f};
    }
    return c;
}

float liquidScroll(float perSecond, std::uint64_t timeMs) {
    if (perSecond <= 0.0f) {
        return 0.0f;
    }
    const auto period = static_cast<std::uint64_t>(std::max(1.0f, std::round(1000.0f / perSecond)));
    return static_cast<float>(timeMs % period) / static_cast<float>(period);
}

WmoLiquidLook wmoLiquidLook(const LiquidTypes& types, std::uint32_t type, std::uint32_t groupFlags,
                            std::uint32_t materialColor) {
    constexpr std::uint32_t kInteriorWater = 17; // "WMO Water - Interior"
    if ((groupFlags & formats::wmoGroupFlag::kOutside) != 0 ||
        (types.find(type).flags & LiquidTypes::kFlagExteriorLit) != 0) {
        return {.type = type, .interior = false, .color = kWhite};
    }
    // The basic water ids 1, 5, 9, 13 and 17 ((id - 1) & 3 == 0 below 21) become interior water.
    const bool water = type != 0 && type < 21 && ((type - 1) & 3) == 0;
    return {.type = water ? kInteriorWater : type, .interior = true, .color = materialColor};
}

// NOLINTBEGIN(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays) liquid vertex layout: the
// arrays are the floats liquid.vert reads, in the order the mesh is built in.
struct LiquidRenderer::Vertex {
    float pos[3]; // relative to the mesh origin
    float uv[2];
    float depth;         // MH2O depth byte / MLIQ data byte 0 (0..255)
    std::uint32_t color; // BGRA: white, or an interior WMO liquid's material colour
};
// NOLINTEND(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays)

namespace detail {

// Water texture coordinates from a position in yards: `perYard` repeats per yard, then LiquidType's
// texture rotation and scale.
glm::vec2 waterUv(glm::vec2 yards, const LiquidTypes::Type& type, float perYard) {
    const glm::vec2 uv = yards * perYard;
    const float angle = glm::radians(type.textureRotation);
    const float scale = type.textureScale != 0.0f ? type.textureScale : 1.0f;
    return glm::vec2(std::cos(angle) * uv.x - std::sin(angle) * uv.y, std::sin(angle) * uv.x + std::cos(angle) * uv.y) /
           scale;
}

} // namespace detail

struct LiquidRenderer::Mesh {
    struct Draw {
        std::uint32_t type = 0;
        std::uint32_t firstIndex = 0, indexCount = 0;
        bool interior = false; // wmoLiquidLook
    };
    glm::dvec3 origin{0.0};
    bool wmo = false;        // a WMO group's liquid: removeWmo(), and drawn indoors too
    std::uint32_t owner = 0; // tile (ty * 64 + tx) for ADT meshes, WMO uniqueId for WMO meshes
    std::uint32_t group = 0; // a WMO mesh's group slot
    gx::Buffer vertices, indices;
    std::vector<Draw> draws;
};

LiquidRenderer::LiquidRenderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                               const FrameUniforms& uniforms, vk::Format colorFormat, vk::Format depthFormat,
                               LiquidTypes types)
    : m_device(device), m_fs(fs), m_textures(textures), m_uniforms(uniforms), m_types(std::move(types)) {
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
            .binding = 0,
            .format = vk::Format::eR32Sfloat,
            .offset = offsetof(Vertex, depth),
        },
        vk::VertexInputAttributeDescription{
            .location = 3,
            .binding = 0,
            .format = vk::Format::eB8G8R8A8Unorm,
            .offset = offsetof(Vertex, color),
        },
    };
    m_pipeline = gx::createMeshPipeline(device.device(), {
                                                             .vertexShader = kLiquidVert,
                                                             .fragmentShader = kLiquidFrag,
                                                             .bindings = bindings,
                                                             .attributes = attributes,
                                                             .layout = *m_layout,
                                                             .colorFormat = colorFormat,
                                                             .depthFormat = depthFormat,
                                                             .blend = gx::BlendKind::Alpha,
                                                         });
}

// Owned by World, which waits for the GPU (and empties the device's retire queue) before destroying it.
LiquidRenderer::~LiquidRenderer() = default;

const LiquidRenderer::Animation& LiquidRenderer::animation(std::uint32_t typeId, gx::Uploader& uploader) {
    if (auto const it = m_animations.find(typeId); it != m_animations.end()) {
        return it->second;
    }
    const auto& type = m_types.find(typeId);
    Animation a;
    a.periodMs = std::max<std::uint32_t>(type.periodMs, 1);
    for (const auto& path : liquidFramePaths(m_fs, type)) {
        a.textures.push_back(m_textures.acquire(path, uploader, SamplerMode::Repeat));
        a.frames.push_back(a.textures.back().slot());
    }
    if (a.frames.empty()) {
        a.frames.push_back(TextureCache::kFallbackSlot);
    }
    return m_animations.emplace(typeId, std::move(a)).first->second;
}

std::vector<std::string> liquidFramePaths(const vfs::FileSystem& fs, const LiquidTypes::Type& type) {
    std::vector<std::string> out;
    const auto percent = type.texture.find("%d");
    if (percent == std::string::npos) {
        if (!type.texture.empty()) {
            out.push_back(type.texture);
        }
        return out;
    }
    // Frames are numbered from 1; load until one is missing (fast water has 16, most have 30).
    for (std::uint32_t i = 1; i <= kMaxFrames; ++i) {
        std::string path = type.texture;
        path.replace(percent, 2, std::to_string(i));
        if (!fs.exists(path)) {
            break;
        }
        out.push_back(std::move(path));
    }
    return out;
}

void LiquidRenderer::appendTileVertices(const formats::AdtChunk& chunk, const formats::AdtLiquid& l,
                                        const glm::dvec3& origin, const LiquidTypes::Type& type,
                                        std::vector<Vertex>& vertices) {
    const int columns = l.width + 1;
    for (int r = 0; std::cmp_less_equal(r, l.height); ++r) {
        for (int c = 0; std::cmp_less_equal(c, l.width); ++c) {
            const auto i =
                (static_cast<std::size_t>(r) * static_cast<std::size_t>(columns)) + static_cast<std::size_t>(c);
            // Cell (column, row) of the chunk: columns run towards -y, rows towards -x.
            const double wx = chunk.position[0] - (static_cast<float>(l.y + r) * formats::kUnitSize);
            const double wy = chunk.position[1] - (static_cast<float>(l.x + c) * formats::kUnitSize);
            const float h = i < l.heights.size() ? l.heights[i] : l.minHeight;
            Vertex v{};
            v.pos[0] = static_cast<float>(wx - origin.x);
            v.pos[1] = static_cast<float>(wy - origin.y);
            v.pos[2] = h;
            // Tile-relative, so the pattern repeats seamlessly (a whole number of repeats per tile).
            // Magma/slime carry their own (unsigned) flow coordinates.
            const glm::vec2 uv = i < l.uvs.size() ? glm::vec2(l.uvs[i][0], l.uvs[i][1]) * kAdtFlowUvScale
                                                  : detail::waterUv({-v.pos[1], -v.pos[0]}, type, kAdtUvPerYard);
            v.uv[0] = uv.x;
            v.uv[1] = uv.y;
            v.depth = i < l.depths.size() ? static_cast<float>(l.depths[i]) : 0.0f;
            v.color = kWhite; // orig: 0x7CE390
            vertices.push_back(v);
        }
    }
}

void LiquidRenderer::appendTileCells(const formats::AdtLiquid& l, std::uint32_t base,
                                     std::vector<std::uint32_t>& indices) {
    const int columns = l.width + 1;
    for (int r = 0; std::cmp_less(r, l.height); ++r) {
        for (int c = 0; std::cmp_less(c, l.width); ++c) {
            if (!l.hasCell(l.x + c, l.y + r)) {
                continue;
            }
            const auto i0 = base + static_cast<std::uint32_t>(r * columns + c);
            const auto i1 = i0 + 1;
            const auto i2 = i0 + static_cast<std::uint32_t>(columns);
            const auto i3 = i2 + 1;
            indices.insert(indices.end(), {i0, i2, i1, i1, i2, i3});
        }
    }
}

void LiquidRenderer::addTile(const formats::AdtFile& adt, int tx, int ty, gx::Uploader& uploader) {
    if (adt.liquids.empty()) {
        return;
    }
    const formats::TileCoord coord{.tx = tx, .ty = ty};
    auto mesh = std::make_unique<Mesh>();
    const auto [ox, oy] = coord.origin(); // TileCoord carries the tx-from-y transposition
    mesh->origin = {ox, oy, 0.0};
    mesh->owner = static_cast<std::uint32_t>(coord.key()); // ADT meshes key by tile

    // Group by type so each tile needs one draw per liquid type.
    std::map<std::uint32_t, std::vector<const formats::AdtLiquid*>> byType;
    for (const auto& l : adt.liquids) {
        byType[l.type].push_back(&l);
    }

    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    for (const auto& [typeId, liquids] : byType) {
        animation(typeId, uploader);
        const auto& type = m_types.find(typeId);
        Mesh::Draw draw{.type = typeId, .firstIndex = static_cast<std::uint32_t>(indices.size()), .indexCount = 0};
        for (const auto* l : liquids) {
            if (l->chunk >= adt.chunks.size()) {
                continue;
            }
            const auto base = static_cast<std::uint32_t>(vertices.size());
            appendTileVertices(adt.chunks[l->chunk], *l, mesh->origin, type, vertices);
            appendTileCells(*l, base, indices);
        }
        draw.indexCount = static_cast<std::uint32_t>(indices.size()) - draw.firstIndex;
        if (draw.indexCount > 0) {
            mesh->draws.push_back(draw);
        }
    }
    if (!addMesh(std::move(mesh), vertices, indices, uploader)) {
        return;
    }
}

void LiquidRenderer::removeTile(int tx, int ty) {
    const auto owner = static_cast<std::uint32_t>(formats::TileCoord{.tx = tx, .ty = ty}.key());
    gx::retireIf(m_device, m_meshes, [&](const std::unique_ptr<Mesh>& m) { return !m->wmo && m->owner == owner; });
}

void LiquidRenderer::removeWmo(std::uint32_t owner) {
    gx::retireIf(m_device, m_meshes, [&](const std::unique_ptr<Mesh>& m) { return m->wmo && m->owner == owner; });
}

namespace {

// A liquid vertex before the placement's rotation, so a cell can be cut by model-space planes.
struct CellCorner {
    glm::vec3 model{0.0f};
    glm::vec2 uv{0.0f};
    float depth = 0.0f;
};

// Sutherland-Hodgman: what of the convex polygon has plane . p >= 0.
std::vector<CellCorner> keepFront(const std::vector<CellCorner>& polygon, const glm::vec4& plane) {
    std::vector<CellCorner> out;
    const auto side = [&](const CellCorner& c) { return glm::dot(glm::vec3(plane), c.model) + plane.w; };
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const auto& a = polygon[i];
        const auto& b = polygon[(i + 1) % polygon.size()];
        const float da = side(a);
        const float db = side(b);
        if (da >= 0.0f) {
            out.push_back(a);
        }
        if ((da >= 0.0f) != (db >= 0.0f)) {
            const float t = da / (da - db);
            out.push_back({
                .model = glm::mix(a.model, b.model, t),
                .uv = glm::mix(a.uv, b.uv, t),
                .depth = std::lerp(a.depth, b.depth, t),
            });
        }
    }
    return out;
}

// The planes cell `cell` of a WMO liquid is cut by (`clips` in cell order, from `next` on); empty for a whole cell.
std::span<const glm::vec4> cutsOf(std::span<const LiquidCellClip> clips, std::uint32_t cell, std::size_t& next) {
    while (next < clips.size() && clips[next].cell < cell) {
        ++next;
    }
    return next < clips.size() && clips[next].cell == cell ? std::span(clips[next].planes)
                                                           : std::span<const glm::vec4>{};
}

} // namespace

// orig: CMapObjGroup liquid geometry @ 0x7A7CC0 (vertices), 0x7A7920 (whole cells) and 0x7A7F60 (the 0x80 cells
// cut by portals, as fans); docs/re/liquids.md#wmo-liquids-mliq.
void LiquidRenderer::addWmoLiquid(const formats::WmoLiquid& liquid, std::uint32_t groupType, const WmoLiquidPlace& at,
                                  gx::Uploader& uploader) {
    if (liquid.tiles.empty()) {
        return;
    }
    const auto look = wmoLiquidLook(m_types, groupType, at.groupFlags, at.materialColor);
    const auto typeId = look.type;
    animation(typeId, uploader);
    const auto& type = m_types.find(typeId);
    const bool flowUvs = type.magma();
    auto mesh = std::make_unique<Mesh>();
    mesh->origin = at.position;
    mesh->group = at.group;
    mesh->wmo = true;
    mesh->owner = at.owner;

    const auto corner = [&](std::uint32_t x, std::uint32_t y) {
        const std::size_t i = std::size_t{y} * liquid.xVerts + x;
        // The grid runs along +x and +y of the model from `corner`.
        const glm::vec2 offset(static_cast<float>(x) * formats::kUnitSize, static_cast<float>(y) * formats::kUnitSize);
        return CellCorner{
            .model = glm::vec3(liquid.corner[0] + offset.x, liquid.corner[1] + offset.y, liquid.heights[i]),
            .uv = flowUvs ? glm::vec2(liquid.uv(i)[0], liquid.uv(i)[1]) : detail::waterUv(offset, type, kWmoUvPerYard),
            .depth = static_cast<float>(liquid.data[i][0]),
        };
    };
    const auto vertex = [&](const CellCorner& c) {
        const glm::vec3 p = at.rotation * c.model;
        return Vertex{.pos = {p.x, p.y, p.z}, .uv = {c.uv.x, c.uv.y}, .depth = c.depth, .color = look.color};
    };
    // A cell the portals cut (0x007A7F60): what is left of its quad, as a fan of its own vertices.
    const auto addCut = [&](std::uint32_t x, std::uint32_t y, std::span<const glm::vec4> planes,
                            std::vector<Vertex>& vertices, std::vector<std::uint32_t>& indices) {
        std::vector<CellCorner> piece{corner(x, y), corner(x, y + 1), corner(x + 1, y + 1), corner(x + 1, y)};
        for (const auto& plane : planes) {
            piece = keepFront(piece, plane);
        }
        const auto base = static_cast<std::uint32_t>(vertices.size());
        for (const auto& c : piece) {
            vertices.push_back(vertex(c));
        }
        for (std::uint32_t k = 1; k + 1 < piece.size(); ++k) {
            indices.insert(indices.end(), {base, base + k, base + k + 1});
        }
    };
    std::vector<Vertex> vertices;
    vertices.reserve(liquid.heights.size());
    for (std::uint32_t y = 0; y < liquid.yVerts; ++y) {
        for (std::uint32_t x = 0; x < liquid.xVerts; ++x) {
            vertices.push_back(vertex(corner(x, y)));
        }
    }
    std::vector<std::uint32_t> indices;
    std::size_t nextClip = 0; // clips come in cell order
    std::size_t cells = 0;
    std::size_t cut = 0;
    for (std::uint32_t y = 0; y < liquid.yTiles; ++y) {
        for (std::uint32_t x = 0; x < liquid.xTiles; ++x) {
            if (!liquid.hasTile(x, y)) {
                continue;
            }
            ++cells;
            if (const auto planes = cutsOf(at.clips, y * liquid.xTiles + x, nextClip); !planes.empty()) {
                addCut(x, y, planes, vertices, indices);
                ++cut;
                continue;
            }
            const auto i0 = y * liquid.xVerts + x;
            const auto i1 = i0 + 1;
            const auto i2 = i0 + liquid.xVerts;
            const auto i3 = i2 + 1;
            indices.insert(indices.end(), {i0, i2, i1, i1, i2, i3});
        }
    }
    if (indices.empty()) {
        return;
    }
    const auto& first = vertices[indices.front()].pos;
    log::debug("liquid: WMO liquid type {}{}, colour {:08x}, {} cells ({} cut by portals), first at ({:.0f}, {:.0f}, "
               "{:.1f})",
               typeId, look.interior ? " (interior)" : "", look.color, cells, cut, at.position.x + first[0],
               at.position.y + first[1], at.position.z + first[2]);
    mesh->draws.push_back({
        .type = typeId,
        .firstIndex = 0,
        .indexCount = static_cast<std::uint32_t>(indices.size()),
        .interior = look.interior,
    });
    if (!addMesh(std::move(mesh), vertices, indices, uploader)) {
        return;
    }
}

bool LiquidRenderer::addMesh(std::unique_ptr<Mesh> mesh, std::span<const Vertex> vertices,
                             std::span<const std::uint32_t> indices, gx::Uploader& uploader) {
    static_assert(sizeof(Vertex) == 28);
    if (indices.empty()) {
        return true;
    }
    auto buffers = gx::createMesh(m_device, uploader, vertices, indices);
    if (!buffers) {
        log::error("liquid: {}", buffers.error());
        return false;
    }
    mesh->vertices = std::move(buffers->vertices);
    mesh->indices = std::move(buffers->indices);
    m_meshes.push_back(std::move(mesh));
    return true;
}

void LiquidRenderer::draw(const gx::FrameContext& frame, const Camera& camera, const LightState& light,
                          std::uint64_t timeMs, bool outdoor, const WmoGroupFilter* wmoGroups) const {
    if (m_meshes.empty()) {
        return;
    }
    const auto& cmd = frame.cmd;
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipeline);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *m_layout, 0,
                           {m_uniforms.set(frame.frameSlot), m_textures.set()}, {});
    PushConstants pc{};
    for (const auto& mesh : m_meshes) {
        if (!mesh->wmo && !outdoor) {
            continue;
        }
        if (mesh->wmo && wmoGroups != nullptr && !(*wmoGroups)(mesh->owner, mesh->group)) {
            continue; // its group was not drawn
        }
        pc.offset = glm::vec4(glm::vec3(mesh->origin - camera.position), 1.0f);
        cmd.bindVertexBuffers(0, {mesh->vertices.handle()}, {0});
        cmd.bindIndexBuffer(mesh->indices.handle(), 0, vk::IndexType::eUint32);
        for (const auto& d : mesh->draws) {
            const auto& type = m_types.find(d.type);
            const auto& anim = m_animations.at(d.type);
            // orig: Liquid::CMaterialSettings frame pick @ 0x8A1D60
            const double phase = static_cast<double>(timeMs % anim.periodMs) / anim.periodMs;
            const auto frameIndex = std::min<std::size_t>(
                static_cast<std::size_t>(
                    std::max(0.0, std::nearbyint((static_cast<double>(anim.frames.size()) * phase) - 0.5))),
                anim.frames.size() - 1);
            // orig: the ramps read DayNight +0x10C..+0x118 (bands 14..17) and +0x140..+0x14C (LightParams
            // alphas); the WMO ramp uses the river's far colour and alphas (0x8A2AC0).
            const bool ocean = type.ramp == LiquidTypes::Ramp::Ocean;
            pc.offset.w = type.depthScale;
            pc.params = glm::ivec4(static_cast<int>(anim.frames[frameIndex]), static_cast<int>(type.ramp),
                                   static_cast<int>(type.depthTable), d.interior ? 1 : 0);
            // orig: CMaterialMagma's texture matrix @ 0x8A34B0
            pc.scroll = glm::vec4(liquidScroll(type.scroll.x, timeMs), liquidScroll(type.scroll.y, timeMs), 0.0f, 0.0f);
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
