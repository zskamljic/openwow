/// @file ui_input.cpp

#include "ow/app/ui_input.hpp"

#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/gx/resources.hpp"
#include "ow/ui/draw2d.hpp"
#include "ow/ui/frame_script.hpp"
#include "ow/ui/glue_renderer.hpp"
#include "ow/ui/interface.hpp"

#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_video.h>

#include <array>
#include <charconv>
#include <format>
#include <memory>
#include <string>
#include <utility>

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
    // The macro's modifier condition reads the key state even when the frame does not take the event.
    if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) {
        input.setModifiers({
            .shift = (event.key.mod & SDL_KMOD_SHIFT) != 0,
            .ctrl = (event.key.mod & SDL_KMOD_CTRL) != 0,
            .alt = (event.key.mod & SDL_KMOD_ALT) != 0,
        });
    }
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

bool scriptedClick(SDL_Window* window, float x, float y, const EventSink& handle, core::FunctionRef<void()> settle) {
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    const float px = x * static_cast<float>(width);
    const float py = y * static_cast<float>(height);
    SDL_Event e{};
    e.motion.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.x = px;
    e.motion.y = py;
    handle(e);
    settle();
    e = SDL_Event{};
    e.button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    e.button.button = SDL_BUTTON_LEFT;
    e.button.down = true;
    e.button.clicks = 1;
    e.button.x = px;
    e.button.y = py;
    const bool took = handle(e);
    e.button.type = SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.down = false;
    handle(e);
    return took;
}

namespace {

// The keycode a script's key name stands for, SDLK_UNKNOWN for none (modifiers already stripped).
SDL_Keycode scriptedKeycode(std::string_view name) {
    if (name.size() == 1) {
        return static_cast<SDL_Keycode>(static_cast<unsigned char>(core::toLowerAscii(name[0])));
    }
    static constexpr std::array<std::pair<std::string_view, SDL_Keycode>, 9> kNamed{
        {
            {"UP", SDLK_UP},
            {"DOWN", SDLK_DOWN},
            {"LEFT", SDLK_LEFT},
            {"RIGHT", SDLK_RIGHT},
            {"ENTER", SDLK_RETURN},
            {"ESCAPE", SDLK_ESCAPE},
            {"TAB", SDLK_TAB},
            {"SPACE", SDLK_SPACE},
            {"BACKSPACE", SDLK_BACKSPACE},
        },
    };
    for (const auto& [n, key] : kNamed) {
        if (name == n) {
            return key;
        }
    }
    if (name.starts_with('F') && name.size() <= 3) {
        int n = 0;
        const auto digits = name.substr(1);
        const char* last = std::to_address(digits.end());
        const auto [end, ec] = std::from_chars(std::to_address(digits.begin()), last, n);
        const bool whole = ec == std::errc{} && end == last;
        return whole && n >= 1 && n <= 12 ? static_cast<SDL_Keycode>(SDLK_F1 + n - 1) : SDLK_UNKNOWN;
    }
    return SDLK_UNKNOWN;
}

} // namespace

bool scriptedKey(std::string_view name, const EventSink& handle) {
    SDL_Keymod mod = SDL_KMOD_NONE;
    for (const auto& [prefix, bit] : {
             std::pair{std::string_view("ALT-"), SDL_KMOD_LALT},
             std::pair{std::string_view("CTRL-"), SDL_KMOD_LCTRL},
             std::pair{std::string_view("SHIFT-"), SDL_KMOD_LSHIFT},
         }) {
        if (name.starts_with(prefix) && name.size() > prefix.size()) {
            mod = static_cast<SDL_Keymod>(mod | bit);
            name.remove_prefix(prefix.size());
        }
    }
    const SDL_Keycode key = scriptedKeycode(name);
    if (key == SDLK_UNKNOWN) {
        return false;
    }
    SDL_Event e{};
    e.key.type = SDL_EVENT_KEY_DOWN;
    e.key.key = key;
    e.key.scancode = SDL_GetScancodeFromKey(key, nullptr);
    e.key.mod = mod;
    e.key.down = true;
    const bool took = handle(e);
    e.key.type = SDL_EVENT_KEY_UP;
    e.key.down = false;
    handle(e);
    return took;
}

bool scriptedText(const std::string& text, const EventSink& handle) {
    SDL_Event e{};
    e.text.type = SDL_EVENT_TEXT_INPUT;
    e.text.text = text.c_str();
    return handle(e);
}

void connectClipboard(ui::FrameScript& script) {
    auto& environment = script.environment();
    environment.clipboardText = [] {
        std::string text;
        if (char* raw = SDL_GetClipboardText()) {
            text = raw;
            SDL_free(raw);
        }
        return text;
    };
    environment.setClipboardText = [](std::string_view text) {
        if (!SDL_SetClipboardText(std::string(text).c_str())) {
            log::warn("ui: cannot set the clipboard: {}", SDL_GetError());
        }
    };
}

} // namespace ow::app
