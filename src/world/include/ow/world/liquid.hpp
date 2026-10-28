#pragma once

// Liquids: rivers, lakes, ocean, magma and slime surfaces from ADT tiles (MH2O) and WMO groups
// (MLIQ). Original counterpart: CChunkLiquid / CMapObjGroup liquids plus Liquid::CMaterialWater /
// CMaterialMagma (docs/re/liquids.md).
//
// Per ADT tile or placed WMO group: one mesh with positions relative to its origin and one draw
// per liquid type. Water follows the client's psLiquidWater: the animated ripple texture (its alpha is
// the opacity) plus a procedural depth ramp built from the zone light's river/ocean close/far colours and
// LightParams' shallow/deep alpha (see liquidRampRow). Magma and slime are their texture only.
// Textures are LiquidType's animated "%d" sequence.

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
    struct Type {
        Kind kind = Kind::Water;
        Ramp ramp = Ramp::River;
        std::string texture;           // printf pattern, e.g. XTextures\river\lake_a.%d.blp
        float textureScale = 1.0f;     // float 0
        float textureRotation = 0.0f;  // float 1 (degrees)
        float depthScale = 1.0f;       // float 2: the ramp's texture matrix scales v by it
        std::uint32_t depthTable = 0;  // int 0: liquidDepthCoord's table
        std::uint32_t periodMs = 1250; // int 1: one pass through the animation frames
    };
    std::unordered_map<std::uint32_t, Type> types;

    static std::expected<LiquidTypes, std::string> load(const db::Database& db);
    // The client falls back to water for unknown types ("Liquid type [%d] not found").
    const Type& find(std::uint32_t id) const;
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

    void addTile(const formats::AdtFile& adt, int tx, int ty, gx::Uploader& uploader);
    // A WMO group's MLIQ, placed with world = rotation * modelPoint + position. `type` is the
    // resolved LiquidType id (formats::wmoLiquidType).
    // `owner` identifies the WMO placement (its uniqueId) for removeOwner(); `group` its group's slot, for draw()'s
    // filter. `clips`: the 0x80 cells the portals cut (liquidCellClips), drawn as the part that is left.
    struct WmoLiquidPlace {
        glm::dvec3 position{0.0};
        glm::mat3 rotation{1.0f};
        std::uint32_t owner = 0, group = 0;
        std::span<const LiquidCellClip> clips;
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
