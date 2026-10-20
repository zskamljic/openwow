#pragma once

// The interim glue front end (T-0117): login -> realm list -> character select -> the world.
// It is what a bare `openwow` shows, drawn with ow::ui's 2D layer (draw2d.hpp) and driven by the
// same network steps the --login path uses (ow::client::Logon, then Session). A stand-in for the
// real GlueXML screens (T-0113/T-0114), kept in src/app so it can be deleted again; --map, --login
// and --bootstrap never touch it.
//
// The blocking steps (auth, world connect, character list, entering the world) each run on a thread
// of their own so the screen keeps drawing; a future hands the result back to the main thread. A
// step owns everything it touches, so quitting or stepping back never waits for one (T-0139).

#include "preview.hpp"

#include "ow/app/options.hpp"
#include "ow/client/logon.hpp"
#include "ow/client/session.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/ui/draw2d.hpp"
#include "ow/ui/text_field.hpp"

#include <cstddef>
#include <expected>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct SDL_Window;
union SDL_Event;

namespace ow::db {
class Database;
}
namespace ow::vfs {
class FileSystem;
}

namespace ow::app {

// The 2D layer's font: the client's Fonts\FRIZQT__.TTF from the archives, else an installed
// sans-serif. Empty when neither can be read.
std::vector<std::uint8_t> loadScreenFont(const vfs::FileSystem& fs);

class FrontEnd {
public:
    // Loads the screens' font (the client's Fonts\FRIZQT__.TTF from the archives when they are
    // mounted, else a system font) and prepares the 2D layer. `window` gets SDL text input.
    static std::expected<std::unique_ptr<FrontEnd>, std::string> create(SDL_Window* window, const gx::Device& device,
                                                                        vk::Format colorFormat,
                                                                        const vfs::FileSystem& fs,
                                                                        const db::Database& db, const Options& options);

    ~FrontEnd();

    // One SDL event. False when the user asked to quit (window close, or Escape at the login screen).
    bool handle(const SDL_Event& event);
    // Collects the running step and, with --ui-step, starts the next automatic one.
    void update();
    // The frame's 2D overlay (ow::ui::Draw2d).
    void draw(const gx::FrameContext& frame);

    // True once nothing is in flight and the --ui-step budget is used up: --frames then starts
    // counting, so a capture always shows the screen the steps reached.
    [[nodiscard]] bool settled() const;
    // The character is in the world: main hands the frame loop over to the world path.
    [[nodiscard]] bool finished() const { return m_finished; }
    // Only after finished(): the session, already in the world.
    [[nodiscard]] std::unique_ptr<client::Session> takeSession() { return std::move(m_session); }

private:
    FrontEnd(const db::Database& db, const Options& options) : m_db(&db), m_options(options) {}

    enum class Screen { Login, Realms, Characters, Done };

    // One blocking step's outcome. The step gets its inputs copied or moved in and hands back what
    // it built here; collectWork() moves that into the members the next screen reads.
    struct StepResult {
        std::string error; // empty: the step worked
        std::shared_ptr<const client::Logon> logon;
        std::unique_ptr<client::Session> session;
        std::vector<net::CharacterInfo> characters;
    };
    using Work = std::move_only_function<void(StepResult&)>;
    // Runs `work` on a detached thread. It must not touch the FrontEnd: an abandoned step finishes
    // on its own and drops what it built.
    void startWork(Work work, std::string status);
    void collectWork();
    void abandonWork();                    // stop waiting for the step in flight (Escape, quitting)
    bool submit();                         // the login screen: start the auth step
    bool pickRealm(std::size_t index);     // the realm screen: connect and ask for the characters
    bool pickCharacter(std::size_t index); // the character screen: enter the world
    void back();                           // Escape: one screen backwards (the login screen quits)
    // The index of the --char character in the list, if it is there.
    [[nodiscard]] std::optional<std::size_t> namedCharacter() const;

    ui::TextField& focusField();
    // The layout of the login screen: shared by the drawing and the hit tests.
    struct LoginLayout {
        ui::Rect panel{};
        ui::Rect fields[3]{};
        ui::Rect button{};
    };
    [[nodiscard]] LoginLayout loginLayout(float w, float h) const;
    [[nodiscard]] ui::Rect rowRect(std::size_t index, float w, float h) const;
    [[nodiscard]] ui::Rect bottomButton(float w, float h) const;
    [[nodiscard]] std::optional<std::size_t> rowAt(float x, float y, std::size_t count) const;
    void click(float x, float y, int clicks);

    // Display helpers, from the DBCs (falling back to the raw ids when a table is missing).
    [[nodiscard]] std::string raceName(std::uint8_t race, std::uint8_t gender) const;
    [[nodiscard]] std::string className(std::uint8_t cls, std::uint8_t gender) const;
    [[nodiscard]] std::string zoneName(std::uint32_t area) const;
    [[nodiscard]] std::string realmDetail(const net::Realm& realm) const;
    // The realm and character screens' text, built when their lists arrive rather than every frame.
    void buildRealmLabels();
    void buildCharacterLabels();

    void drawLogin(float w, float h);
    void drawRealms(float w, float h);
    void drawCharacters(float w, float h);
    static std::string populationName(float population);

    const db::Database* m_db;
    const gx::Device* m_device = nullptr; // for the teardown of the 2D layer's GPU objects
    Options m_options;
    client::LoginOptions m_loginOptions; // what the login screen submits

    std::unique_ptr<ui::Draw2d> m_draw;
    ui::Font m_body, m_title;

    ui::TextField m_user{32}, m_password{32, true}, m_server{64};
    int m_focus = 0;       // 0 account, 1 password, 2 server, 3 the button
    std::string m_message; // the status/error line under the panel
    bool m_messageIsError = false;

    std::shared_ptr<const client::Logon> m_logon; // shared (read-only) with a connect step while it runs
    std::unique_ptr<client::Session> m_session;
    std::vector<net::CharacterInfo> m_characters;
    std::string m_realmsHeader, m_charactersHeader;
    std::vector<std::string> m_realmLabels, m_characterLabels; // one per row
    std::size_t m_realmIndex = 0, m_charIndex = 0;

    std::future<StepResult> m_work; // valid while a step is in flight
    Screen m_screen = Screen::Login;
    bool m_busy = false, m_finished = false;
    // --ui-step: how many steps to run on their own before holding for the capture. -1: none.
    int m_stepsDone = 0;
    bool m_autoBlocked = false;     // a step failed: stop guessing until the user types again
    SDL_Window* m_window = nullptr; // SDL text input is toggled on it

    float m_mouseX = 0, m_mouseY = 0; // for hover highlights and clicks
    // The character screen's model (null without client data); dragging on it turns it.
    std::unique_ptr<CharacterPreview> m_preview;
    bool m_dragging = false;
    float m_width = 0, m_height = 0; // the last frame's extent, for hit tests
};

} // namespace ow::app
