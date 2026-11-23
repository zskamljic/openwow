/// @file glue_screen.cpp

#include "ow/app/glue_screen.hpp"
#include "ow/app/ui_input.hpp"
#include "ow/client/logon.hpp"
#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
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

} // namespace

std::expected<std::unique_ptr<GlueScreen>, std::string>
GlueScreen::create(SDL_Window* window, const gx::Device& device, vk::Format colorFormat, const vfs::FileSystem& fs,
                   const db::Database& db, ClientConfig& config, client::LoginOptions server,
                   std::unique_ptr<client::Session> session) {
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
                                                   .cvars = &config.cvars(),
                                               });
    if (!interface) {
        return std::unexpected(interface.error());
    }
    connectClipboard((*interface)->script());
    ui::LoadLog loadLog;
    if (!(*interface)->load("Interface\\GlueXML\\GlueXML.toc", loadLog)) {
        return std::unexpected("glue: cannot load Interface\\GlueXML\\GlueXML.toc");
    }
    auto screen = std::make_unique<GlueScreen>(Token{}, window, device, fs, db, config, std::move(*draw),
                                               std::move(*interface), std::move(server));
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
        if (self->m_session == nullptr) {
            self->m_ui->script().environment().glue.connected = false; // the step had the realm's session
        }
    };
    script.quitGame = [self] { self->m_quit = true; };
    script.characterListUpdate = [self] { self->requestCharacters(); };
    script.enterWorld = [self](std::size_t index) { self->enterWorld(index); };
    script.disconnectFromServer = [self] { self->disconnect(); };
    if (session != nullptr) {
        screen->m_session = std::move(session);
        script.environment().glue.connected = true;
        screen->m_ui->startGlue("charselect");
        screen->requestCharacters();
    } else {
        screen->m_ui->startGlue("login");
    }
    // Every font the font strings ask for, then the atlas once (Draw2d builds it a single time).
    if (auto fonts = screen->m_renderer.prepareFonts(screen->m_ui->registry(), screen->m_ui->pixelsPerUnit()); !fonts) {
        return std::unexpected(fonts.error());
    }
    gx::Uploader uploader(device);
    if (auto built = screen->m_draw->build(uploader); !built) {
        return std::unexpected(built.error());
    }
    screen->m_pixels = {
        .width = static_cast<std::uint32_t>(pixelWidth),
        .height = static_cast<std::uint32_t>(pixelHeight),
    };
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
                       const db::Database& db, ClientConfig& config, std::unique_ptr<ui::Draw2d> draw,
                       std::unique_ptr<ui::Interface> ui, client::LoginOptions server)
    : m_window(window), m_device(&device), m_db(&db), m_config(&config), m_draw(std::move(draw)),
      m_images(device, fs, *m_draw), m_ui(std::move(ui)),
      m_renderer(*m_draw, m_ui->fonts(), m_ui->reader(), [this](std::string_view path) { return m_images.get(path); }),
      m_screen(m_ui->screen()), m_input(m_ui->script(), m_screen), m_server(std::move(server)) {}

GlueScreen::~GlueScreen() {
    SDL_StopTextInput(m_window);
    if (m_draw) {
        m_draw->release(*m_device);
    }
}

bool GlueScreen::handle(const SDL_Event& event) {
    feedUi(m_input, m_window, m_screen, event);
    return !m_quit;
}

bool GlueScreen::clickAt(float x, float y) {
    return scriptedClick(
        m_window, x, y, [this](const SDL_Event& e) { return feedUi(m_input, m_window, m_screen, e); },
        [this] { m_input.update(0.0f); }); // the hover follows the motion before the press
}

bool GlueScreen::pressKey(std::string_view name) {
    return scriptedKey(name, [this](const SDL_Event& e) { return feedUi(m_input, m_window, m_screen, e); });
}

bool GlueScreen::typeText(const std::string& text) {
    return m_ui->script().focus() != nullptr &&
           scriptedText(text, [this](const SDL_Event& e) { return feedUi(m_input, m_window, m_screen, e); });
}

bool GlueScreen::runLua(std::string_view code) { return m_ui->vm().run(code, "script ui()"); }

void GlueScreen::update(float elapsed) {
    collectStep();
    m_ui->script().update(elapsed);
    m_input.update(elapsed);
    m_modelFrame = modelFrame();
    if (m_scene) {
        m_scene->setCharacter(selectedCharacter(), m_ui->script().environment().glue.facing);
        m_scene->update(m_modelFrame, elapsed);
    }
    m_errorLog.drain(m_ui->vm(), "glue");
}

// The character the character screen shows: the selection while the frame SetCharSelectModelFrame named is the
// model frame shown (the client hangs the character on that frame's background, 0x004E3CD0).
const net::CharacterInfo* GlueScreen::selectedCharacter() const {
    const auto& glue = m_ui->script().environment().glue;
    if (m_modelFrame == nullptr || glue.modelFrame.empty() || !core::iequals(m_modelFrame->name(), glue.modelFrame) ||
        glue.selected < 0 || static_cast<std::size_t>(glue.selected) >= m_characters.size()) {
        return nullptr;
    }
    return &m_characters[static_cast<std::size_t>(glue.selected)];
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
    if (auto followed = followWindowSize({.width = frame.extent.width, .height = frame.extent.height}, m_pixels, *m_ui,
                                         m_renderer, *m_draw, *m_device, m_screen);
        !followed) {
        log::warn("glue: {}", followed.error());
    }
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
                m_scene->draw(frame,
                              vk::Rect2D{
                                  .offset = vk::Offset2D{.x = left, .y = top},
                                  .extent =
                                      vk::Extent2D{
                                          .width = static_cast<std::uint32_t>(right - left),
                                          .height = static_cast<std::uint32_t>(bottom - top),
                                      },
                              },
                              m_config->cvars());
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

// orig: Glue_ShowLoginStatus @ 0x004D80C0 (docs/re/ui.md), the failed state: the code's LOGIN_* GlueString in
// the OKAY dialog; LOGIN_FAILED in CONNECTION_HELP; a text containing "<HTML>" (any case) in OKAY_HTML
// (CONNECTION_HELP_HTML for LOGIN_FAILED); parental control in PARENTAL_CONTROL. Codes past the table show nothing, as
// there.
void GlueScreen::loginErrorDialog(std::uint32_t code) {
    if (code >= client::loginerror::kCount) {
        return;
    }
    ui::FrameScript const& script = m_ui->script();
    if (code == client::loginerror::kParentalControl) {
        // The client formats the text with AUTH_PARENTAL_CONTROL_URL (0x00819D40's extra argument); the 3.3.5a
        // string has no placeholder for it.
        statusDialog("OPEN_STATUS_DIALOG", "PARENTAL_CONTROL", script.globalText(client::loginErrorName(code)));
        return;
    }
    const std::string text = script.globalText(client::loginErrorName(code));
    const bool html = core::icontains(text, "<HTML>");
    std::string_view which = html ? "OKAY_HTML" : "OKAY";
    if (code == client::loginerror::kFailed) {
        which = html ? "CONNECTION_HELP_HTML" : "CONNECTION_HELP";
    }
    statusDialog("OPEN_STATUS_DIALOG", which, text);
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
            out.loginError = client::loginErrorCode(logon.error());
            out.error = std::move(logon.error().message);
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
        log::error("glue: {}", result.error);
        // A step that had the realm's session and failed lost it (character list, entering the world).
        m_session = std::move(result.session);
        script.environment().glue.connected = m_session != nullptr;
        if (result.loginError) {
            loginErrorDialog(*result.loginError);
        } else {
            statusDialog("OPEN_STATUS_DIALOG", "OKAY", result.error);
        }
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
            out.session = std::move(*session);
        });
        // The realm the character screen names (GetServerName reads the CVar the client sets here).
        if (script.environment().cvars != nullptr) {
            script.environment().cvars->setString("realmName", m_logon->realms()[*realm].name);
        }
        return;
    }
    m_session = std::move(result.session);
    if (result.entered) {
        log::info("glue: in the world as '{}'", m_session->character().name);
        m_finished = true;
        return;
    }
    if (result.characters) {
        m_characters = std::move(*result.characters);
        log::info("glue: {} character(s)", m_characters.size());
        statusDialog("CLOSE_STATUS_DIALOG", {});
        script.setGlueCharacters(glueCharacters());
        return;
    }
    // At the realm: the character screen's OnShow asks for the list (GetCharacterListUpdate).
    log::info("glue: at the character screen");
    script.environment().glue.connected = true;
    statusDialog("CLOSE_STATUS_DIALOG", {});
    script.fireEvent("SET_GLUE_SCREEN", std::array{std::string("charselect")});
}

// GetCharacterListUpdate: CMSG_CHAR_ENUM on a step that has the session until the list is back.
void GlueScreen::requestCharacters() {
    if (m_work.valid() || m_session == nullptr) {
        return;
    }
    m_characters.clear();
    startStep([session = std::move(m_session)](StepResult& out) mutable {
        auto characters = session->characters();
        out.session = std::move(session);
        if (!characters) {
            out.error = std::move(characters.error());
            return;
        }
        out.characters = std::move(*characters);
    });
}

// EnterWorld, after the script's checks: CMSG_PLAYER_LOGIN for the listed character, on a step until the world
// is verified (Session::enterWorld). A failure is the OKAY dialog, and the session is gone with it.
void GlueScreen::enterWorld(std::size_t index) {
    if (m_work.valid() || m_session == nullptr || index >= m_characters.size()) {
        return;
    }
    log::info("glue: entering the world as '{}'", m_characters[index].name);
    // orig: Glue_EnterWorld 0x004D9BD0 saves Config.wtf (lastCharacterIndex, the account name) as it logs in.
    m_config->save();
    startStep([session = std::move(m_session), character = m_characters[index]](StepResult& out) mutable {
        if (auto entered = session->enterWorld(character); !entered) {
            out.error = std::move(entered.error());
            return;
        }
        out.session = std::move(session);
        out.entered = true;
    });
    m_ui->script().environment().glue.connected = false; // until the step gives the session back
}

// DisconnectFromServer: the realm's session and the logon go; the screen goes back to the login itself.
void GlueScreen::disconnect() {
    m_work = {};
    m_session.reset();
    m_logon.reset();
    m_characters.clear();
    m_ui->script().environment().glue.characters.clear();
    log::info("glue: disconnected");
}

std::vector<ui::FrameScript::GlueCharacter> GlueScreen::glueCharacters() const {
    const auto areas = m_db->table<db::schema::AreaTable>();
    std::vector<ui::FrameScript::GlueCharacter> out;
    out.reserve(m_characters.size());
    for (const net::CharacterInfo& c : m_characters) {
        std::optional<std::string> zone;
        if (areas) {
            if (const auto row = areas->get().find(c.zone)) {
                zone = std::string(row->getLocString(db::schema::AreaTable::kAreaName));
            }
        }
        out.push_back({
            .name = c.name,
            .race = c.race,
            .classId = c.cls,
            .sex = c.gender,
            .level = c.level,
            .zone = std::move(zone),
            .flags = c.flags,
            .customizeFlags = c.customizeFlags,
        });
    }
    return out;
}

} // namespace ow::app
