// With OW_TRACE_TRAJECTORY set, logs the missile-trajectory form of a cast (T-0260, docs/re/spell-rules.md "The
// missile trajectory"): every Spell_C_WatermarkTrajectory (0x007FE520) call with its counter (0x00D3F4EC) and the
// raw bits of the pitch, speed, source and destination before and after, and every trajectory solve (0x006FCD60)
// with the caster's position and facing and what it found. Enough to check ow::net::watermarkTrajectory bit for bit
// and to replay the solve.

#include "hooks.hpp"
#include "log.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace owhook {
namespace {

std::uint32_t bits(const float* f) {
    std::uint32_t u = 0;
    std::memcpy(&u, f, 4);
    return u;
}

// void __cdecl Spell_C_WatermarkTrajectory(float* pitch, float* speed, C3Vector* source, C3Vector* dest)
using WatermarkFn = void(__cdecl*)(float* pitch, float* speed, float* source, float* dest);
WatermarkFn s_watermark = nullptr;

void __cdecl watermark(float* pitch, float* speed, float* source, float* dest) {
    std::uint32_t counter = 0;
    std::memcpy(&counter, reinterpret_cast<const void*>(0x00D3F4EC), 4);
    const auto line = [&] {
        return std::format("{:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x} {:08x}", bits(pitch), bits(speed),
                           bits(source), bits(source + 1), bits(source + 2), bits(dest), bits(dest + 1),
                           bits(dest + 2));
    };
    const auto before = line();
    s_watermark(pitch, speed, source, dest);
    log::print("wmark counter={:08x} in {} out {}", counter, before, line());
}

// int __thiscall solve(CGUnit_C* caster, SpellRec* spell, float* pitch, float* speed, C3Vector* source,
//                      C3Vector* dest, float* time, C3Vector* points, int* count, int noRandom) (0x006FCD60)
using SolveFn = int(__fastcall*)(void* self, void* edx, void* spell, float* pitch, float* speed, float* source,
                                 float* dest, float* time, void* points, int* count, int noRandom);
SolveFn s_solve = nullptr;

int __fastcall solve(void* self, void* edx, void* spell, float* pitch, float* speed, float* source, float* dest,
                     float* time, void* points, int* count, int noRandom) {
    const int r = s_solve(self, edx, spell, pitch, speed, source, dest, time, points, count, noRandom);
    // The unit's CMovement (+0xD8): position +0x10, facing +0x20 (CGUnit_C vtable +0x34, 0x006E6F40).
    float pos[4]{};
    void* movement = nullptr;
    std::memcpy(&movement, static_cast<const std::uint8_t*>(self) + 0xD8, 4);
    if (movement != nullptr) {
        std::memcpy(pos, static_cast<const std::uint8_t*>(movement) + 0x10, 12);
        std::memcpy(pos + 3, static_cast<const std::uint8_t*>(movement) + 0x20, 4);
    }
    std::uint32_t spellId = 0;
    std::memcpy(&spellId, spell, 4);
    log::print("tsolve r={} spell={} norand={} at {:.4f} {:.4f} {:.4f} o={:.4f} -> pitch {:.6f} speed {:.6f} src "
               "{:.4f} {:.4f} {:.4f} dst {:.4f} {:.4f} {:.4f} t {:.4f}",
               r, spellId, noRandom, pos[0], pos[1], pos[2], pos[3], *pitch, *speed, source[0], source[1], source[2],
               dest[0], dest[1], dest[2], *time);
    return r;
}

} // namespace

bool installTrajectoryHooks() {
    if (std::getenv("OW_TRACE_TRAJECTORY") == nullptr) return true;
    return hooks::attach("Spell_C_WatermarkTrajectory", 0x007FE520, &watermark, &s_watermark) &&
           hooks::attach("Spell_C_SolveTrajectory", 0x006FCD60, &solve, &s_solve);
}

} // namespace owhook
