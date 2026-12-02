#include "ow/world/scene_collision.hpp"

#include "ow/core/strings.hpp"
#include "ow/vfs/filesystem.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <numbers>
#include <utility>

namespace ow::world {

namespace {

using Matrix44 = std::array<float, 16>;

// orig: FUN_004C1F00 @ 0x004C1F00: a * b, row-major, each element summed on the x87 stack (double precision on the game
// thread) and stored as a float.
Matrix44 multiply44(const Matrix44& a, const Matrix44& b) {
    Matrix44 out{};
    for (std::size_t r = 0; r < 4; ++r) {
        for (std::size_t c = 0; c < 4; ++c) {
            double sum = 0.0;
            for (std::size_t k = 0; k < 4; ++k) {
                sum += static_cast<double>(a[(r * 4) + k]) * b[(k * 4) + c];
            }
            out[(r * 4) + c] = static_cast<float>(sum);
        }
    }
    return out;
}

// orig: 0x004C3290 (z), 0x004C3220 (y), 0x004C31B0 (x): fcos/fsin of the float angle, stored as floats.
Matrix44 rotation44(int axis, float angle) {
    const auto c = static_cast<float>(std::cos(static_cast<double>(angle)));
    const auto s = static_cast<float>(std::sin(static_cast<double>(angle)));
    switch (axis) {
    case 2: return {c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    case 1: return {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1};
    default: return {1, 0, 0, 0, 0, c, s, 0, 0, -s, c, 0, 0, 0, 0, 1};
    }
}

// orig: 0x007BF460 (CMapObjDef from its MODF entry): the translation (17066.666 - z, 17066.666 - x, y) in floats,
// then C44Matrix_RotateZ(rot.y * deg + pi) 0x004C3380, a y rotation by rot.x (0x004C3340) and an x rotation by rot.z
// (0x004C3300), each multiplied in front (0x004C1F00). deg is the float 0x009E2B40, pi 0x00A401C0.
Matrix44 clientPlacement(const std::array<float, 3>& position, const std::array<float, 3>& rotationDegrees) {
    constexpr float kDeg = 0.0174532924f;            // 0x009E2B40
    constexpr float kPi = std::numbers::pi_v<float>; // 0x00A401C0
    constexpr float kOrigin = 17066.666f;            // 0x009E2ACC
    Matrix44 m{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, kOrigin - position[2], kOrigin - position[0], position[1], 1};
    // 0x007BF4E1..0x007BF58E: rot.y * deg + pi on the x87 stack, rounded once as RotateZ's float argument.
    const auto angleZ = static_cast<float>((static_cast<double>(rotationDegrees[1]) * kDeg) + static_cast<double>(kPi));
    m = multiply44(rotation44(2, angleZ), m);
    m = multiply44(rotation44(1, rotationDegrees[0] * kDeg), m);
    m = multiply44(rotation44(0, rotationDegrees[2] * kDeg), m);
    return m;
}

} // namespace

glm::vec3 Placement::clientPoint(const glm::vec3& model) const {
    glm::vec3 out;
    for (int c = 0; c < 3; ++c) {
        const auto i = static_cast<std::size_t>(c);
        out[c] = static_cast<float>((static_cast<double>(model.x) * client[i]) +
                                    (static_cast<double>(model.y) * client[4 + i]) +
                                    (static_cast<double>(model.z) * client[8 + i]) + client[12 + i]);
    }
    return out;
}

// orig: Collide_AppendMapObjTriangles @ 0x00782740 (0x007828C0..0x00782A22): the model-space (v1 - v0) x (v2 - v0) on
// the x87 stack, turned by the placement's float matrix ((m[8 + c] * z + m[4 + c] * y) + m[c] * x), each component
// stored, then clientNormal's RSQRTSS with the squared length summed on the x87 stack.
glm::vec3 Placement::clientNormal(const std::array<float, 3>& a, const std::array<float, 3>& b,
                                  const std::array<float, 3>& c) const {
    const glm::dvec3 v0(a[0], a[1], a[2]);
    const glm::dvec3 e1 = glm::dvec3(b[0], b[1], b[2]) - v0;
    const glm::dvec3 e2 = glm::dvec3(c[0], c[1], c[2]) - v0;
    const glm::dvec3 cross((e1.y * e2.z) - (e1.z * e2.y), (e1.z * e2.x) - (e2.z * e1.x), (e2.y * e1.x) - (e1.y * e2.x));
    glm::vec3 raw;
    for (int k = 0; k < 3; ++k) {
        const auto i = static_cast<std::size_t>(k);
        raw[k] = static_cast<float>(((client[8 + i] * cross.z) + (client[4 + i] * cross.y)) + (client[i] * cross.x));
    }
    return world::clientNormal(raw, ClientNormalSum::X87);
}

Placement doodadPlacementToWorld(const std::array<float, 3>& position, const std::array<float, 3>& rotationDegrees,
                                 float scale) {
    Placement out = placementToWorld(position, rotationDegrees);
    // FUN_004C1BF0: the 3x3 times the scale, each product stored as a float.
    for (const std::size_t i : {0U, 1U, 2U, 4U, 5U, 6U, 8U, 9U, 10U}) {
        out.client[i] = out.client[i] * scale;
    }
    return out;
}

Placement placementToWorld(const std::array<float, 3>& position, const std::array<float, 3>& rotationDegrees) {
    // Placement space: (x, y = up, z), origin at the map corner, axes flipped relative to the
    // world. Rotation: R = Rz(rot.y + 180°) * Ry(rot.x) * Rx(rot.z) (the 180° accounts for the
    // x/y flip). Reference: AzerothCore's vmap extractor (read, not copied); docs/formats/wmo.md.
    Placement out;
    out.position = {32.0 * formats::kTileSize - position[2], 32.0 * formats::kTileSize - position[0], position[1]};
    glm::mat4 r(1.0f);
    r = glm::rotate(r, glm::radians(rotationDegrees[1] + 180.0f), glm::vec3(0, 0, 1));
    r = glm::rotate(r, glm::radians(rotationDegrees[0]), glm::vec3(0, 1, 0));
    r = glm::rotate(r, glm::radians(rotationDegrees[2]), glm::vec3(1, 0, 0));
    out.rotation = glm::mat3(r);
    out.client = clientPlacement(position, rotationDegrees);
    out.hasClient = true;
    return out;
}

// --- WMO ---------------------------------------------------------------------------------------

WmoCollision::WmoCollision(const formats::WmoRoot& root)
    : groupSlot(root.groupCount, -1), portalRefs(root.portalRefs), portals(root.portals),
      portalVertices(root.portalVertices), fogs(root.fogs), ambientColor(root.ambientColor), wmoId(root.wmoId),
      rootFlags(root.flags) {}

void WmoCollision::addGroup(std::uint32_t index, formats::WmoGroup& group) {
    if (index >= groupSlot.size()) {
        return;
    }
    for (const auto& p : group.positions) {
        boundsMin = glm::min(boundsMin, glm::vec3(p[0], p[1], p[2]));
        boundsMax = glm::max(boundsMax, glm::vec3(p[0], p[1], p[2]));
    }
    formats::WmoGroup c;
    c.flags = group.flags;
    c.bounds = group.bounds;
    c.portalStart = group.portalStart;
    c.portalCount = group.portalCount;
    c.fogIds = group.fogIds;
    c.wmoGroupId = group.wmoGroupId;
    c.positions = std::move(group.positions);
    c.indices = std::move(group.indices);
    c.bspNodes = std::move(group.bspNodes);
    c.bspFaces = std::move(group.bspFaces);
    c.faceFlags = std::move(group.faceFlags);
    c.doodadRefs = std::move(group.doodadRefs);
    c.colors = std::move(group.colors); // a game object's light indoors (wmoEntityLink)
    groupSlot[index] = static_cast<int>(groups.size());
    groupFile.push_back(index);
    groups.push_back(std::move(c));
}

std::expected<WmoCollision, std::string> loadWmoCollision(const vfs::FileSystem& fs, std::string_view path) {
    const auto rootBytes = fs.read(path);
    if (!rootBytes) {
        return std::unexpected(std::format("{} not found", path));
    }
    const auto root = formats::parseWmoRoot(*rootBytes);
    if (!root) {
        return std::unexpected(std::format("{}: {}", path, root.error()));
    }
    WmoCollision out(*root);
    for (std::uint32_t g = 0; g < root->groupCount; ++g) {
        const auto groupPath = formats::wmoGroupPath(path, g);
        const auto bytes = fs.read(groupPath);
        if (!bytes) {
            return std::unexpected(std::format("{} not found", groupPath));
        }
        auto group = formats::parseWmoGroup(*bytes);
        if (!group) {
            return std::unexpected(std::format("{}: {}", groupPath, group.error()));
        }
        out.addGroup(g, *group);
    }
    return out;
}

bool portalHolds(const WmoCollision& wmo, const formats::WmoPortal& portal, const glm::vec3& q) {
    const std::size_t first = portal.startVertex;
    const std::size_t count = portal.vertexCount;
    if (count < 3 || first + count > wmo.portalVertices.size()) {
        return false;
    }
    const glm::vec3 n(portal.plane[0], portal.plane[1], portal.plane[2]);
    const auto vertex = [&](std::size_t i) {
        const auto& v = wmo.portalVertices[first + (i % count)];
        return glm::vec3(v[0], v[1], v[2]);
    };
    const glm::vec3 projected = q - n * (glm::dot(n, q) + portal.plane[3]);
    float sign = 0.0f;
    for (std::size_t i = 0; i < count; ++i) {
        const float s = glm::dot(n, glm::cross(vertex(i + 1) - vertex(i), projected - vertex(i)));
        if (sign == 0.0f) {
            sign = s;
        }
        if (s * sign < 0.0f) {
            return false;
        }
    }
    return true;
}

namespace {

// The placed model's bounding sphere, for culling.
std::pair<glm::dvec3, double> sphereOf(const glm::vec3& lo, const glm::vec3& hi, const glm::dvec3& position,
                                       const glm::mat3& rotationScale) {
    return {position + glm::dvec3(rotationScale * ((lo + hi) * 0.5f)),
            glm::length(hi - lo) * 0.5 * glm::length(rotationScale[0])};
}

bool contains(const std::array<float, 6>& b, const glm::vec3& q) {
    return q.x >= b[0] && q.y >= b[1] && q.z >= b[2] && q.x <= b[3] && q.y <= b[4] && q.z <= b[5];
}

// The group a model-space point is in: of the groups whose bounds hold it, the one with the nearest
// floor below.
const formats::WmoGroup* groupAt(const WmoCollision& wmo, const glm::vec3& q, float& drop) {
    const formats::WmoGroup* best = nullptr;
    drop = std::numeric_limits<float>::max();
    for (const auto& g : wmo.groups) {
        if (!contains(g.bounds, q)) {
            continue;
        }
        const auto floor = g.floorBelow({q.x, q.y, q.z});
        if (!floor || q.z - *floor >= drop) {
            continue;
        }
        drop = q.z - *floor;
        best = &g;
    }
    return best;
}

const formats::WmoGroup* groupBySlot(const WmoCollision& wmo, std::size_t fileIndex) {
    if (fileIndex >= wmo.groupSlot.size() || wmo.groupSlot[fileIndex] < 0) {
        return nullptr;
    }
    return &wmo.groups[static_cast<std::size_t>(wmo.groupSlot[fileIndex])];
}

// Distance from `q` to a portal's polygon: to its plane when the point projects inside it, else to
// its nearest edge (orig: 0x00984E50).
float portalDistance(const WmoCollision& wmo, const formats::WmoPortal& portal, const glm::vec3& q) {
    const glm::vec3 n(portal.plane[0], portal.plane[1], portal.plane[2]);
    const float side = glm::dot(n, q) + portal.plane[3];
    const std::size_t first = portal.startVertex;
    const std::size_t count = portal.vertexCount;
    if (count < 3 || first + count > wmo.portalVertices.size()) {
        return std::numeric_limits<float>::max();
    }
    const auto vertex = [&](std::size_t i) {
        const auto& v = wmo.portalVertices[first + (i % count)];
        return glm::vec3(v[0], v[1], v[2]);
    };
    if (portalHolds(wmo, portal, q)) {
        return std::abs(side);
    }
    float best = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < count; ++i) {
        const glm::vec3 a = vertex(i);
        const glm::vec3 b = vertex(i + 1);
        const float t = glm::clamp(glm::dot(q - a, b - a) / std::max(glm::dot(b - a, b - a), 1e-12f), 0.0f, 1.0f);
        best = std::min(best, glm::length(q - (a + (b - a) * t)));
    }
    return best;
}

// The nearest portal into a group flagged `exteriorMask`, walking at most four portals from `group`
// and counting only those nearer than 25 yards (orig: 0x007D77C0).
// NOLINTNEXTLINE(misc-no-recursion) the client's walk; bounded by kMaxPortals
void nearestWayOut(const WmoCollision& wmo, const formats::WmoGroup& group, const formats::WmoGroup* from,
                   const glm::vec3& q, std::uint32_t exteriorMask, int depth, float& nearest) {
    constexpr int kMaxPortals = 4;
    constexpr float kMaxDistance = 25.0f; // 0x00A2E868
    if (depth >= kMaxPortals) {
        return;
    }
    for (const auto& ref : portalRefsOf(wmo, group)) {
        const auto* other = groupBySlot(wmo, ref.group);
        if (other == nullptr || other == from) {
            continue;
        }
        if ((other->flags & exteriorMask) == 0) {
            nearestWayOut(wmo, *other, &group, q, exteriorMask, depth + 1, nearest);
        } else if (ref.portal < wmo.portals.size()) {
            const float d = portalDistance(wmo, wmo.portals[ref.portal], q);
            if (d < kMaxDistance && d < nearest) {
                nearest = d;
            }
        }
    }
}

glm::vec3 bgra(std::uint32_t c) {
    return glm::vec3(static_cast<float>((c >> 16) & 0xFF), static_cast<float>((c >> 8) & 0xFF),
                     static_cast<float>(c & 0xFF)) /
           255.0f;
}

} // namespace

std::optional<WmoFogSample> wmoFog(const WmoCollision& wmo, const Placement& at, const glm::dvec3& point,
                                   int cameraSlot) {
    constexpr float kDepthScale = 0.04f; // 0x00A32E2C: full strength 25 yards from the way out
    if (wmo.fogs.size() <= 1) {          // the client skips a WMO with fog 0 alone
        return std::nullopt;
    }
    const auto [centre, radius] = sphereOf(wmo.boundsMin, wmo.boundsMax, at.position, at.rotation);
    if (glm::length(point - centre) > radius) {
        return std::nullopt;
    }
    const glm::vec3 q = at.toModel(point);
    float drop = 0.0f;
    const auto* group = cameraSlot >= 0 && static_cast<std::size_t>(cameraSlot) < wmo.groups.size()
                            ? &wmo.groups[static_cast<std::size_t>(cameraSlot)]
                            : groupAt(wmo, q, drop);
    if (group == nullptr || (group->flags & formats::wmoGroupFlag::kOutside) != 0) {
        return std::nullopt;
    }

    const auto& base = wmo.fogs.front().fog;
    WmoFogSample out{
        .color = bgra(base.color),
        .end = base.end,
        .startScalar = base.startScalar,
        .weight = 1.0f,
    };
    std::vector<std::pair<float, std::uint8_t>> inside;
    for (const std::uint8_t id : group->fogIds) {
        if (id == 0 || id >= wmo.fogs.size()) {
            continue;
        }
        const auto& f = wmo.fogs[id];
        const float d = glm::length(glm::vec3(f.position[0], f.position[1], f.position[2]) - q);
        if (d < f.outerRadius && (f.flags & 1) == 0) {
            inside.emplace_back(d, id);
        }
    }
    std::ranges::sort(inside, std::greater{}); // the client's heap pops the farthest first
    for (const auto& [d, id] : inside) {
        const auto& f = wmo.fogs[id];
        const float t = std::clamp(d, 0.0f, f.outerRadius);
        const float w = t >= f.innerRadius ? 1.0f - (t - f.innerRadius) / (f.outerRadius - f.innerRadius) : 1.0f;
        out.color = glm::mix(out.color, bgra(f.fog.color), w);
        out.end = std::lerp(out.end, f.fog.end, w);
        out.startScalar = std::lerp(out.startScalar, f.fog.startScalar, w);
    }
    float nearest = std::numeric_limits<float>::max();
    nearestWayOut(wmo, *group, nullptr, q, formats::wmoGroupFlag::kOutside, 0, nearest);
    if (nearest != std::numeric_limits<float>::max()) {
        out.weight = std::clamp(nearest * kDepthScale, 0.0f, 1.0f);
    }
    return out;
}

std::optional<double> floorBelow(const WmoCollision& wmo, const Placement& at, const glm::dvec3& point) {
    const auto [centre, radius] = sphereOf(wmo.boundsMin, wmo.boundsMax, at.position, at.rotation);
    if (glm::length(point - centre) > radius) {
        return std::nullopt;
    }
    const glm::vec3 q = at.toModel(point);
    std::optional<double> best;
    for (const auto& g : wmo.groups) {
        const auto& b = g.bounds;
        if (q.x < b[0] || q.y < b[1] || q.x > b[3] || q.y > b[4] || q.z < b[2]) {
            continue;
        }
        const auto floor = g.floorBelow({q.x, q.y, std::min(q.z, b[5])});
        if (!floor) {
            continue;
        }
        const double z = (at.position + glm::dvec3(at.rotation * glm::vec3(q.x, q.y, *floor))).z;
        if (!best || z > *best) {
            best = z;
        }
    }
    return best;
}

std::optional<WmoEntityLink> wmoEntityLink(const WmoCollision& wmo, const Placement& at, const glm::dvec3& start) {
    const auto [centre, radius] = sphereOf(wmo.boundsMin, wmo.boundsMax, at.position, at.rotation);
    if (glm::length(glm::dvec2(start - centre)) > radius) {
        return std::nullopt;
    }
    constexpr std::uint8_t kSkipFaces = 0x02; // the ray's face mask 0x82 (0x80: the BSP walk's visited bit)
    const glm::vec3 q = at.toModel(start);
    const formats::WmoGroup* best = nullptr;
    formats::WmoGroup::FaceBelow hit;
    for (const auto& g : wmo.groups) {
        const auto& b = g.bounds;
        if ((g.flags & formats::wmoGroupFlag::kLinkSkip) != 0 || q.x < b[0] || q.y < b[1] || q.x > b[3] || q.y > b[4] ||
            q.z < b[2]) {
            continue;
        }
        if (const auto below = g.faceBelow({q.x, q.y, std::min(q.z, b[5])}, kSkipFaces);
            below && (best == nullptr || below->z > hit.z)) {
            best = &g;
            hit = *below;
        }
    }
    if (best == nullptr) {
        return std::nullopt;
    }
    const glm::vec3 point(q.x, q.y, hit.z);
    WmoEntityLink link;
    link.z = (at.position + glm::dvec3(at.rotation * point)).z;
    link.group = static_cast<std::size_t>(best - wmo.groups.data());
    link.groupFlags = best->flags;
    link.indoors = (best->flags & formats::wmoGroupFlag::kOutside) == 0;
    if (!link.indoors) {
        return link;
    }
    // orig: 0x007C7FE0 gives MOHD's ambient for a triangle past its count; a group without MOCV has none to give.
    const std::size_t i = std::size_t{hit.face} * 3;
    if (best->colors.size() < best->positions.size() || i + 2 >= best->indices.size()) {
        link.color = EntityColor{.bgra = wmo.ambientColor};
        return link;
    }
    WmoTriangleColors triangle;
    for (std::size_t k = 0; k < 3; ++k) {
        const auto v = best->indices[i + k];
        const auto& p = best->positions[v];
        triangle.corners.at(k) = glm::vec3(p[0], p[1], p[2]);
        triangle.colors.at(k) = best->colors[v];
    }
    triangle.faceFlags = hit.face < best->faceFlags.size() ? best->faceFlags[hit.face] : 0;
    constexpr std::uint16_t kAmbientInColors = 0x2; // MOHD flags (0x007C7FE0 reads MOHD +0x3C)
    link.color = wmoColorAt(triangle, point, wmo.ambientColor, (wmo.rootFlags & kAmbientInColors) != 0);
    return link;
}

// NOLINTBEGIN(readability-function-cognitive-complexity) the group, BSP and face filters of 0x007AEF00 / 0x007C9B10,
// and the client's vertices
void collisionTriangles(const WmoCollision& wmo, const Placement& at, const glm::dvec3& origin, const glm::vec3& lo,
                        const glm::vec3& hi, std::vector<CollisionTriangle>& out, CollisionUse use) {
    const auto [centre, radius] = sphereOf(wmo.boundsMin, wmo.boundsMax, at.position, at.rotation);
    if (glm::length(origin + glm::dvec3((lo + hi) * 0.5f) - centre) > radius + glm::length(hi - lo) * 0.5) {
        return;
    }
    // The box in model space (WMO placements only rotate): bounds of its rotated corners.
    glm::vec3 mlo(std::numeric_limits<float>::max());
    glm::vec3 mhi(std::numeric_limits<float>::lowest());
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 corner(((i & 1) != 0) ? hi.x : lo.x, ((i & 2) != 0) ? hi.y : lo.y,
                               ((i & 4) != 0) ? hi.z : lo.z);
        const glm::vec3 m = at.toModel(origin + glm::dvec3(corner));
        mlo = glm::min(mlo, m);
        mhi = glm::max(mhi, m);
    }
    const glm::vec3 shift(at.position - origin);
    for (const auto& c : wmo.groups) {
        if ((c.flags & formats::wmoGroupFlag::kNoCollision) != 0) {
            continue; // orig: 0x007AEF00 skips the group for movement and the camera alike
        }
        const auto& b = c.bounds;
        if (mhi.x < b[0] || mhi.y < b[1] || mhi.z < b[2] || mlo.x > b[3] || mlo.y > b[4] || mlo.z > b[5]) {
            continue;
        }
        // orig: CMapObjGroup_GatherFace 0x007C9B10 marks a face visited (MOPY | 0x80) the first time a leaf gives it:
        // the cache keeps each face once, where the walk first met it (a later copy would win a sweep's ties).
        thread_local std::vector<std::uint32_t> seen;
        thread_local std::uint32_t walkStamp = 0;
        if (seen.size() < c.indices.size() / 3) {
            seen.resize(c.indices.size() / 3, 0);
        }
        if (++walkStamp == 0) {
            std::ranges::fill(seen, 0U);
            walkStamp = 1;
        }
        c.forEachFaceInBox({mlo.x, mlo.y, mlo.z}, {mhi.x, mhi.y, mhi.z}, [&](std::size_t face) {
            if (face < seen.size()) {
                if (seen[face] == walkStamp) {
                    return;
                }
                seen[face] = walkStamp;
            }
            const std::size_t i = face * 3;
            // orig: FUN_007C7230 @ 0x007C7230 (the BSP walk's leaf faces with the leaf vertex cache): a face goes into
            // the collision cache only when its three model-space vertices are not all beyond one side of the model
            // box (outcodes: v <= min, max < v).
            if (i + 2 < c.indices.size()) {
                const auto outcode = [&](std::size_t k) {
                    const auto& v = c.positions[c.indices[i + k]];
                    return (v[0] <= mlo.x ? 0x20 : 0) | (mhi.x < v[0] ? 0x10 : 0) | (v[1] <= mlo.y ? 0x08 : 0) |
                           (mhi.y < v[1] ? 0x04 : 0) | (v[2] <= mlo.z ? 0x02 : 0) | (mhi.z < v[2] ? 0x01 : 0);
                };
                if ((outcode(0) & outcode(1) & outcode(2)) != 0) {
                    return;
                }
            }
            bool hit = false;
            switch (use) {
            case CollisionUse::Movement: hit = c.collides(face); break;
            case CollisionUse::Camera: hit = c.cameraCollides(face); break;
            case CollisionUse::Projector: hit = c.projectorHits(face); break;
            }
            if (i + 2 >= c.indices.size() || !hit) {
                return;
            }
            const auto world = [&](std::size_t k) {
                const auto& p = c.positions[c.indices[i + k]];
                return at.rotation * glm::vec3(p[0], p[1], p[2]) + shift;
            };
            if (auto t = CollisionTriangle::make(world(0), world(1), world(2))) {
                if (at.hasClient) {
                    for (std::size_t k = 0; k < 3; ++k) {
                        const auto& p = c.positions[c.indices[i + k]];
                        t->world[k] = at.clientPoint({p[0], p[1], p[2]});
                    }
                    t->exactWorld = true;
                    t->normal = at.clientNormal(c.positions[c.indices[i]], c.positions[c.indices[i + 1]],
                                                c.positions[c.indices[i + 2]]);
                }
                out.push_back(*t);
            }
        });
    }
}
// NOLINTEND(readability-function-cognitive-complexity)

// --- M2 ----------------------------------------------------------------------------------------

M2Collision M2Collision::from(const formats::M2Model& m2) {
    M2Collision out;
    for (const auto i : m2.collisionIndices) {
        if (i >= m2.collisionPositions.size()) {
            return {}; // a broken mesh collides with nothing
        }
        const auto& p = m2.collisionPositions[i];
        out.triangles.emplace_back(p[0], p[1], p[2]);
    }
    out.triangles.resize(out.triangles.size() / 3 * 3);
    if (m2.collisionNormals.size() == out.triangles.size() / 3) {
        for (const auto& n : m2.collisionNormals) {
            out.normals.emplace_back(n[0], n[1], n[2]);
        }
    }
    if (out.triangles.empty()) {
        return out;
    }
    out.boundsMin = out.boundsMax = out.triangles.front();
    for (const auto& v : out.triangles) {
        out.boundsMin = glm::min(out.boundsMin, v);
        out.boundsMax = glm::max(out.boundsMax, v);
    }
    return out;
}

std::expected<M2Collision, std::string> loadM2Collision(const vfs::FileSystem& fs, std::string_view path) {
    const auto key = formats::m2Path(path);
    const auto bytes = fs.read(key);
    if (!bytes) {
        return std::unexpected(std::format("{} not found", key));
    }
    const auto m2 = formats::parseM2(*bytes);
    if (!m2) {
        return std::unexpected(std::format("{}: {}", key, m2.error()));
    }
    return M2Collision::from(*m2);
}

std::optional<double> floorBelow(const M2Collision& m2, const glm::dvec3& position, const glm::mat3& rotationScale,
                                 const glm::dvec3& point) {
    if (m2.empty()) {
        return std::nullopt;
    }
    const auto [centre, radius] = sphereOf(m2.boundsMin, m2.boundsMax, position, rotationScale);
    const glm::dvec2 d(point.x - centre.x, point.y - centre.y);
    if (glm::dot(d, d) > radius * radius || point.z < centre.z - radius) {
        return std::nullopt;
    }
    // Cast the downward ray in model space (placements may tilt and scale): Moller-Trumbore.
    const glm::mat3 inv = glm::inverse(rotationScale);
    const glm::vec3 origin = inv * glm::vec3(point - position);
    const glm::vec3 dir = inv * glm::vec3(0.0f, 0.0f, -1.0f); // world displacement (0, 0, -t)
    const auto& tri = m2.triangles;
    std::optional<double> best;
    for (std::size_t i = 0; i + 2 < tri.size(); i += 3) {
        const glm::vec3 e1 = tri[i + 1] - tri[i];
        const glm::vec3 e2 = tri[i + 2] - tri[i];
        const glm::vec3 p = glm::cross(dir, e2);
        const float det = glm::dot(e1, p);
        if (std::abs(det) < 1e-8f) {
            continue;
        }
        const glm::vec3 s = origin - tri[i];
        const float u = glm::dot(s, p) / det;
        if (u < 0.0f || u > 1.0f) {
            continue;
        }
        const glm::vec3 q = glm::cross(s, e1);
        const float v = glm::dot(dir, q) / det;
        if (v < 0.0f || u + v > 1.0f) {
            continue;
        }
        const float t = glm::dot(e2, q) / det;
        if (t < 0.0f) {
            continue;
        }
        const double z = point.z - t;
        if (!best || z > *best) {
            best = z;
        }
    }
    return best;
}

namespace {

constexpr float kAngleEpsilon = 0x1p-22f; // 0x009EA27C

// orig: FUN_0082EC30 (Collide_AppendDoodadTriangles 0x007A4AF0's CM2Model part). Each collision vertex through the
// placement's float matrix (FUN_004C21B0) and its outcode against the query box (below the min 1/4/0x10, above the max
// 2/8/0x20, in world floats); a triangle whose three outcodes share a bit is dropped. Its plane is the file's normal
// turned by the matrix's 3x3 rows made unit (0x0082ED99: (y^2 + z^2) + x^2 for the first, (z^2 + y^2) + x^2 for the
// others, 1/sqrt on the x87 stack, stored as floats), each component a sum on the x87 stack stored as a float
// (0x0082F04A).
void clientDoodadTriangles(const M2Collision& m2, const Placement& at, const glm::dvec3& origin, const glm::vec3& lo,
                           const glm::vec3& hi, std::vector<CollisionTriangle>& out) {
    const glm::vec3 boxLo(origin + glm::dvec3(lo));
    const glm::vec3 boxHi(origin + glm::dvec3(hi));
    const auto outcode = [&](const glm::vec3& p) {
        unsigned code = 0;
        for (int c = 0; c < 3; ++c) {
            if (p[c] < boxLo[c]) {
                code |= 1U << (2 * c);
            } else if (boxHi[c] < p[c]) {
                code |= 2U << (2 * c);
            }
        }
        return code;
    };
    const auto& m = at.client;
    std::array<glm::dvec3, 3> rows{};
    for (std::size_t r = 0; r < 3; ++r) {
        const double x = m[(4 * r) + 0];
        const double y = m[(4 * r) + 1];
        const double z = m[(4 * r) + 2];
        const double l2 = r == 0 ? ((y * y) + (z * z)) + (x * x) : ((z * z) + (y * y)) + (x * x);
        glm::vec3 row(m[(4 * r) + 0], m[(4 * r) + 1], m[(4 * r) + 2]);
        if (static_cast<double>(kAngleEpsilon) < l2) {
            const double inverse = 1.0 / std::sqrt(l2);
            row = glm::vec3(static_cast<float>(x * inverse), static_cast<float>(y * inverse),
                            static_cast<float>(z * inverse));
        }
        rows[r] = glm::dvec3(row);
    }
    const auto& tri = m2.triangles;
    for (std::size_t i = 0; i + 2 < tri.size(); i += 3) {
        const std::array<glm::vec3, 3> w{
            at.clientPoint(tri[i]),
            at.clientPoint(tri[i + 1]),
            at.clientPoint(tri[i + 2]),
        };
        if ((outcode(w[0]) & outcode(w[2]) & outcode(w[1])) != 0) {
            continue;
        }
        const glm::dvec3 n(m2.normals[i / 3]);
        const glm::vec3 normal(static_cast<float>(((n.y * rows[1].x) + (n.z * rows[2].x)) + (n.x * rows[0].x)),
                               static_cast<float>(((n.z * rows[2].y) + (n.x * rows[0].y)) + (n.y * rows[1].y)),
                               static_cast<float>(((n.x * rows[0].z) + (n.y * rows[1].z)) + (n.z * rows[2].z)));
        CollisionTriangle t;
        for (std::size_t k = 0; k < 3; ++k) {
            t.world[k] = w[k];
            t.v[k] = glm::vec3(glm::dvec3(w[k]) - origin);
        }
        t.normal = normal;
        t.exactWorld = true;
        out.push_back(t);
    }
}

} // namespace

void collisionTriangles(const M2Collision& m2, const glm::dvec3& position, const glm::mat3& rotationScale,
                        const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                        std::vector<CollisionTriangle>& out, const Placement* client) {
    if (m2.empty()) {
        return;
    }
    const auto [centre, radius] = sphereOf(m2.boundsMin, m2.boundsMax, position, rotationScale);
    if (glm::length(origin + glm::dvec3((lo + hi) * 0.5f) - centre) > radius + glm::length(hi - lo) * 0.5) {
        return;
    }
    if (client != nullptr && client->hasClient && m2.normals.size() == m2.triangles.size() / 3) {
        clientDoodadTriangles(m2, *client, origin, lo, hi, out);
        return;
    }
    const glm::vec3 shift(position - origin);
    const auto& tri = m2.triangles;
    for (std::size_t i = 0; i + 2 < tri.size(); i += 3) {
        const glm::vec3 a = rotationScale * tri[i] + shift;
        const glm::vec3 b = rotationScale * tri[i + 1] + shift;
        const glm::vec3 c = rotationScale * tri[i + 2] + shift;
        const glm::vec3 tLo = glm::min(glm::min(a, b), c);
        const glm::vec3 tHi = glm::max(glm::max(a, b), c);
        if (glm::any(glm::lessThan(tHi, lo)) || glm::any(glm::greaterThan(tLo, hi))) {
            continue;
        }
        if (auto t = CollisionTriangle::make(a, b, c)) {
            out.push_back(*t);
        }
    }
}

std::pair<glm::dvec3, double> collisionSphere(const M2Collision& m2, const glm::dvec3& position,
                                              const glm::mat3& rotationScale) {
    return sphereOf(m2.boundsMin, m2.boundsMax, position, rotationScale);
}

// --- terrain -----------------------------------------------------------------------------------

// A chunk's world corner as the client keeps it (FUN_007C64B0: chunk +0x7C/+0x80 from its global row and column, the
// float 33.333332 (0x00A3E554) and kMapHalfExtent 17066.666 (0x009E2ACC), stored as floats; +0x84 the MCNK header's z).
// The file's own MCNK x and y are not used, and they differ from these by up to a millimetre.
float terrainChunkCorner(int index) {
    constexpr double kChunk = std::bit_cast<float>(0x42055555U);
    constexpr double kHalf = std::bit_cast<float>(0x46855555U);
    return static_cast<float>(kHalf - (kChunk * static_cast<double>(index)));
}

void TerrainCollision::addTile(int tx, int ty, const formats::AdtFile& adt) {
    std::vector<Chunk> chunks(256);
    for (const auto& c : adt.chunks) {
        if (c.indexX < 16 && c.indexY < 16) {
            // The client's corner, not the file's (terrainChunkCorner): rows count down x, columns down y.
            chunks[c.indexY * 16 + c.indexX] = {
                .position =
                    {
                        terrainChunkCorner((ty * 16) + static_cast<int>(c.indexY)),
                        terrainChunkCorner((tx * 16) + static_cast<int>(c.indexX)),
                        c.position[2],
                    },
                .heights = c.heights,
                .normals = c.normals,
                .holes = c.holes,
                .areaId = c.areaId,
            };
        }
    }
    const int key = formats::TileCoord{.tx = tx, .ty = ty}.key();
    m_tiles[key] = std::move(chunks);
    if (adt.flightBounds) {
        m_flightBounds[key] = *adt.flightBounds;
    } else {
        m_flightBounds.erase(key);
    }
}

void TerrainCollision::removeTile(int tx, int ty) {
    const int key = formats::TileCoord{.tx = tx, .ty = ty}.key();
    m_tiles.erase(key);
    m_flightBounds.erase(key);
}

namespace {

// orig: 0x007A4590's corner offsets (0x00ADFDF0) and its fan around the middle corner (0x00ADFD90).
constexpr auto kFlightFan = std::to_array<std::array<std::size_t, 3>>({
    {3, 0, 4},
    {0, 1, 4},
    {1, 2, 4},
    {2, 5, 4},
    {5, 8, 4},
    {8, 7, 4},
    {7, 6, 4},
    {6, 3, 4},
});

// One MFBO plane's triangles: `heights` at the corners of the tile whose high corner is `high`, relative to `origin`;
// `keep` decides from the three corner heights, `ceiling` keeps the fan's winding (facing down) or reverses it.
template <typename Keep>
void flightPlane(const std::array<std::int16_t, 9>& heights, const glm::dvec2& high, const glm::dvec3& origin,
                 bool ceiling, Keep keep, std::vector<CollisionTriangle>& out) {
    constexpr double kHalfTile = formats::kTileSize / 2.0;
    const auto corner = [&](std::size_t i) {
        const std::size_t row = i / 3;
        const std::size_t col = i % 3;
        return glm::vec3(static_cast<float>(high.x - (static_cast<double>(row) * kHalfTile) - origin.x),
                         static_cast<float>(high.y - (static_cast<double>(col) * kHalfTile) - origin.y),
                         static_cast<float>(heights[i] - origin.z));
    };
    for (const auto& [a, b, c] : kFlightFan) {
        if (!keep(heights[a], heights[b], heights[c])) {
            continue;
        }
        const auto t = ceiling ? CollisionTriangle::make(corner(a), corner(b), corner(c))
                               : CollisionTriangle::make(corner(a), corner(c), corner(b));
        if (t) {
            out.push_back(*t);
        }
    }
}

} // namespace

// orig: 0x007A4590. The corners sit on a 3x3 grid from the tile's high corner, fanned around the middle one; the
// ceiling's triangles keep that winding (facing down: the corners go clockwise seen from above), the floor's are
// reversed. The box's top and bottom are truncated to whole yards (Math_TruncateToInt, CVTTSD2SI) one yard out, and
// compared with the corners as shorts: a ceiling triangle goes when the top is below all three corners, a floor one
// when all three are below the bottom.
void TerrainCollision::flightBoundTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                            std::vector<CollisionTriangle>& out) const {
    if (m_flightBounds.empty()) {
        return;
    }
    const auto top = static_cast<std::int16_t>(std::trunc(origin.z + hi.z + 1.0));
    const auto bottom = static_cast<std::int16_t>(std::trunc(origin.z + lo.z - 1.0));
    const auto belowTop = [top](std::int16_t a, std::int16_t b, std::int16_t c) {
        return top >= a || top >= b || top >= c;
    };
    const auto aboveBottom = [bottom](std::int16_t a, std::int16_t b, std::int16_t c) {
        return a >= bottom || b >= bottom || c >= bottom;
    };
    const auto first = formats::TileCoord::at(static_cast<float>(origin.x + hi.x), static_cast<float>(origin.y + hi.y));
    const auto last = formats::TileCoord::at(static_cast<float>(origin.x + lo.x), static_cast<float>(origin.y + lo.y));
    for (int ty = first.ty; ty <= last.ty; ++ty) {
        for (int tx = first.tx; tx <= last.tx; ++tx) {
            const formats::TileCoord tile{.tx = tx, .ty = ty};
            const auto it = m_flightBounds.find(tile.key());
            if (it == m_flightBounds.end()) {
                continue;
            }
            const auto [highX, highY] = tile.origin();
            const glm::dvec2 high(highX, highY);
            flightPlane(it->second.max, high, origin, true, belowTop, out);
            flightPlane(it->second.min, high, origin, false, aboveBottom, out);
        }
    }
}

bool TerrainCollision::hasTileAt(double x, double y) const {
    return m_tiles.contains(formats::TileCoord::chunkAt(x, y).tile.key());
}

std::optional<double> TerrainCollision::height(double x, double y) const {
    const auto at = formats::TileCoord::chunkAt(x, y);
    const auto it = m_tiles.find(at.tile.key());
    if (it == m_tiles.end()) {
        return std::nullopt;
    }
    const auto& c = it->second[at.index()];
    const auto h = formats::terrainHeight(c.position, c.heights, c.holes, static_cast<float>(x), static_cast<float>(y));
    return h ? std::optional<double>(*h) : std::nullopt;
}

std::optional<glm::vec3> TerrainCollision::normal(double x, double y) const {
    const auto at = formats::TileCoord::chunkAt(x, y);
    const auto it = m_tiles.find(at.tile.key());
    if (it == m_tiles.end()) {
        return std::nullopt;
    }
    const auto& c = it->second[at.index()];
    const auto n = formats::terrainNormal(c.position, c.normals, c.holes, static_cast<float>(x), static_cast<float>(y));
    if (!n) {
        return std::nullopt;
    }
    return glm::vec3((*n)[0], (*n)[1], (*n)[2]);
}

std::optional<std::uint32_t> TerrainCollision::areaAt(double x, double y) const {
    const auto at = formats::TileCoord::chunkAt(x, y);
    const auto it = m_tiles.find(at.tile.key());
    if (it == m_tiles.end()) {
        return std::nullopt;
    }
    return it->second[at.index()].areaId;
}

namespace {

// The client's chunk-local vertex grid (FUN_007C3C60 fills DAT_00D25498 once): an outer row r lies at x = r * -kUnit
// (the float 0xC0855555, multiplied in double and stored as a float), its inner row half a unit further, and the
// columns at these float constants (0x00A3FDB0, 0x00A40328..0x00A4035C).
constexpr float kGridUnit = std::bit_cast<float>(0xC0855555U);     // -4.1666665
constexpr float kGridHalfUnit = std::bit_cast<float>(0x40055555U); // 2.0833333
constexpr std::array<float, 9> kOuterColumn{
    0.0F,
    std::bit_cast<float>(0xC0855555U),
    std::bit_cast<float>(0xC1055555U),
    std::bit_cast<float>(0xC1480000U),
    std::bit_cast<float>(0xC1855555U),
    std::bit_cast<float>(0xC1A6AAAAU),
    std::bit_cast<float>(0xC1C80000U),
    std::bit_cast<float>(0xC1E95555U),
    std::bit_cast<float>(0xC2055555U),
};
constexpr std::array<float, 8> kInnerColumn{
    std::bit_cast<float>(0xC0055555U), std::bit_cast<float>(0xC0C80000U), std::bit_cast<float>(0xC126AAAAU),
    std::bit_cast<float>(0xC1695555U), std::bit_cast<float>(0xC1960000U), std::bit_cast<float>(0xC1B75555U),
    std::bit_cast<float>(0xC1D8AAAAU), std::bit_cast<float>(0xC1F9FFFFU),
};

// One chunk's ground triangles under [x0, x1] x [y0, y1]: four per cell around its inner vertex, facing up, holes
// left out; relative to `origin`. Their world vertices are the client's floats, local grid plus the chunk's corner
// (FUN_007D8840, the terrain step of CMap_QueryCollision 0x007A5F20): the movement sweep runs on them (T-0600).
// NOLINTBEGIN(readability-function-cognitive-complexity) the client's fan per cell and its per-triangle box test
template <typename Chunk>
void chunkTriangles(const Chunk& c, const glm::dvec3& origin, const glm::dvec3& boxLo, const glm::dvec3& boxHi,
                    std::vector<CollisionTriangle>& out) {
    const double x0 = boxLo.x;
    const double x1 = boxHi.x;
    const double y0 = boxLo.y;
    const double y1 = boxHi.y;
    // orig: FUN_007A61D0 @ 0x007A61D0: a vertex's outcode against the box, each side by its sign with 0.019444
    // (0x00A3FDB8) of slack; FUN_007D8840 caches a triangle unless its three outcodes share a side.
    constexpr double kSlack = static_cast<double>(std::bit_cast<float>(0x3C9F49F4U));
    const auto outcode = [&](const glm::vec3& w) {
        const glm::dvec3 v(w);
        return ((v.x - boxLo.x) + kSlack < 0.0 ? 0x01 : 0) | ((v.y - boxLo.y) + kSlack < 0.0 ? 0x02 : 0) |
               ((v.z - boxLo.z) + kSlack < 0.0 ? 0x04 : 0) | ((boxHi.x - v.x) + kSlack < 0.0 ? 0x08 : 0) |
               ((boxHi.y - v.y) + kSlack < 0.0 ? 0x10 : 0) | ((boxHi.z - v.z) + kSlack < 0.0 ? 0x20 : 0);
    };
    constexpr double kUnit = formats::kUnitSize;
    const float cornerX = c.position[0]; // the client's corner (addTile)
    const float cornerY = c.position[1];
    const auto cell = [&](float corner, double w) {
        return std::clamp(static_cast<int>(std::floor((corner - w) / kUnit)), 0, 7);
    };
    const auto add = [](float local, float corner) {
        return static_cast<float>(static_cast<double>(local) + static_cast<double>(corner));
    };
    // `inner`: the inner vertex of cell (r, q); else the outer vertex (r, q).
    const auto vertex = [&](int r, int q, bool inner) {
        const auto outerX = static_cast<float>(static_cast<double>(r) * static_cast<double>(kGridUnit));
        const float localX =
            inner ? static_cast<float>(static_cast<double>(outerX) - static_cast<double>(kGridHalfUnit)) : outerX;
        const float localY =
            inner ? kInnerColumn[static_cast<std::size_t>(q)] : kOuterColumn[static_cast<std::size_t>(q)];
        const std::size_t i = (static_cast<std::size_t>(r) * 17) + static_cast<std::size_t>(q) + (inner ? 9 : 0);
        return glm::vec3(add(localX, cornerX), add(localY, cornerY), add(c.heights[i], c.position[2]));
    };
    for (int r = cell(cornerX, x1); r <= cell(cornerX, x0); ++r) {
        for (int q = cell(cornerY, y1); q <= cell(cornerY, y0); ++q) {
            if ((c.holes & (1u << ((r / 2) * 4 + (q / 2)))) != 0) {
                continue;
            }
            // FUN_007D8840's index table 0x00A405E8: offsets from the cell's outer vertex (0 = (r, q), 1 = (r, q + 1),
            // 17 = (r + 1, q), 18 = (r + 1, q + 1), 9 = the inner one), all facing up as listed.
            const glm::vec3 centre = vertex(r, q, true);
            const glm::vec3 o00 = vertex(r, q, false);
            const glm::vec3 o01 = vertex(r, q + 1, false);
            const glm::vec3 o10 = vertex(r + 1, q, false);
            const glm::vec3 o11 = vertex(r + 1, q + 1, false);
            const std::array fan{
                std::array{o10, centre, o00},
                std::array{centre, o01, o00},
                std::array{centre, o10, o11},
                std::array{centre, o11, o01},
            };
            const auto local = [&](const glm::vec3& w) { return glm::vec3(glm::dvec3(w) - origin); };
            for (const auto& w : fan) {
                if ((outcode(w[0]) & outcode(w[1]) & outcode(w[2])) != 0) {
                    continue;
                }
                if (auto t = CollisionTriangle::make(local(w[0]), local(w[1]), local(w[2]))) {
                    // The plane as FUN_007D8840 makes it (0x007D8C8F): (v1 - v0) x (v2 - v0) on the x87 stack from
                    // the world floats, each component stored, then clientNormal's RSQRTSS.
                    const glm::dvec3 e1 = glm::dvec3(w[1]) - glm::dvec3(w[0]);
                    const glm::dvec3 e2 = glm::dvec3(w[2]) - glm::dvec3(w[0]);
                    const glm::vec3 raw(static_cast<float>((e1.y * e2.z) - (e1.z * e2.y)),
                                        static_cast<float>((e1.z * e2.x) - (e2.z * e1.x)),
                                        static_cast<float>((e2.y * e1.x) - (e1.y * e2.x)));
                    t->normal = clientNormal(raw, ClientNormalSum::Sse);
                    t->world = w;
                    t->exactWorld = true;
                    out.push_back(*t);
                }
            }
        }
    }
}
// NOLINTEND(readability-function-cognitive-complexity)

} // namespace

void TerrainCollision::collisionTriangles(const glm::dvec3& origin, const glm::vec3& lo, const glm::vec3& hi,
                                          std::vector<CollisionTriangle>& out) const {
    constexpr double kTile = 1600.0 / 3.0;
    const double x0 = origin.x + lo.x;
    const double x1 = origin.x + hi.x;
    const double y0 = origin.y + lo.y;
    const double y1 = origin.y + hi.y;
    // Global chunk rows count down from the map's high x (rows) and high y (columns).
    constexpr int kLast = formats::kTilesPerRow * 16 - 1;
    const auto chunkIndex = [](double w) {
        return static_cast<int>(std::floor((formats::kTilesPerRow / 2.0 - w / kTile) * 16.0));
    };
    for (int row = std::max(chunkIndex(x1), 0); row <= std::min(chunkIndex(x0), kLast); ++row) {
        for (int col = std::max(chunkIndex(y1), 0); col <= std::min(chunkIndex(y0), kLast); ++col) {
            const auto it = m_tiles.find(formats::TileCoord{.tx = col / 16, .ty = row / 16}.key());
            if (it != m_tiles.end()) {
                chunkTriangles(it->second[static_cast<std::size_t>((row % 16) * 16 + col % 16)], origin,
                               origin + glm::dvec3(lo), origin + glm::dvec3(hi), out);
            }
        }
    }
}

} // namespace ow::world
