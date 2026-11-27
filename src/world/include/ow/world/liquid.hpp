#pragma once

// Liquids: rivers, lakes, ocean, magma and slime surfaces from ADT tiles (MH2O) and WMO groups
// (MLIQ). Original counterpart: CChunkLiquid / CMapObjGroup liquids plus Liquid::CMaterialWater /
// CMaterialMagma (docs/re/liquids.md).
//
// Per ADT tile or placed WMO group: one mesh with positions relative to its origin and one draw
// per liquid type. Water follows the client's psLiquidWater: the animated ripple texture (its alpha is
// the opacity) plus a procedural depth ramp built from the zone light's river/ocean close/far colours and
// LightParams' shallow/deep alpha (see liquidRampRow). Magma and slime are psLiquidMagma: their scrolling
// texture times the vertex colour, unlit and opaque. Textures are LiquidType's animated "%d" sequence.

#include "ow/formats/adt.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/gx/resources.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/lighting.hpp"
#include "ow/world/textures.hpp"
#include "ow/world/wmo_portals.hpp"
#include "ow/world/world.hpp"

#include <expected>
#include <functional>
#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace ow::vfs {
class FileSystem;
}

namespace ow::db {
class Database;
}

namespace ow::world {

// LiquidType.dbc, the parts we use.
struct LiquidTypes {
    enum class Kind : std::uint8_t { Water = 0, Ocean = 1, Magma = 2, Slime = 3 };
    // The procedural texture named by texture 1 (built by 0x8A2E20); None for magma and slime.
    enum class Ramp : std::uint8_t { None = 0, River = 1, Ocean = 2, Wmo = 3 };
    // LiquidType flag 0x200: lit like outdoor liquid even in an interior WMO group (0x793D20).
    static constexpr std::uint32_t kFlagExteriorLit = 0x200;
    // LiquidType byte +8 bit 0x4: the only liquids the water-walking query flag 0x10000 keeps
    // (0x007A5A60, 0x007C94B0; docs/re/collision.md, T-0464).
    static constexpr std::uint32_t kFlagWaterWalkable = 0x4;
    struct Type {
        std::uint32_t flags = 0;
        Kind kind = Kind::Water;
        Ramp ramp = Ramp::River;
        std::string texture;           // printf pattern, e.g. XTextures\river\lake_a.%d.blp
        float textureScale = 1.0f;     // float 0 (water)
        float textureRotation = 0.0f;  // float 1 (degrees; water)
        glm::vec2 scroll{0.0f};        // floats 0 and 1 for magma/slime: texture repeats per second in u and v
        float depthScale = 1.0f;       // float 2: the ramp's texture matrix scales v by it
        std::uint32_t depthTable = 0;  // int 0: liquidDepthCoord's table
        std::uint32_t periodMs = 1250; // int 1: one pass through the animation frames (magma: always 1250)

        [[nodiscard]] bool magma() const { return kind == Kind::Magma || kind == Kind::Slime; }
    };
    // The four LiquidTypeID fields of an AreaTable row, plus its parent for the fallback below.
    struct Area {
        std::uint32_t parent = 0;
        std::array<std::uint32_t, 4> liquidIds{};
    };

    std::unordered_map<std::uint32_t, Type> types;
    std::unordered_map<std::uint32_t, Area> areas;

    static std::expected<LiquidTypes, std::string> load(const db::Database& db);
    // The client falls back to water for unknown types ("Liquid type [%d] not found").
    const Type& find(std::uint32_t id) const;
    // The LiquidType an area substitutes for a basic (1..20) terrain type, or nullopt when there is no
    // override. Index (type - 1) & 3; a zero in the area's field falls back to the parent area's field
    // (AreaTable +0x8), then to no override at all.
    // orig: FUN_009905C0 @ 0x009905C0; AreaTable DB at 0x00AD314C, fields at row +0x34..+0x40.
    [[nodiscard]] std::optional<std::uint32_t> areaLiquidType(std::uint32_t areaId, std::uint32_t type) const;
};

// The files of a liquid type's animation: its "%d" pattern numbered from 1 until a frame is missing, or the
// one texture a type without a pattern names. Empty: the fallback texture.
std::vector<std::string> liquidFramePaths(const vfs::FileSystem& fs, const LiquidTypes::Type& type);

// The depth ramp's v coordinate for a vertex's depth byte (MH2O depth, MLIQ data byte 0). Table 0
// saturates at 42, table 1 at 255.
// orig: tables built by 0x79E3C0, picked by LiquidType int 0 in Liquid_GetDepthTable @ 0x79B870
float liquidDepthCoord(std::uint32_t table, std::uint8_t depth);

// Row `row` (0..63) of the procedural river/ocean depth texture, from the close colour and shallow alpha
// (`close`) towards the far colour and deep alpha (`far`): row y = close + (far - close) * y / 64. The
// ocean ramp's last row is 10% darker and opaque. liquid.frag computes the same thing.
// orig: proceduralRiverDepthTex / proceduralOceanDepthTex fill @ 0x8A2BF0 (docs/re/liquids.md)
glm::vec4 liquidRampRow(const glm::vec4& close, const glm::vec4& far, int row, bool ocean);

// How far magma's texture has scrolled at `timeMs` along one axis (0..1) for `perSecond` repeats per second:
// (t mod p) / p with p = round(1000 / perSecond) ms, and 0 without a speed.
// orig: the magma texture matrix's translation @ 0x8A34B0
float liquidScroll(float perSecond, std::uint64_t timeMs);

// A WMO group liquid as the client draws it: in a group that is neither exterior (0x8) nor 0x40, liquid without
// LiquidType flag 0x200 is interior: water ids become 17 ("WMO Water - Interior"), it takes its MLIQ material's
// diffuse colour as vertex colour and is lit by a white light straight down (primary = that colour, no
// specular), and the WMO ramp is read at its white half (u = 1). Otherwise the vertex colour is white.
// orig: CMapObj_UpdateGroupLiquids @ 0x793D20, CClientEnvironment_Liquid light @ 0x7D4F40 (docs/re/liquids.md)
struct WmoLiquidLook {
    std::uint32_t type = 0;
    bool interior = false;
    std::uint32_t color = 0xFFFFFFFF; // BGRA vertex colour
};
WmoLiquidLook wmoLiquidLook(const LiquidTypes& types, std::uint32_t type, std::uint32_t groupFlags,
                            std::uint32_t materialColor);

// Pure helpers of the liquid renderer, which the tests call without a GPU (T-0175).
namespace detail {

// Water texture coordinates from a position in yards: `perYard` repeats per yard, then LiquidType's
// texture rotation and scale.
glm::vec2 waterUv(glm::vec2 yards, const LiquidTypes::Type& type, float perYard);

} // namespace detail

class LiquidRenderer {
public:
    // LiquidType.dbc as loaded; read-only, so the streaming thread may read it too.
    const LiquidTypes& types() const { return m_types; }
    LiquidRenderer(const gx::Device& device, const vfs::FileSystem& fs, TextureCache& textures,
                   const FrameUniforms& uniforms, vk::Format colorFormat, vk::Format depthFormat, LiquidTypes types);
    ~LiquidRenderer();
    LiquidRenderer(const LiquidRenderer&) = delete;
    LiquidRenderer& operator=(const LiquidRenderer&) = delete;
    LiquidRenderer(LiquidRenderer&&) = delete;
    LiquidRenderer& operator=(LiquidRenderer&&) = delete;

    void addTile(const formats::AdtFile& adt, int tx, int ty, gx::Uploader& uploader);
    // A WMO group's MLIQ, placed with world = rotation * modelPoint + position. `type` is the
    // resolved LiquidType id (formats::wmoLiquidType).
    // `owner` identifies the WMO placement (its uniqueId) for removeOwner(); `group` its group's slot, for draw()'s
    // filter. `clips`: the 0x80 cells the portals cut (liquidCellClips), drawn as the part that is left.
    // `groupFlags` (MOGP) and `materialColor` (MOMT[liquid.material].color2) choose wmoLiquidLook.
    struct WmoLiquidPlace {
        glm::dvec3 position{0.0};
        glm::mat3 rotation{1.0f};
        std::uint32_t owner = 0, group = 0;
        std::span<const LiquidCellClip> clips;
        std::uint32_t groupFlags = formats::wmoGroupFlag::kExterior, materialColor = 0xFFFFFFFF;
    };
    void addWmoLiquid(const formats::WmoLiquid& liquid, std::uint32_t type, const WmoLiquidPlace& at,
                      gx::Uploader& uploader);
    // Free GPU resources: the caller makes sure no frame in flight still uses them.
    void removeTile(int tx, int ty);
    void removeWmo(std::uint32_t owner);
    // `timeMs` drives the texture animation; `light` gives the water colours. `outdoor` = false
    // draws only WMO liquids (camera inside a WMO with no view outside). `wmoGroups`, when given, says which WMO
    // groups were drawn (owner uniqueId, group slot): a liquid shows with its group.
    using WmoGroupFilter = std::function<bool(std::uint32_t owner, std::uint32_t group)>;
    void draw(const gx::FrameContext& frame, const Camera& camera, const LightState& light, std::uint64_t timeMs,
              bool outdoor = true, const WmoGroupFilter* wmoGroups = nullptr) const;

    std::size_t meshCount() const { return m_meshes.size(); }

private:
    struct Animation {
        std::vector<std::uint32_t> frames; // texture slots, held by `textures`
        std::vector<TextureRef> textures;
        std::uint32_t periodMs = 1250;
    };
    struct Vertex;
    // addTile()'s parts: an MH2O instance's (width + 1) x (height + 1) vertices relative to `origin`, and the two
    // triangles of each of its cells that holds liquid.
    static void appendTileVertices(const formats::AdtChunk& chunk, const formats::AdtLiquid& l,
                                   const glm::dvec3& origin, const LiquidTypes::Type& type,
                                   std::vector<Vertex>& vertices);
    static void appendTileCells(const formats::AdtLiquid& l, std::uint32_t base, std::vector<std::uint32_t>& indices);
    struct Mesh;
    const Animation& animation(std::uint32_t typeId, gx::Uploader& uploader);
    // False when a GPU buffer could not be allocated; the mesh is dropped.
    bool addMesh(std::unique_ptr<Mesh> mesh, std::span<const Vertex> vertices, std::span<const std::uint32_t> indices,
                 gx::Uploader& uploader);

    const gx::Device& m_device;
    const vfs::FileSystem& m_fs;
    TextureCache& m_textures;
    const FrameUniforms& m_uniforms;
    LiquidTypes m_types;
    vk::raii::PipelineLayout m_layout{nullptr};
    vk::raii::Pipeline m_pipeline{nullptr};
    std::unordered_map<std::uint32_t, Animation> m_animations; // by LiquidType id
    std::vector<std::unique_ptr<Mesh>> m_meshes;
};

} // namespace ow::world
