#pragma once

// The nine movement speeds of a LIVING object, as named fields.
//
// These are nine consecutive floats in a MovementBlock and in every MSG_MOVE_SET_*_SPEED packet,
// so they were a std::array<float, 9> indexed by bare numbers (`speeds[7]`) in four places, with
// the default values copied into object_manager.hpp, session.hpp and player.hpp. An index like that
// has no type to catch a wrong one, and the copies could drift apart silently.
//
// Field order matches the wire order; kDefaultMoveSpeeds is the client's own set.

#include <array>
#include <cstddef>
#include <cstdint>

namespace ow::net {

struct MoveSpeeds {
    float walk = 0;       // 0
    float run = 0;        // 1
    float runBack = 0;    // 2
    float swim = 0;       // 3
    float swimBack = 0;   // 4
    float flight = 0;     // 5
    float flightBack = 0; // 6
    float turnRate = 0;   // 7
    float pitchRate = 0;  // 8

    // Access by wire position, for the one place that must walk the nine floats in order (reading
    // a MovementBlock). Out of range reads as 0 and out of range writes are dropped: a mutable
    // `float& at()` would have to either dangle or clamp to a neighbour, and clamping to the last
    // field silently corrupts pitchRate. Through member pointers: indexing past `walk` would be undefined
    // behaviour even though the fields sit next to each other (clang-analyzer ArrayBound, T-0251).
    [[nodiscard]] float at(std::size_t index) const noexcept { return index < kCount ? this->*kFields[index] : 0.0f; }
    void setAt(std::size_t index, float value) noexcept {
        if (index >= kCount) return;
        this->*kFields[index] = value;
    }

    static constexpr std::size_t kCount = 9;

private:
    static constexpr std::array<float MoveSpeeds::*, kCount> kFields{
        &MoveSpeeds::walk,       &MoveSpeeds::run,      &MoveSpeeds::runBack,
        &MoveSpeeds::swim,       &MoveSpeeds::swimBack, &MoveSpeeds::flight,
        &MoveSpeeds::flightBack, &MoveSpeeds::turnRate, &MoveSpeeds::pitchRate,
    };
};

// The client's defaults: walk 2.5, run 7.0, runBack 4.5, swim 4.722222, swimBack 2.5, flight 7.0,
// flightBack 4.5, turnRate and pitchRate both pi. The one copy of these in the tree.
inline constexpr MoveSpeeds kDefaultMoveSpeeds{.walk = 2.5f,
                                               .run = 7.0f,
                                               .runBack = 4.5f,
                                               .swim = 4.722222f,
                                               .swimBack = 2.5f,
                                               .flight = 7.0f,
                                               .flightBack = 4.5f,
                                               .turnRate = 3.141594f,
                                               .pitchRate = 3.141594f};

} // namespace ow::net
