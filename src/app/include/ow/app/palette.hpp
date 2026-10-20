#pragma once

// The colours the glue screens, the HUD and the action bar share: the client's gold trim and text.

#include <glm/vec4.hpp>

namespace ow::app::palette {

inline constexpr glm::vec4 kBorder{0.42f, 0.36f, 0.20f, 1.0f};
inline constexpr glm::vec4 kGold{1.00f, 0.82f, 0.00f, 1.0f};
inline constexpr glm::vec4 kText{0.94f, 0.92f, 0.84f, 1.0f};

} // namespace ow::app::palette
