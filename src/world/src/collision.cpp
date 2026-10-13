#include "ow/world/collision.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace ow::world {

std::optional<CollisionTriangle> CollisionTriangle::make(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    const glm::vec3 n = glm::cross(b - a, c - a);
    const float length = glm::length(n);
    if (!(length > 1e-6f)) return std::nullopt;
    return CollisionTriangle{{a, b, c}, n / length};
}

UnitShape UnitShape::fromModel(float collisionWidth, float collisionHeight, float scale) {
    return {collisionWidth * scale * 0.5f, collisionHeight * scale, std::max(1.0f, scale)};
}

ConvexShape ConvexShape::unit(const UnitShape& s) {
    const float r = s.radius, waist = s.radius * kPyramidHeight;
    const float top = std::max(s.height, waist + kCollisionSkin);
    ConvexShape shape;
    shape.vertices = {{0.0f, 0.0f, 0.0f}};
    for (const float z : {waist, top})
        for (const auto& [x, y] : {std::pair{-r, -r}, {-r, r}, {r, r}, {r, -r}}) shape.vertices.emplace_back(x, y, z);
    const float k = kPyramidHeight;
    shape.faceNormals = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {k, 0, -1}, {-k, 0, -1}, {0, k, -1}, {0, -k, -1}};
    shape.edges = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, k}, {1, -1, k}, {-1, 1, k}, {-1, -1, k}};
    return shape;
}

ConvexShape ConvexShape::cube(float h) {
    ConvexShape shape;
    for (const float z : {-h, h})
        for (const auto& [x, y] : {std::pair{-h, -h}, {-h, h}, {h, h}, {h, -h}}) shape.vertices.emplace_back(x, y, z);
    shape.faceNormals = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    shape.edges = shape.faceNormals;
    return shape;
}

namespace {

struct Impact {
    float time;     // fraction of the motion
    glm::vec3 axis; // pointing back against the motion
};

// Separating-axis time of impact of `shape` (at `from`, moving by `motion`) against `tri`: on every
// candidate axis the two projected intervals overlap during [enter, exit]; the shapes touch during
// the intersection of those ranges, and the axis that opens it last is the contact normal.
std::optional<Impact> timeOfImpact(const ConvexShape& shape, const glm::vec3& from, const glm::vec3& motion,
                                   const CollisionTriangle& tri) {
    constexpr float kInf = std::numeric_limits<float>::infinity();
    float enter = -kInf, exit = kInf;
    glm::vec3 enterAxis{0.0f};
    float enterSpeed = 0.0f; // along enterAxis
    // false once the shapes are found to stay apart for the whole motion.
    const auto test = [&](glm::vec3 n) {
        const float length2 = glm::dot(n, n);
        if (length2 < 1e-10f) return true; // parallel edges: no axis
        n *= 1.0f / std::sqrt(length2);
        float aLo = kInf, aHi = -kInf, bLo = kInf, bHi = -kInf;
        for (const auto& v : shape.vertices) {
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
        if (std::abs(speed) < 1e-9f) return aHi > bLo && bHi > aLo;
        float t0 = (bLo - aHi) / speed, t1 = (bHi - aLo) / speed;
        if (t0 > t1) std::swap(t0, t1);
        if (t0 > enter) {
            enter = t0;
            enterAxis = speed > 0.0f ? -n : n;
            enterSpeed = std::abs(speed);
        }
        exit = std::min(exit, t1);
        return enter <= exit && enter <= 1.0f && exit >= 0.0f;
    };
    if (!test(tri.normal)) return std::nullopt;
    for (const auto& n : shape.faceNormals)
        if (!test(n)) return std::nullopt;
    const std::array<glm::vec3, 3> triEdges{tri.v[1] - tri.v[0], tri.v[2] - tri.v[1], tri.v[0] - tri.v[2]};
    for (const auto& e : shape.edges)
        for (const auto& f : triEdges)
            if (!test(glm::cross(e, f))) return std::nullopt;
    if (enter < 0.0f) {
        // Overlapping at the start. Rounding leaves a shape resting on a surface a hair inside it:
        // that is a contact now. Deeper, the shape started inside the triangle: let it leave.
        constexpr float kResting = 0.01f;
        if (-enter * enterSpeed > kResting) return std::nullopt;
        enter = 0.0f;
    }
    return Impact{enter, enterAxis};
}

} // namespace

std::optional<SweepHit> sweep(const ConvexShape& shape, const glm::vec3& from, const glm::vec3& direction, float length,
                              std::span<const CollisionTriangle> triangles) {
    if (!(length > 0.0f) || shape.vertices.empty()) return std::nullopt;
    const glm::vec3 motion = direction * length;
    // Bounds of the swept shape, to skip far triangles before the full test.
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
    for (const auto& v : shape.vertices) {
        lo = glm::min(lo, from + v);
        hi = glm::max(hi, from + v);
    }
    lo = glm::min(lo, lo + motion) - kCollisionSkin;
    hi = glm::max(hi, hi + motion) + kCollisionSkin;

    std::optional<SweepHit> best;
    float bestTime = std::numeric_limits<float>::max();
    for (std::uint32_t i = 0; i < triangles.size(); ++i) {
        const auto& tri = triangles[i];
        // One-sided, as the client: only surfaces moved against.
        // orig: Collide_SweepFace @ 0x0075C5A0 (n . dir <= -1e-5)
        if (glm::dot(tri.normal, direction) > -1e-5f) continue;
        const glm::vec3 tLo = glm::min(glm::min(tri.v[0], tri.v[1]), tri.v[2]);
        const glm::vec3 tHi = glm::max(glm::max(tri.v[0], tri.v[1]), tri.v[2]);
        if (glm::any(glm::lessThan(tHi, lo)) || glm::any(glm::greaterThan(tLo, hi))) continue;
        const auto impact = timeOfImpact(shape, from, motion, tri);
        if (!impact || impact->time >= bestTime) continue;
        bestTime = impact->time;
        // Stop short so that the gap along the contact normal is the skin, even at grazing angles.
        const float approach = std::max(-glm::dot(impact->axis, direction), 0.05f);
        best = SweepHit{std::max(0.0f, impact->time * length - kCollisionSkin / approach), impact->axis, i};
    }
    return best;
}

} // namespace ow::world
