#pragma once

// The unit nameplate colour for a unit's reaction to us (T-0174: moved out of hud.cpp's anonymous
// namespace so tests/reaction_test.cpp can check each reaction without a device).

#include "ow/app/targeting.hpp"

#include <glm/vec4.hpp>

namespace ow::app {

// `player` picks the friendlier blue over the green for a friendly player character.
[[nodiscard]] glm::vec4 reactionColor(int reaction, bool player);

} // namespace ow::app
