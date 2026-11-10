#include "ow/ui/input_control.hpp"

namespace ow::ui {

namespace {
constexpr std::uint32_t kBothButtons = InputControl::kRightButton | InputControl::kLeftButton;
}

// orig: InputControl_SetFlags @ 0x005FA170. Its returns and the two autorun clears (flags & 0x30, then both
// buttons newly down: & ~0x1000); the rest of it starts the camera, the cursor and the movement, which the player
// controller does from these flags.
bool InputControl::set(std::uint32_t flags) {
    if ((m_flags & flags) != 0) {
        return false;
    }
    const bool bothBefore = (m_flags & kBothButtons) == kBothButtons;
    m_flags |= flags;
    if ((flags & (kForward | kBackward)) != 0) {
        m_flags &= ~kAutoRun;
    }
    if (!bothBefore && (m_flags & kBothButtons) == kBothButtons) {
        m_flags &= ~kAutoRun;
    }
    return true;
}

// orig: 0x005FA450, the same updates the other way.
bool InputControl::clear(std::uint32_t flags) {
    if ((m_flags & flags) == 0) {
        return false;
    }
    m_flags &= ~flags;
    return true;
}

} // namespace ow::ui
