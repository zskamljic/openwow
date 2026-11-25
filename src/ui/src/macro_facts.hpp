#pragma once
/// @file macro_facts.hpp
/// The facts behind [conditions] (the functions in the table 0x00AD1560), shared by the macro resolver and
/// Script_SecureCmdOptionParse (0x00564AE0). Internal to ow_ui.

#include "ow/ui/game_world.hpp"
#include "ow/ui/macro_resolve.hpp"

namespace ow::ui {

class FrameScript;

/// The condition functions' answers, or nullopt where our world does not model the client's source yet.
[[nodiscard]] macro::ConditionFacts macroFacts(const FrameScript& script, const GameWorld* world);

} // namespace ow::ui
