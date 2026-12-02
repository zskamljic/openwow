// With OW_TRACE_MOVE set, logs every CMovement_GroundStep (0x007620F0) and CMovement_FallStep (0x007618B0) call
// (docs/re/collision.md): the unit's position (+0x10), movement flags (+0x44: 0x1000 falling, 0x4000000 climbing a
// step) and the climb's start z (+0x88) before and after, and the step's time and length. Every unit the client moves
// goes through them. For comparing the ground step frame by frame (T-0317).

#include "hooks.hpp"
#include "log.hpp"

#include <windows.h>

#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>

namespace owhook {
namespace {

// uint __thiscall CMovement_GroundStep(CMovement* this, int time, uint ms, float length, C3Vector* dir)
using GroundStepFn = unsigned(__fastcall*)(void* self, void* edx, int time, unsigned ms, float length, float* dir);
GroundStepFn s_groundStep = nullptr;

struct State {
    float x, y, z;
    std::uint32_t flags;
    float climbStart;
};

State read(const void* self) {
    const auto* b = static_cast<const std::uint8_t*>(self);
    State s{};
    std::memcpy(&s.x, b + 0x10, 4);
    std::memcpy(&s.y, b + 0x14, 4);
    std::memcpy(&s.z, b + 0x18, 4);
    std::memcpy(&s.flags, b + 0x44, 4);
    std::memcpy(&s.climbStart, b + 0x88, 4);
    return s;
}

const void* s_tracedFall =
    nullptr; // the CMovement whose traced Fall/GroundStep is running, while OW_TRACE_SWEEP is set

struct Point2 {
    float x, y;
    float radius = 3.0f;
};

// OW_TRACE_SWEEP's "x y [radius]" (3 yards by default), or nothing when it is unset or does not parse.
std::optional<Point2> tracePoint() {
    const char* text = std::getenv("OW_TRACE_SWEEP");
    if (text == nullptr) return std::nullopt;
    const char* end = text + std::strlen(text);
    Point2 p{};
    auto r = std::from_chars(text, end, p.x);
    if (r.ec != std::errc{} || r.ptr == end) return std::nullopt;
    r = std::from_chars(r.ptr + 1, end, p.y);
    if (r.ec != std::errc{}) return std::nullopt;
    if (r.ptr != end) {
        float radius = 0.0f;
        const auto rr = std::from_chars(r.ptr + 1, end, radius);
        if (rr.ec == std::errc{} && radius > 0.0f) p.radius = radius;
    }
    return p;
}

// Whether a step starting at `a` is traced: within OW_TRACE_SWEEP's radius of its point.
bool traced(const State& a) {
    static const auto s_near = tracePoint();
    return s_near && (a.x - s_near->x) * (a.x - s_near->x) + (a.y - s_near->y) * (a.y - s_near->y) <
                         s_near->radius * s_near->radius;
}

unsigned __fastcall groundStep(void* self, void* edx, int time, unsigned ms, float length, float* dir) {
    const State a = read(self);
    // With OW_TRACE_SWEEP_GROUND, the ground steps near the point trace their sweeps and IsWalkable calls too (T-0553).
    static const bool s_ground = std::getenv("OW_TRACE_SWEEP_GROUND") != nullptr;
    if (s_ground && traced(a)) {
        s_tracedFall = self;
    }
    const unsigned r = s_groundStep(self, edx, time, ms, length, dir);
    s_tracedFall = nullptr;
    const State b = read(self);
    log::print("gstep {} t={} ms={} len={:.4f} dir=({:.3f} {:.3f}) | {:.3f} {:.3f} {:.3f} f={:#x} c={:.3f} -> {:.3f} "
               "{:.3f} {:.3f} f={:#x} c={:.3f}",
               self, time, ms, length, dir ? dir[0] : 0.0f, dir ? dir[1] : 0.0f, a.x, a.y, a.z, a.flags, a.climbStart,
               b.x, b.y, b.z, b.flags, b.climbStart);
    return r;
}

// int __thiscall CMovement_FallStep(CMovement* this, int time, int ms, float length, C3Vector* dir) (0x007618B0)
using FallStepFn = int(__fastcall*)(void* self, void* edx, int time, int ms, float length, float* dir);
FallStepFn s_fallStep = nullptr;

// int __thiscall CMovement_Sweep(CMovement* this, CollisionCache* tris, const C3Vector* dir, float length,
//     uint* triangle, C4Plane* contacts, uint* contactCount, float* distance, const C3Vector* from) (0x0075F9D0)
using SweepFn = int(__fastcall*)(void* self, void* edx, const void* tris, const float* dir, float length,
                                 std::uint32_t* triangle, float* contacts, std::uint32_t* contactCount, float* distance,
                                 const float* from);
SweepFn s_sweep = nullptr;

int __fastcall sweep(void* self, void* edx, const void* tris, const float* dir, float length, std::uint32_t* triangle,
                     float* contacts, std::uint32_t* contactCount, float* distance, const float* from) {
    const int r = s_sweep(self, edx, tris, dir, length, triangle, contacts, contactCount, distance, from);
    if (self != s_tracedFall || dir == nullptr) return r;
    const State a = read(self);
    log::print(
        "sweep {} at {:.4f} {:.4f} {:.4f} dir=({:.5f} {:.5f} {:.5f}) len={:.5f} from=({:.5f} {:.5f} {:.5f}) -> {} "
        "dist={:.5f} tri={} contacts={}",
        self, a.x, a.y, a.z, dir[0], dir[1], dir[2], length, from ? from[0] : 0.0f, from ? from[1] : 0.0f,
        from ? from[2] : 0.0f, r, distance ? *distance : -1.0f, triangle ? *triangle : 0xFFFFFFFFu,
        contactCount ? *contactCount : 0u);
    if (r == 0 || contacts == nullptr || contactCount == nullptr) return r;
    for (std::uint32_t i = 0; i < *contactCount && i < 8; ++i) {
        log::print("  plane {:.5f} {:.5f} {:.5f} {:.5f}", contacts[i * 4], contacts[i * 4 + 1], contacts[i * 4 + 2],
                   contacts[i * 4 + 3]);
    }
    // CollisionCache: +4 count, +8 the 0x34-byte entries (plane, 3 vertices), +0x18 the guid per triangle.
    const auto* c = static_cast<const std::uint8_t*>(tris);
    std::uint32_t count = 0;
    const float* entries = nullptr;
    const std::uint32_t* guids = nullptr;
    std::memcpy(&count, c + 4, 4);
    std::memcpy(&entries, c + 8, 4);
    std::memcpy(&guids, c + 0x18, 4);
    // OW_TRACE_SWEEP_CACHE: every cached triangle as exact hex floats (plane, 3 vertices, guid), and the sweep's own
    // inputs in hex, so a replay can use the client's numbers bit for bit (T-0568).
    static const bool s_cache = std::getenv("OW_TRACE_SWEEP_CACHE") != nullptr;
    if (s_cache && entries != nullptr) {
        log::print("  exact at {:a} {:a} {:a} dir {:a} {:a} {:a} len {:a}", a.x, a.y, a.z, dir[0], dir[1], dir[2],
                   length);
        for (std::uint32_t i = 0; i < count; ++i) {
            const float* e = entries + (i * 13);
            log::print("  cache {} {:a} {:a} {:a} {:a} | {:a} {:a} {:a} | {:a} {:a} {:a} | {:a} {:a} {:a} | {:#x}", i,
                       e[0], e[1], e[2], e[3], e[4], e[5], e[6], e[7], e[8], e[9], e[10], e[11], e[12],
                       guids ? guids[i * 2] : 0u);
        }
    }
    if (triangle != nullptr && *triangle < count && entries != nullptr) {
        const float* e = entries + (*triangle * 13);
        log::print(
            "  tri n=({:.5f} {:.5f} {:.5f} {:.5f}) v=({:.4f} {:.4f} {:.4f}) ({:.4f} {:.4f} {:.4f}) ({:.4f} {:.4f} "
            "{:.4f}) guid={:#x}{:08x} of {}",
            e[0], e[1], e[2], e[3], e[4], e[5], e[6], e[7], e[8], e[9], e[10], e[11], e[12],
            guids ? guids[*triangle * 2 + 1] : 0u, guids ? guids[*triangle * 2] : 0u, count);
    }
    return r;
}

// uint __thiscall CMovement_IsWalkable(CMovement* this, uint triangle, int* stoppedClimb) (0x0075D1C0). Inside a traced
// ground step (OW_TRACE_SWEEP_GROUND): the triangle, the result, the stopped-climb flag and the flags around it.
using IsWalkableFn = unsigned(__fastcall*)(void* self, void* edx, std::uint32_t triangle, int* stoppedClimb);
IsWalkableFn s_isWalkable = nullptr;

unsigned __fastcall isWalkable(void* self, void* edx, std::uint32_t triangle, int* stoppedClimb) {
    const State a = read(self);
    const unsigned r = s_isWalkable(self, edx, triangle, stoppedClimb);
    if (self != s_tracedFall) return r;
    const State b = read(self);
    log::print("  walkable {} tri={} -> {} stopped={} at {:a} {:a} {:a} f={:#x} -> {:#x}", self, triangle, r,
               stoppedClimb ? *stoppedClimb : -1, b.x, b.y, b.z, a.flags, b.flags);
    return r;
}

// int Collide_SweepFace(CollisionCache* tris, const C3Vector* dir, const C4Plane* prism, uint count,
//     const C4Plane* shapePlanes, uint face, float* distance, uint* triangle) (0x0075C5A0), cdecl. With
// OW_TRACE_SWEEP_FACES, inside a traced fall: each face's prism and shape planes and its result, as hex (T-0568).
using SweepFaceFn = int(__cdecl*)(const void* tris, const float* dir, const float* prism, std::uint32_t count,
                                  const float* shapePlanes, std::uint32_t face, float* distance,
                                  std::uint32_t* triangle);
SweepFaceFn s_sweepFace = nullptr;

int __cdecl sweepFace(const void* tris, const float* dir, const float* prism, std::uint32_t count,
                      const float* shapePlanes, std::uint32_t face, float* distance, std::uint32_t* triangle) {
    const float before = distance ? *distance : 0.0f;
    const int r = s_sweepFace(tris, dir, prism, count, shapePlanes, face, distance, triangle);
    if (s_tracedFall == nullptr) return r;
    log::print("  face {} r={} dist {:a} -> {:a} tri {}", face, r, before, distance ? *distance : 0.0f,
               triangle ? *triangle : 0u);
    for (std::uint32_t i = 0; i < count && i < 4; ++i) {
        log::print("   prism {:a} {:a} {:a} {:a}", prism[i * 4], prism[i * 4 + 1], prism[i * 4 + 2], prism[i * 4 + 3]);
    }
    log::print("   shape {:a} {:a} {:a} {:a}", shapePlanes[face * 4], shapePlanes[face * 4 + 1],
               shapePlanes[face * 4 + 2], shapePlanes[face * 4 + 3]);
    return r;
}

int __fastcall fallStep(void* self, void* edx, int time, int ms, float length, float* dir) {
    const State a = read(self);
    // Only the steps that start near the point given in OW_TRACE_SWEEP ("x y"), within 3 yards.
    if (traced(a)) {
        s_tracedFall = self;
    }
    std::uint32_t fallTime = 0;
    std::memcpy(&fallTime, static_cast<const std::uint8_t*>(self) + 0x80, 4);
    if (s_tracedFall != nullptr && std::getenv("OW_TRACE_SWEEP_CACHE") != nullptr) {
        // FallStep's inputs and the CMovement fields its motion comes from, exact (T-0568).
        const auto* b = static_cast<const std::uint8_t*>(self);
        const auto at = [&](std::size_t o) {
            float v = 0.0f;
            std::memcpy(&v, b + o, 4);
            return v;
        };
        log::print("  fexact ms={} len {:a} dir {:a} {:a} pos {:a} {:a} {:a} d64 {:a} {:a} {:a} d70 {:a} {:a} spd {:a} "
                   "zs {:a} z84 {:a} s4c {:a} {:a} {:a} t60 {}",
                   ms, length, dir ? dir[0] : 0.0f, dir ? dir[1] : 0.0f, at(0x10), at(0x14), at(0x18), at(0x64),
                   at(0x68), at(0x6c), at(0x70), at(0x74), at(0x8c), at(0xb8), at(0x84), at(0x4c), at(0x50), at(0x54),
                   static_cast<unsigned>(*reinterpret_cast<const std::uint32_t*>(b + 0x60)));
    }
    const int r = s_fallStep(self, edx, time, ms, length, dir);
    s_tracedFall = nullptr;
    const State b = read(self);
    log::print(
        "fstep {} t={} ms={} len={:.4f} fallms={} | {:.3f} {:.3f} {:.3f} f={:#x} -> {:.3f} {:.3f} {:.3f} f={:#x} "
        "used={}",
        self, time, ms, length, fallTime, a.x, a.y, a.z, a.flags, b.x, b.y, b.z, b.flags, r);
    return r;
}

// float* __thiscall CMovement_FallSlide(CMovement* this, float* out, const float* dir, float moved, float length,
// uint triangle, const float* planes, uint planeCount) (0x0075E9C0). Inside a traced fall (OW_TRACE_SWEEP): its inputs
// and the slide it returns, as exact hex floats (T-0600).
using FallSlideFn = float*(__fastcall*)(void* self, void* edx, float* out, const float* dir, float moved, float length,
                                        std::uint32_t triangle, const float* planes, std::uint32_t planeCount);
FallSlideFn s_fallSlide = nullptr;

float* __fastcall fallSlide(void* self, void* edx, float* out, const float* dir, float moved, float length,
                            std::uint32_t triangle, const float* planes, std::uint32_t planeCount) {
    float* r = s_fallSlide(self, edx, out, dir, moved, length, triangle, planes, planeCount);
    if (self != s_tracedFall || dir == nullptr || r == nullptr) return r;
    log::print("  fallslide dir {:a} {:a} {:a} moved {:a} len {:a} tri={} planes={} -> {:a} {:a}", dir[0], dir[1],
               dir[2], moved, length, triangle, planeCount, r[0], r[1]);
    return r;
}

// int __thiscall CMovement_GatherMoveCollision(CMovement* this, float seconds, int ms, float dx, float dy, float dz)
// (0x0075FF90). With OW_TRACE_SWEEP, near the point: the box it queried (0x00CA1660, min then max) and how many
// triangles the cache got (0x00ADBA38), as exact hex floats (T-0600).
using GatherFn = int(__fastcall*)(void* self, void* edx, float seconds, int ms, float dx, float dy, float dz);
GatherFn s_gather = nullptr;

int __fastcall gather(void* self, void* edx, float seconds, int ms, float dx, float dy, float dz) {
    const int r = s_gather(self, edx, seconds, ms, dx, dy, dz);
    const State a = read(self);
    if (!traced(a)) return r;
    const auto* box = reinterpret_cast<const float*>(0x00CA1660);
    const auto count = *reinterpret_cast<const std::uint32_t*>(0x00ADBA38);
    log::print(
        "  gather {} -> {} at {:a} {:a} {:a} d {:a} {:a} {:a} s {:a} box {:a} {:a} {:a} .. {:a} {:a} {:a} count {}",
        self, r, a.x, a.y, a.z, dx, dy, dz, seconds, box[0], box[1], box[2], box[3], box[4], box[5], count);
    return r;
}

} // namespace

bool installMovementHooks() {
    if (std::getenv("OW_TRACE_MOVE") == nullptr) return true;
    return hooks::attach("CMovement_GroundStep", 0x007620F0, &groundStep, &s_groundStep) &&
           hooks::attach("CMovement_FallStep", 0x007618B0, &fallStep, &s_fallStep) &&
           (std::getenv("OW_TRACE_SWEEP") == nullptr ||
            (hooks::attach("CMovement_Sweep", 0x0075F9D0, &sweep, &s_sweep) &&
             hooks::attach("CMovement_FallSlide", 0x0075E9C0, &fallSlide, &s_fallSlide) &&
             hooks::attach("CMovement_GatherMoveCollision", 0x0075FF90, &gather, &s_gather))) &&
           (std::getenv("OW_TRACE_SWEEP_GROUND") == nullptr ||
            hooks::attach("CMovement_IsWalkable", 0x0075D1C0, &isWalkable, &s_isWalkable)) &&
           (std::getenv("OW_TRACE_SWEEP_FACES") == nullptr ||
            hooks::attach("Collide_SweepFace", 0x0075C5A0, &sweepFace, &s_sweepFace));
}

} // namespace owhook
