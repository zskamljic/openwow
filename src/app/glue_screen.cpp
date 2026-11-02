/// @file glue_screen.cpp

#include "ow/app/glue_screen.hpp"
#include "ow/core/log.hpp"
#include "ow/gx/device.hpp"
#include "ow/gx/resources.hpp"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <thread>
#include <utility>

namespace ow::app {

namespace {

constexpr float kUiHeight = 768.0f; // the client's UI is 768 units high at any window size

// The client's name for a key (its key name table, 0x00ACDF30: "ENTER", "ESCAPE", "A", "F1", ...), or empty
// for a key the frames never see.
std::string keyName(SDL_Keycode key) {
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

std::optional<ui::MouseButton> mouseButton(std::uint8_t button) {
    switch (button) {
    case SDL_BUTTON_LEFT: return ui::MouseButton::Left;
    case SDL_BUTTON_RIGHT: return ui::MouseButton::Right;
    case SDL_BUTTON_MIDDLE: return ui::MouseButton::Middle;
    case SDL_BUTTON_X1: return ui::MouseButton::Button4;
    case SDL_BUTTON_X2: return ui::MouseButton::Button5;
    default: return std::nullopt;
    }
}

} // namespace

std::expected<std::unique_ptr<GlueScreen>, std::string>
GlueScreen::create(SDL_Window* window, const gx::Device& device, vk::Format colorFormat, const vfs::FileSystem& fs,
                   const db::Database& db, client::LoginOptions server) {
    int pixelWidth = 0;
    int pixelHeight = 0;
    SDL_GetWindowSizeInPixels(window, &pixelWidth, &pixelHeight);
    if (pixelWidth <= 0 || pixelHeight <= 0) {
        return std::unexpected("glue: the window has no size");
    }
    auto draw = ui::Draw2d::create(device, colorFormat);
    if (!draw) {
        return std::unexpected(draw.error());
    }
    const auto height = static_cast<float>(pixelHeight);
    auto interface = ui::Interface::create(fs, {
                                                   .screenWidth = kUiHeight * static_cast<float>(pixelWidth) / height,
                                                   .screenHeight = kUiHeight,
                                                   .pixelHeight = height,
                                               });
    if (!interface) {
        return std::unexpected(interface.error());
    }
    ui::LoadLog loadLog;
    if (!(*interface)->load("Interface\\GlueXML\\GlueXML.toc", loadLog)) {
        return std::unexpected("glue: cannot load Interface\\GlueXML\\GlueXML.toc");
    }
    auto screen = std::make_unique<GlueScreen>(Token{}, window, device, fs, std::move(*draw), std::move(*interface),
                                               std::move(server));
    ui::FrameScript& script = screen->m_ui->script();
    GlueScreen* self = screen.get(); // the screen owns the script that calls back into it
    script.serverLogin = [self](std::string account, std::string password) {
        self->login(std::move(account), std::move(password));
    };
    script.cancelLogin = [self] {
        if (self->m_work.valid()) {
            log::info("glue: login cancelled");
        }
        self->m_work = {}; // the step finishes on its own thread and drops what it built
    };
    script.quitGame = [self] { self->m_quit = true; };
    screen->m_ui->startGlue("login");
    // Every font the font strings ask for, then the atlas once (Draw2d builds it a single time).
    if (auto fonts = screen->m_renderer.prepareFonts(screen->m_ui->registry(), screen->m_ui->pixelsPerUnit()); !fonts) {
        return std::unexpected(fonts.error());
    }
    gx::Uploader uploader(device);
    if (auto built = screen->m_draw->build(uploader); !built) {
        return std::unexpected(built.error());
    }
    if (auto scene = GlueModelScene::create(device, colorFormat, fs, db)) {
        screen->m_scene = std::move(*scene);
    } else {
        log::warn("glue: no 3D scene for the model frames: {}", scene.error());
    }
    SDL_StartTextInput(window);
    log::info("glue: {} frames, {} to draw", screen->m_ui->registry().frames().size(),
              screen->m_ui->layout().items().size());
    return screen;
}

GlueScreen::GlueScreen(Token /*token*/, SDL_Window* window, const gx::Device& device, const vfs::FileSystem& fs,
                       std::unique_ptr<ui::Draw2d> draw, std::unique_ptr<ui::Interface> ui, client::LoginOptions server)
    : m_window(window), m_device(&device), m_draw(std::move(draw)), m_images(device, fs, *m_draw), m_ui(std::move(ui)),
      m_renderer(*m_draw, m_ui->fonts(), m_ui->reader(), [this](std::string_view path) { return m_images.get(path); }),
      m_screen(m_ui->screen()), m_input(m_ui->script(), m_screen), m_server(std::move(server)) {}

GlueScreen::~GlueScreen() {
    SDL_StopTextInput(m_window);
    if (m_draw) {
        m_draw->release(*m_device);
    }
}

bool GlueScreen::handle(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_MOUSE_MOTION: {
        // Window coordinates, y down, into UI units, y up.
        int width = 0;
        int height = 0;
        SDL_GetWindowSize(m_window, &width, &height);
        if (width > 0 && height > 0) {
            m_input.mouseMove(event.motion.x / static_cast<float>(width) * m_screen.width,
                              m_screen.height - (event.motion.y / static_cast<float>(height) * m_screen.height));
        }
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (const auto button = mouseButton(event.button.button)) {
            m_input.mouseDown(*button);
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (const auto button = mouseButton(event.button.button)) {
            m_input.mouseUp(*button, event.button.clicks == 2);
        }
        break;
    case SDL_EVENT_KEY_DOWN:
        if (const std::string key = keyName(event.key.key); !key.empty()) {
            m_input.keyDown(key);
        }
        break;
    case SDL_EVENT_KEY_UP:
        if (const std::string key = keyName(event.key.key); !key.empty()) {
            m_input.keyUp(key);
        }
        break;
    case SDL_EVENT_TEXT_INPUT: m_input.text(event.text.text); break;
    default: break;
    }
    return !m_quit;
}

void GlueScreen::type(std::string_view keys) {
    while (!keys.empty()) {
        const std::size_t open = keys.find('{');
        if (open != 0) {
            m_input.text(keys.substr(0, open));
            if (open == std::string_view::npos) {
                break;
            }
            keys.remove_prefix(open);
        }
        const std::size_t close = keys.find('}');
        if (close == std::string_view::npos) {
            m_input.text(keys);
            break;
        }
        const std::string_view key = keys.substr(1, close - 1);
        m_input.keyDown(key);
        m_input.keyUp(key);
        keys.remove_prefix(close + 1);
    }
}

void GlueScreen::update(float elapsed) {
    collectStep();
    m_ui->script().update(elapsed);
    m_input.update(elapsed);
    m_modelFrame = modelFrame();
    if (m_scene) {
        m_scene->update(m_modelFrame, elapsed);
    }
    const auto errors = m_ui->vm().errors();
    for (; m_errorsLogged < errors.size(); ++m_errorsLogged) {
        log::warn("glue: lua: {}", errors[m_errorsLogged]);
    }
}

const ui::Frame* GlueScreen::modelFrame() const {
    for (const auto& frame : m_ui->registry().frames()) {
        if (!frame->model.file.empty() && frame->visible()) {
            return frame.get();
        }
    }
    return nullptr;
}

void GlueScreen::draw(const gx::FrameContext& frame) {
    const ui::DrawList& list = m_ui->layout(m_input.hovered());
    // The model frame's rectangle in pixels (y down), clamped to the screen as the client clamps its viewport.
    if (m_scene && m_modelFrame != nullptr) {
        if (const auto rect = ui::layoutRect(*m_modelFrame, m_ui->screen())) {
            const float scale = m_ui->pixelsPerUnit();
            const float height = m_ui->screen().height;
            const auto pixel = [](float v, std::uint32_t limit) {
                return static_cast<std::int32_t>(std::clamp(std::round(v), 0.0f, static_cast<float>(limit)));
            };
            const std::int32_t left = pixel(rect->left * scale, frame.extent.width);
            const std::int32_t right = pixel(rect->right * scale, frame.extent.width);
            const std::int32_t top = pixel((height - rect->top) * scale, frame.extent.height);
            const std::int32_t bottom = pixel((height - rect->bottom) * scale, frame.extent.height);
            if (right > left && bottom > top) {
                m_scene->draw(frame, vk::Rect2D{
                                         .offset = vk::Offset2D{.x = left, .y = top},
                                         .extent =
                                             vk::Extent2D{
                                                 .width = static_cast<std::uint32_t>(right - left),
                                                 .height = static_cast<std::uint32_t>(bottom - top),
                                             },
                                     });
            }
        }
    }
    m_draw->begin(frame);
    m_renderer.draw(list, m_ui->screen(), m_ui->pixelsPerUnit());
    m_draw->end();
}

void GlueScreen::statusDialog(std::string_view event, std::string_view arg1, std::string_view arg2) {
    std::vector<std::string> args;
    if (!arg1.empty()) {
        args.emplace_back(arg1);
    }
    if (!arg2.empty()) {
        args.emplace_back(arg2);
    }
    m_ui->script().fireEvent(event, args);
}

// orig: 0x004D8A30: ignored while a login is in flight; an empty name or password is the OKAY dialog with
// LOGIN_ENTER_NAME or LOGIN_ENTER_PASSWORD; else the CANCEL dialog and the login starts.
void GlueScreen::login(std::string account, std::string password) {
    if (m_work.valid()) {
        return;
    }
    ui::FrameScript const& script = m_ui->script();
    if (account.empty() || password.empty()) {
        statusDialog("OPEN_STATUS_DIALOG", "OKAY",
                     script.globalText(account.empty() ? "LOGIN_ENTER_NAME" : "LOGIN_ENTER_PASSWORD"));
        return;
    }
    statusDialog("OPEN_STATUS_DIALOG", "CANCEL");
    statusDialog("UPDATE_STATUS_DIALOG", script.globalText("LOGIN_STATE_CONNECTING"));
    m_server.user = std::move(account);
    m_server.password = std::move(password);
    log::info("glue: logging in to {}:{} as {}", m_server.host, m_server.port, m_server.user);
    startStep([options = m_server](StepResult& out) {
        auto logon = client::Logon::login(options);
        if (!logon) {
            out.error = std::move(logon.error());
            return;
        }
        out.logon = std::make_shared<client::Logon>(std::move(*logon));
    });
    m_server.password.clear(); // the step has its copy; the client wipes its own too (0x004D8A30)
}

void GlueScreen::startStep(std::move_only_function<void(StepResult&)> work) {
    std::promise<StepResult> promise;
    m_work = promise.get_future();
    // Detached, not joined: cancelling (or closing) must not wait for a connect that can take the whole
    // timeout. Whatever the step throws becomes its error.
    std::thread([work = std::move(work), promise = std::move(promise)] mutable {
        StepResult result;
        try {
            work(result);
        } catch (const std::exception& e) {
            result.error = e.what();
        }
        promise.set_value(std::move(result));
    }).detach();
}

// The login's steps: the logon server (account and realm list), then the realm (its character list), then
// the character screen.
void GlueScreen::collectStep() {
    if (!m_work.valid() || m_work.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return;
    }
    StepResult result = m_work.get();
    ui::FrameScript& script = m_ui->script();
    if (!result.error.empty()) {
        log::error("glue: login: {}", result.error);
        statusDialog("OPEN_STATUS_DIALOG", "OKAY", result.error);
        return;
    }
    if (result.logon) {
        m_logon = std::move(result.logon);
        const auto realm = m_logon->defaultRealm(m_server);
        if (!realm) {
            log::error("glue: login: {}", realm.error());
            statusDialog("OPEN_STATUS_DIALOG", "OKAY", realm.error());
            return;
        }
        log::info("glue: logged in as {}; {} realm(s), connecting to '{}'", m_logon->account(),
                  m_logon->realms().size(), m_logon->realms()[*realm].name);
        statusDialog("UPDATE_STATUS_DIALOG", script.globalText("CHAR_LIST_RETRIEVING"));
        startStep([logon = m_logon, options = m_server, index = *realm](StepResult& out) {
            auto session = logon->connectTo(index, options);
            if (!session) {
                out.error = std::move(session.error());
                return;
            }
            auto characters = (*session)->characters();
            if (!characters) {
                out.error = std::move(characters.error());
                return;
            }
            out.characters = characters->size();
            out.session = std::move(*session);
        });
        return;
    }
    m_session = std::move(result.session);
    log::info("glue: at the character screen: {} character(s)", result.characters);
    statusDialog("CLOSE_STATUS_DIALOG", {});
    script.fireEvent("SET_GLUE_SCREEN", std::array{std::string("charselect")});
}

} // namespace ow::app
