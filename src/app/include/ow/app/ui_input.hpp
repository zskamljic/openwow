#pragma once
// The window's SDL events into the frames (ow::ui::InputRouter, the client's CSimpleTop), shared by the glue
// screens (glue_screen.hpp) and the game UI (game_ui.hpp): the mouse in UI units, the buttons and the keys by
// the client's names; and the window's size (followWindowSize).

#include "ow/core/function_ref.hpp"
#include "ow/ui/input.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keycode.h>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

struct SDL_Window;
union SDL_Event; // NOLINT(readability-identifier-naming) SDL's type

namespace ow::gx {
class Device;
}
namespace ow::ui {
class Draw2d;
class FrameScript;
class GlueRenderer;
class Interface;
} // namespace ow::ui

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

// The pixels a UI is laid out for.
struct UiPixels {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

// Follows a resized window, once a frame before the layout: when the frame's `pixels` differ from `last`, the UI
// gets its new screen (768 units high, as wide as the window's aspect; Interface::resize), `screen` (what the
// input router reads) follows, and the fonts are rasterised again at the new pixel height into a new atlas
// (GlueRenderer::clearFonts, prepareFonts, Draw2d::build). A window with no pixels (minimised) changes nothing.
// orig: CSimpleTop's resize handler 0x004955E0 (the fonts, 0x006BE020; then the UI's own step at CSimpleTop+0x1240).
std::expected<void, std::string> followWindowSize(UiPixels pixels, UiPixels& last, ui::Interface& ui,
                                                  ui::GlueRenderer& renderer, ui::Draw2d& draw,
                                                  const gx::Device& device, ui::Screen& screen);

// A test script's input (test_script.hpp) as the SDL events the mouse and keyboard would make, handed to `handle`
// (GameUi's or GlueScreen's): the same path a real event takes.
using EventSink = std::function<bool(const SDL_Event&)>;
// A left click at fractions (0..1) of the window: the motion, `settle` (the hover follows it, as a frame in between
// would), the press and the release. Whether a frame took the press.
bool scriptedClick(SDL_Window* window, float x, float y, const EventSink& handle, core::FunctionRef<void()> settle);
// A key pressed and released by its binding name ("1", "SHIFT-2", "CTRL-F1", "TAB", "ENTER", "ESCAPE", "UP", ...).
// False for a name it does not know, or when nothing took it.
bool scriptedKey(std::string_view name, const EventSink& handle);
// Text typed as SDL's text input delivers it. Whether something took it.
bool scriptedText(const std::string& text, const EventSink& handle);

// The system clipboard behind the edit boxes' Ctrl-C/X/V (SDL's), for the script's environment (T-0395).
void connectClipboard(ui::FrameScript& script);

} // namespace ow::app
