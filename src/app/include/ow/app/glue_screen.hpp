#pragma once
// The glue screens as GlueXML draws them (T-0218): Interface\GlueXML\GlueXML.toc loaded, run and laid
// out by ow::ui::Interface and drawn by ow::ui::GlueRenderer, in the window's size: what a bare `openwow`
// shows before the world (T-0361; the interim native screens are gone). The window's mouse and keys go
// to the frames (ow::ui::InputRouter, T-0243); the Login button (DefaultServerLogin) logs in to the
// server on a background thread, reports through the status dialog as the client does, connects to the
// realm and shows the character screen, which lists the account's characters (GetCharacterListUpdate asks
// the realm), selects one and enters the world with it (EnterWorld); then finished() and the session goes to
// the world. A shown Model frame's scene (the login background, the race's background at the character
// screen) draws under the 2D layer (glue_model.hpp); the character's own model is not drawn yet.

#include "ow/app/client_config.hpp"
#include "ow/app/glue_model.hpp"
#include "ow/app/icons.hpp"
#include "ow/app/ui_input.hpp"
#include "ow/client/logon.hpp"
#include "ow/client/session.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/ui/draw2d.hpp"
#include "ow/ui/glue_renderer.hpp"
#include "ow/ui/input.hpp"
#include "ow/ui/interface.hpp"
#include "ow/ui/script_vm.hpp"

#include <expected>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Window;
union SDL_Event; // NOLINT(readability-identifier-naming) SDL's type

namespace ow::db {
class Database;
}
namespace ow::vfs {
class FileSystem;
}

namespace ow::app {

class GlueScreen {
    struct Token { // only create() makes one
        explicit Token() = default;
    };

public:
    // The UI laid out for `window`'s size in pixels (768 UI units high, as the client's), logging in to
    // `server`'s host and port (its realm and character pick the realm and, later, the character), with the
    // client's CVars from `config` (saved when the character enters the world, as Glue_EnterWorld does).
    // `window`, `device`, `fs`, `db` and `config` are non-owning observers and must outlive the screen; the
    // window gets SDL text input while it lives. Without a 3D scene (its World fails) the model frames stay empty.
    static std::expected<std::unique_ptr<GlueScreen>, std::string>
    create(SDL_Window* window, const gx::Device& device, vk::Format colorFormat, const vfs::FileSystem& fs,
           const db::Database& db, ClientConfig& config, client::LoginOptions server,
           std::unique_ptr<client::Session> session = nullptr);
    GlueScreen(Token token, SDL_Window* window, const gx::Device& device, const vfs::FileSystem& fs,
               const db::Database& db, ClientConfig& config, std::unique_ptr<ui::Draw2d> draw,
               std::unique_ptr<ui::Interface> ui, client::LoginOptions server);
    ~GlueScreen();
    GlueScreen(const GlueScreen&) = delete;
    GlueScreen& operator=(const GlueScreen&) = delete;
    GlueScreen(GlueScreen&&) = delete;
    GlueScreen& operator=(GlueScreen&&) = delete;

    // One SDL event: the mouse and keys into the frames. False once the UI asked to quit (QuitGame).
    bool handle(const SDL_Event& event);
    // A test script's input (test_script.hpp, T-0448), as GameUi takes it: a left click at window fractions, a key by
    // its name ("TAB", "ENTER"), text into the focused edit box, Lua in the glue VM. Whether something took it.
    bool clickAt(float x, float y);
    bool pressKey(std::string_view name);
    bool typeText(const std::string& text);
    bool runLua(std::string_view code);
    // The UI asked to quit (QuitGame), from an event or a script's input.
    [[nodiscard]] bool quitAsked() const { return m_quit; }
    // The GlueXML interface (the host gives its environment the sound system).
    [[nodiscard]] ui::Interface& interface() { return *m_ui; }
    // Once a frame, before draw(): the input's frame (the mouse's frame, the cursor's blink) and the login.
    void update(float elapsed);
    void draw(const gx::FrameContext& frame);

    // A login is in flight (tests and a script's frame() wait for it).
    [[nodiscard]] bool busy() const { return m_work.valid(); }
    // The session at the character screen once logged in, else null (also while a step has it).
    [[nodiscard]] client::Session* session() const { return m_session.get(); }
    // EnterWorld worked: the character is in the world and takeSession() hands the session over.
    [[nodiscard]] bool finished() const { return m_finished; }
    [[nodiscard]] std::unique_ptr<client::Session> takeSession() { return std::move(m_session); }

private:
    // One login step's outcome, built on its thread and collected by update().
    struct StepResult {
        std::string error;                       // empty: the step worked
        std::optional<std::uint32_t> loginError; // the logon failed: the client's error code (client::login_error)
        std::shared_ptr<const client::Logon> logon;
        std::unique_ptr<client::Session> session;
        std::optional<std::vector<net::CharacterInfo>> characters; // a character list arrived
        bool entered = false;                                      // the session is in the world
    };
    void login(std::string account, std::string password); // DefaultServerLogin
    void requestCharacters();                              // GetCharacterListUpdate
    void enterWorld(std::size_t index);                    // EnterWorld
    void disconnect();                                     // DisconnectFromServer
    // The list as the character screen reads it: the zones' names from AreaTable.
    [[nodiscard]] std::vector<ui::FrameScript::GlueCharacter> glueCharacters() const;
    void startStep(std::move_only_function<void(StepResult&)> work);
    void collectStep();
    void statusDialog(std::string_view event, std::string_view arg1, std::string_view arg2 = {});
    void loginErrorDialog(std::uint32_t code);
    // The first shown Model frame with a model, or null: the one the scene shows.
    [[nodiscard]] const net::CharacterInfo* selectedCharacter() const;
    [[nodiscard]] const ui::Frame* modelFrame() const;

    SDL_Window* m_window;       // never null
    const gx::Device* m_device; // never null: the 2D layer's GPU objects go back to it
    const db::Database* m_db;   // never null
    ClientConfig* m_config;     // never null
    std::unique_ptr<ui::Draw2d> m_draw;
    IconCache m_images;
    std::unique_ptr<ui::Interface> m_ui;
    ui::GlueRenderer m_renderer;
    ui::Screen m_screen; // the UI's size, which the input router reads
    UiPixels m_pixels;   // the window's pixels the UI is laid out for (followWindowSize)
    ui::InputRouter m_input;
    std::unique_ptr<GlueModelScene> m_scene; // null when it could not be made
    const ui::Frame* m_modelFrame = nullptr; // what the scene shows, as of the last update
    client::LoginOptions m_server;
    std::future<StepResult> m_work;
    std::shared_ptr<const client::Logon> m_logon;
    std::unique_ptr<client::Session> m_session;
    std::vector<net::CharacterInfo> m_characters; // the realm's list, as the character screen shows it
    bool m_quit = false;
    bool m_finished = false;
    ui::ScriptErrorLog m_errorLog; // logs the VM's Lua errors once each (the load's come with the first update)
};

} // namespace ow::app
