#pragma once

// The main loop's frame clock: the wall clock, or (with --frame-ms) a synthetic one that advances
// exactly N ms per frame, so captured frames are reproducible run to run (T-0102) - the idle
// animation and the particles seed off frame time, and the wall clock made them differ between
// otherwise same runs. Moved out of main.cpp's anonymous namespace so both modes are tested.

#include <chrono>

namespace ow::app {

struct Frame {
    float t = 0.0f;  // seconds since start
    float dt = 0.0f; // seconds since the last frame
};

class FrameClock {
public:
    // `frameMs` 0: the wall clock; above 0: exactly that many ms per frame.
    FrameClock(float frameMs, std::chrono::steady_clock::time_point start)
        : m_frameMs(frameMs), m_start(start), m_last(start) {}

    [[nodiscard]] Frame next(std::chrono::steady_clock::time_point now) {
        const float dt = m_frameMs > 0.0f ? m_frameMs / 1000.0f : std::chrono::duration<float>(now - m_last).count();
        m_pinned += dt;
        m_last = now;
        return {m_frameMs > 0.0f ? m_pinned : std::chrono::duration<float>(now - m_start).count(), dt};
    }

private:
    float m_frameMs; // ms per frame; 0: the wall clock
    std::chrono::steady_clock::time_point m_start, m_last;
    float m_pinned = 0.0f; // seconds the synthetic clock has run for
};

} // namespace ow::app
