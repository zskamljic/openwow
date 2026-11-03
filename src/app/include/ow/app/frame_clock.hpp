#pragma once

// The main loop's frame clock: the wall clock, or (with --frame-ms) a synthetic one that advances
// exactly N ms per frame, so captured frames are reproducible run to run (T-0102) - the idle
// animation and the particles seed off frame time, and the wall clock made them differ between
// otherwise same runs. Moved out of main.cpp's anonymous namespace so both modes are tested.

#include <algorithm>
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
        return {.t = m_frameMs > 0.0f ? m_pinned : std::chrono::duration<float>(now - m_start).count(), .dt = dt};
    }

private:
    float m_frameMs; // ms per frame; 0: the wall clock
    std::chrono::steady_clock::time_point m_start, m_last;
    float m_pinned = 0.0f; // seconds the synthetic clock has run for
};

// The original's frame rate cap (CVars maxFPS, default 200, and maxFPSBk, default 30, for a window in the
// background): after each frame it sleeps until 1000 / cap ms after it last woke.
// orig: GxDevice_LimitFrameRate @ 0x006836D0 (see docs/re/frame-rate.md)
class FrameLimiter {
public:
    static constexpr unsigned kMaxFps = 200; // the CVars' defaults
    static constexpr unsigned kMaxFpsBk = 30;

    // The cap for a frame: maxFPS, or maxFPSBk in the background when that is lower; a CVar at 0 caps
    // nothing, and 0 comes back when neither does. A cap below 8 reads as 8.
    [[nodiscard]] static unsigned cap(unsigned maxFps, unsigned maxFpsBk, bool background) {
        unsigned fps = maxFps;
        if (background && maxFpsBk != 0 && (fps == 0 || maxFpsBk <= fps)) {
            fps = maxFpsBk;
        }
        return fps == 0 ? 0 : std::max(fps, 8u);
    }

    // When the frame after the one that ended at `now` may start, at most `fps` a second (0: right away).
    // The caller sleeps until then. A wait of a second or more (the clock jumped) is not waited for.
    [[nodiscard]] std::chrono::steady_clock::time_point next(std::chrono::steady_clock::time_point now, unsigned fps) {
        auto wake = now;
        if (m_next > now && m_next - now < std::chrono::seconds(1)) {
            wake = m_next;
        }
        m_next = fps == 0 ? wake : wake + std::chrono::milliseconds(1000 / fps);
        return wake;
    }

private:
    std::chrono::steady_clock::time_point m_next;
};

} // namespace ow::app
