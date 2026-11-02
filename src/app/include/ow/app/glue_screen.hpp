#pragma once
// The glue screens as GlueXML draws them (T-0218): Interface\GlueXML\GlueXML.toc loaded, run and laid
// out by ow::ui::Interface and drawn by ow::ui::GlueRenderer, in the window's size. `--glue` shows the
// login screen this way instead of the interim front end (screens.hpp). The window's mouse and keys go
// to the frames (ow::ui::InputRouter, T-0243); the Login button (DefaultServerLogin) logs in to the
// server on a background thread, reports through the status dialog as the client does, connects to the
// realm and shows the character screen. A shown Model frame's scene (the login background, AccountLogin)
// draws under the 2D layer (glue_model.hpp); the character screen lists nothing yet.

#include "ow/app/glue_model.hpp"
#include "ow/app/icons.hpp"
#include "ow/client/logon.hpp"
#include "ow/client/session.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/ui/draw2d.hpp"
#include "ow/ui/glue_renderer.hpp"
#include "ow/ui/input.hpp"
#include "ow/ui/interface.hpp"

#include <expected>
#include <future>
#include <memory>
#include <string>
#include <string_view>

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
    // `server`'s host and port (its realm and character pick the realm and, later, the character).
    // `window`, `device`, `fs` and `db` are non-owning observers and must outlive the screen; the window gets
    // SDL text input while it lives. Without a 3D scene (its World fails) the model frames stay empty.
    static std::expected<std::unique_ptr<GlueScreen>, std::string>
    create(SDL_Window* window, const gx::Device& device, vk::Format colorFormat, const vfs::FileSystem& fs,
           const db::Database& db, client::LoginOptions server);
    GlueScreen(Token token, SDL_Window* window, const gx::Device& device, const vfs::FileSystem& fs,
               std::unique_ptr<ui::Draw2d> draw, std::unique_ptr<ui::Interface> ui, client::LoginOptions server);
    ~GlueScreen();
    GlueScreen(const GlueScreen&) = delete;
    GlueScreen& operator=(const GlueScreen&) = delete;
    GlueScreen(GlueScreen&&) = delete;
    GlueScreen& operator=(GlueScreen&&) = delete;

    // One SDL event: the mouse and keys into the frames. False once the UI asked to quit (QuitGame).
    bool handle(const SDL_Event& event);
    // Typed as if from the keyboard (--glue-type): text, with {TAB}, {ENTER} and other key names in braces.
    void type(std::string_view keys);
    // Once a frame, before draw(): the input's frame (the mouse's frame, the cursor's blink) and the login.
    void update(float elapsed);
    void draw(const gx::FrameContext& frame);

    // A login is in flight (tests and --frames wait for it).
    [[nodiscard]] bool busy() const { return m_work.valid(); }
    // The session at the character screen once logged in, else null.
    [[nodiscard]] client::Session* session() const { return m_session.get(); }

private:
    // One login step's outcome, built on its thread and collected by update().
    struct StepResult {
        std::string error; // empty: the step worked
        std::shared_ptr<const client::Logon> logon;
        std::unique_ptr<client::Session> session;
        std::size_t characters = 0;
    };
    void login(std::string account, std::string password); // DefaultServerLogin
    void startStep(std::move_only_function<void(StepResult&)> work);
    void collectStep();
    void statusDialog(std::string_view event, std::string_view arg1, std::string_view arg2 = {});
    // The first shown Model frame with a model, or null: the one the scene shows.
    [[nodiscard]] const ui::Frame* modelFrame() const;

    SDL_Window* m_window;       // never null
    const gx::Device* m_device; // never null: the 2D layer's GPU objects go back to it
    std::unique_ptr<ui::Draw2d> m_draw;
    IconCache m_images;
    std::unique_ptr<ui::Interface> m_ui;
    ui::GlueRenderer m_renderer;
    ui::Screen m_screen; // the UI's size, which the input router reads
    ui::InputRouter m_input;
    std::unique_ptr<GlueModelScene> m_scene; // null when it could not be made
    const ui::Frame* m_modelFrame = nullptr; // what the scene shows, as of the last update
    client::LoginOptions m_server;
    std::future<StepResult> m_work;
    std::shared_ptr<const client::Logon> m_logon;
    std::unique_ptr<client::Session> m_session;
    bool m_quit = false;
    std::size_t m_errorsLogged = 0; // the VM's Lua errors logged so far (the load's come with the first update)
};

} // namespace ow::app
