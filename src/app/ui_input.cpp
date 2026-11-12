/// @file ui_input.cpp

#include "ow/app/ui_input.hpp"

#include "ow/core/log.hpp"
#include "ow/gx/resources.hpp"
#include "ow/ui/draw2d.hpp"
#include "ow/ui/glue_renderer.hpp"
#include "ow/ui/interface.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_video.h>

#include <array>
#include <format>

namespace ow::app {

std::string uiKeyName(SDL_Keycode key) {
    struct Named {
        SDL_Keycode key;
        const char* name;
    };
    static constexpr std::array kNamed{
        Named{.key = SDLK_RETURN, .name = "ENTER"},
        Named{.key = SDLK_KP_ENTER, .name = "ENTER"},
        Named{.key = SDLK_ESCAPE, .name = "ESCAPE"},
        Named{.key = SDLK_TAB, .name = "TAB"},
        Named{.key = SDLK_BACKSPACE, .name = "BACKSPACE"},
        Named{.key = SDLK_DELETE, .name = "DELETE"},
        Named{.key = SDLK_INSERT, .name = "INSERT"},
        Named{.key = SDLK_LEFT, .name = "LEFT"},
        Named{.key = SDLK_RIGHT, .name = "RIGHT"},
        Named{.key = SDLK_UP, .name = "UP"},
        Named{.key = SDLK_DOWN, .name = "DOWN"},
        Named{.key = SDLK_HOME, .name = "HOME"},
        Named{.key = SDLK_END, .name = "END"},
        Named{.key = SDLK_PAGEUP, .name = "PAGEUP"},
        Named{.key = SDLK_PAGEDOWN, .name = "PAGEDOWN"},
        Named{.key = SDLK_SPACE, .name = "SPACE"},
        Named{.key = SDLK_PRINTSCREEN, .name = "PRINTSCREEN"},
    };
    for (const Named& named : kNamed) {
        if (named.key == key) {
            return named.name;
        }
    }
    if (key >= SDLK_A && key <= SDLK_Z) {
        return {1, static_cast<char>('A' + (key - SDLK_A))};
    }
    if (key >= SDLK_0 && key <= SDLK_9) {
        return {1, static_cast<char>('0' + (key - SDLK_0))};
    }
    if (key >= SDLK_F1 && key <= SDLK_F12) {
        return std::format("F{}", key - SDLK_F1 + 1);
    }
    return {};
}

std::optional<ui::MouseButton> uiMouseButton(std::uint8_t button) {
    switch (button) {
    case SDL_BUTTON_LEFT: return ui::MouseButton::Left;
    case SDL_BUTTON_RIGHT: return ui::MouseButton::Right;
    case SDL_BUTTON_MIDDLE: return ui::MouseButton::Middle;
    case SDL_BUTTON_X1: return ui::MouseButton::Button4;
    case SDL_BUTTON_X2: return ui::MouseButton::Button5;
    default: return std::nullopt;
    }
}

bool feedUi(ui::InputRouter& input, SDL_Window* window, const ui::Screen& screen, const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_MOUSE_MOTION: {
        // Window coordinates, y down, into UI units, y up.
        int width = 0;
        int height = 0;
        SDL_GetWindowSize(window, &width, &height);
        if (width > 0 && height > 0) {
            input.mouseMove(event.motion.x / static_cast<float>(width) * screen.width,
                            screen.height - (event.motion.y / static_cast<float>(height) * screen.height));
        }
        return input.hovered() != nullptr;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (const auto button = uiMouseButton(event.button.button)) {
            return input.mouseDown(*button);
        }
        return false;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (const auto button = uiMouseButton(event.button.button)) {
            return input.mouseUp(*button, event.button.clicks == 2);
        }
        return input.hovered() != nullptr;
    case SDL_EVENT_KEY_DOWN:
        if (const std::string key = uiKeyName(event.key.key); !key.empty()) {
            return input.keyDown(key, {
                                          .shift = (event.key.mod & SDL_KMOD_SHIFT) != 0,
                                          .ctrl = (event.key.mod & SDL_KMOD_CTRL) != 0,
                                          .alt = (event.key.mod & SDL_KMOD_ALT) != 0,
                                      });
        }
        return false;
    case SDL_EVENT_KEY_UP:
        if (const std::string key = uiKeyName(event.key.key); !key.empty()) {
            return input.keyUp(key);
        }
        return false;
    case SDL_EVENT_TEXT_INPUT: return input.text(event.text.text);
    default: return false;
    }
}

std::expected<void, std::string> followWindowSize(UiPixels pixels, UiPixels& last, ui::Interface& ui,
                                                  ui::GlueRenderer& renderer, ui::Draw2d& draw,
                                                  const gx::Device& device, ui::Screen& screen) {
    if (pixels.width == 0 || pixels.height == 0 || (pixels.width == last.width && pixels.height == last.height)) {
        return {};
    }
    last = pixels;
    constexpr float kUiHeight = 768.0f; // the client's UI is 768 units high at any window size
    const auto height = static_cast<float>(pixels.height);
    ui.resize(kUiHeight * static_cast<float>(pixels.width) / height, height);
    screen = ui.screen();
    if (auto cleared = renderer.clearFonts(); !cleared) {
        return cleared;
    }
    if (auto fonts = renderer.prepareFonts(ui.registry(), ui.pixelsPerUnit()); !fonts) {
        return fonts;
    }
    gx::Uploader uploader(device);
    if (auto built = draw.build(uploader); !built) {
        return built;
    }
    log::debug("ui: the window is {}x{} pixels, the screen {:.1f}x{:.0f} units", pixels.width, pixels.height,
               screen.width, screen.height);
    return {};
}

} // namespace ow::app
