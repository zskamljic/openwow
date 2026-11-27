#pragma once

// Which WMO groups the camera is in and which it sees through their portals, the way the client works them
// out each frame (docs/formats/wmo.md#portals). No GPU here: WmoRenderer feeds it the placements and the
// camera, and draws what comes back.

#include "ow/world/scene_collision.hpp"

#include <glm/glm.hpp>

#include <array>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ow::world {

// The groups (slots into WmoCollision::groups) a ray straight down from the eye says the camera is in, in one
// placed WMO: the group whose geometry it hits first within `maxDrop` yards (the terrain below), or - when it
// crosses a portal before that - the group on the eye's side of the portal and, unless that is exterior, the one
// beyond. `exterior`: the first group has formats::wmoGroupFlag::kExterior, so the camera counts as outside.
// orig: 0x00795D40 (the 1760-yard ray from the camera) -> 0x007D59B0 per placement, 0x007AF280 for the portals.
struct WmoCameraGroups {
    std::array<int, 2> slots{-1, -1};
    float drop = 0.0f; // yards from the eye down to the hit
    bool exterior = false;
};
[[nodiscard]] std::optional<WmoCameraGroups> cameraGroups(const WmoCollision& wmo, const Placement& at,
                                                          const glm::dvec3& eye, float maxDrop);

// A placed group's world box: its MOGP box turned and moved (the client's def group box, +0x24..+0x38).
[[nodiscard]] std::pair<glm::dvec3, glm::dvec3> groupWorldBox(const Placement& at, const formats::WmoGroup& group);

// With the camera inside placement `in`, whether exterior group `group` of placement `at` is drawn (and walked
// inwards): a way out was seen, or its box overlaps that of a group of `in` already drawn (`drawn`, per slot). The
// caller has checked that the group is exterior and its box in view. orig: CWorldScene_CullMapObjGroups @ 0x00799F80's
// test.
[[nodiscard]] bool exteriorDrawnFromInside(const Placement& at, const formats::WmoGroup& group, bool wayOut,
                                           const WmoCollision& in, const Placement& inAt,
                                           const std::vector<bool>& drawn);

// A rectangle in normalised device coordinates (x, y in -1..1), the client's portal "view".
struct NdcRect {
    float minX = -1.0f, minY = -1.0f, maxX = 1.0f, maxY = 1.0f;
};

// The frame's camera as the portal walk needs it: the eye and the camera-relative view-projection (Vulkan clip
// space, depth 0..1; Camera::viewProjection).
struct PortalCamera {
    glm::dvec3 eye{0.0};
    glm::mat4 viewProj{1.0f};
};

// What a walk found in one placed WMO: the groups to draw and whether a portal into an exterior group was seen
// (when walking from inside, the outdoor scene is drawn only then).
struct PortalVisibility {
    std::vector<bool> visible;  // per slot of WmoCollision::groups
    std::vector<NdcRect> rects; // the first (widest) screen rectangle that reached each visible group
    bool exteriorSeen = false;
};

// Walks the portals from group `slot` with the screen rectangle `rect`, marking what it reaches visible
// (orig: 0x007AC060). `fromInside`: the camera is in the WMO (0x007AD1F0's mode); the walk then stops at exterior
// groups and notes them in `exteriorSeen`. From outside (0x007AD350, started at a frustum-visible exterior group)
// it goes into interior groups only. Ten portals deep at most (0x00ADFE40).
void walkPortals(const WmoCollision& wmo, const Placement& at, const PortalCamera& camera, int slot,
                 const NdcRect& rect, bool fromInside, PortalVisibility& out);

// The screen rectangle portal `portal` covers, if any (orig: 0x007A9090): all of it when the eye is within 0.01 of
// its plane and over its polygon (0x007A7210), else the bounds of its polygon clipped to the near plane and
// projected. nullopt when nothing of it is in front of the camera.
[[nodiscard]] std::optional<NdcRect> portalRect(const WmoCollision& wmo, const Placement& at,
                                                const PortalCamera& camera, const formats::WmoPortal& portal);

// Whether a world-space sphere reaches screen rectangle `rect` (the client's `FUN_00983FB0` volume test, used for
// entities linked to a drawn WMO group at 0x00799B70). `viewProj` is camera-relative, Vulkan clip space.
[[nodiscard]] bool ndcRectIntersectsSphere(const NdcRect& rect, const glm::mat4& viewProj, const glm::dvec3& eye,
                                           const glm::dvec3& centre, double radius);

// Whether a group the portal walk drew lets a linked entity through: its rect must reach the sphere. A group that
// was not drawn queues no entities at all (0x00799B70), even though its unused rect slot holds a full screen.
[[nodiscard]] bool portalRectsAllowEntity(const std::vector<bool>& visible, const std::vector<NdcRect>& rects,
                                          std::size_t group, const glm::mat4& viewProj, const glm::dvec3& eye,
                                          const glm::dvec3& centre, double radius);

// A group liquid's cell flagged 0x80 and the planes it is cut by: the part with n.p + d >= 0 for each is kept.
struct LiquidCellClip {
    std::uint32_t cell = 0; // y * xTiles + x
    std::vector<glm::vec4> planes;
};
// The 0x80 cells of group `slot`'s liquid and their planes (orig: 0x007A7F60): each portal of the group into a group
// whose liquid grid overlaps the cell in x and y cuts it, keeping this group's side. `liquidOf` holds each slot's
// liquid (null for none). The rest of the cells are drawn whole (0x007A7920).
[[nodiscard]] std::vector<LiquidCellClip> liquidCellClips(const WmoCollision& wmo, int slot,
                                                          const formats::WmoLiquid& liquid,
                                                          std::span<const formats::WmoLiquid* const> liquidOf);

} // namespace ow::world
