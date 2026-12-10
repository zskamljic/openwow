#pragma once

// WMO (world map object: buildings, caves, dungeons) parsing for 3.3.5a (version 17).
// docs/formats/wmo.md. Model space is WoW world orientation: x north, y west, z up.

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ow::formats {

// MOGI group flags. The composite masks are the client's tests in the portal/camera
// walks (docs/formats/wmo.md#portals): 0x007D59B0 skips 0x410080, and 0x007AC060
// stops at 0x10008 while 0x007A8F20 notes 0x50148 as a way out.
namespace wmoGroupFlag {
inline constexpr std::uint32_t kHasVertexColors = 0x4;
inline constexpr std::uint32_t kExterior = 0x8;
inline constexpr std::uint32_t kExteriorLit = 0x40;
inline constexpr std::uint32_t kLiquid = 0x1000;
inline constexpr std::uint32_t kInterior = 0x2000;
inline constexpr std::uint32_t kAlwaysDraw = 0x10000;
inline constexpr std::uint32_t kOceanLiquid = 0x80000;
// An interior group that shows the outdoor sky: CWorldScene_LocateCamera (0x00795D40) gives camera
// groups whose flags include 0x40140 (this | kShowSkybox | kExteriorLit) outdoor fog and light.
inline constexpr std::uint32_t kShowExteriorSky = 0x100;
// A group that shows the WMO's MOSB skybox. CMapObj_ReadRootChunks (0x007D7470) and
// CMapObjGroup_OnRead (0x007D82E0) clear it when MOSB is absent or empty; CMapObj_WalkPortals
// (0x007AC060) then copies the skybox name from CMapObj+0x12C into 0x00CD861C for such a group.
inline constexpr std::uint32_t kShowSkybox = 0x40000;
// The group takes no part in collision, for units or the camera: World_QueryCollision's group
// loop (0x007AEF00) passes over it.
inline constexpr std::uint32_t kNoCollision = 0x80;
// The group does not block the camera's group ray: CMapObj_FindCameraGroups (0x007D59B0) skips
// groups with 0x410080 (this | kAlwaysDraw | kNoCollision). No 3.3.5a WMO group sets this bit
// (0 of 9,346 groups in 1,985 roots), but the client still tests it.
inline constexpr std::uint32_t kNoCameraCollision = 0x400000;
// The groups a map entity's link ray (0x007C25D0) and the camera's group walk (0x007D59B0) pass over.
inline constexpr std::uint32_t kLinkSkip = kNoCollision | kAlwaysDraw | kNoCameraCollision;

inline constexpr std::uint32_t kOutside = kExterior | kExteriorLit;
inline constexpr std::uint32_t kNoPortalEntry = kExterior | kAlwaysDraw;
// Reaching such a group through a portal from inside shows the outdoor view (0x007AC060).
inline constexpr std::uint32_t kOutdoorViewTarget =
    kShowSkybox | kAlwaysDraw | kShowExteriorSky | kExteriorLit | kExterior;
inline constexpr std::uint32_t kCameraRayExcluded = kNoCameraCollision | kAlwaysDraw | kNoCollision;
} // namespace wmoGroupFlag

// MOMT flags.
namespace wmoMaterialFlag {
// Drawn from both sides; every other material has its back faces culled (render state 0x11, 0x007AC6A0).
inline constexpr std::uint32_t kTwoSided = 0x4;
} // namespace wmoMaterialFlag

struct WmoMaterial {
    std::uint32_t flags = 0; // 0x1 unlit, 0x4 two-sided, 0x10 sidn (night glow), 0x40 clamp S, 0x80 clamp T …
    std::uint32_t shader = 0;
    std::uint32_t blendMode = 0; // 0 opaque, 1 alpha key, 2 alpha blend, 3+ additive/mod variants
    std::string texture1, texture2;
    std::uint32_t color1 = 0; // BGRA emissive/sidn colour
    std::uint32_t color2 = 0; // BGRA diffuse colour (+0x1C); interior liquid takes it as its vertex colour (0x7A6D70)
};

struct WmoGroupInfo {
    std::uint32_t flags = 0;
    std::array<float, 6> bounds{};
};

struct WmoDoodadDef {
    std::uint32_t nameOffset = 0; // into the MODN string block (24 bits) + flags
    std::array<float, 3> position{};
    std::array<float, 4> rotation{}; // quaternion x, y, z, w
    float scale = 1.0f;
    std::uint32_t color = 0;
};

struct WmoDoodadSet {
    std::string name;
    std::uint32_t first = 0, count = 0;
};

// MOPR: one side of a portal, listed per group (MOGP portalStart/portalCount index into these).
struct WmoPortalRef {
    std::uint16_t portal = 0;
    std::uint16_t group = 0; // the group on the other side
    std::int16_t side = 0;
};

// MFOG: a fog sphere the client blends in while the camera is inside the WMO (docs/formats/wmo.md#fog;
// orig: 0x007A1150). Fog 0 is the WMO's default; groups name the others by MOGP's fog ids.
struct WmoFog {
    std::uint32_t flags = 0; // 0x1: never used for the camera's fog
    std::array<float, 3> position{};
    float innerRadius = 0.0f, outerRadius = 0.0f; // full strength inside the inner, none past the outer
    struct Params {
        float end = 0.0f;
        float startScalar = 0.0f; // fog start = end * scalar
        std::uint32_t color = 0;  // BGRA
    };
    Params fog, underwater;
};

// MOPT: a portal's polygon (MOPV vertices [start, start + count)) and its plane (normal, distance).
struct WmoPortal {
    std::uint16_t startVertex = 0, vertexCount = 0;
    std::array<float, 4> plane{};
};

struct WmoRoot {
    std::uint32_t groupCount = 0;
    std::uint32_t ambientColor = 0; // BGRA
    std::uint32_t wmoId = 0;        // MOHD +0x20: WMOAreaTable's field 1
    std::array<float, 6> bounds{};  // MOHD +0x24: min x, y, z, max x, y, z in model space
    std::uint16_t flags = 0;
    std::vector<WmoMaterial> materials;
    std::vector<WmoGroupInfo> groups;
    std::vector<WmoDoodadSet> doodadSets;
    std::vector<WmoDoodadDef> doodads;
    std::vector<char> doodadNames; // MODN block
    std::vector<WmoPortalRef> portalRefs;
    std::vector<WmoPortal> portals;
    std::vector<std::array<float, 3>> portalVertices; // MOPV
    std::vector<WmoFog> fogs;
    // MCVP, the convex volume planes (16 bytes each: normal, d; orig: CMapObj+0x15C, count +0x198 = size / 16, read
    // at 0x007D76DB). A transport's passenger who is off its floor stays aboard while inside all of them
    // (0x007AEA10: normal . p + d <= 0 for each; docs/re/transports.md).
    std::vector<std::array<float, 4>> convexVolumePlanes;
};

// MOBN: a node of a group's BSP tree over its triangles.
struct WmoBspNode {
    std::uint16_t flags = 0;    // 0..2: splitting axis (x, y, z); 0x4: leaf
    std::int16_t negative = -1; // child for coordinates below `distance` (-1 = none)
    std::int16_t positive = -1;
    std::uint16_t faceCount = 0; // leaves: MOBR range
    std::uint32_t firstFace = 0;
    float distance = 0.0f;

    [[nodiscard]] bool leaf() const { return (flags & 0x4) != 0; }
};

struct WmoBatch {
    std::uint32_t startIndex = 0;
    std::uint16_t indexCount = 0;
    std::uint16_t minVertex = 0, maxVertex = 0;
    std::uint8_t flags = 0;
    std::uint8_t material = 0;
};

// MLIQ: a group's liquid, a grid of xVerts × yVerts vertices (xTiles × yTiles cells) starting at
// `corner` in model space, one cell = kUnitSize. docs/formats/wmo.md#mliq
struct WmoLiquid {
    std::uint32_t xVerts = 0, yVerts = 0, xTiles = 0, yTiles = 0;
    std::array<float, 3> corner{};
    std::uint16_t material = 0; // MOMT index
    // 8 bytes per vertex: 4 bytes of per-kind data, then the height. Water keeps a depth/flow byte
    // in data[0]; magma and slime keep s16 u, v texture coordinates.
    std::vector<std::array<std::uint8_t, 4>> data;
    std::vector<float> heights;
    // One byte per cell: low nibble = liquid kind (0xF = no liquid), 0x40 fishable, 0x80 the cell is
    // clipped against portals by the original.
    std::vector<std::uint8_t> tiles;

    [[nodiscard]] bool hasTile(std::uint32_t x, std::uint32_t y) const {
        return (tiles[y * xTiles + x] & 0x0F) != 0x0F;
    }
    // Magma/slime texture coordinate of vertex i, in texture repeats (s16 / 256).
    [[nodiscard]] std::array<float, 2> uv(std::size_t i) const;
};

struct WmoGroup {
    std::uint32_t flags = 0; // 0x8 exterior, 0x2000 interior, 0x4 has MOCV, 0x1000 has MLIQ …
    std::array<float, 6> bounds{};
    std::uint16_t transBatchCount = 0, intBatchCount = 0, extBatchCount = 0;
    std::vector<std::array<float, 3>> positions;
    std::vector<std::array<float, 3>> normals;
    std::vector<std::array<float, 2>> uvs;
    std::vector<std::uint32_t> colors; // MOCV BGRA, empty if absent
    std::vector<std::uint16_t> indices;
    std::vector<WmoBatch> batches;
    std::uint32_t groupLiquid = 0; // MOGP +0x34, see wmoLiquidType()
    std::int32_t wmoGroupId = 0;   // MOGP +0x38: WMOAreaTable's field 3
    std::optional<WmoLiquid> liquid;
    std::uint16_t portalStart = 0, portalCount = 0; // range of WmoRoot::portalRefs
    std::array<std::uint8_t, 4> fogIds{};           // MOGP: WmoRoot::fogs this group blends in (0: none)
    std::vector<WmoBspNode> bspNodes;
    std::vector<std::uint16_t> bspFaces;   // MOBR: triangle indices (into indices / 3)
    std::vector<std::uint8_t> faceFlags;   // MOPY: per triangle, 0x04 detail, 0x08 collision, 0x20 render
    std::vector<std::uint16_t> doodadRefs; // MODR (flag 0x800): the root's MODD doodads this group shows

    // Whether units collide with triangle `face`: all but the detail faces (MOPY 0x04), whatever their
    // other flags. orig: CMovement_CollisionQueryFlags' 0x100111 (0x102111 for other units) makes
    // CMapObj_IntersectFaceMask (0x007AE140) return 0x84, and the BSP walk's face test (0x007C9B10)
    // skips a face that has any of those bits; 0x80 is the walk's own visited bit.
    [[nodiscard]] bool collides(std::size_t face) const {
        return face >= faceFlags.size() || (faceFlags[face] & 0x04) == 0;
    }

    // Whether the camera's probes hit triangle `face`: all but those flagged 0x02 (orig: the face mask 0x82 from
    // 0x007AE140 for Camera_Collide's flags, tested in 0x007C6C30; 0x80 is the walk's own visited bit).
    [[nodiscard]] bool cameraCollides(std::size_t face) const {
        return face >= faceFlags.size() || (faceFlags[face] & 0x02) == 0;
    }

    // Whether the texture projector's query takes triangle `face` (the ground circle): all but those flagged 0x08
    // (orig: the face mask 0x88 from 0x007AE140 for 0x004F8A40's flags 0x200122).
    [[nodiscard]] bool projectorHits(std::size_t face) const {
        return face >= faceFlags.size() || (faceFlags[face] & 0x08) == 0;
    }

    // Height of the highest triangle straight below `point` (model space), searched through the BSP
    // tree, or nullopt if there is none. Used to find the group that contains a point.
    [[nodiscard]] std::optional<float> floorBelow(const std::array<float, 3>& point) const;
    // The same with the triangle: the highest straight below `point` whose MOPY flags have none of `skipFlags`.
    struct FaceBelow {
        std::uint32_t face = 0;
        float z = 0.0f;
    };
    [[nodiscard]] std::optional<FaceBelow> faceBelow(const std::array<float, 3>& point,
                                                     std::uint8_t skipFlags = 0) const;
    // Calls f(face) for the triangles in BSP leaves that overlap the box [lo, hi] (model space), in the client's walk
    // order. A triangle may be reported more than once (it can sit in several leaves).
    template <typename F>
    void forEachFaceInBox(const std::array<float, 3>& lo, const std::array<float, 3>& hi, F f) const;

    [[nodiscard]] bool exterior() const { return (flags & wmoGroupFlag::kExterior) != 0; }
    [[nodiscard]] bool interior() const { return (flags & wmoGroupFlag::kInterior) != 0; }
};

template <typename F>
void WmoGroup::forEachFaceInBox(const std::array<float, 3>& lo, const std::array<float, 3>& hi, F f) const {
    if (bspNodes.empty()) {
        for (std::size_t face = 0; face < indices.size() / 3; ++face) {
            f(face);
        }
        return;
    }
    constexpr int kMaxDepth = 64;
    // NOLINTBEGIN(misc-no-recursion) BSP traversal stops past the depth bound of 64 above.
    const auto walk = [&](this const auto& self, std::int16_t index, int depth) -> void {
        if (index < 0 || static_cast<std::size_t>(index) >= bspNodes.size() || depth > kMaxDepth) {
            return;
        }
        const auto& n = bspNodes[static_cast<std::size_t>(index)];
        if (n.leaf()) {
            for (std::uint32_t k = 0; k < n.faceCount; ++k) {
                if (const std::size_t i = std::size_t{n.firstFace} + k; i < bspFaces.size()) {
                    f(bspFaces[i]);
                }
            }
            return;
        }
        const auto axis = static_cast<std::size_t>(n.flags & 0x3);
        if (axis > 2) {
            return;
        }
        // orig: FUN_007CA920 @ 0x007CA920: wholly above the plane the positive child, wholly below the negative one,
        // across it the positive child first (the order the client's collision cache gets its faces in).
        if (hi[axis] >= n.distance) {
            self(n.positive, depth + 1);
        }
        if (lo[axis] <= n.distance) {
            self(n.negative, depth + 1);
        }
    };
    // NOLINTEND(misc-no-recursion)
    walk(0, 0);
}

std::expected<WmoRoot, std::string> parseWmoRoot(std::span<const std::uint8_t> bytes);
std::expected<WmoGroup, std::string> parseWmoGroup(std::span<const std::uint8_t> bytes);

// The LiquidType id of a group's liquid, as the client resolves it while reading the group.
// `rootFlags` is MOHD's flags (0x4: groupLiquid already is a LiquidType id).
// orig: CMapObjGroup read @ 0x7D82E0, type mapping @ 0x7D7310 (docs/re/liquids.md#wmo-liquids-mliq)
std::uint32_t wmoLiquidType(std::uint16_t rootFlags, const WmoGroup& group);

// "World\wmo\X\Foo.wmo" -> "World\wmo\X\Foo_003.wmo"
std::string wmoGroupPath(std::string_view rootPath, std::uint32_t index);

} // namespace ow::formats
