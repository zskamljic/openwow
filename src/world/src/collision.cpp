#include "ow/world/collision.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <tuple>
#include <utility>

namespace ow::world {

namespace {

constexpr float kAngleEpsilon = 0x1p-22f;  // Math_FloatsDiffer's floor, 0x009EA27C
constexpr float kSweepPlaneMin = 0x1p-20f; // a swept face edge's plane needs this much area, 0x009F1224

// orig: FUN_0075DB00. The triangle edge nearest `point` (the sweep's start plus the move so far), and the outward
// normal of that edge. The client tests the three edges v1-v0, v2-v1 and v0-v2 as infinite lines, normalises each,
// keeps the one with the least squared distance, crosses it with the face normal, and turns it against `dir`.
glm::vec3 faceSlideNormal(const CollisionTriangle& t, const glm::vec3& point, const glm::vec3& dir) {
    const std::array<glm::vec3, 3> starts{t.v[0], t.v[1], t.v[2]};
    const std::array<glm::vec3, 3> ends{t.v[1], t.v[2], t.v[0]};
    float best = std::numeric_limits<float>::max();
    glm::vec3 bestEdge{};
    for (std::size_t i = 0; i < starts.size(); ++i) {
        const glm::vec3 edge = ends[i] - starts[i];
        const float length = glm::length(edge);
        if (!(length > kAngleEpsilon)) {
            continue;
        }
        const glm::vec3 unit = edge / length;
        const glm::vec3 off = point - starts[i] - unit * glm::dot(point - starts[i], unit);
        const float distance = glm::dot(off, off);
        if (distance < best) {
            best = distance;
            bestEdge = unit;
        }
    }
    glm::vec3 n = glm::cross(bestEdge, t.normal);
    if (glm::dot(n, dir) < 0.0f) {
        n = -n;
    }
    return n;
}

} // namespace

std::optional<CollisionTriangle> CollisionTriangle::make(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    const glm::vec3 n = glm::cross(b - a, c - a);
    const float length = glm::length(n);
    if (!(length > 1e-6f)) {
        return std::nullopt;
    }
    return CollisionTriangle{.v = {a, b, c}, .normal = n / length};
}

UnitShape UnitShape::fromModel(float collisionWidth, float collisionHeight, float scale) {
    return {
        .radius = collisionWidth * scale * 0.5f,
        .height = collisionHeight * scale,
        .stepHeight = std::max(1.0f, scale),
    };
}

ConvexShape ConvexShape::unit(const UnitShape& s) {
    const float r = s.radius;
    const float waist = s.radius * kPyramidHeight;
    const float top = std::max(s.height, waist + kCollisionSkin);
    ConvexShape shape;
    shape.vertices = {{0.0f, 0.0f, 0.0f}};
    for (const float z : {waist, top}) {
        for (const auto& [x, y] : {std::pair{-r, -r}, {-r, r}, {r, r}, {r, -r}}) {
            shape.vertices.emplace_back(x, y, z);
        }
    }
    const float k = kPyramidHeight;
    shape.faceNormals = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {k, 0, -1}, {-k, 0, -1}, {0, k, -1}, {0, -k, -1}};
    shape.edges = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, k}, {1, -1, k}, {-1, 1, k}, {-1, -1, k}};
    // The faces in the client's plane order (0x0075C8F0): -x, +x, +y, -y sides, the top, then the pyramid's.
    const auto& v = shape.vertices;
    const auto quad = [&](std::size_t a, std::size_t b, std::size_t c, std::size_t d, glm::vec3 n) {
        shape.faces.push_back({.v = {v[a], v[b], v[c], v[d]}, .count = 4, .normal = n, .pyramid = false});
    };
    const auto tri = [&](std::size_t b, std::size_t c, glm::vec3 n) {
        shape.faces.push_back({.v = {v[0], v[b], v[c], {}}, .count = 3, .normal = glm::normalize(n), .pyramid = true});
    };
    quad(1, 2, 6, 5, {-1, 0, 0});
    quad(3, 4, 8, 7, {1, 0, 0});
    quad(2, 3, 7, 6, {0, 1, 0});
    quad(4, 1, 5, 8, {0, -1, 0});
    quad(5, 6, 7, 8, {0, 0, 1});
    tri(1, 2, {-k, 0, -1});
    tri(3, 4, {k, 0, -1});
    tri(2, 3, {0, k, -1});
    tri(4, 1, {0, -k, -1});
    return shape;
}

ConvexShape ConvexShape::cube(float h) {
    ConvexShape shape;
    for (const float z : {-h, h}) {
        for (const auto& [x, y] : {std::pair{-h, -h}, {-h, h}, {h, h}, {h, -h}}) {
            shape.vertices.emplace_back(x, y, z);
        }
    }
    shape.faceNormals = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    shape.edges = shape.faceNormals;
    return shape;
}

const ConvexShape& ConvexShape::ray() {
    constexpr float kRaySize = 0.001f;
    static const ConvexShape shape = cube(kRaySize);
    return shape;
}

namespace {

struct Impact {
    float time;     // fraction of the motion
    glm::vec3 axis; // pointing back against the motion
};

// The separating-axis sweep timeOfImpact runs: per candidate axis the two projected intervals overlap during
// [enter, exit]; the shapes touch during the intersection of those ranges, and the axis that opens it last is the
// contact normal.
struct AxisSweep {
    static constexpr float kInf = std::numeric_limits<float>::infinity();
    std::span<const glm::vec3> vertices;
    const glm::vec3& from;
    const glm::vec3& motion;
    const CollisionTriangle& tri;
    float enter = -kInf;
    float exit = kInf;
    glm::vec3 enterAxis{0.0f};
    float enterSpeed = 0.0f; // along enterAxis

    // False once the shapes are found to stay apart for the whole motion.
    bool test(glm::vec3 n) {
        const float length2 = glm::dot(n, n);
        if (length2 < 1e-10f) {
            return true; // parallel edges: no axis
        }
        n *= 1.0f / std::sqrt(length2);
        float aLo = kInf;
        float aHi = -kInf;
        float bLo = kInf;
        float bHi = -kInf;
        for (const auto& v : vertices) {
            const float d = glm::dot(v, n);
            aLo = std::min(aLo, d);
            aHi = std::max(aHi, d);
        }
        const float base = glm::dot(from, n);
        aLo += base;
        aHi += base;
        for (const auto& v : tri.v) {
            const float d = glm::dot(v, n);
            bLo = std::min(bLo, d);
            bHi = std::max(bHi, d);
        }
        const float speed = glm::dot(motion, n);
        if (std::abs(speed) < 1e-9f) {
            return aHi > bLo && bHi > aLo;
        }
        float t0 = (bLo - aHi) / speed;
        float t1 = (bHi - aLo) / speed;
        if (t0 > t1) {
            std::swap(t0, t1);
        }
        if (t0 > enter) {
            enter = t0;
            enterAxis = speed > 0.0f ? -n : n;
            enterSpeed = std::abs(speed);
        }
        exit = std::min(exit, t1);
        return enter <= exit && enter <= 1.0f && exit >= 0.0f;
    }
};

// The impact the axes found: overlapping at the start counts as touching now when it is shallow (rounding leaves a
// shape resting on a surface a hair inside it); deeper, the shape started inside the triangle: let it leave.
std::optional<Impact> contact(AxisSweep& axes) {
    if (axes.enter < 0.0f) {
        constexpr float kResting = 0.01f;
        if (-axes.enter * axes.enterSpeed > kResting) {
            return std::nullopt;
        }
        axes.enter = 0.0f;
    }
    return Impact{.time = axes.enter, .axis = axes.enterAxis};
}

// Separating-axis time of impact of `shape` (at `from`, moving by `motion`) against `tri` (AxisSweep).
std::optional<Impact> timeOfImpact(const ConvexShape& shape, const glm::vec3& from, const glm::vec3& motion,
                                   const CollisionTriangle& tri) {
    AxisSweep axes{.vertices = shape.vertices, .from = from, .motion = motion, .tri = tri};
    if (!axes.test(tri.normal)) {
        return std::nullopt;
    }
    for (const auto& n : shape.faceNormals) {
        if (!axes.test(n)) {
            return std::nullopt;
        }
    }
    const std::array<glm::vec3, 3> triEdges{tri.v[1] - tri.v[0], tri.v[2] - tri.v[1], tri.v[0] - tri.v[2]};
    for (const auto& e : shape.edges) {
        for (const auto& f : triEdges) {
            if (!axes.test(glm::cross(e, f))) {
                return std::nullopt;
            }
        }
    }
    return contact(axes);
}

// A triangle clipped by one plane; at most one extra vertex per edge (FUN_0075B710 clips the cached triangle this
// way, keeping only vertices with `inside >= 0`).
using SweepPolygon = std::array<glm::vec3, 12>;

template <class Inside>
std::size_t clipSweepPolygon(const SweepPolygon& in, std::size_t count, SweepPolygon& out, const Inside& inside) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const glm::vec3& a = in[(i + count - 1) % count];
        const glm::vec3& b = in[i];
        const float da = inside(a);
        const float db = inside(b);
        if ((da < 0.0f) != (db < 0.0f)) {
            out[n++] = a + (b - a) * (da / (da - db));
        }
        if (db >= 0.0f) {
            out[n++] = b;
        }
    }
    return n;
}

// orig: FUN_0075B710 @ 0x0075B710. The client keeps a clipped polygon only when some vertex is at least the
// contact skin (0x00A37F14) inside the plane (0x0075B8A0) and clipping leaves three or more vertices
// (0x0075BAD7); otherwise it zeroes the count and Collide_SweepFace skips the triangle.
template <class Inside>
std::optional<std::size_t> clipSweepByPlane(SweepPolygon& polygon, std::size_t count, SweepPolygon& clipped,
                                            const Inside& inside) {
    float farthest = -std::numeric_limits<float>::max();
    for (std::size_t v = 0; v < count; ++v) {
        farthest = std::max(farthest, inside(polygon[v]));
    }
    if (!(farthest >= kCollisionSkin)) {
        return std::nullopt;
    }
    const std::size_t next = clipSweepPolygon(polygon, count, clipped, inside);
    if (next < 3) {
        return std::nullopt;
    }
    polygon = clipped;
    return next;
}

// The face plane is built at the sweep's start: its equation is dot(n, p) - dot(n, from + corner0) = 0.
// The returned pair is the earliest positive crossing and whether every vertex is behind -2^-20.
struct FaceTimes {
    float first;
    bool behind;
};

FaceTimes faceTimes(const ConvexShape::Face& face, const glm::vec3& from, const glm::vec3& motion,
                    const SweepPolygon& polygon, std::size_t count) {
    const float speed = glm::dot(face.normal, motion);
    FaceTimes result{.first = std::numeric_limits<float>::max(), .behind = true};
    for (std::size_t v = 0; v < count; ++v) {
        const float t = glm::dot(face.normal, polygon[v] - from - face.v[0]) / speed;
        if (t > -kSweepPlaneMin) {
            result.behind = false;
        }
        if (t > 0.0f) {
            result.first = std::min(result.first, t);
        }
    }
    return result;
}

// One face of the unit shape (ConvexShape::Face) swept on its own against `tri`, as the client sweeps each face
// (Collide_SweepFace @ 0x0075C5A0, docs/re/collision.md): the time it first touches, or nullopt. The client does
// not intersect the two flat polygons directly; it builds the face's swept prism (FUN_0075BE80 @ 0x0075BE80),
// clips the triangle to it, and only then times the clipped polygon against the face's plane (FUN_0075C0B0).
// The clip is what drops an edge-on (zero-area) intersection: a face whose edge only grazes the triangle leaves
// at most two clipped vertices, or none further than the skin inside a prism plane.
std::optional<float> faceTimeOfImpact(const ConvexShape& shape, std::size_t faceIndex, const glm::vec3& from,
                                      const glm::vec3& motion, const CollisionTriangle& tri) {
    const ConvexShape::Face& face = shape.faces[faceIndex];
    const std::span<const glm::vec3> corners(face.v.data(), face.count);
    SweepPolygon polygon{};
    for (std::size_t i = 0; i < 3; ++i) {
        polygon[i] = tri.v[i];
    }
    std::size_t count = 3;
    SweepPolygon clipped{};
    for (std::size_t i = 0; i < face.count; ++i) {
        // orig: FUN_0075BE80 @ 0x0075BE80. Each side plane of the swept face is the cross product of a face
        // edge with the motion, through that edge and flipped so the face lies on its negative side. An edge
        // parallel to the motion spans a zero-area plane: the client gives up on the whole face when the cross
        // product's squared length is below 2^-20 (0x009F1224, read at 0x0075BF5F).
        const glm::vec3 a = from + corners[i];
        const glm::vec3 edge = corners[(i + 1) % face.count] - corners[i];
        const glm::vec3 across = glm::cross(edge, motion);
        const float area = glm::dot(across, across);
        if (!(area >= kSweepPlaneMin)) {
            return std::nullopt;
        }
        glm::vec3 n = across * (1.0f / std::sqrt(area));
        float d = -glm::dot(n, a);
        const glm::vec3 previous = from + corners[(i + face.count - 1) % face.count];
        if (glm::dot(n, previous - a) > 0.0f) {
            n = -n;
            d = -d;
        }
        const auto next =
            clipSweepByPlane(polygon, count, clipped, [&](const glm::vec3& p) { return -glm::dot(n, p) - d; });
        if (!next) {
            return std::nullopt;
        }
        count = *next;
    }
    // orig: FUN_0075C0B0 @ 0x0075C0B0. Time each clipped vertex against the face plane at the start of the
    // sweep; the earliest positive one is the face's contact time.
    if (!(glm::dot(face.normal, motion) > kAngleEpsilon)) {
        return std::nullopt;
    }
    FaceTimes times = faceTimes(face, from, motion, polygon, count);
    if (times.behind) {
        // orig: FUN_0075C0B0 @ 0x0075C0B0. A triangle wholly behind the face plane is not an approaching
        // contact; the client clips it by the shape's other planes and rejects it if it is still more than
        // 1/36 yard behind (0x00A37F20).
        for (std::size_t j = 0; j < shape.faces.size(); ++j) {
            if (j == faceIndex) {
                continue;
            }
            const auto& other = shape.faces[j];
            const float d = -glm::dot(other.normal, from + other.v[0]);
            const auto next = clipSweepByPlane(polygon, count, clipped,
                                               [&](const glm::vec3& p) { return -(glm::dot(other.normal, p) + d); });
            if (!next) {
                return std::nullopt;
            }
            count = *next;
        }
        constexpr float kInsideFar = -1.0f / 36.0f;
        float deepest = std::numeric_limits<float>::max();
        const float speed = glm::dot(face.normal, motion);
        for (std::size_t v = 0; v < count; ++v) {
            deepest = std::min(deepest, glm::dot(face.normal, polygon[v] - from - corners[0]) / speed);
        }
        if (deepest <= kInsideFar) {
            return std::nullopt;
        }
    }
    return times.first < std::numeric_limits<float>::max() ? std::optional<float>(times.first) : std::nullopt;
}

// The contact planes of a sweep whose earliest contact is `hit` at `bestTime`: each face of the shape facing the motion
// (n . d > 0, as CMovement_Sweep's and 0x0075CD70's loops test) whose own sweep against the contact triangles touches
// within the skin of it, earliest first (FUN_0075B560 moves a new earliest to the front).
void addContactPlanes(const ConvexShape& shape, const glm::vec3& from, const glm::vec3& direction, float length,
                      std::span<const std::uint32_t> candidates, std::span<const CollisionTriangle> triangles,
                      float bestTime, SweepHit& hit) {
    const glm::vec3 motion = direction * length;
    const float limit = bestTime + kCollisionSkin / length;
    std::array<float, SweepHit::kMaxPlanes> times{};
    for (std::size_t faceIndex = 0; faceIndex < shape.faces.size(); ++faceIndex) {
        const auto& face = shape.faces[faceIndex];
        if (!(glm::dot(face.normal, direction) > 0.0f)) {
            continue;
        }
        float first = std::numeric_limits<float>::max();
        for (const auto i : candidates) {
            if (const auto t = faceTimeOfImpact(shape, faceIndex, from, motion, triangles[i])) {
                first = std::min(first, *t);
            }
        }
        if (first >= limit || hit.planeCount == SweepHit::kMaxPlanes) {
            continue;
        }
        std::size_t at = hit.planeCount++;
        for (; at > 0 && times[at - 1] > first; --at) {
            times[at] = times[at - 1];
            hit.planes[at] = hit.planes[at - 1];
        }
        times[at] = first;
        hit.planes[at] = ContactPlane{.normal = face.normal, .pyramid = face.pyramid};
    }
}

} // namespace

std::optional<SweepHit> sweep(const ConvexShape& shape, const glm::vec3& from, const glm::vec3& direction, float length,
                              std::span<const CollisionTriangle> triangles) {
    if (!(length > 0.0f) || shape.vertices.empty()) {
        return std::nullopt;
    }
    const glm::vec3 motion = direction * length;
    // Bounds of the swept shape, to skip far triangles before the full test.
    glm::vec3 lo(std::numeric_limits<float>::max());
    glm::vec3 hi(std::numeric_limits<float>::lowest());
    for (const auto& v : shape.vertices) {
        lo = glm::min(lo, from + v);
        hi = glm::max(hi, from + v);
    }
    lo = glm::min(lo, lo + motion) - kCollisionSkin;
    hi = glm::max(hi, hi + motion) + kCollisionSkin;

    std::optional<SweepHit> best;
    float bestTime = std::numeric_limits<float>::max();
    // The triangles touched within the skin of the earliest so far, for the contact planes.
    constexpr std::size_t kMaxCandidates = 16;
    std::array<std::uint32_t, kMaxCandidates> candidates{};
    std::array<float, kMaxCandidates> candidateTimes{};
    std::size_t candidateCount = 0;
    const float skinTime = kCollisionSkin / length;
    for (std::uint32_t i = 0; i < triangles.size(); ++i) {
        const auto& tri = triangles[i];
        // One-sided, as the client: only surfaces moved against.
        // orig: Collide_SweepFace @ 0x0075C5A0 (n . dir <= -1e-5)
        if (glm::dot(tri.normal, direction) > -1e-5f) {
            continue;
        }
        const glm::vec3 tLo = glm::min(glm::min(tri.v[0], tri.v[1]), tri.v[2]);
        const glm::vec3 tHi = glm::max(glm::max(tri.v[0], tri.v[1]), tri.v[2]);
        if (glm::any(glm::lessThan(tHi, lo)) || glm::any(glm::greaterThan(tLo, hi))) {
            continue;
        }
        const auto impact = timeOfImpact(shape, from, motion, tri);
        if (!impact || impact->time >= bestTime + skinTime) {
            continue;
        }
        if (candidateCount < kMaxCandidates) {
            candidates[candidateCount] = i;
            candidateTimes[candidateCount++] = impact->time;
        }
        if (impact->time >= bestTime) {
            continue;
        }
        bestTime = impact->time;
        // Stop short so that the gap along the contact normal is the skin, even at grazing angles.
        const float approach = std::max(-glm::dot(impact->axis, direction), 0.05f);
        best = SweepHit{
            .distance = std::max(0.0f, impact->time * length - kCollisionSkin / approach),
            .normal = impact->axis,
            .triangle = i,
        };
    }
    if (best && !shape.faces.empty()) {
        std::size_t kept = 0;
        for (std::size_t c = 0; c < candidateCount; ++c) {
            if (candidateTimes[c] < bestTime + skinTime) {
                candidates[kept++] = candidates[c];
            }
        }
        addContactPlanes(shape, from, direction, length, std::span(candidates.data(), kept), triangles, bestTime,
                         *best);
    }
    return best;
}

CameraNearPlane cameraNearPlane(float nearClip, float fov, float aspect) {
    const float fovY = fov / std::sqrt(1.0f + aspect * aspect);
    const float halfHeight = nearClip * std::tan(fovY * 0.5f);
    return {.distance = nearClip, .halfWidth = halfHeight * aspect, .halfHeight = halfHeight};
}

namespace {

// A triangle clipped to the unit cube: at most one more vertex per plane (Sutherland-Hodgman, as the
// client's 0x00791380 against the six planes 0x0078FFA0 measures: x, 1 - x, y, 1 - y, z, 1 - z).
using ClipPolygon = std::array<glm::vec3, 9>;

std::size_t clipToPlane(const ClipPolygon& in, std::size_t count, ClipPolygon& out, int axis, bool upper) {
    const auto inside = [&](const glm::vec3& p) { return upper ? 1.0f - p[axis] : p[axis]; };
    std::size_t n = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const glm::vec3& a = in[(i + count - 1) % count];
        const glm::vec3& b = in[i];
        const float da = inside(a);
        const float db = inside(b);
        if ((da < 0.0f) != (db < 0.0f)) {
            out[n++] = a + (b - a) * (da / (da - db));
        }
        if (db >= 0.0f) {
            out[n++] = b;
        }
    }
    return n;
}

} // namespace

FrustumResult frustumPullIn(const glm::vec3& camera, const glm::vec3& pivot, float distance,
                            const CameraNearPlane& near, std::span<const FrustumPass> passes) {
    constexpr float kTooClose = 0.001f; // 0x00A1E34C
    const float length = distance - near.distance;
    if (length < kTooClose) {
        return {.distance = 0.0f, .touched = true};
    }
    glm::vec3 toPivot = pivot - camera;
    if (glm::dot(toPivot, toPivot) < kTooClose) {
        return {.distance = distance, .touched = false};
    }
    toPivot = glm::normalize(toPivot);
    // The eye's up hint is the view crossed with world x (y when they are parallel), not world z: the
    // rectangle's roll follows the view's heading, as the client's (0x006059E0, lookAt 0x006BFE60).
    glm::vec3 hint = glm::cross(toPivot, glm::vec3(1.0f, 0.0f, 0.0f));
    if (glm::dot(hint, hint) < kTooClose) {
        hint = glm::cross(toPivot, glm::vec3(0.0f, 1.0f, 0.0f));
    }
    const glm::vec3 right = glm::normalize(glm::cross(toPivot, glm::normalize(hint)));
    const glm::vec3 up = glm::cross(right, toPivot);

    bool touched = false;
    float deepest = 0.0f;
    ClipPolygon a{};
    ClipPolygon b{};
    for (const auto& pass : passes) {
        const float halfWidth = near.halfWidth * pass.scale;
        const float halfHeight = near.halfHeight * pass.scale;
        const glm::vec3 corner = camera + toPivot * near.distance - right * halfWidth - up * halfHeight;
        // The box in unit-cube coordinates: x across, y up, z from the near plane (0) to the pivot (1).
        const auto local = [&](const glm::vec3& p) {
            const glm::vec3 d = p - corner;
            return glm::vec3(glm::dot(d, right) / (2.0f * halfWidth), glm::dot(d, up) / (2.0f * halfHeight),
                             glm::dot(d, toPivot) / length);
        };
        for (const auto& t : pass.triangles) {
            a[0] = local(t.v[0]);
            a[1] = local(t.v[1]);
            a[2] = local(t.v[2]);
            std::size_t count = 3;
            for (int axis = 0; axis < 3 && count > 0; ++axis) {
                count = clipToPlane(a, count, b, axis, false);
                count = clipToPlane(b, count, a, axis, true);
            }
            if (count == 0) {
                continue;
            }
            touched = true;
            for (std::size_t i = 0; i < count; ++i) {
                deepest = std::max(deepest, a[i].z);
            }
        }
    }
    if (!touched) {
        return {.distance = distance, .touched = false};
    }
    return {.distance = std::max(distance - deepest * length, 0.0f), .touched = true};
}

std::optional<glm::vec3> pyramidContactNormal(const SweepHit& hit) {
    constexpr float kPerpendicularPair = 0.638556f; // 0x00A37F5C: 1 / |a + b| for two perpendicular pyramid faces
    constexpr float kOnAxis = 0x1p-20f;             // kCameraPullInMin
    const std::size_t count = hit.planeCount;
    if (count == 0 || count > 4) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < count; ++i) {
        if (!hit.planes[i].pyramid) {
            return std::nullopt;
        }
    }
    const auto& p = hit.planes;
    switch (count) {
    case 1: return p[0].normal;
    case 2: return (p[0].normal + p[1].normal) * kPerpendicularPair;
    case 3: {
        // The faces split by axis (an x face has y 0, a y face x 0): the one alone on its axis.
        std::array<std::size_t, 3> xFaces{};
        std::array<std::size_t, 3> yFaces{};
        std::size_t xs = 0;
        std::size_t ys = 0;
        for (std::size_t i = 0; i < 3; ++i) {
            if (std::abs(p[i].normal.y) < kOnAxis) {
                xFaces[xs++] = i;
            } else if (std::abs(p[i].normal.x) < kOnAxis) {
                yFaces[ys++] = i;
            }
        }
        return p[xs == 1 || ys == 0 ? xFaces[0] : yFaces[0]].normal;
    }
    default: return glm::vec3(0.0f);
    }
}

// FUN_0075E760, the steep-contact normal of FallSlide. For one contact plane on the unit's pyramid it is the
// plane's negated normal; for two non-pyramid planes it is their intersection (the triangle edge the client picks,
// approximated here by the crossed planes, oriented against the first). Two pyramid planes and all other cases
// fall through to the contact triangle's normal. Do not use Collide_PyramidContactNormal here: that helper is for a
// climb and returns the *sum* of two pyramid faces, which pushes a falling unit into a crease (T-0354).
namespace {

glm::vec3 steepSlideNormal(const SweepHit& hit, const CollisionTriangle& tri) {
    constexpr float kOnAxis = 0x1p-20f; // kCameraPullInMin
    if (hit.planeCount == 1 && hit.planes[0].pyramid) {
        return -hit.planes[0].normal;
    }
    if (hit.planeCount == 2 && !hit.planes[0].pyramid && !hit.planes[1].pyramid) {
        const glm::vec3 cross = glm::cross(hit.planes[0].normal, hit.planes[1].normal);
        if (std::abs(cross.z) >= kOnAxis && std::abs(glm::dot(cross, tri.normal)) >= kOnAxis) {
            return glm::dot(cross, hit.planes[0].normal) <= 0.0f ? cross : -cross;
        }
    }
    return tri.normal;
}

} // namespace

glm::vec3 fallSlide(const SweepHit& hit, std::span<const CollisionTriangle> triangles, const glm::vec3& dir,
                    float moved, float length, const glm::vec3& from) {
    if (hit.triangle >= triangles.size()) {
        return glm::vec3(0.0f);
    }
    const auto& tri = triangles[hit.triangle];
    // FUN_0075D2D0: a walkable contact face or a ceiling goes to FUN_0075DB00's edge normal; the steep ones go
    // to FUN_0075E760 above.
    glm::vec3 n = hit.normal;
    if (tri.normal.z > kWalkableNormalZ || -tri.normal.z >= kWalkableNormalZ) {
        n = faceSlideNormal(tri, from + dir * moved, dir);
    } else {
        n = steepSlideNormal(hit, tri);
    }
    glm::vec2 out(n);
    const float out2 = glm::dot(out, out);
    if (out2 <= kAngleEpsilon) {
        return glm::vec3(0.0f);
    }
    out /= std::sqrt(out2);
    // CMovement_FallSlide's last three instructions: the remaining penetration along the normal, divided by the
    // part of the normal the horizontal out direction has, then the 1/720-yard push-off (0x009E1134).
    float push = (length - moved) * -glm::dot(n, dir);
    const float across = glm::dot(out, glm::vec2(n));
    if (std::abs(across) >= kAngleEpsilon) {
        push /= across;
    }
    push += kCollisionSkin;
    return {out * push, 0.0f};
}

} // namespace ow::world
