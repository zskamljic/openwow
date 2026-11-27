#include "ow/world/wmo_portals.hpp"

#include "ow/formats/adt.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace ow::world {
namespace {

constexpr int kMaxDepth = 10;        // 0x00ADFE40
constexpr float kOnPlane = 0.01f;    // 0x00A104B4 / 0x009F1968: the eye in the portal
constexpr float kEpsilon = 1e-4f;    // kParticleMinScale (0x009E8CD0): the w floor and the hit tie
constexpr float kDegenerate = 1e-3f; // 0x009E1134: a rectangle narrower than this shows nothing

const formats::WmoGroup* slotGroup(const WmoCollision& wmo, std::size_t fileIndex, int& slot) {
    slot = fileIndex < wmo.groupSlot.size() ? wmo.groupSlot[fileIndex] : -1;
    return slot >= 0 ? &wmo.groups[static_cast<std::size_t>(slot)] : nullptr;
}

float planeAt(const formats::WmoPortal& portal, const glm::vec3& q) {
    return portal.plane[0] * q.x + portal.plane[1] * q.y + portal.plane[2] * q.z + portal.plane[3];
}

// The file index of the group in slot `slot` (the portal references name groups by file index).
std::size_t fileIndexOf(const WmoCollision& wmo, int slot) {
    const auto s = static_cast<std::size_t>(slot);
    return s < wmo.groupFile.size() ? wmo.groupFile[s] : std::numeric_limits<std::size_t>::max();
}

// What one walk carries along (orig: the globals 0x007AC060 reads).
struct Walk {
    const WmoCollision* wmo;
    const Placement* at;
    const PortalCamera* camera;
    glm::vec3 eye; // model space
    bool fromInside;
    PortalVisibility* out;
};

// Whether the walk goes on into `other` through a portal it can see (0x007AC060's mode test); notes a way out.
bool entersGroup(const Walk& walk, const formats::WmoGroup& other) {
    if (walk.fromInside && (other.flags & formats::wmoGroupFlag::kOutdoorViewTarget) != 0) {
        walk.out->exteriorSeen = true; // 0x007A8F20 notes the way out for the outdoor scene
    }
    // From inside it stops at those, from outside it only goes in.
    return (other.flags & formats::wmoGroupFlag::kNoPortalEntry) == 0;
}

// The part of `rect` portal `ref` shows from the walk's eye: nothing when it faces away, is out of view or what is
// left is too narrow.
std::optional<NdcRect> throughPortal(const Walk& walk, const formats::WmoPortalRef& ref, const NdcRect& rect) {
    const auto& portal = walk.wmo->portals[ref.portal];
    // Only a portal whose group side the eye is on leads anywhere.
    if (planeAt(portal, walk.eye) * (ref.side < 0 ? -1.0f : 1.0f) < 0.0f) {
        return std::nullopt;
    }
    const auto seen = portalRect(*walk.wmo, *walk.at, *walk.camera, portal);
    if (!seen || seen->minX > rect.maxX || rect.minX > seen->maxX || seen->minY > rect.maxY || rect.minY > seen->maxY) {
        return std::nullopt;
    }
    // The overlap. The client clamps maxY to the portal's alone, not to the current rectangle (0x007AC060 takes
    // min(maxX) twice); kept, it only ever lets more through.
    const NdcRect next{
        .minX = std::max(seen->minX, rect.minX),
        .minY = std::max(seen->minY, rect.minY),
        .maxX = std::min(seen->maxX, rect.maxX),
        .maxY = seen->maxY,
    };
    if (std::abs(next.maxX - next.minX) <= kDegenerate || std::abs(next.maxY - next.minY) <= kDegenerate) {
        return std::nullopt;
    }
    return next;
}

// NOLINTNEXTLINE(misc-no-recursion) the client's walk; bounded by kMaxDepth
void visit(const Walk& walk, int slot, std::size_t from, const NdcRect& rect, int depth) {
    const auto& wmo = *walk.wmo;
    const auto& group = wmo.groups[static_cast<std::size_t>(slot)];
    if (depth > kMaxDepth || (group.flags & formats::wmoGroupFlag::kAlwaysDraw) != 0) {
        return;
    }
    if (!walk.out->visible[static_cast<std::size_t>(slot)]) {
        walk.out->rects[static_cast<std::size_t>(slot)] = rect; // first walk reaches a group through the widest rect
    }
    walk.out->visible[static_cast<std::size_t>(slot)] = true;
    const std::size_t here = fileIndexOf(wmo, slot);
    for (const auto& ref : portalRefsOf(wmo, group)) {
        int target = -1;
        const auto* other = ref.group != from ? slotGroup(wmo, ref.group, target) : nullptr;
        if (other == nullptr || ref.portal >= wmo.portals.size()) {
            continue;
        }
        if (const auto next = throughPortal(walk, ref, rect); next && entersGroup(walk, *other)) {
            visit(walk, target, here, *next, depth + 1);
        }
    }
}

// The nearest floor a ray straight down from model-space `q` hits within `limit` yards, among the groups it may hit
// (0x007D59B0 -> 0x007CB0C0 per group).
std::optional<WmoCameraGroups> meshHit(const WmoCollision& wmo, const glm::vec3& q, float limit) {
    std::optional<WmoCameraGroups> out;
    for (std::size_t s = 0; s < wmo.groups.size(); ++s) {
        const auto& g = wmo.groups[s];
        const auto& b = g.bounds;
        if ((g.flags & formats::wmoGroupFlag::kCameraRayExcluded) != 0 || q.x < b[0] || q.y < b[1] || q.x > b[3] ||
            q.y > b[4] || q.z < b[2]) {
            continue;
        }
        const auto floor = g.floorBelow({q.x, q.y, q.z});
        if (floor && q.z - *floor <= limit) {
            limit = q.z - *floor;
            out = WmoCameraGroups{
                .slots = {static_cast<int>(s), -1},
                .drop = limit,
                .exterior = (g.flags & formats::wmoGroupFlag::kExterior) != 0,
            };
        }
    }
    return out;
}

// The nearest portal a ray straight down from `q` crosses within `maxDrop` yards (0x007AF280): how far down, and
// its two groups, the one on the eye's side first (-1 for one that is not loaded).
struct PortalHit {
    float drop = 0.0f;
    int first = -1, second = -1;
};
// How far down from `q` a vertical ray crosses portal `ref` inside its polygon, within `maxDrop` yards.
std::optional<float> crossing(const WmoCollision& wmo, const formats::WmoPortalRef& ref, const glm::vec3& q,
                              float maxDrop) {
    if (ref.portal >= wmo.portals.size()) {
        return std::nullopt;
    }
    const auto& portal = wmo.portals[ref.portal];
    const float rate = -portal.plane[2]; // the plane's change per yard down
    if (std::abs(rate) < kEpsilon) {
        return std::nullopt;
    }
    const float t = -planeAt(portal, q) / rate;
    if (t < 0.0f || t > maxDrop || !portalHolds(wmo, portal, q - glm::vec3(0, 0, t))) {
        return std::nullopt;
    }
    return t;
}

std::optional<PortalHit> portalHit(const WmoCollision& wmo, const glm::vec3& q, float maxDrop) {
    std::optional<PortalHit> out;
    for (std::size_t s = 0; s < wmo.groups.size(); ++s) {
        const auto& g = wmo.groups[s];
        for (const auto& ref : portalRefsOf(wmo, g)) {
            const auto t = crossing(wmo, ref, q, maxDrop);
            if (!t || (out && *t >= out->drop)) {
                continue;
            }
            const float f = planeAt(wmo.portals[ref.portal], q);
            int other = -1;
            (void)slotGroup(wmo, ref.group, other);
            const bool eyeHere = (f < 0.0f && ref.side <= 0) || (f >= 0.0f && ref.side > 0);
            const int here = static_cast<int>(s);
            if (eyeHere || other >= 0) {
                out = PortalHit{.drop = *t, .first = eyeHere ? here : other, .second = eyeHere ? other : here};
            }
        }
    }
    return out;
}

// The portal planes of `group` that cut a liquid cell [lo, hi] (x, y): those into a group whose liquid grid overlaps
// it, turned to keep this group's side.
std::vector<glm::vec4> cellCuts(const WmoCollision& wmo, const formats::WmoGroup& group, const glm::vec2& lo,
                                const glm::vec2& hi, std::span<const formats::WmoLiquid* const> liquidOf) {
    const float size = formats::kUnitSize;
    std::vector<glm::vec4> planes;
    for (const auto& ref : portalRefsOf(wmo, group)) {
        int other = -1;
        (void)slotGroup(wmo, ref.group, other);
        const auto* beyond = other >= 0 && static_cast<std::size_t>(other) < liquidOf.size()
                                 ? liquidOf[static_cast<std::size_t>(other)]
                                 : nullptr;
        if (beyond == nullptr || ref.portal >= wmo.portals.size()) {
            continue;
        }
        const glm::vec2 otherLo(beyond->corner[0], beyond->corner[1]);
        const glm::vec2 otherHi =
            otherLo + glm::vec2(static_cast<float>(beyond->xTiles) * size, static_cast<float>(beyond->yTiles) * size);
        if (otherLo.x >= hi.x || otherLo.y >= hi.y || otherHi.x < lo.x || otherHi.y < lo.y) {
            continue;
        }
        const auto& p = wmo.portals[ref.portal].plane;
        planes.emplace_back(glm::vec4(p[0], p[1], p[2], p[3]) * static_cast<float>(ref.side));
    }
    return planes;
}

} // namespace

std::pair<glm::dvec3, glm::dvec3> groupWorldBox(const Placement& at, const formats::WmoGroup& group) {
    const glm::vec3 lo(group.bounds[0], group.bounds[1], group.bounds[2]);
    const glm::vec3 hi(group.bounds[3], group.bounds[4], group.bounds[5]);
    const glm::mat3& r = at.rotation;
    const glm::vec3 half = (hi - lo) * 0.5f;
    glm::vec3 extent(0.0f);
    for (int axis = 0; axis < 3; ++axis) {
        extent += glm::abs(r[axis]) * half[axis]; // the turned box's half extent along x, y and z
    }
    const glm::dvec3 centre = at.position + glm::dvec3(r * ((lo + hi) * 0.5f));
    return {centre - glm::dvec3(extent), centre + glm::dvec3(extent)};
}

// The client compares the boxes as min <= other max and other min < max (0x0079A03A..0x0079A0BE).
bool exteriorDrawnFromInside(const Placement& at, const formats::WmoGroup& group, bool wayOut, const WmoCollision& in,
                             const Placement& inAt, const std::vector<bool>& drawn) {
    if (wayOut) {
        return true;
    }
    const auto [lo, hi] = groupWorldBox(at, group);
    for (std::size_t s = 0; s < in.groups.size() && s < drawn.size(); ++s) {
        if (!drawn[s]) {
            continue;
        }
        const auto [dlo, dhi] = groupWorldBox(inAt, in.groups[s]);
        if (lo.x <= dhi.x && lo.y <= dhi.y && lo.z <= dhi.z && dlo.x < hi.x && dlo.y < hi.y && dlo.z < hi.z) {
            return true;
        }
    }
    return false;
}

std::optional<WmoCameraGroups> cameraGroups(const WmoCollision& wmo, const Placement& at, const glm::dvec3& eye,
                                            float maxDrop) {
    const glm::vec3 q = at.toModel(eye);
    if (q.x < wmo.boundsMin.x || q.y < wmo.boundsMin.y || q.x > wmo.boundsMax.x || q.y > wmo.boundsMax.y ||
        q.z < wmo.boundsMin.z || q.z - maxDrop > wmo.boundsMax.z) {
        return std::nullopt;
    }
    auto out = meshHit(wmo, q, maxDrop);
    // A portal the ray crosses no farther down decides (1e-4), its group on the eye's side first.
    const float limit = out ? out->drop : maxDrop;
    if (const auto portal = portalHit(wmo, q, maxDrop); portal && portal->drop - limit < kEpsilon) {
        const auto& first = wmo.groups[static_cast<std::size_t>(portal->first)];
        const bool secondExterior = portal->second < 0 || (wmo.groups[static_cast<std::size_t>(portal->second)].flags &
                                                           formats::wmoGroupFlag::kExterior) != 0;
        out = WmoCameraGroups{
            .slots = {portal->first, secondExterior ? -1 : portal->second},
            .drop = portal->drop,
            .exterior = (first.flags & formats::wmoGroupFlag::kExterior) != 0,
        };
    }
    return out;
}

std::optional<NdcRect> portalRect(const WmoCollision& wmo, const Placement& at, const PortalCamera& camera,
                                  const formats::WmoPortal& portal) {
    const std::size_t first = portal.startVertex;
    const std::size_t count = portal.vertexCount;
    if (count < 3 || first + count > wmo.portalVertices.size()) {
        return std::nullopt;
    }
    const glm::vec3 eye = at.toModel(camera.eye);
    const float side = planeAt(portal, eye);
    if (side > -kOnPlane && side < kOnPlane && portalHolds(wmo, portal, eye)) {
        return NdcRect(); // the camera stands in the portal: all of the screen
    }
    // Sutherland-Hodgman against the near plane (clip z >= 0, Vulkan's depth range), keeping only the bounds of
    // what it emits: no polygon is built, so a frame's walk allocates nothing.
    const glm::vec3 offset(at.position - camera.eye);
    const auto clipAt = [&](std::size_t i) {
        const auto& v = wmo.portalVertices[first + i % count];
        return camera.viewProj * glm::vec4(at.rotation * glm::vec3(v[0], v[1], v[2]) + offset, 1.0f);
    };
    NdcRect r{
        .minX = std::numeric_limits<float>::max(),
        .minY = std::numeric_limits<float>::max(),
        .maxX = std::numeric_limits<float>::lowest(),
        .maxY = std::numeric_limits<float>::lowest(),
    };
    std::size_t emitted = 0;
    const auto emit = [&](const glm::vec4& c) {
        const float w = std::max(c.w, kEpsilon);
        r.minX = std::min(r.minX, c.x / w);
        r.maxX = std::max(r.maxX, c.x / w);
        r.minY = std::min(r.minY, c.y / w);
        r.maxY = std::max(r.maxY, c.y / w);
        ++emitted;
    };
    const glm::vec4 start = clipAt(0);
    glm::vec4 a = start;
    for (std::size_t i = 0; i < count; ++i) {
        const glm::vec4 b = i + 1 < count ? clipAt(i + 1) : start;
        if (a.z >= 0.0f) {
            emit(a);
        }
        if ((a.z >= 0.0f) != (b.z >= 0.0f)) {
            emit(a + (b - a) * (a.z / (a.z - b.z)));
        }
        a = b;
    }
    if (emitted < 3) {
        return std::nullopt;
    }
    return r;
}

bool ndcRectIntersectsSphere(const NdcRect& rect, const glm::mat4& viewProj, const glm::dvec3& eye,
                             const glm::dvec3& centre, double radius) {
    const auto project = [&](const glm::dvec3& p) -> std::optional<glm::vec2> {
        const glm::vec4 clip = viewProj * glm::vec4(glm::vec3(p), 1.0f);
        if (clip.w <= kEpsilon) {
            return std::nullopt;
        }
        return glm::vec2(clip.x / clip.w, clip.y / clip.w);
    };
    const auto mid = project(centre - eye);
    if (!mid) {
        return false; // behind the near plane; M2Renderer::shown already culled spheres that straddle it
    }
    // The first two rows of P*V are the view's right and up axes scaled by the projection.
    const glm::vec3 right = glm::normalize(glm::vec3(viewProj[0][0], viewProj[1][0], viewProj[2][0]));
    const glm::vec3 up = glm::normalize(glm::vec3(viewProj[0][1], viewProj[1][1], viewProj[2][1]));
    const glm::dvec3 rightR = glm::dvec3(right) * radius;
    const glm::dvec3 upR = glm::dvec3(up) * radius;
    const auto edgeX = project(centre - eye + rightR);
    const auto edgeY = project(centre - eye + upR);
    if (!edgeX || !edgeY) {
        return true; // a huge sphere reaching the near plane; let the frustum decide
    }
    const float padX = std::max(std::abs(edgeX->x - mid->x), std::abs(edgeY->x - mid->x));
    const float padY = std::max(std::abs(edgeX->y - mid->y), std::abs(edgeY->y - mid->y));
    return mid->x + padX >= rect.minX && mid->x - padX <= rect.maxX && mid->y + padY >= rect.minY &&
           mid->y - padY <= rect.maxY;
}

bool portalRectsAllowEntity(const std::vector<bool>& visible, const std::vector<NdcRect>& rects, std::size_t group,
                            const glm::mat4& viewProj, const glm::dvec3& eye, const glm::dvec3& centre, double radius) {
    if (group >= visible.size() || !visible[group] || group >= rects.size()) {
        return false;
    }
    return ndcRectIntersectsSphere(rects[group], viewProj, eye, centre, radius);
}

std::vector<LiquidCellClip> liquidCellClips(const WmoCollision& wmo, int slot, const formats::WmoLiquid& liquid,
                                            std::span<const formats::WmoLiquid* const> liquidOf) {
    constexpr std::uint8_t kClipped = 0x80;
    std::vector<LiquidCellClip> out;
    if (slot < 0 || static_cast<std::size_t>(slot) >= wmo.groups.size() ||
        liquid.tiles.size() < std::size_t{liquid.xTiles} * liquid.yTiles) {
        return out;
    }
    const auto& group = wmo.groups[static_cast<std::size_t>(slot)];
    const float size = formats::kUnitSize;
    for (std::uint32_t y = 0; y < liquid.yTiles; ++y) {
        for (std::uint32_t x = 0; x < liquid.xTiles; ++x) {
            const std::uint32_t cell = y * liquid.xTiles + x;
            if (!liquid.hasTile(x, y) || (liquid.tiles[cell] & kClipped) == 0) {
                continue;
            }
            const glm::vec2 lo(liquid.corner[0] + static_cast<float>(x) * size,
                               liquid.corner[1] + static_cast<float>(y) * size);
            const glm::vec2 hi = lo + glm::vec2(size);
            out.push_back({.cell = cell, .planes = cellCuts(wmo, group, lo, hi, liquidOf)});
        }
    }
    return out;
}

void walkPortals(const WmoCollision& wmo, const Placement& at, const PortalCamera& camera, int slot,
                 const NdcRect& rect, bool fromInside, PortalVisibility& out) {
    if (slot < 0 || static_cast<std::size_t>(slot) >= wmo.groups.size()) {
        return;
    }
    out.visible.resize(wmo.groups.size(), false);
    out.rects.resize(wmo.groups.size(), NdcRect{});
    const glm::vec3 eye = at.toModel(camera.eye);
    const Walk walk{
        .wmo = &wmo,
        .at = &at,
        .camera = &camera,
        .eye = eye,
        .fromInside = fromInside,
        .out = &out,
    };
    visit(walk, slot, std::numeric_limits<std::size_t>::max(), rect, 0);
}

} // namespace ow::world
