#pragma once
/// @file input_control.hpp
/// The movement keys' state (T-0341): CGInputControl's flag word (g_inputControl 0x00C24954, +4), which the
/// movement functions FrameXML's bindings call (MoveForwardStart, TurnLeftStop, ...; movement_api.cpp) set and
/// clear, and the player controller reads each frame. docs/re/bindings.md.

#include <cstdint>

namespace ow::ui {

class InputControl {
public:
    /// The bits of +4 (orig: the constants the Lua functions at 0x005FBF80..0x005FC5C0 pass).
    static constexpr std::uint32_t kRightButton = 0x1;
    static constexpr std::uint32_t kLeftButton = 0x2;
    static constexpr std::uint32_t kForward = 0x10;
    static constexpr std::uint32_t kBackward = 0x20;
    static constexpr std::uint32_t kStrafeLeft = 0x40;
    static constexpr std::uint32_t kStrafeRight = 0x80;
    static constexpr std::uint32_t kTurnLeft = 0x100;
    static constexpr std::uint32_t kTurnRight = 0x200;
    static constexpr std::uint32_t kPitchUp = 0x400;
    static constexpr std::uint32_t kPitchDown = 0x800;
    static constexpr std::uint32_t kAutoRun = 0x1000;
    static constexpr std::uint32_t kAscend = 0x2000; ///< JumpOrAscendStart: held, it swims up; on land the press jumps
    static constexpr std::uint32_t kDescend = 0x4000;

    /// ORs `flags` in; false (and nothing changes) when one of them is already set. Forward or backward, and both
    /// mouse buttons coming down together, stop the autorun. orig: InputControl_SetFlags @ 0x005FA170 (the
    /// camera, the cursor and the movement updates it starts are the player controller's here).
    bool set(std::uint32_t flags);
    /// Clears `flags`; false (and nothing changes) when none of them is set. orig: 0x005FA450.
    bool clear(std::uint32_t flags);
    [[nodiscard]] bool has(std::uint32_t flag) const noexcept { return (m_flags & flag) != 0; }
    [[nodiscard]] std::uint32_t flags() const noexcept { return m_flags; }

    /// ToggleRun's walk: the client flips the player's movement flag 0x100 (0x0071AE50 -> 0x006ECF10); the player
    /// controller sets that flag from this each frame.
    [[nodiscard]] bool walking() const noexcept { return m_walk; }
    void toggleWalk() noexcept { m_walk = !m_walk; }

private:
    std::uint32_t m_flags = 0;
    bool m_walk = false;
};

} // namespace ow::ui
