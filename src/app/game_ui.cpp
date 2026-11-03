/// @file game_ui.cpp

#include "ow/app/game_ui.hpp"
#include "ow/app/ui_input.hpp"
#include "ow/core/log.hpp"
#include "ow/gx/device.hpp"
#include "ow/gx/resources.hpp"
#include "ow/net/char_enum.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>

#include <utility>

namespace ow::app {

namespace {

constexpr float kUiHeight = 768.0f; // the client's UI is 768 units high at any window size

} // namespace

std::expected<std::unique_ptr<GameUi>, std::string> GameUi::create(SDL_Window* window, const gx::Device& device,
                                                                   vk::Format colorFormat, const vfs::FileSystem& fs,
                                                                   const net::CharacterInfo& character) {
    int pixelWidth = 0;
    int pixelHeight = 0;
    SDL_GetWindowSizeInPixels(window, &pixelWidth, &pixelHeight);
    if (pixelWidth <= 0 || pixelHeight <= 0) {
        return std::unexpected("game ui: the window has no size");
    }
    auto draw = ui::Draw2d::create(device, colorFormat);
    if (!draw) {
        return std::unexpected(draw.error());
    }
    const auto height = static_cast<float>(pixelHeight);
    auto interface = ui::Interface::create(fs, {
                                                   .game = true,
                                                   .screenWidth = kUiHeight * static_cast<float>(pixelWidth) / height,
                                                   .screenHeight = kUiHeight,
                                                   .pixelHeight = height,
                                               });
    if (!interface) {
        return std::unexpected(interface.error());
    }
    // "player" answers with the character we entered the world with until its object exists (T-0327).
    auto& selected = (*interface)->script().environment.character;
    selected.name = character.name;
    selected.race = character.race;
    selected.classId = character.cls;
    selected.sex = character.gender;
    selected.level = character.level;
    ui::LoadLog loadLog;
    if (!(*interface)->load("Interface\\FrameXML\\FrameXML.toc", loadLog)) {
        return std::unexpected("game ui: cannot load Interface\\FrameXML\\FrameXML.toc");
    }
    if (loadLog.problemCount() != 0) {
        log::warn("game ui: {} problem(s) loading FrameXML (FrameXML.log):\n{}", loadLog.problemCount(),
                  loadLog.text());
    }
    auto gameUi = std::make_unique<GameUi>(Token{}, window, device, fs, std::move(*draw), std::move(*interface));
    gameUi->m_ui->enterWorld();
    // Every font the font strings ask for, then the atlas once (Draw2d builds it a single time).
    if (auto fonts = gameUi->m_renderer.prepareFonts(gameUi->m_ui->registry(), gameUi->m_ui->pixelsPerUnit()); !fonts) {
        return std::unexpected(fonts.error());
    }
    gx::Uploader uploader(device);
    if (auto built = gameUi->m_draw->build(uploader); !built) {
        return std::unexpected(built.error());
    }
    log::info("game ui: {} frames, {} to draw", gameUi->m_ui->registry().frames().size(),
              gameUi->m_ui->layout().items().size());
    return gameUi;
}

GameUi::GameUi(Token /*token*/, SDL_Window* window, const gx::Device& device, const vfs::FileSystem& fs,
               std::unique_ptr<ui::Draw2d> draw, std::unique_ptr<ui::Interface> ui)
    : m_window(window), m_device(&device), m_draw(std::move(draw)), m_images(device, fs, *m_draw), m_ui(std::move(ui)),
      m_renderer(*m_draw, m_ui->fonts(), m_ui->reader(), [this](std::string_view path) { return m_images.get(path); }),
      m_screen(m_ui->screen()), m_input(m_ui->script(), m_screen) {}

GameUi::~GameUi() {
    if (m_textInput) {
        SDL_StopTextInput(m_window);
    }
    if (m_draw) {
        m_draw->release(*m_device);
    }
}

// The client's CSimpleTop hands each event to the frames registered for its kind, top strata first, until
// one takes it (key down 0x004943C0, key up 0x00494490, mouse motion 0x004945A0); WorldFrame registers for
// keys, the mouse and the wheel at strata WORLD (CGWorldFrame 0x004FABD0: EnableEvent 1, 2, 3), the lowest,
// so it gets what nothing above took. A key's release goes to whoever took its press (CSimpleTop + 0x80, a
// frame per key). While the world holds a button (the camera drag) the frames get no motion (the capture
// flag, CSimpleTop + 0xD0C).
bool GameUi::handle(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_MOUSE_MOTION: return m_worldButtons == 0 && feedUi(m_input, m_window, m_screen, event);
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        const SDL_MouseButtonFlags mask = SDL_BUTTON_MASK(event.button.button);
        if (m_worldButtons == 0 && feedUi(m_input, m_window, m_screen, event)) {
            m_uiButtons |= mask;
            return true;
        }
        m_worldButtons |= mask;
        return false;
    }
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        const SDL_MouseButtonFlags mask = SDL_BUTTON_MASK(event.button.button);
        if ((m_uiButtons & mask) != 0) {
            m_uiButtons &= ~mask;
            feedUi(m_input, m_window, m_screen, event);
            return true;
        }
        m_worldButtons &= ~mask;
        return false;
    }
    case SDL_EVENT_KEY_DOWN:
        if (event.key.repeat && m_uiKeys.test(event.key.scancode)) {
            feedUi(m_input, m_window, m_screen, event); // a held key's repeat stays with the frame
            return true;
        }
        if (feedUi(m_input, m_window, m_screen, event)) {
            m_uiKeys.set(event.key.scancode);
            return true;
        }
        return false;
    case SDL_EVENT_KEY_UP:
        if (m_uiKeys.test(event.key.scancode)) {
            m_uiKeys.reset(event.key.scancode);
            feedUi(m_input, m_window, m_screen, event);
            return true;
        }
        return false;
    case SDL_EVENT_TEXT_INPUT: return feedUi(m_input, m_window, m_screen, event);
    default: return false; // the wheel too: no frame takes it yet (OnMouseWheel)
    }
}

bool GameUi::holdsKey(std::size_t key) const {
    return m_ui->script().focus != nullptr || (key < m_uiKeys.size() && m_uiKeys.test(key));
}

void GameUi::update(float elapsed) {
    m_ui->script().update(elapsed);
    m_input.update(elapsed);
    // Text only while an edit box has the focus, so the movement keys are never an input method's.
    const bool wantText = m_ui->script().focus != nullptr;
    if (wantText != m_textInput) {
        m_textInput = wantText;
        if (wantText) {
            SDL_StartTextInput(m_window);
        } else {
            SDL_StopTextInput(m_window);
        }
    }
    const auto errors = m_ui->vm().errors();
    for (; m_errorsLogged < errors.size(); ++m_errorsLogged) {
        log::warn("game ui: lua: {}", errors[m_errorsLogged]);
    }
}

void GameUi::draw(const gx::FrameContext& frame) {
    const ui::DrawList& list = m_ui->layout(m_input.hovered());
    m_draw->begin(frame);
    m_renderer.draw(list, m_ui->screen(), m_ui->pixelsPerUnit());
    m_draw->end();
}

} // namespace ow::app
