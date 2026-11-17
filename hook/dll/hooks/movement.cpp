// With OW_TRACE_MOVE set, logs every CMovement_GroundStep (0x007620F0) and CMovement_FallStep (0x007618B0) call
// (docs/re/collision.md): the unit's position (+0x10), movement flags (+0x44: 0x1000 falling, 0x4000000 climbing a
// step) and the climb's start z (+0x88) before and after, and the step's time and length. Every unit the client moves
// goes through them. For comparing the ground step frame by frame (T-0317).

#include "hooks.hpp"
#include "log.hpp"

#include <windows.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>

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

unsigned __fastcall groundStep(void* self, void* edx, int time, unsigned ms, float length, float* dir) {
    const State a = read(self);
    const unsigned r = s_groundStep(self, edx, time, ms, length, dir);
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

int __fastcall fallStep(void* self, void* edx, int time, int ms, float length, float* dir) {
    const State a = read(self);
    std::uint32_t fallTime = 0;
    std::memcpy(&fallTime, static_cast<const std::uint8_t*>(self) + 0x80, 4);
    const int r = s_fallStep(self, edx, time, ms, length, dir);
    const State b = read(self);
    log::print(
        "fstep {} t={} ms={} len={:.4f} fallms={} | {:.3f} {:.3f} {:.3f} f={:#x} -> {:.3f} {:.3f} {:.3f} f={:#x} "
        "used={}",
        self, time, ms, length, fallTime, a.x, a.y, a.z, a.flags, b.x, b.y, b.z, b.flags, r);
    return r;
}

} // namespace

bool installMovementHooks() {
    if (std::getenv("OW_TRACE_MOVE") == nullptr) return true;
    return hooks::attach("CMovement_GroundStep", 0x007620F0, &groundStep, &s_groundStep) &&
           hooks::attach("CMovement_FallStep", 0x007618B0, &fallStep, &s_fallStep);
}

} // namespace owhook
