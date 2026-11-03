#pragma once
// The window's SDL events into the frames (ow::ui::InputRouter, the client's CSimpleTop), shared by the glue
// screens (glue_screen.hpp) and the game UI (game_ui.hpp): the mouse in UI units, the buttons and the keys by
// the client's names.

#include "ow/ui/input.hpp"

#include <SDL3/SDL_keycode.h>

#include <cstdint>
#include <optional>
#include <string>

struct SDL_Window;
union SDL_Event; // NOLINT(readability-identifier-naming) SDL's type

namespace ow::app {

// The client's name for a key (its key name table, 0x00ACDF30: "ENTER", "ESCAPE", "A", "F1", ...), or empty
// for a key the frames never see.
[[nodiscard]] std::string uiKeyName(SDL_Keycode key);
[[nodiscard]] std::optional<ui::MouseButton> uiMouseButton(std::uint8_t button);

// One event into `input` (`screen` is its size in UI units, `window` the one the event came from). True when a
// frame took it: the mouse's frame for motion and presses, the edit box or keyboard frame for keys and text.
// A release goes to the frames either way (the pressed frame gets its OnMouseUp) and counts as taken when a
// frame is under the mouse.
bool feedUi(ui::InputRouter& input, SDL_Window* window, const ui::Screen& screen, const SDL_Event& event);

} // namespace ow::app
