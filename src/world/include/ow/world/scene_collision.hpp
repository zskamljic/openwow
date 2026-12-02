#pragma once

// What units walk on and run into, kept apart from the GPU objects that draw it, so it can be built and
// queried without a device (tests load real models through load*Collision). The renderers own one
// collision object per model and the placements; World owns the terrain's (T-0178).
//   WmoCollision      a WMO's groups: BSP, collision triangles, flags, portals
//   M2Collision       a doodad's collision mesh
//   TerrainCollision  the loaded tiles' chunk heights and holes
// The queries take world positions; collisionTriangles appends triangles relative to `origin`, as
// World::collisionTriangles hands them to the sweep (collision.hpp).

#include "ow/formats/adt.hpp"
#include "ow/formats/m2.hpp"
#include "ow/formats/wmo.hpp"
#include "ow/world/collision.hpp"
#include "ow/world/lighting.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ow::vfs {
class FileSystem;
}

namespace ow::world {

// A WMO's world transform: world = rotation * model + position (WMO placements do not scale).
struct Placement {
    glm::dvec3 position{0.0};
    glm::mat3 rotation{1.0f};
    // The client's float matrix for the same placement (row vectors: world = model * m), built as CMapObjDef's from
    // its MODF entry (0x007BF460); set by placementToWorld, so a WMO's triangles can be placed to the client's bit.
    std::array<float, 16> client{};
    bool hasClient = false;

    // The client's world position of `model` (FUN_004C21B0 @ 0x004C21B0); only with hasClient.
    [[nodiscard]] glm::vec3 clientPoint(const glm::vec3& model) const;
    // The client's plane normal of the model-space triangle (a, b, c) placed here; only with hasClient.
    [[nodiscard]] glm::vec3 clientNormal(const std::array<float, 3>& a, const std::array<float, 3>& b,
                                         const std::array<float, 3>& c) const;

    [[nodiscard]] glm::dvec3 toModel(const glm::dvec3& point) const {
        return glm::transpose(rotation) * (point - position);
    }
};

template <class Wmo>
[[nodiscard]] std::span<const formats::WmoPortalRef> portalRefsOf(const Wmo& wmo, const formats::WmoGroup& group) {
    const auto start = std::min<std::size_t>(group.portalStart, wmo.portalRefs.size());
    const auto count = std::min<std::size_t>(group.portalCount, wmo.portalRefs.size() - start);
    return std::span{wmo.portalRefs}.subspan(start, count);
}
// Converts an ADT/WDT placement (MODF/MDDF: position (x, y=up, z), rotation in degrees) into a
// world transform: world = rotation * modelPoint + position.
Placement placementToWorld(const std::array<float, 3>& position, const std::array<float, 3>& rotationDegrees);
// A doodad placed by its MDDF entry: as placementToWorld, the client's matrix (FUN_007BECD0, built as CMapObjDef's)
// then scaled by `scale` (FUN_004C1BF0, each of its 3x3 floats times the scale). `rotation` stays unscaled.
Placement doodadPlacementToWorld(const std::array<float, 3>& position, const std::array<float, 3>& rotationDegrees,
                                 float scale);

struct WmoCollision {
    // Per loaded group, in the order they were added: only the collision fields are filled (bounds,
    // flags, portal range, positions, indices, BSP, face flags).
    std::vector<formats::WmoGroup> groups;
    std::vector<int> groupSlot;           // file group index -> index into `groups`, -1 if it failed to load
    std::vector<std::uint32_t> groupFile; // index into `groups` -> its file group index (groupSlot's inverse)
    std::vector<formats::WmoPortalRef> portalRefs;
    std::vector<formats::WmoPortal> portals;
    std::vector<std::array<float, 3>> portalVertices;
    std::vector<formats::WmoFog> fogs;
    glm::vec3 boundsMin{1e9f}, boundsMax{-1e9f}; // of every group's vertices
    std::uint32_t ambientColor = 0;              // MOHD (BGRA)
    std::uint32_t wmoId = 0;                     // MOHD +0x20, WMOAreaTable's field 1
    std::uint16_t rootFlags = 0;                 // MOHD

    WmoCollision() = default;
    // Sizes groupSlot and takes the portal references from the root.
    explicit WmoCollision(const formats::WmoRoot& root);
    // Takes over the collision fields of file group `index` (moves its positions, indices and BSP out)
    // and extends the bounds.
    void addGroup(std::uint32_t index, formats::WmoGroup& group);
};

// Whether model-space `q`, moved along the portal's normal onto its plane, lies inside its polygon (orig: the
// point-in-polygon test 0x009830D0 after a plane hit).
[[nodiscard]] bool portalHolds(const WmoCollision& wmo, const formats::WmoPortal& portal, const glm::vec3& q);

// What a map entity (a game object) standing at `start` links to in a placed WMO (orig: CMapEntity_LinkDynamic
// 0x007C2E70 -> 0x007C2700 -> 0x007C25D0 / 0x007C1DC0): the highest triangle straight below, in a group not flagged
// kLinkSkip, skipping MOPY 0x02 faces (the ray's face mask 0x82, 0x007C77D0). `indoors`: the group is neither
// exterior nor exterior-lit (0x007C15F0), and then `color` is the group's colour there (wmoColorAt, lighting.hpp).
struct WmoEntityLink {
    double z = 0.0;
    bool indoors = false;
    std::uint32_t wmo = 0; // MODF uniqueId of the placement, set by WmoRenderer::entityLink
    EntityColor color;
    std::size_t group = 0;        // the linked group: an index into WmoCollision::groups
    std::uint32_t groupFlags = 0; // its MOGP flags
};
std::optional<WmoEntityLink> wmoEntityLink(const WmoCollision& wmo, const Placement& at, const glm::dvec3& start);

// A game object linked to a placed WMO group (World::linkMapEntity; orig: CMapEntity_LinkDynamic 0x007C2E70).
// The client queues a group's linked entities for drawing only when the entity's sphere meets one of the group's
// portal rectangles (CWorldScene_CullMapObjGroups 0x00799F80 -> CWorldScene_CullGroupEntities 0x00799B70 ->
// FUN_00983FB0). `wmo` is the MODF uniqueId, `group` a slot in WmoCollision::groups.
struct MapEntityLink {
    std::uint32_t wmo = 0;
    std::size_t group = 0;
};
using MapEntityFilter = std::function<bool(const MapEntityLink& link, const glm::dvec3& centre, double radius)>;
// Pure cull helper (tests call it without a GPU): an unlinked object, or one with no filter, is drawn as before.
constexpr bool mapEntityVisible(const std::optional<MapEntityLink>& link, const MapEntityFilter* filter,
                                const glm::dvec3& centre, double radius) {
    return !link || filter == nullptr || (*filter)(*link, centre, radius);
}

// The WMOAreaTable key of a linked group (WmoRenderer::areaLink).
struct WmoAreaLink {
    std::uint32_t wmoId = 0;   // MOHD +0x20
    std::uint32_t nameSet = 0; // MODF's
    std::int32_t groupId = 0;  // MOGP +0x38
    bool interior = false;     // MOGP 0x8 clear
};

// Reads a WMO root and its groups for collision alone.
std::expected<WmoCollision, std::string> loadWmoCollision(const vfs::FileSystem& fs, std::string_view path);

// The fog a placed WMO lends the camera at `point` (docs/formats/wmo.md#fog; orig: 0x007A1150, used by
// the day/night fog 0x007F16F0). In an interior group of a WMO with more than one MFOG fog: fog 0,
// then the group's fogs whose spheres hold the point, farthest first, each blended in fully inside
// its inner radius and fading to nothing at the outer. `weight` is how much of it replaces the
// outdoor fog: the distance to the nearest portal into an exterior group, within four portals and 25
// yards, times 1/25; 1 when there is none that near.
struct WmoFogSample {
    glm::vec3 color{0.0f}; // 0..1
    float end = 0.0f;
    float startScalar = 0.0f;
    float weight = 0.0f;
};
// `cameraSlot`: the camera's group (wmo_portals.hpp cameraGroups), as the client takes it from its camera group
// list; -1 looks one up by bounds and the floor below.
std::optional<WmoFogSample> wmoFog(const WmoCollision& wmo, const Placement& at, const glm::dvec3& point,
                                   int cameraSlot = -1);

// World height of the highest floor of the placed WMO straight below `point`.
std::optional<double> floorBelow(const WmoCollision& wmo, const Placement& at, const glm::dvec3& point);
void collisionTriangles(const WmoCollision& wmo, const Placement& at, const glm::dvec3& origin, const glm::vec3& lo,
                        const glm::vec3& hi, std::vector<CollisionTriangle>& out,
                        CollisionUse use = CollisionUse::Movement);

struct M2Collision {
    std::vector<glm::vec3> triangles; // 3 vertices each, model space
    std::vector<glm::vec3> normals;   // the file's face normal of each triangle (model space), or empty
    glm::vec3 boundsMin{0.0f}, boundsMax{0.0f};

    // From the parsed model's collision indices and positions (which it leaves in place).
    static M2Collision from(const formats::M2Model& m2);
    [[nodiscard]] bool empty() const { return triangles.empty(); }
};

// Reads an M2 (.mdx/.mdl paths are mapped to .m2) for its collision mesh alone.
std::expected<M2Collision, std::string> loadM2Collision(const vfs::FileSystem& fs, std::string_view path);

// A doodad's world transform: world = rotationScale * model + position (doodads may scale and tilt).
std::optional<double> floorBelow(const M2Collision& m2, const glm::dvec3& position, const glm::mat3& rotationScale,
                                 const glm::dvec3& point);
// With `client` (a doodadPlacementToWorld of the same placement) and the file's normals, the triangles are the
// client's to the bit (FUN_0082EC30): world vertices through its float matrix, the box's outcodes, the file normal
// turned by the matrix's normalised rows.
void collisionTriangles(const M2Collision& m2, const glm::dvec3& position, const glm::mat3& rotationScale,
                        const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                        std::vector<CollisionTriangle>& out, const Placement* client = nullptr);
// The placed mesh's bounding sphere (centre, radius), the one the two queries above cull with first.
std::pair<glm::dvec3, double> collisionSphere(const M2Collision& m2, const glm::dvec3& position,
                                              const glm::mat3& rotationScale);

// The world x (of a global chunk row) or y (of a global chunk column) of a terrain chunk's corner, as the client keeps
// it: 17066.666 - 33.333332 * index in floats (FUN_007C64B0). The ADT's MCNK x and y can be a millimetre off it.
float terrainChunkCorner(int index);

class TerrainCollision {
public:
    void addTile(int tx, int ty, const formats::AdtFile& adt);
    void removeTile(int tx, int ty);
    [[nodiscard]] bool hasTileAt(double x, double y) const;
    // The terrain surface at world (x, y); nullopt in a hole or where no tile is loaded.
    [[nodiscard]] std::optional<double> height(double x, double y) const;
    // The interpolated MCNR ground normal at world (x, y) (orig: CMovement's surface up vector).
    [[nodiscard]] std::optional<glm::vec3> normal(double x, double y) const;
    // The AreaTable id of the chunk under world (x, y) (MCNK +0x34), nullopt where no tile is loaded (orig: the
    // terrain answer of 0x0077FA00, through 0x007A0490).
    [[nodiscard]] std::optional<std::uint32_t> areaAt(double x, double y) const;
    // The cells of the chunks under the box [lo, hi] around `origin`, four triangles each around the
    // cell's inner vertex (as formats::terrainHeight splits them), facing up.
    void collisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                            std::vector<CollisionTriangle>& out) const;
    // The flight bounds (MFBO) of the tiles under the box: a flier's ceiling and floor, the world query with flag
    // 0x200 (orig: 0x007A4590, docs/re/collision.md "Flying"). Eight triangles per plane, the ceiling's facing down
    // and the floor's up; a ceiling triangle wholly above the box (trunc(top + 1)) and a floor one wholly below it
    // (trunc(bottom - 1)) are left out.
    void flightBoundTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                              std::vector<CollisionTriangle>& out) const;

private:
    struct Chunk {
        std::array<float, 3> position;
        std::array<float, formats::kChunkVertices> heights;
        std::array<std::array<std::int8_t, 3>, formats::kChunkVertices> normals;
        std::uint16_t holes;
        std::uint32_t areaId;
    };
    std::map<int, std::vector<Chunk>> m_tiles; // by TileCoord::key; 256 chunks, row-major (indexY, indexX)
    std::map<int, formats::AdtFile::FlightBounds> m_flightBounds; // by TileCoord::key, the tiles with MFBO
};

} // namespace ow::world
