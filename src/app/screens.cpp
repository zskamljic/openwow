#include "screens.hpp"

#include "ow/app/palette.hpp"
#include "ow/core/args.hpp"
#include "ow/core/file.hpp"
#include "ow/core/log.hpp"
#include "ow/core/strings.hpp"
#include "ow/db/database.hpp"
#include "ow/db/dbc_schemas.hpp"
#include "ow/gx/device.hpp"
#include "ow/vfs/filesystem.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <format>
#include <future>
#include <memory>
#include <span>
#include <system_error>
#include <thread>
#include <utility>

#include <glm/glm.hpp>

namespace ow::app {
namespace {

using glm::vec4;
using palette::kBorder;
using palette::kGold;
using palette::kText;

// The screens' palette: dark panels with the client's gold trim.
constexpr vec4 kBackground{0.02f, 0.03f, 0.06f, 1.0f};
constexpr vec4 kPanel{0.06f, 0.07f, 0.10f, 0.92f};
constexpr vec4 kField{0.11f, 0.12f, 0.16f, 1.0f};
constexpr vec4 kHover{0.13f, 0.14f, 0.19f, 1.0f};
constexpr vec4 kSelected{0.17f, 0.19f, 0.27f, 1.0f};
constexpr vec4 kDim{0.62f, 0.60f, 0.55f, 1.0f};
constexpr vec4 kError{0.95f, 0.36f, 0.30f, 1.0f};
constexpr vec4 kLocked{0.62f, 0.32f, 0.30f, 1.0f};

constexpr float kRowHeight = 54.0f, kRowGap = 8.0f;
constexpr float kCharacterMargin = 48.0f; // the character column's distance from the right edge
constexpr float kTurnPerPixel = 0.01f;    // radians the model turns per pixel dragged
constexpr std::size_t kFieldCount = 3;    // account, password, server

// The client's Fonts\FRIZQT__.TTF comes from the archives; when there are none (a login screen
// without client data), any installed sans-serif will do.
constexpr const char* kSystemFonts[] = {
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "/usr/share/fonts/TTF/LiberationSans-Regular.ttf",
};

constexpr std::size_t kServerChars = 24; // what fits in the server field on one line

// The name of `id` in a table whose localised names are plain + female + male: the 3.3.5a data
// leaves the two gendered ones empty (checked in ChrRaces/ChrClasses of the reference client), so
// the plain one is the answer unless a gender-specific name really exists.
std::string locName(const db::RecordView& record, std::uint32_t plain, std::uint32_t female, std::uint32_t male,
                    std::uint8_t gender) {
    for (const std::uint32_t offset : {gender == 1 ? female : male, plain}) {
        const auto name = record.getLocString(offset);
        if (!name.empty()) return std::string(name);
    }
    return {};
}

} // namespace

std::vector<std::uint8_t> loadScreenFont(const vfs::FileSystem& fs) {
    if (auto fromClient = fs.read("Fonts\\FRIZQT__.TTF"); fromClient && !fromClient->empty())
        return std::move(*fromClient);
    for (const char* path : kSystemFonts) {
        auto ttf = core::readFile(path);
        if (ttf && !ttf->empty()) {
            log::warn("screens: the client's Fonts\\FRIZQT__.TTF is not available; using {}", path);
            return std::move(*ttf);
        }
    }
    return {};
}

std::string FrontEnd::populationName(float population) {
    if (population < 0.25f) return "low";
    if (population < 0.5f) return "medium";
    if (population < 0.75f) return "high";
    return "full";
}

std::expected<std::unique_ptr<FrontEnd>, std::string> FrontEnd::create(SDL_Window* window, const gx::Device& device,
                                                                       vk::Format colorFormat,
                                                                       const vfs::FileSystem& fs,
                                                                       const db::Database& db, const Options& options) {
    std::unique_ptr<FrontEnd> ui(new FrontEnd(db, options));
    ui->m_device = &device;
    auto draw = ui::Draw2d::create(device, colorFormat);
    if (!draw) return std::unexpected(draw.error());
    ui->m_draw = std::move(*draw);

    const std::vector<std::uint8_t> ttf = loadScreenFont(fs);
    if (ttf.empty())
        return std::unexpected("no font: neither the client's Fonts\\FRIZQT__.TTF nor a system font could be read");

    const auto glyphs = std::as_bytes(std::span(ttf));
    auto body = ui->m_draw->addFont(glyphs, 16.0f);
    if (!body) return std::unexpected(body.error());
    auto title = ui->m_draw->addFont(glyphs, 34.0f);
    if (!title) return std::unexpected(title.error());
    ui->m_body = std::move(*body);
    ui->m_title = std::move(*title);

    gx::Uploader uploader(device);
    if (auto built = ui->m_draw->build(uploader); !built) return std::unexpected(built.error());

    if (db.table<db::schema::ChrRaces>()) { // without client data there is nothing to show
        if (auto preview = CharacterPreview::create(device, colorFormat, fs, db))
            ui->m_preview = std::move(*preview);
        else
            log::warn("front end: no character preview: {}", preview.error());
    }

    // What the command line already knows fills the fields in, which is also what makes --ui-step
    // able to drive the screens without a keyboard.
    if (options.login) {
        ui->m_loginOptions = *options.login;
        ui->m_user.setText(options.login->user);
        ui->m_password.setText(options.login->password);
        if (!options.login->host.empty())
            ui->m_server.setText(std::format("{}:{}", options.login->host, options.login->port));
    }
    if (ui->m_server.empty()) ui->m_server.setText("127.0.0.1:3724");

    ui->m_window = window;
    SDL_StartTextInput(window);
    log::info("front end: login screen (account '{}', server '{}')", ui->m_user.text(), ui->m_server.text());
    return ui;
}

FrontEnd::~FrontEnd() {
    abandonWork(); // never wait for a connect: the step's thread ends on its own
    SDL_StopTextInput(m_window);
    // Frames we submitted may still read the 2D layer's buffer/pipeline/descriptor set.
    if (m_draw && m_device) m_draw->release(*m_device);
}

ui::TextField& FrontEnd::focusField() {
    switch (m_focus) {
    case 1: return m_password;
    case 2: return m_server;
    default: return m_user;
    }
}

bool FrontEnd::handle(const SDL_Event& e) {
    switch (e.type) {
    case SDL_EVENT_MOUSE_MOTION:
        m_mouseX = e.motion.x;
        m_mouseY = e.motion.y;
        if (m_dragging && m_preview && (e.motion.state & SDL_BUTTON_LMASK))
            m_preview->turn(e.motion.xrel * kTurnPerPixel);
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        m_autoBlocked = false; // the user is driving again
        if (e.button.button == SDL_BUTTON_LEFT) click(e.button.x, e.button.y, e.button.clicks);
        return true;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e.button.button == SDL_BUTTON_LEFT) m_dragging = false;
        return true;
    case SDL_EVENT_TEXT_INPUT:
        m_autoBlocked = false;
        if (m_screen == Screen::Login && m_focus < static_cast<int>(kFieldCount)) focusField().insert(e.text.text);
        return true;
    case SDL_EVENT_KEY_DOWN:
        // Only real input clears the "the step failed, stop guessing" latch: window events (a
        // WM-sent motion, a resize) must not make an unattended --ui-step retry its failing step.
        m_autoBlocked = false;
        break;
    default: return true;
    }

    switch (e.key.key) {
    case SDLK_ESCAPE:
        if (m_screen == Screen::Login) return false; // nothing behind the login screen: quit
        back();
        return true;
    case SDLK_TAB:
        if (m_screen == Screen::Login) {
            const int step = (e.key.mod & SDL_KMOD_SHIFT) ? static_cast<int>(kFieldCount) : 1;
            m_focus = (m_focus + step) % (static_cast<int>(kFieldCount) + 1);
        }
        return true;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        if (m_screen == Screen::Login)
            submit();
        else if (m_screen == Screen::Realms)
            pickRealm(m_realmIndex);
        else if (m_screen == Screen::Characters)
            pickCharacter(m_charIndex);
        return true;
    case SDLK_BACKSPACE:
        if (m_screen == Screen::Login && m_focus < static_cast<int>(kFieldCount)) focusField().backspace();
        return true;
    case SDLK_UP:
    case SDLK_DOWN: {
        const bool down = e.key.key == SDLK_DOWN;
        if (m_screen == Screen::Realms && m_logon && !m_logon->realms().empty()) {
            const std::size_t count = m_logon->realms().size();
            m_realmIndex = down ? std::min(m_realmIndex + 1, count - 1) : (m_realmIndex == 0 ? 0 : m_realmIndex - 1);
        } else if (m_screen == Screen::Characters && !m_characters.empty()) {
            const std::size_t count = m_characters.size();
            m_charIndex = down ? std::min(m_charIndex + 1, count - 1) : (m_charIndex == 0 ? 0 : m_charIndex - 1);
        }
        return true;
    }
    default: return true;
    }
}

void FrontEnd::back() {
    abandonWork(); // Escape during a step: it may finish, but nobody is waiting any more
    if (m_screen == Screen::Realms) {
        // The auth session is only useful to the realms screen; the next login makes a new one.
        m_logon.reset();
        m_realmIndex = 0;
        m_message.clear();
        m_focus = 0;
        m_screen = Screen::Login;
    } else if (m_screen == Screen::Characters) {
        m_session.reset(); // clean disconnect: the Session's destructor closes the world socket
        m_characters.clear();
        m_charIndex = 0;
        m_message.clear();
        m_screen = Screen::Realms;
    }
}

void FrontEnd::startWork(Work work, std::string status) {
    std::promise<StepResult> promise;
    auto future = promise.get_future();
    try {
        // Detached, not joined: a std::async future (or a jthread) would make ~FrontEnd wait for a
        // connect that can take the whole timeout. Whatever the step throws becomes its error.
        std::thread([work = std::move(work), promise = std::move(promise)]() mutable {
            StepResult result;
            try {
                work(result);
            } catch (const std::exception& e) {
                result.error = e.what();
            } catch (...) {
                result.error = "the step failed with an unknown exception";
            }
            promise.set_value(std::move(result));
        }).detach();
    } catch (const std::system_error& e) {
        m_message = std::format("cannot start the step: {}", e.what());
        m_messageIsError = true;
        m_autoBlocked = true;
        log::error("front end: {}", m_message);
        return;
    }
    m_work = std::move(future);
    m_message = std::move(status);
    m_messageIsError = false;
    m_busy = true;
}

void FrontEnd::abandonWork() {
    if (!m_work.valid()) return;
    log::info("front end: not waiting for '{}' any more; it ends on its own thread", m_message);
    m_work = {};
    m_busy = false;
}

void FrontEnd::collectWork() {
    if (!m_work.valid() || m_work.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    StepResult result = m_work.get();
    m_busy = false;
    if (result.logon) m_logon = std::move(result.logon);
    if (result.session) m_session = std::move(result.session);
    if (!result.error.empty()) {
        m_message = result.error;
        m_messageIsError = true;
        m_autoBlocked = true; // do not immediately retry the step that just failed
        log::error("front end: {}", result.error);
        return;
    }
    if (m_screen == Screen::Realms) m_characters = std::move(result.characters);
    ++m_stepsDone;
    m_message.clear();
    switch (m_screen) {
    case Screen::Login:
        m_screen = Screen::Realms;
        m_realmIndex = 0;
        buildRealmLabels();
        if (m_logon) {
            const std::span<const net::Realm> realms = m_logon->realms();
            log::info("front end: realm list: {} realm(s)", realms.size());
            for (const net::Realm& realm : realms)
                log::info("front end:   '{}' at {}{} — {} character(s)", realm.name, realm.address,
                          realm.locked ? " (locked)" : "", realm.characters);
        }
        break;
    case Screen::Realms:
        m_screen = Screen::Characters;
        m_charIndex = namedCharacter().value_or(0); // --char preselects, like the client's last-played
        buildCharacterLabels();
        log::info("front end: {} character(s) on the realm", m_characters.size());
        for (const net::CharacterInfo& c : m_characters)
            log::info("front end:   '{}' level {} {} {}, area {}", c.name, c.level, raceName(c.race, c.gender),
                      className(c.cls, c.gender), zoneName(c.zone));
        break;
    case Screen::Characters:
        m_finished = true;
        m_screen = Screen::Done;
        break;
    case Screen::Done: break;
    }
}

std::optional<std::size_t> FrontEnd::namedCharacter() const {
    if (m_loginOptions.character.empty()) return std::nullopt;
    const auto it = std::ranges::find_if(
        m_characters, [&](const net::CharacterInfo& c) { return core::iequals(c.name, m_loginOptions.character); });
    if (it == m_characters.end()) return std::nullopt;
    return static_cast<std::size_t>(std::distance(m_characters.begin(), it));
}

void FrontEnd::update() {
    collectWork();
    if (m_finished || m_busy || m_autoBlocked || m_options.uiStep <= 0 || m_stepsDone >= m_options.uiStep) return;

    switch (m_screen) {
    case Screen::Login:
        if (!submit()) m_autoBlocked = true;
        break;
    case Screen::Realms: {
        if (!m_logon) break;
        const auto index = m_logon->defaultRealm(m_loginOptions);
        if (!index) {
            m_message = index.error();
            m_messageIsError = true;
            m_autoBlocked = true;
            break;
        }
        if (!pickRealm(*index)) m_autoBlocked = true;
        break;
    }
    case Screen::Characters: {
        if (m_characters.empty()) {
            m_message = "this account has no characters";
            m_messageIsError = true;
            m_autoBlocked = true;
            break;
        }
        std::size_t index = 0;
        if (!m_loginOptions.character.empty()) {
            const auto named = namedCharacter();
            if (!named) {
                m_message = std::format("no character named '{}'", m_loginOptions.character);
                m_messageIsError = true;
                m_autoBlocked = true;
                break;
            }
            index = *named;
        }
        if (!pickCharacter(index)) m_autoBlocked = true;
        break;
    }
    case Screen::Done: break;
    }
}

bool FrontEnd::submit() {
    if (m_busy || m_finished) return false;
    if (m_user.empty()) {
        m_message = "Enter an account name";
        m_messageIsError = true;
        m_focus = 0;
        return false;
    }
    if (m_password.empty()) {
        m_message = "Enter a password";
        m_messageIsError = true;
        m_focus = 1;
        return false;
    }
    const auto server = core::ArgParser::parseHostPort(m_server.text(), m_loginOptions.port);
    if (!server) {
        m_message = "Server must be HOST or HOST:PORT (port 1..65535)";
        m_messageIsError = true;
        m_focus = 2;
        return false;
    }
    m_loginOptions.user = m_user.text();
    m_loginOptions.password = m_password.text();
    std::tie(m_loginOptions.host, m_loginOptions.port) = *server;

    startWork(
        [options = m_loginOptions](StepResult& out) {
            auto logon = client::Logon::login(options);
            if (!logon) {
                out.error = std::move(logon.error());
                return;
            }
            out.logon = std::make_shared<client::Logon>(std::move(*logon));
        },
        std::format("Contacting {}:{}…", m_loginOptions.host, m_loginOptions.port));
    return true;
}

bool FrontEnd::pickRealm(std::size_t index) {
    if (m_busy || m_finished || !m_logon) return false;
    if (index >= m_logon->realms().size()) return false;
    m_realmIndex = index;
    const net::Realm& realm = m_logon->realms()[index];
    if (realm.locked) {
        m_message = std::format("{} is locked", realm.name);
        m_messageIsError = true;
        return false;
    }
    const std::string name = realm.name;
    startWork(
        [logon = m_logon, options = m_loginOptions, index](StepResult& out) {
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
            out.characters = std::move(*characters);
            out.session = std::move(*session);
        },
        std::format("Connecting to {}…", name));
    return true;
}

bool FrontEnd::pickCharacter(std::size_t index) {
    if (m_busy || m_finished || !m_session) return false;
    if (index >= m_characters.size()) return false;
    m_charIndex = index;
    const std::string name = m_characters[index].name;
    // The session goes with the step and comes back with its result, entered or not.
    startWork(
        [session = std::move(m_session), name](StepResult& out) mutable {
            if (auto entered = session->enterWorld(name); !entered) out.error = std::move(entered.error());
            out.session = std::move(session);
        },
        std::format("Entering the world as {}…", name));
    return true;
}

bool FrontEnd::settled() const {
    if (m_busy) return false;
    if (m_options.uiStep <= 0) return true;
    return m_stepsDone >= m_options.uiStep || m_autoBlocked || m_finished;
}

// --- layout ------------------------------------------------------------------------------------

FrontEnd::LoginLayout FrontEnd::loginLayout(float w, float h) const {
    constexpr float kPanelW = 440, kPanelH = 322, kFieldH = 30;
    LoginLayout layout;
    layout.panel = {(w - kPanelW) * 0.5f, h * 0.30f, kPanelW, kPanelH};
    const float fieldX = layout.panel.x + 28, fieldW = kPanelW - 56;
    for (std::size_t i = 0; i < kFieldCount; ++i)
        layout.fields[i] = {fieldX, layout.panel.y + 56.0f + static_cast<float>(i) * 72.0f, fieldW, kFieldH};
    layout.button = {layout.panel.x + (kPanelW - 190) * 0.5f, layout.panel.y + kPanelH - 58.0f, 190, 36};
    return layout;
}

ui::Rect FrontEnd::rowRect(std::size_t index, float w, float h) const {
    const float top = h * 0.26f + static_cast<float>(index) * (kRowHeight + kRowGap);
    if (m_screen == Screen::Characters) { // a column on the right, the model to its left (like the original)
        const float rowW = std::clamp(w * 0.36f, 300.0f, 520.0f);
        return {w - rowW - kCharacterMargin, top, rowW, kRowHeight};
    }
    const float rowW = std::min(660.0f, w - 120.0f);
    return {(w - rowW) * 0.5f, top, rowW, kRowHeight};
}

ui::Rect FrontEnd::bottomButton(float w, float h) const {
    if (m_screen == Screen::Characters) { // under the column of characters
        const ui::Rect column = rowRect(0, w, h);
        return {column.x + (column.w - 210) * 0.5f, h - 104.0f, 210, 38};
    }
    return {(w - 210) * 0.5f, h - 104.0f, 210, 38};
}

std::optional<std::size_t> FrontEnd::rowAt(float x, float y, std::size_t count) const {
    for (std::size_t i = 0; i < count; ++i)
        if (rowRect(i, m_width, m_height).contains(x, y)) return i;
    return std::nullopt;
}

void FrontEnd::click(float x, float y, int clicks) {
    if (m_busy || m_finished) return;
    if (m_screen == Screen::Login) {
        const LoginLayout layout = loginLayout(m_width, m_height);
        for (std::size_t i = 0; i < kFieldCount; ++i) {
            if (layout.fields[i].contains(x, y)) {
                m_focus = static_cast<int>(i);
                return;
            }
        }
        if (layout.button.contains(x, y)) {
            m_focus = static_cast<int>(kFieldCount);
            submit();
        }
        return;
    }
    const std::size_t count =
        m_screen == Screen::Realms ? (m_logon ? m_logon->realms().size() : 0) : m_characters.size();
    if (const auto index = rowAt(x, y, count)) {
        if (m_screen == Screen::Realms) {
            m_realmIndex = *index;
            pickRealm(*index);
        } else {
            // One click shows the character, a double click enters the world with it.
            m_charIndex = *index;
            if (clicks >= 2) pickCharacter(*index);
        }
        return;
    }
    if (bottomButton(m_width, m_height).contains(x, y)) {
        if (m_screen == Screen::Realms)
            pickRealm(m_realmIndex);
        else
            pickCharacter(m_charIndex);
        return;
    }
    // Anywhere else on the character screen grabs the model to turn it.
    m_dragging = m_screen == Screen::Characters;
}

// --- display names -----------------------------------------------------------------------------

std::string FrontEnd::raceName(std::uint8_t race, std::uint8_t gender) const {
    const auto table = m_db->table<db::schema::ChrRaces>();
    if (table) {
        if (const auto rec = table->get().find(race)) {
            auto name = locName(*rec, db::schema::ChrRaces::kName, db::schema::ChrRaces::kNameFemale,
                                db::schema::ChrRaces::kNameMale, gender);
            if (!name.empty()) return name;
        }
    }
    return std::format("race {}", race);
}

std::string FrontEnd::className(std::uint8_t cls, std::uint8_t gender) const {
    const auto table = m_db->table<db::schema::ChrClasses>();
    if (table) {
        if (const auto rec = table->get().find(cls)) {
            auto name = locName(*rec, db::schema::ChrClasses::kName, db::schema::ChrClasses::kNameFemale,
                                db::schema::ChrClasses::kNameMale, gender);
            if (!name.empty()) return name;
        }
    }
    return std::format("class {}", cls);
}

std::string FrontEnd::zoneName(std::uint32_t area) const {
    const auto table = m_db->table<db::schema::AreaTable>();
    if (table) {
        if (const auto rec = table->get().find(area)) {
            const auto name = rec->getLocString(db::schema::AreaTable::kAreaName);
            if (!name.empty()) return std::string(name);
        }
    }
    return std::format("area {}", area);
}

std::string FrontEnd::realmDetail(const net::Realm& realm) const {
    static constexpr const char* kTypes[] = {"normal", "PvP", "RP", "RP-PvP"};
    const std::string type = realm.type < std::size(kTypes) ? kTypes[realm.type] : "?";
    return std::format("{} · population {} · {} character{}", type, populationName(realm.population), realm.characters,
                       realm.characters == 1 ? "" : "s");
}

void FrontEnd::buildRealmLabels() {
    m_realmsHeader = m_logon ? std::format("{} — logged in as {}", m_loginOptions.host, m_logon->account()) : "";
    m_realmLabels.clear();
    if (m_logon)
        for (const net::Realm& realm : m_logon->realms()) m_realmLabels.push_back(realmDetail(realm));
}

void FrontEnd::buildCharacterLabels() {
    const std::string realm =
        (m_logon && m_realmIndex < m_logon->realms().size()) ? m_logon->realms()[m_realmIndex].name : std::string{};
    m_charactersHeader = m_characters.empty() ? std::format("{} — this account has no characters", realm)
                                              : std::format("{} — {} character{}", realm, m_characters.size(),
                                                            m_characters.size() == 1 ? "" : "s");
    m_characterLabels.clear();
    for (const net::CharacterInfo& c : m_characters)
        m_characterLabels.push_back(std::format("Level {} {} {} · {}", c.level, raceName(c.race, c.gender),
                                                className(c.cls, c.gender), zoneName(c.zone)));
}

// --- drawing -----------------------------------------------------------------------------------

void FrontEnd::draw(const gx::FrameContext& frame) {
    m_width = static_cast<float>(frame.extent.width);
    m_height = static_cast<float>(frame.extent.height);
    if (m_screen == Screen::Characters && m_preview) {
        // The model first; the 2D layer then draws over it without the opaque background.
        m_preview->show(m_charIndex < m_characters.size() ? &m_characters[m_charIndex] : nullptr);
        m_preview->draw(frame, 0.0f, rowRect(0, m_width, m_height).x / std::max(m_width, 1.0f));
    }
    m_draw->begin(frame);
    if (m_screen != Screen::Characters || !m_preview) m_draw->rect({0, 0, m_width, m_height}, kBackground);
    switch (m_screen) {
    case Screen::Login: drawLogin(m_width, m_height); break;
    case Screen::Realms: drawRealms(m_width, m_height); break;
    case Screen::Characters: drawCharacters(m_width, m_height); break;
    case Screen::Done: break;
    }
    // The status line (an error, a "connecting…", or nothing) and the key hints.
    if (!m_message.empty())
        m_draw->centred(m_body, {0, m_height - 168.0f, m_width, 22}, m_message, m_messageIsError ? kError : kDim);
    const char* hint = "Tab switches field · Enter confirms · Esc quits";
    if (m_screen == Screen::Realms)
        hint = "Up/Down select · Enter or click connects · Esc back";
    else if (m_screen == Screen::Characters)
        hint = "Up/Down or click select · drag turns · Enter or double-click enters the world · Esc back";
    m_draw->centred(m_body, {0, m_height - 40.0f, m_width, 20}, hint, kDim);
    m_draw->end();
}

void FrontEnd::drawLogin(float w, float h) {
    m_draw->centred(m_title, {0, h * 0.12f, w, 46}, "OPENWOW", kGold);
    m_draw->centred(m_body, {0, h * 0.12f + 50.0f, w, 22}, "World of Warcraft 3.3.5a (build 12340)", kDim);

    const LoginLayout layout = loginLayout(w, h);
    m_draw->rect(layout.panel, kPanel);
    m_draw->border(layout.panel, 1.0f, kBorder);

    static constexpr const char* kLabels[kFieldCount] = {"Account", "Password", "Server"};
    for (std::size_t i = 0; i < kFieldCount; ++i) {
        const ui::Rect field = layout.fields[i];
        m_draw->text(m_body, field.x + 2, field.y - 22.0f, kLabels[i], kDim, 0.85f);
        const bool focused = static_cast<int>(i) == m_focus && !m_busy;
        m_draw->rect(field, kField);
        m_draw->border(field, focused ? 2.0f : 1.0f, focused ? kGold : kBorder);
        const ui::TextField& value = i == 0 ? m_user : (i == 1 ? m_password : m_server);
        const std::string_view shown = value.display();
        const float textY = field.y + (field.h - m_body.lineHeight()) * 0.5f;
        m_draw->text(m_body, field.x + 10, textY, shown, kText);
        if (focused) {
            const float caret = field.x + 10 + m_body.width(shown);
            m_draw->rect({caret + 1, field.y + 6, 2, field.h - 12}, kGold);
        }
    }

    const bool buttonHot = layout.button.contains(m_mouseX, m_mouseY) || m_focus == static_cast<int>(kFieldCount);
    m_draw->rect(layout.button, buttonHot ? kSelected : kPanel);
    m_draw->border(layout.button, buttonHot ? 2.0f : 1.0f, buttonHot ? kGold : kBorder);
    m_draw->centred(m_body, layout.button, m_busy ? "Logging in…" : "Log In", kText);
}

void FrontEnd::drawRealms(float w, float h) {
    m_draw->centred(m_title, {0, h * 0.09f, w, 46}, "Choose a Realm", kGold);
    m_draw->centred(m_body, {0, h * 0.09f + 50.0f, w, 22}, m_realmsHeader, kDim);

    const std::span<const net::Realm> realms = m_logon ? m_logon->realms() : std::span<const net::Realm>{};
    for (std::size_t i = 0; i < realms.size(); ++i) {
        const net::Realm& realm = realms[i];
        const ui::Rect row = rowRect(i, w, h);
        const bool selected = i == m_realmIndex;
        m_draw->rect(row, selected ? kSelected : (row.contains(m_mouseX, m_mouseY) ? kHover : kPanel));
        if (selected) m_draw->border(row, 1.0f, kGold);
        m_draw->text(m_body, row.x + 16, row.y + 6, realm.name, realm.locked ? kDim : kText, 1.15f);
        if (i < m_realmLabels.size()) m_draw->text(m_body, row.x + 16, row.y + 31, m_realmLabels[i], kDim, 0.85f);
        if (realm.locked) m_draw->text(m_body, row.x + row.w - 76, row.y + 6, "Locked", kLocked, 1.0f);
    }

    const ui::Rect button = bottomButton(w, h);
    const bool hot = button.contains(m_mouseX, m_mouseY);
    m_draw->rect(button, hot ? kSelected : kPanel);
    m_draw->border(button, hot ? 2.0f : 1.0f, hot ? kGold : kBorder);
    m_draw->centred(m_body, button, m_busy ? "Connecting…" : "Connect", kText);
}

void FrontEnd::drawCharacters(float w, float h) {
    const ui::Rect column = rowRect(0, w, h); // the title sits over the list, the model takes the rest
    m_draw->centred(m_title, {column.x, h * 0.09f, column.w, 46}, "Choose a Character", kGold);
    m_draw->centred(m_body, {column.x, h * 0.09f + 50.0f, column.w, 22}, m_charactersHeader, kDim);

    for (std::size_t i = 0; i < m_characters.size(); ++i) {
        const net::CharacterInfo& c = m_characters[i];
        const ui::Rect row = rowRect(i, w, h);
        const bool selected = i == m_charIndex;
        m_draw->rect(row, selected ? kSelected : (row.contains(m_mouseX, m_mouseY) ? kHover : kPanel));
        if (selected) m_draw->border(row, 1.0f, kGold);
        m_draw->text(m_body, row.x + 16, row.y + 6, c.name, kText, 1.15f);
        if (i < m_characterLabels.size())
            m_draw->text(m_body, row.x + 16, row.y + 31, m_characterLabels[i], kDim, 0.85f);
    }

    const ui::Rect button = bottomButton(w, h);
    const bool hot = button.contains(m_mouseX, m_mouseY);
    m_draw->rect(button, hot ? kSelected : kPanel);
    m_draw->border(button, hot ? 2.0f : 1.0f, hot ? kGold : kBorder);
    m_draw->centred(m_body, button, m_busy ? "Entering…" : "Enter World", kText);
}

} // namespace ow::app
