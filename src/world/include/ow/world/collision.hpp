#pragma once

// Unit movement collision: the shape the client sweeps for a unit, the world's triangles near it,
// and the sweep itself. Original counterpart: Collide.cpp (CMovement's collision, 0x75B000..0x763200);
// the parameters below are the client's. docs/re/collision.md.

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ow::world {

// Who asks for the world's triangles. The camera's probes (Camera_Collide's World_Intersect flags 0x100171) take a WMO
// group's faces unless MOPY flags them 0x02, the "no camera collision" bit: render-only and detail faces too, which
// movement walks through (0x007AE140 builds the face mask 0x82 the BSP walk 0x007C6C30 excludes; T-0235).
enum class CollisionUse : std::uint8_t {
    Movement,
    Camera,
    Projector, // the texture projector's query (the ground circle, spell_shadow.hpp)
};

// A one-sided triangle: a sweep only stops at it when moving against its normal, as the client's
// sweep does (it skips planes whose normal faces along the motion). Positions are relative to the
// origin of the query that produced them.
struct CollisionTriangle {
    std::array<glm::vec3, 3> v{};
    glm::vec3 normal{}; // unit length, (v1 - v0) x (v2 - v0)
    // Whose triangle it is: a movable WMO's id (World::addMovableWmo), 0 for the static world. The client keeps a
    // GUID per triangle beside its collision cache (+0x18, from the WMO def +0x148 or the M2 def +0xB8; filled by
    // 0x00782740 and 0x007A4AF0): the ground step boards the transport that owns the ground (docs/re/transports.md).
    std::uint32_t owner = 0;
    // The client's own world vertices, as floats, when the triangle's placement is known to the bit (a WMO placed by
    // its MODF entry): the movement sweep runs in world floats, and its skin-sized decisions depend on them (T-0568).
    std::array<glm::vec3, 3> world{};
    bool exactWorld = false;

    // nullopt for a degenerate (zero-area) triangle.
    static std::optional<CollisionTriangle> make(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c);
};

// How the client sums a plane normal's squared length before RSQRTSS: in SSE floats (the terrain's FUN_007D8840) or on
// the x87 stack and stored as a float (Collide_AppendMapObjTriangles 0x00782740).
enum class ClientNormalSum : std::uint8_t { Sse, X87 };

// The client's unit-ish plane normal from an unnormalized one, as its collision cache keeps it on a CPU with SSE (the
// DAT_00CF08F8 path): |n|^2, the hardware's approximate reciprocal square root (RSQRTSS, about 12 bits; it differs
// between CPU vendors, as the client's does), each component times it stored as a float. The result is up to a few
// 1e-4 off unit length, and the walkable and climb tests see that.
glm::vec3 clientNormal(const glm::vec3& n, ClientNormalSum sum);

// A surface is walkable when its normal is at most 50 degrees from up (orig: 0x00A37F0C, cos 50;
// units the client doesn't control use cos 80 at 0x00A37F10).
inline constexpr float kWalkableNormalZ = 0.64278764f;
// Collision distances are kept this far apart (orig: 0x00A37F14, 1/720 yard).
inline constexpr float kCollisionSkin = 1.0f / 720.0f;
// The unit shape's bottom is a pyramid this many radii tall (orig: 0x00A32830); the ground is
// followed down by the distance moved times the same factor, i.e. slopes up to 61.6 degrees.
inline constexpr float kPyramidHeight = 1.8493990f;
// A step-up probes this many step heights forward (orig: 0x00A37F78, tan 50).
inline constexpr float kStepProbe = 1.1917536f;

// A unit's collision size, from CreatureModelData collision width (@0x38) and height (@0x3C) times
// the unit's scale. orig: CMovement_SetCollisionSize @ 0x006E9570.
struct UnitShape {
    float radius = 0.30555f; // half the collision width
    float height = 2.031f;
    float stepHeight = 1.0f; // the client: max(1, scale) for units it controls, 2.0 for others

    static UnitShape fromModel(float collisionWidth, float collisionHeight, float scale);
};

// A convex shape to sweep: its vertices (relative to its reference point) and the directions the
// separating-axis test needs, its face normals and edge directions.
struct ConvexShape {
    // One of the shape's faces as the client sweeps it on its own (CMovement_Sweep 0x0075F9D0 and 0x0075CD70: the
    // planes of 0x0075C8F0, the face polygons of CMovement_BuildCollisionShape): 3 or 4 corners, the outward normal.
    struct Face {
        std::array<glm::vec3, 4> v{};
        std::uint8_t count = 0;
        glm::vec3 normal{}; // unit length, outward
        bool pyramid = false;
    };

    std::vector<glm::vec3> vertices, faceNormals, edges;
    std::vector<Face> faces; // unit() only: the 4 sides, the top, the 4 pyramid faces

    // The client's unit shape: a square box of half-width `radius` from radius * kPyramidHeight up
    // to `height`, on a pyramid whose tip is at the feet (the reference point). The pyramid is what
    // lets a unit slide onto low ledges and gentle slopes.
    // orig: CMovement_BuildCollisionShape @ 0x0075CA80
    static ConvexShape unit(const UnitShape& shape);
    // An axis-aligned cube centred on the reference point.
    static ConvexShape cube(float halfSize);
    // What a ray is swept as: the client's world intersect is a segment test, and a cube this small (0.001 yd
    // half-width) is ours. One shape, built once.
    static const ConvexShape& ray();
};

// One plane of a sweep's contact (CMovement_Sweep's C4Plane list): a face of the shape (ConvexShape::faces) that
// touched, outward. `pyramid`: one of the shape's four lower (pyramid) faces.
struct ContactPlane {
    glm::vec3 normal{};
    bool pyramid = false;
    std::uint8_t face = 0; // its index in ConvexShape::faces
};

struct SweepHit {
    static constexpr std::size_t kMaxPlanes = 6; // CMovement_GroundStep's list holds 6

    float distance;         // how far the shape moves before touching (less the skin), >= 0
    glm::vec3 normal;       // the contact's separating direction, pointing back against the motion
    std::uint32_t triangle; // index into the triangles swept against
    // The shape's faces facing the motion that touch within the skin of the earliest contact, earliest first, as the
    // client lists them; only for a shape with faces.
    std::array<ContactPlane, kMaxPlanes> planes{};
    std::uint8_t planeCount = 0;
};

// orig: FUN_0075DE80 (docs/re/collision.md "Riding an edge"). When every contact plane of `hit` is a pyramid face (one
// to four of them): the face the shape rides the edge with, outward - one face as it is, two faces' sum normalised as
// for two perpendicular faces (0x00A37F5C), of three the one alone on its axis, four none (zero). nullopt otherwise.
std::optional<glm::vec3> pyramidContactNormal(const SweepHit& hit);

// orig: CMovement_FallSlide @ 0x0075E9C0. The horizontal offset a fall adds after a contact at `moved` of a move
// `length` long: out of the contact by the penetration the rest of the move would make, plus 0.001 yard (0x009E1134).
// `dir` is the move's unit direction and `from` its start, both in the triangles' coordinates; z is deliberately
// untouched. The normal is the contact face's nearest edge (FUN_0075DB00) on a walkable face or ceiling. On a steep
// face FUN_0075E760 negates a single pyramid plane, crosses two non-pyramid planes, or falls back to the contact
// normal.
// With `origin` (the triangles' world origin), the edge normal is worked in the client's world floats.
glm::vec3 fallSlide(const SweepHit& hit, std::span<const CollisionTriangle> triangles, const ConvexShape& shape,
                    const glm::vec3& dir, float moved, float length, const glm::vec3& from,
                    const glm::dvec3* origin = nullptr);

// Moves `shape` from `from` along unit vector `direction` for up to `length` and returns the first contact.
// A shape with faces (ConvexShape::unit) is swept as the client's CMovement_Sweep 0x0075F9D0 does: each face facing
// the motion on its own, the earliest face's distance, the faces within the skin of it as the contact planes, and the
// client's triangle (see sweepFaces in collision.cpp). `origin`: what the triangles and `from` are relative to; the
// client sweeps in absolute world floats, and its skin-sized decisions (1/720 yard) depend on that rounding, so the
// player passes its position. A shape without faces (cube, ray) is swept by separating axes: a shape resting a hair
// inside a triangle touches it at once; triangles it is deeper inside at the start are ignored.
std::optional<SweepHit> sweep(const ConvexShape& shape, const glm::vec3& from, const glm::vec3& direction, float length,
                              std::span<const CollisionTriangle> triangles);
std::optional<SweepHit> sweep(const ConvexShape& shape, const glm::vec3& from, const glm::vec3& direction, float length,
                              std::span<const CollisionTriangle> triangles, const glm::dvec3& origin);

inline bool walkable(const CollisionTriangle& t) { return t.normal.z >= kWalkableNormalZ; }

// The ground up vector CMovement_SetGroundUpFromCollision writes (0x0075EE60, through the cached-polygon average
// 0x0075EC10): with the triangles' origin at the mover's feet, keep each triangle whose intersection with the box
// x/y in [-radius, radius], z in [0, height] survives clipping by all six planes (FUN_0075B710, as the sweep clips:
// docs/re/collision.md), then normalize the mean of their normals. Slopes with normal.z <= sin(1°) are skipped. The
// result is (0, 0, 1) when none survive.
[[nodiscard]] glm::vec3 clippedGroundNormal(std::span<const CollisionTriangle> triangles, float radius, float height);

// The camera's near-plane rectangle as the client's frustum test projects it: `fov` is the camera's
// diagonal field of view, which the projection turns into a vertical one as fov / sqrt(1 + aspect^2)
// (0x006BFE00, then 0x006BF370 builds the matrix; docs/re/camera.md).
struct CameraNearPlane {
    float distance;   // the near clip, in front of the eye
    float halfWidth;  // along the eye's right
    float halfHeight; // along the eye's up
};
[[nodiscard]] CameraNearPlane cameraNearPlane(float nearClip, float fov, float aspect);

// One set of triangles for the frustum test, with the scale of its rectangle: the client tests the
// liquids at 1.0 and the world at 1.75 (Camera_FrustumTriangles @ 0x006057B0, twice).
struct FrustumPass {
    float scale;
    std::span<const CollisionTriangle> triangles;
};

// orig: Camera_FrustumPullIn @ 0x006059E0 (docs/re/camera.md). After the camera's ray, the client
// looks from the camera toward the pivot, extrudes the near-plane rectangle (scaled by each pass's
// scale about its centre) from the near plane to the pivot, clips the pass's triangles to that box
// and moves the camera in by the deepest clipped point's fraction of the box, over all passes:
// whatever the ray passed beside then lies in front of the near plane. Returns the new distance (0
// when it is within the near clip), and whether any triangle reached into the box (the client's
// return value: its callers move the camera onto the view again only then).
struct FrustumResult {
    float distance;
    bool touched;
};
[[nodiscard]] FrustumResult frustumPullIn(const glm::vec3& camera, const glm::vec3& pivot, float distance,
                                          const CameraNearPlane& near, std::span<const FrustumPass> passes);

} // namespace ow::world
