#include "ow/world/collision.hpp"

#include <algorithm>
#if defined(__SSE__) || defined(_M_X64) || defined(_M_IX86)
#include <xmmintrin.h>
#endif
#include <cmath>
#include <limits>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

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

// orig: FUN_0075DB00 @ 0x0075DB00 in world floats: the client's cached vertices and plane, the contact point the
// unit's float position plus dir * moved (stored as floats), each edge's unit direction on the x87 stack stored as
// floats, the point's squared distance to each edge's line, and cross(nearest edge, plane normal) turned along `dir`.
// At |x| near 8900 a float vertex is only good to 2^-10 yard, which tilts a short edge by 1e-4: the slide's push-off
// cancels against the penetration there, so the tilt decides the slide (T-0600).
glm::vec3 faceSlideNormalWorld(const CollisionTriangle& t, const glm::dvec3& origin, const glm::vec3& from,
                               const glm::vec3& dir, float moved) {
    std::array<glm::dvec3, 3> v{};
    for (std::size_t k = 0; k < 3; ++k) {
        v[k] = glm::dvec3(t.exactWorld ? t.world[k] : glm::vec3(origin + glm::dvec3(t.v[k])));
    }
    const glm::vec3 position(origin + glm::dvec3(from));
    glm::dvec3 point;
    for (int i = 0; i < 3; ++i) {
        point[i] = static_cast<float>(static_cast<double>(position[i]) + (static_cast<double>(dir[i]) * moved));
    }
    // Each edge's unit direction on the x87 stack (FUN_004C3600's sums, 1 / length unrounded). The first edge stays
    // there unrounded; the second and third are stored as floats and reloaded when they win (0x0075DC9D, 0x0075DDA2).
    // The nearest distance so far is kept as a float (0x0075DBB8, 0x0075DC94) for the comparisons.
    const auto unitEdge = [](const glm::dvec3& a, const glm::dvec3& b) {
        glm::dvec3 e = b - a;
        const double l2 = ((e.x * e.x) + (e.y * e.y)) + (e.z * e.z);
        if (static_cast<double>(kAngleEpsilon) < l2) {
            e *= 1.0 / std::sqrt(l2);
        }
        return e;
    };
    const auto offLine = [&](const glm::dvec3& start, const glm::dvec3& unit) {
        const double along = glm::dot(point - start, unit);
        const glm::dvec3 off = point - (start + (unit * along));
        return glm::dot(off, off);
    };
    glm::dvec3 best = unitEdge(v[0], v[1]);
    auto nearest = static_cast<float>(offLine(v[0], best));
    for (const auto& [a, b] : {std::pair{v[1], v[2]}, std::pair{v[2], v[0]}}) {
        const glm::dvec3 e = unitEdge(a, b);
        const double d = offLine(a, e);
        if (d < static_cast<double>(nearest)) {
            nearest = static_cast<float>(d);
            best = glm::dvec3(glm::vec3(e));
        }
    }
    const glm::dvec3 nn(t.normal);
    glm::vec3 n(static_cast<float>((nn.z * best.y) - (nn.y * best.z)),
                static_cast<float>((best.z * nn.x) - (nn.z * best.x)),
                static_cast<float>((nn.y * best.x) - (best.y * nn.x)));
    if ((static_cast<double>(n.x) * dir.x) + (static_cast<double>(dir.y) * n.y) + (static_cast<double>(dir.z) * n.z) <
        0.0) {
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

glm::vec3 clientNormal(const glm::vec3& n, ClientNormalSum sum) {
    float lengthSquared = 0.0f;
    if (sum == ClientNormalSum::Sse) {
        lengthSquared = ((n.x * n.x) + (n.y * n.y)) + (n.z * n.z); // MULSS, ADDSS in floats
    } else {
        lengthSquared = static_cast<float>((static_cast<double>(n.x) * n.x) + (static_cast<double>(n.y) * n.y) +
                                           (static_cast<double>(n.z) * n.z));
    }
    if (lengthSquared == 0.0f) {
        return {0.0f, 0.0f, 1.0f}; // the client's degenerate triangle ("data needs to be fixed")
    }
#if defined(__SSE__) || defined(_M_X64) || defined(_M_IX86)
    const float r = _mm_cvtss_f32(_mm_rsqrt_ss(_mm_set_ss(lengthSquared)));
#else
    const float r = 1.0f / std::sqrt(lengthSquared); // no RSQRTSS: the exact value (the client's non-SSE path)
#endif
    const auto times = [r](float v) { return static_cast<float>(static_cast<double>(r) * v); };
    return {times(n.x), times(n.y), times(n.z)};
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
        shape.faces.push_back({.v = {v[0], v[b], v[c], {}}, .count = 3, .normal = n, .pyramid = true});
    };
    quad(1, 2, 6, 5, {-1, 0, 0});
    quad(3, 4, 8, 7, {1, 0, 0});
    quad(2, 3, 7, 6, {0, 1, 0});
    quad(4, 1, 5, 8, {0, -1, 0});
    quad(5, 6, 7, 8, {0, 0, 1});
    // orig: CMovement_BuildShapePlanes @ 0x0075C8F0 stores the pyramid normals as constants, not normalized at run
    // time: 0.87964189 (0x00A37F28) across and -0.4756366 (0x00A37F30) down; an ulp's difference moves a plane's d by
    // ~1e-3 at world coordinates, as much as the contact skin.
    constexpr float kAcross = 0.87964189f;
    constexpr float kDown = -0.4756366f;
    tri(1, 2, {-kAcross, 0, kDown});
    tri(3, 4, {kAcross, 0, kDown});
    tri(2, 3, {0, kAcross, kDown});
    tri(4, 1, {0, -kAcross, kDown});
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

// The polygon Collide_SweepFace clips and times: a cached triangle cut down by up to 4 prism planes and 8 shape
// planes, at most one vertex more per cut (the client's buffer holds 15).
struct SweepPolygon {
    std::array<glm::vec3, 16> v{};
    std::size_t count = 0;
};

// A plane as the client stores it (C4Plane): n . p + d, n unit length, both floats. The client evaluates it on the
// x87 stack, wider than a float, and rounds only the stored result; in world coordinates (|p| ~ 9000) a float sum
// would lose a quarter of the 1/720-yard skin, so the sums here are in double (T-0568: the abbey replay).
struct SweepPlane {
    glm::vec3 n{};
    float d = 0.0f;
    [[nodiscard]] float at(const glm::vec3& p) const {
        return static_cast<float>((static_cast<double>(n.x) * p.x) + (static_cast<double>(n.y) * p.y) +
                                  (static_cast<double>(n.z) * p.z) + d);
    }
};

// n . p in double, as the x87 sums it.
double wideDot(const glm::vec3& n, const glm::vec3& p) {
    return (static_cast<double>(n.x) * p.x) + (static_cast<double>(n.y) * p.y) + (static_cast<double>(n.z) * p.z);
}

// orig: FUN_0075B710 @ 0x0075B710. Keeps the part of the polygon with -(n . p + d) >= 0. Nothing is cut unless some
// vertex is more than the contact skin outside (-1/720, 0x00A37F18): a polygon that only grazes the plane is kept
// whole. With a vertex that far out, the polygon needs one at least the skin inside (0x00A37F14) and three vertices
// left, or it is emptied (count 0: Collide_SweepFace skips the triangle). A crossing point is only inserted when the
// vertex on the inside is deeper than the skin.
void clipSweepPolygon(SweepPolygon& polygon, const SweepPlane& plane) {
    const std::size_t count = polygon.count;
    std::array<float, 16> inside{};
    float nearest = std::numeric_limits<float>::max();
    float farthest = -std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < count; ++i) {
        inside[i] = -plane.at(polygon.v[i]);
        nearest = std::min(nearest, inside[i]);
        farthest = std::max(farthest, inside[i]);
    }
    if (!(nearest <= -kCollisionSkin)) {
        return;
    }
    if (!(kCollisionSkin <= farthest)) {
        polygon.count = 0;
        return;
    }
    const SweepPolygon in = polygon;
    std::size_t n = 0;
    for (std::size_t i = 0; i < count && n + 2 <= polygon.v.size(); ++i) {
        const std::size_t prev = (i + count - 1) % count;
        const float a = inside[prev];
        const float b = inside[i];
        const auto crossing = [&] {
            const glm::dvec3 from(in.v[prev]);
            return glm::vec3(from +
                             ((glm::dvec3(in.v[i]) - from) * (static_cast<double>(a) / (static_cast<double>(a) - b))));
        };
        if (a >= 0.0f) {
            if (b >= 0.0f) {
                polygon.v[n++] = in.v[i];
            } else if (kCollisionSkin < a) {
                polygon.v[n++] = crossing();
            }
        } else if (b >= 0.0f) {
            if (kCollisionSkin < b) {
                polygon.v[n++] = crossing();
            }
            polygon.v[n++] = in.v[i];
        }
    }
    polygon.count = n > 2 ? n : 0;
}

// orig: FUN_0075BE80 @ 0x0075BE80 (the box faces) and FUN_0075BC50 @ 0x0075BC50 (the pyramid's triangles). One face
// of the shape swept along `motion`: a side plane per face edge, cross(edge, motion) through the edge's first corner,
// flipped so the corner before it lies on its negative side. An edge parallel to the motion gives up on the whole face
// (the cross product's squared length below 2^-20, 0x009F1224).
bool buildSweepPrism(const ConvexShape::Face& face, const glm::vec3& from, const glm::vec3& motion,
                     std::array<SweepPlane, 4>& prism) {
    for (std::size_t i = 0; i < face.count; ++i) {
        const glm::vec3 v = from + face.v[i];
        const glm::vec3 next = from + face.v[(i + 1) % face.count];
        const glm::vec3 prev = from + face.v[(i + face.count - 1) % face.count];
        // (v + motion) - v stays on the x87 stack: exactly the motion, not rounded at world coordinates.
        const glm::dvec3 across = glm::cross(glm::dvec3(next) - glm::dvec3(v), glm::dvec3(motion));
        const double area = glm::dot(across, across);
        if (area < kSweepPlaneMin) {
            return false;
        }
        // orig: 0x0075BE80 stores the unit normal as floats but takes d from the unrounded one still on the x87 stack
        // (0x0075BFA6..0x0075BFBB).
        const glm::dvec3 unit = across * (1.0 / std::sqrt(area));
        SweepPlane plane{.n = glm::vec3(unit), .d = static_cast<float>(-glm::dot(unit, glm::dvec3(v)))};
        if (glm::dot(plane.n, prev - v) > 0.0f) {
            plane.n = -plane.n;
            plane.d = -plane.d;
        }
        prism[i] = plane;
    }
    return true;
}

// orig: FUN_0075C0B0 @ 0x0075C0B0. The clipped polygon timed against the shape's face plane `face` at the start of
// the sweep: per vertex its distance ahead along the unit `dir` (n . p + d over n . dir). A vertex below the best so
// far makes the best its distance, or 0 when that is not positive (0x0075C15C..0x0075C16D): a polygon reaching
// behind the face is a contact now. A polygon wholly behind the face (every vertex at or below -2^-20, 0x00A37F24) is
// clipped by the shape's eight other planes and dropped if nothing is left or if it is still more than 1/36 yard
// (0x00A37F20) behind; otherwise it too is a contact now.
// NOLINTBEGIN(readability-function-cognitive-complexity) one branch per test of FUN_0075C0B0, in its order
std::optional<float> sweepPolygonDistance(SweepPolygon& polygon, std::span<const SweepPlane> planes, std::size_t face,
                                          const glm::vec3& dir) {
    constexpr float kBehind = -0x1p-20f;
    constexpr float kInsideFar = -1.0f / 36.0f;
    const SweepPlane& plane = planes[face];
    // 0x0075C0F1..0x0075C13B: the face's speed along dir stays on the x87 stack (never stored), and so does each
    // vertex's ((z nz + x nx) + y ny) + d and its quotient; only the best is kept as a float.
    const double speed = ((static_cast<double>(dir.z) * plane.n.z) + (static_cast<double>(dir.y) * plane.n.y)) +
                         (static_cast<double>(plane.n.x) * dir.x);
    const auto distance = [&](const glm::vec3& p) {
        const double along = (((static_cast<double>(p.z) * plane.n.z) + (static_cast<double>(p.x) * plane.n.x)) +
                              (static_cast<double>(p.y) * plane.n.y)) +
                             static_cast<double>(plane.d);
        return std::abs(speed) >= static_cast<double>(kAngleEpsilon) ? along / speed : along;
    };
    float best = std::numeric_limits<float>::max();
    bool behind = true;
    for (std::size_t i = 0; i < polygon.count; ++i) {
        const double t = distance(polygon.v[i]);
        if (t < static_cast<double>(best)) {
            best = t > 0.0 ? static_cast<float>(t) : 0.0f;
        }
        if (static_cast<double>(kBehind) < t) {
            behind = false;
        }
    }
    if (behind) {
        for (std::size_t j = 0; j < planes.size(); ++j) {
            if (j == face) {
                continue;
            }
            clipSweepPolygon(polygon, planes[j]);
            if (polygon.count == 0) {
                return std::nullopt;
            }
        }
        bool deep = true;
        for (std::size_t i = 0; i < polygon.count; ++i) {
            if (kInsideFar < distance(polygon.v[i])) {
                deep = false;
            }
        }
        if (deep) {
            return std::nullopt;
        }
    }
    return best;
}
// NOLINTEND(readability-function-cognitive-complexity)

// orig: Collide_SweepFace @ 0x0075C5A0. One face's prism against every cached triangle facing the motion
// (n . dir <= -1e-5, 0x00A34EEC): the triangle clipped by the prism's side planes, then timed. `best` comes in as the
// sweep's length and leaves as the face's earliest distance; `triangle` is overwritten with each triangle that
// improves it, which CMovement_Sweep shares between all faces (SweepHit::triangle).
bool sweepFace(std::span<const CollisionTriangle> triangles, std::span<const std::uint32_t> candidates,
               const glm::vec3& dir, std::span<const SweepPlane> prism, std::span<const SweepPlane> planes,
               std::size_t face, float& best, std::uint32_t& triangle) {
    bool found = false;
    for (const auto i : candidates) {
        const auto& tri = triangles[i];
        if (!(glm::dot(tri.normal, dir) <= -1e-5f)) {
            continue;
        }
        SweepPolygon polygon;
        polygon.v[0] = tri.v[0];
        polygon.v[1] = tri.v[1];
        polygon.v[2] = tri.v[2];
        polygon.count = 3;
        for (const auto& side : prism) {
            clipSweepPolygon(polygon, side);
            if (polygon.count == 0) {
                break;
            }
        }
        if (polygon.count == 0) {
            continue;
        }
        // `local_10 < best != (local_10 == best)` at 0x0075C68B: no later than the best, so a later triangle at the
        // same distance (one sharing the contact vertex) replaces an earlier one.
        if (const auto t = sweepPolygonDistance(polygon, planes, face, dir); t && *t <= best) {
            best = *t;
            triangle = i;
            found = true;
        }
    }
    return found;
}

// The candidate triangles of a faced sweep, reused between calls (sweeps run on the game thread, many per frame).
std::vector<std::uint32_t>& sweepScratch() {
    thread_local std::vector<std::uint32_t> scratch;
    return scratch;
}

// orig: CMovement_Sweep @ 0x0075F9D0 with Collide_SweepPyramidFaces @ 0x0075CD70: the shape's faces that face the
// motion (n . motion > 0), the pyramid's four (planes 5..8) and then the box's five (0..4), each swept on its own.
// The sweep's distance is the earliest face's; its contact planes are the faces within the skin of it (a face more
// than the skin earlier starts the list again; FUN_0075B560 swaps a new earliest with the first). The triangle is the
// last face's best one, not necessarily the earliest contact's: the client's quirk, kept because its slide and landing
// read that triangle (T-0548: the abbey knockback's second contact reports a wall 9 yards away).
// NOLINTBEGIN(readability-function-cognitive-complexity) one branch per test of CMovement_Sweep 0x0075F9D0 with
// Collide_SweepPyramidFaces 0x0075CD70, in its order
std::optional<SweepHit> sweepFaces(const ConvexShape& shape, const glm::vec3& from, const glm::vec3& direction,
                                   float length, std::span<const CollisionTriangle> triangles,
                                   std::span<const std::uint32_t> candidates) {
    constexpr float kMinPrismMotion = 1.0f / 36.0f; // 0x00A3F854
    const glm::vec3 motion = direction * std::max(length, kMinPrismMotion);
    std::array<SweepPlane, 9> planes{};
    const std::size_t planeCount = std::min(shape.faces.size(), planes.size());
    for (std::size_t j = 0; j < planeCount; ++j) {
        const auto& face = shape.faces[j];
        planes[j] = {.n = face.normal, .d = static_cast<float>(-wideDot(face.normal, from + face.v[0]))};
    }
    const std::span<const SweepPlane> shapePlanes(planes.data(), planeCount);
    SweepHit hit{.distance = length, .normal = {}, .triangle = static_cast<std::uint32_t>(triangles.size())};
    float best = length;
    const auto sweepOne = [&](std::size_t j) {
        const auto& face = shape.faces[j];
        std::array<SweepPlane, 4> prism{};
        if (!(glm::dot(face.normal, motion) > 0.0f) || !buildSweepPrism(face, from, motion, prism)) {
            return;
        }
        float distance = length;
        const bool any = sweepFace(triangles, candidates, direction, std::span(prism).first(face.count), shapePlanes, j,
                                   distance, hit.triangle);
        if (!any) {
            return;
        }
        const ContactPlane plane{.normal = face.normal, .pyramid = face.pyramid, .face = static_cast<std::uint8_t>(j)};
        if (best - kCollisionSkin <= distance) {
            if (distance < best + kCollisionSkin && hit.planeCount < SweepHit::kMaxPlanes) {
                hit.planes[hit.planeCount++] = plane;
            }
        } else {
            hit.planes[0] = plane;
            hit.planeCount = 1;
        }
        if (distance < best) {
            best = distance;
            if (hit.planeCount > 1) {
                std::swap(hit.planes[hit.planeCount - 1], hit.planes[0]);
            }
        }
    };
    for (std::size_t j = 0; j < planeCount; ++j) {
        if (shape.faces[j].pyramid) {
            sweepOne(j);
        }
    }
    for (std::size_t j = 0; j < planeCount; ++j) {
        if (!shape.faces[j].pyramid) {
            sweepOne(j);
        }
    }
    if (hit.planeCount == 0 || hit.triangle >= triangles.size()) {
        return std::nullopt;
    }
    hit.distance = best >= kCollisionSkin ? best : 0.0f;
    // The client has no separating axis; what reads this gets the reported triangle's normal, as its slides do.
    hit.normal = triangles[hit.triangle].normal;
    return hit;
}
// NOLINTEND(readability-function-cognitive-complexity)

} // namespace

// orig: CMovement_SetGroundUpFromCollision @ 0x0075EE60 and FUN_0075EC10 @ 0x0075EC10 (docs/re/spell-rules.md): six
// planes around the movement's feet, each cached polygon clipped by all of them (FUN_0075B710, clipSweepPolygon), the
// mean of the survivors' normals.
glm::vec3 clippedGroundNormal(std::span<const CollisionTriangle> triangles, float radius, float height) {
    constexpr float kMinNormalZ = 0.017452405765652657f; // 0x00A37F64, sin(1 degree)
    const glm::vec3 up(0.0f, 0.0f, 1.0f);
    if (!(radius > 0.0f) || !(height > 0.0f)) {
        return up;
    }
    // The six planes FUN_0075EE60 builds around the movement's feet (+0x10), using its collision size (+0xc8/+0xcc).
    const std::array<SweepPlane, 6> planes{
        SweepPlane{.n = {1.0f, 0.0f, 0.0f}, .d = -radius}, SweepPlane{.n = {-1.0f, 0.0f, 0.0f}, .d = -radius},
        SweepPlane{.n = {0.0f, 1.0f, 0.0f}, .d = -radius}, SweepPlane{.n = {0.0f, -1.0f, 0.0f}, .d = -radius},
        SweepPlane{.n = {0.0f, 0.0f, 1.0f}, .d = -height}, SweepPlane{.n = {0.0f, 0.0f, -1.0f}, .d = 0.0f},
    };
    glm::vec3 sum(0.0f);
    std::size_t kept = 0;
    for (const auto& triangle : triangles) {
        if (!(triangle.normal.z > kMinNormalZ)) {
            continue;
        }
        SweepPolygon polygon;
        std::copy_n(triangle.v.begin(), triangle.v.size(), polygon.v.begin());
        polygon.count = triangle.v.size();
        for (const auto& plane : planes) {
            clipSweepPolygon(polygon, plane);
            if (polygon.count == 0) {
                break;
            }
        }
        if (polygon.count != 0) {
            sum += triangle.normal;
            ++kept;
        }
    }
    return kept != 0 ? glm::normalize(sum / static_cast<float>(kept)) : up;
}

namespace {

// NOLINTBEGIN(readability-function-cognitive-complexity) one branch per test of CMovement_Sweep and its world-float
// copy, in its order
std::optional<SweepHit> sweepImpl(const ConvexShape& shape, const glm::vec3& from, const glm::vec3& direction,
                                  float length, std::span<const CollisionTriangle> triangles,
                                  const glm::dvec3* origin) {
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

    if (!shape.faces.empty()) {
        // The triangles the swept box can reach: the client clips every cached triangle by each face's prism, and a
        // triangle outside the swept bounds cannot leave a polygon inside one.
        std::vector<std::uint32_t>& near = sweepScratch();
        near.clear();
        for (std::uint32_t i = 0; i < triangles.size(); ++i) {
            const auto& tri = triangles[i];
            const glm::vec3 tLo = glm::min(glm::min(tri.v[0], tri.v[1]), tri.v[2]);
            const glm::vec3 tHi = glm::max(glm::max(tri.v[0], tri.v[1]), tri.v[2]);
            if (!glm::any(glm::lessThan(tHi, lo)) && !glm::any(glm::greaterThan(tLo, hi))) {
                near.push_back(i);
            }
        }
        if (origin == nullptr) {
            return sweepFaces(shape, from, direction, length, triangles, near);
        }
        // The client's cache and shape are in world coordinates: round them as it does.
        thread_local std::vector<CollisionTriangle> world;
        thread_local std::vector<std::uint32_t> worldIndex;
        world.clear();
        worldIndex.clear();
        for (const auto i : near) {
            const auto& t = triangles[i];
            const auto at = [&](std::size_t k) {
                return t.exactWorld ? t.world[k] : glm::vec3(*origin + glm::dvec3(t.v[k]));
            };
            if (auto w = CollisionTriangle::make(at(0), at(1), at(2))) {
                // The client keeps one plane per cached triangle (from the model, not the rounded world vertices)
                // for both the facing test and the slides: keep ours, or a climb along it still faces it.
                w->normal = t.normal;
                w->owner = t.owner;
                world.push_back(*w);
                worldIndex.push_back(i);
            }
        }
        near.clear();
        for (std::uint32_t i = 0; i < world.size(); ++i) {
            near.push_back(i);
        }
        auto hit = sweepFaces(shape, glm::vec3(*origin + glm::dvec3(from)), direction, length, world, near);
        if (hit) {
            hit->triangle = worldIndex[hit->triangle];
            hit->normal = triangles[hit->triangle].normal;
        }
        return hit;
    }
    // A shape without faces (ConvexShape::cube, ray) is swept by separating axes.
    std::optional<SweepHit> best;
    float bestTime = std::numeric_limits<float>::max();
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
        if (!impact || impact->time >= bestTime) {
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
    return best;
}
// NOLINTEND(readability-function-cognitive-complexity)

} // namespace

std::optional<SweepHit> sweep(const ConvexShape& shape, const glm::vec3& from, const glm::vec3& direction, float length,
                              std::span<const CollisionTriangle> triangles) {
    return sweepImpl(shape, from, direction, length, triangles, nullptr);
}

std::optional<SweepHit> sweep(const ConvexShape& shape, const glm::vec3& from, const glm::vec3& direction, float length,
                              std::span<const CollisionTriangle> triangles, const glm::dvec3& origin) {
    return sweepImpl(shape, from, direction, length, triangles, &origin);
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

namespace {

// The unit shape's points as the client lists them around its position (CMovement +0x10, radius +0xC8, height +0xCC):
// the feet (the pyramid's tip), the four waist corners (+x+y, -x+y, +x-y, -x-y) and the four top corners in that
// order. ConvexShape::unit keeps the same points as feet, then (-,-) (-,+) (+,+) (+,-) at the waist and the top.
std::array<glm::vec3, 9> clientShapePoints(const ConvexShape& shape, const glm::vec3& from) {
    const auto& v = shape.vertices;
    return {
        from + v[0], from + v[3], from + v[2], from + v[4], from + v[1],
        from + v[7], from + v[6], from + v[8], from + v[5],
    };
}

// orig: FUN_0075D740 @ 0x0075D740: one of the pyramid's points (the feet and the waist corners) lies within the
// contact skin of the triangle's plane.
bool pyramidTouchesPlane(const CollisionTriangle& tri, const std::array<glm::vec3, 9>& points) {
    // The client's cached plane: n . p + d on the x87 stack, d = -(v0 . n) stored as a float (0x00782A58).
    const glm::dvec3 n(tri.normal);
    const auto d =
        static_cast<float>(-((static_cast<double>(tri.v[0].x) * n.x) + (static_cast<double>(tri.v[0].y) * n.y) +
                             (static_cast<double>(tri.v[0].z) * n.z)));
    for (std::size_t i = 0; i < 5; ++i) {
        const glm::dvec3 q(points[i]);
        const double side = ((q.y * n.y) + (q.z * n.z) + (q.x * n.x)) + static_cast<double>(d);
        if (std::abs(side) < static_cast<double>(kCollisionSkin)) {
            return true;
        }
    }
    return false;
}

// orig: FUN_0075D4B0 @ 0x0075D4B0: of the triangle's edges (v0-v1, v1-v2, v2-v0, unit length), the one whose line
// lies nearest `point` measured across `along` (the distance from the plane through the edge and `along`; for an
// edge parallel to `along`, the distance from its line).
glm::vec3 nearestEdge(const CollisionTriangle& tri, const glm::vec3& along, const glm::vec3& point) {
    glm::vec3 best(0.0f);
    float bestDistance = std::numeric_limits<float>::max();
    for (std::size_t k = 0; k < 3; ++k) {
        const glm::vec3& a = tri.v[k];
        // FUN_0075D4B0: the edge on the x87 stack, times 1 / its length, kept as floats.
        const glm::dvec3 d = glm::dvec3(a) - glm::dvec3(tri.v[(k + 1) % 3]);
        const double l = std::sqrt((d.x * d.x) + (d.y * d.y) + (d.z * d.z));
        if (!(std::abs(l) >= static_cast<double>(kAngleEpsilon))) {
            continue;
        }
        const double inverse = 1.0 / l;
        const glm::vec3 e(static_cast<float>(inverse * d.x), static_cast<float>(d.y * inverse),
                          static_cast<float>(d.z * inverse));
        float distance = 0.0f;
        if (std::abs(glm::dot(along, e) - 1.0f) >= 0x1p-20f) {
            const glm::vec3 m = glm::cross(e, along);
            const float across = glm::dot(m, a) - glm::dot(m, point);
            distance = across * across;
        } else {
            const glm::vec3 foot = point + (along * glm::dot(a - point, along));
            distance = glm::dot(a - foot, a - foot);
        }
        if (distance < bestDistance) {
            bestDistance = distance;
            best = e;
        }
    }
    return best;
}

// orig: FUN_0075E760 @ 0x0075E760, FallSlide's normal for a steep contact. One contact plane whose face a shape edge
// crosses the triangle's plane at (FUN_0075D890): that plane, negated. Two planes: their crossing direction, when it
// is not horizontal, not along the triangle, and either straight up or the pyramid is clear of the triangle's plane
// (FUN_0075D740): the triangle edge nearest the point the two planes and the triangle meet at (FUN_0075D680,
// FUN_0075D4B0), crossed with that direction (0x005FEC70) and turned against the first plane. Otherwise the
// triangle's own normal. Not Collide_PyramidContactNormal: that is the climb's (T-0354).
glm::vec3 steepSlideNormal(const SweepHit& hit, const CollisionTriangle& tri, const ConvexShape& shape,
                           const glm::vec3& from) {
    constexpr float kOnAxis = 0x1p-20f; // kCameraPullInMin
    const auto points = clientShapePoints(shape, from);
    // One contact plane: FUN_0075E760 returns -plane when FUN_0075D890 says a shape edge crosses the triangle's plane,
    // but that test (0x0075DAAB..0x0075DACF) compares |side a| * |side b| < 0, which never holds: the client always
    // slides on the triangle's own plane there, and so do we (T-0600).
    if (hit.planeCount == 2) {
        const glm::vec3 n0 = hit.planes[0].normal;
        const glm::vec3 n1 = hit.planes[1].normal;
        // FUN_0075E760: the planes' line n0 x n1, times 1 / its length, kept as floats.
        const glm::dvec3 cd((static_cast<double>(n1.z) * n0.y) - (static_cast<double>(n0.z) * n1.y),
                            (static_cast<double>(n1.x) * n0.z) - (static_cast<double>(n0.x) * n1.z),
                            (static_cast<double>(n0.x) * n1.y) - (static_cast<double>(n1.x) * n0.y));
        const double cInverse = 1.0 / std::sqrt((cd.z * cd.z) + (cd.x * cd.x) + (cd.y * cd.y));
        const glm::vec3 c(static_cast<float>(cd.x * cInverse), static_cast<float>(cd.y * cInverse),
                          static_cast<float>(cInverse * cd.z));
        if (std::abs(c.z) >= kOnAxis && std::abs(glm::dot(c, tri.normal)) >= kOnAxis &&
            (std::abs(c.z - 1.0f) < kOnAxis || !pyramidTouchesPlane(tri, points))) {
            // The point on all three planes (FUN_0075D680): each face plane through its own face at `from`.
            const auto& f0 = shape.faces[hit.planes[0].face];
            const auto& f1 = shape.faces[hit.planes[1].face];
            const glm::mat3 rows = glm::transpose(glm::mat3(n0, n1, tri.normal));
            const glm::vec3 rhs(glm::dot(n0, from + f0.v[0]), glm::dot(n1, from + f1.v[0]),
                                glm::dot(tri.normal, tri.v[0]));
            const float det = glm::determinant(rows);
            const glm::vec3 meet = std::abs(det) > kAngleEpsilon ? glm::inverse(rows) * rhs : from;
            const glm::vec3 e = nearestEdge(tri, c, meet);
            // FUN_005FEC70 (c x e, stored as floats), its length rooted on the x87 stack ((y^2 + z^2) + x^2) and kept
            // as a float, then FUN_004C35D0: 1 / length on the x87 stack (not rounded), each component times it stored.
            glm::vec3 n(static_cast<float>((static_cast<double>(e.z) * c.y) - (static_cast<double>(c.z) * e.y)),
                        static_cast<float>((static_cast<double>(c.z) * e.x) - (static_cast<double>(e.z) * c.x)),
                        static_cast<float>((static_cast<double>(e.y) * c.x) - (static_cast<double>(e.x) * c.y)));
            const auto l =
                static_cast<float>(std::sqrt(((static_cast<double>(n.y) * n.y) + (static_cast<double>(n.z) * n.z)) +
                                             (static_cast<double>(n.x) * n.x)));
            if (std::abs(l) < kAngleEpsilon) {
                return glm::vec3(0.0f);
            }
            const double inverse = 1.0 / static_cast<double>(l);
            n = glm::vec3(static_cast<float>(n.x * inverse), static_cast<float>(inverse * n.y),
                          static_cast<float>(inverse * n.z));
            const double side = (static_cast<double>(n.y) * n0.y) + (static_cast<double>(n0.x) * n.x) +
                                (static_cast<double>(n0.z) * n.z);
            return side <= 0.0 ? n : -n;
        }
    }
    return tri.normal;
}

} // namespace

glm::vec3 fallSlide(const SweepHit& hit, std::span<const CollisionTriangle> triangles, const ConvexShape& shape,
                    const glm::vec3& dir, float moved, float length, const glm::vec3& from, const glm::dvec3* origin) {
    if (hit.triangle >= triangles.size()) {
        return glm::vec3(0.0f);
    }
    const auto& tri = triangles[hit.triangle];
    // FUN_0075D2D0: a walkable contact face or a ceiling goes to FUN_0075DB00's edge normal; the steep ones go
    // to FUN_0075E760 above.
    glm::vec3 n = hit.normal;
    if (tri.normal.z > kWalkableNormalZ || -tri.normal.z >= kWalkableNormalZ) {
        n = origin != nullptr ? faceSlideNormalWorld(tri, *origin, from, dir, moved)
                              : faceSlideNormal(tri, from + dir * moved, dir);
    } else if (origin != nullptr) {
        // The client's FUN_0075E760 works on its cache: world-float vertices and the unit's world-float position.
        CollisionTriangle world = tri;
        for (std::size_t k = 0; k < 3; ++k) {
            world.v[k] = tri.exactWorld ? tri.world[k] : glm::vec3(*origin + glm::dvec3(tri.v[k]));
        }
        n = steepSlideNormal(hit, world, shape, glm::vec3(*origin + glm::dvec3(from)));
    } else {
        n = steepSlideNormal(hit, tri, shape, from);
    }
    // CMovement_FallSlide's tail, on the x87 stack: the normal's horizontal part made unit length only when it is
    // longer than kAngleEpsilon (a nearly flat normal keeps its tiny x and y, so the slide is tiny, not none), the
    // remaining penetration along the normal over the part of the normal that direction has, plus the 0.001-yard
    // push-off (0x009E1134, not the 1/720-yard skin at 0x00A37F14); only the result is stored.
    double outX = n.x;
    double outY = n.y;
    const double out2 = (outX * outX) + (outY * outY);
    if (static_cast<double>(kAngleEpsilon) < out2) {
        const double inverse = 1.0 / std::sqrt(out2);
        outX *= inverse;
        outY *= inverse;
    }
    double push = (static_cast<double>(length) - static_cast<double>(moved)) *
                  (((-static_cast<double>(n.z) * dir.z) + (static_cast<double>(dir.y) * -n.y)) +
                   (static_cast<double>(dir.x) * -n.x));
    const double across = ((static_cast<double>(n.z) * 0.0) + (static_cast<double>(n.y) * outY)) + (outX * n.x);
    if (std::abs(across) >= static_cast<double>(kAngleEpsilon)) {
        push /= across;
    }
    constexpr float kPushOff = 0.001f;
    push += static_cast<double>(kPushOff);
    return {static_cast<float>(outX * push), static_cast<float>(push * outY), 0.0f};
}

} // namespace ow::world
