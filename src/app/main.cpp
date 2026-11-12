// openwow — the client executable.
//
//   openwow [--client DIR]                      # the login, realm and character screens
//   openwow [--validate|--no-validate] [--novsync] [--max-fps N] [--max-fps-bk N] [--no-glow] [--frames N]
//           [--screenshot out.ppm] [--size WxH] [-v] [--ui-step N] ...
//
// With none of --map, --login or --bootstrap the app shows the glue front end (screens.hpp):
// log in (--login USER:PASS and --server prefill the fields), pick a realm, pick a character and
// enter the world. --ui-step N performs N of those steps without input and then holds the screen,
// so --frames/--screenshot capture each one deterministically.
// --bootstrap draws the gx test triangle (no client data needed). With --map: renders that map's
// terrain around the given world position (WoW coordinates: x north, y west, z up; yaw 0 = north,
// like the server's orientation). Fly with WASD/QE, look with the right mouse button, Shift = fast.
// With --login: logs in to a server (default 127.0.0.1:3724), enters the world with the
// character (--char NAME, default the first) and plays it: our movement goes to the server and
// every unit and player around is drawn where the server says it is.
//   --frames N        exit after N frames (automation)
//   --screenshot F    write the last frame to F (binary PPM); implies --frames 60 if not given
// All options: options.cpp (usage()).

#include "ow/app/frame_clock.hpp"
#include "ow/app/game_ui.hpp"
#include "ow/app/glue_screen.hpp"
#include "ow/app/hud.hpp"
#include "ow/app/input.hpp"
#include "ow/app/online.hpp"
#include "ow/app/options.hpp"
#include "ow/app/scene.hpp"
#include "ow/app/screens.hpp"
#include "ow/app/scripted_run.hpp"
#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/world.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

namespace {

struct WindowDeleter {
    void operator()(SDL_Window* w) const { SDL_DestroyWindow(w); }
};

struct SdlSession {
    bool ok = SDL_Init(SDL_INIT_VIDEO);
    ~SdlSession() { SDL_Quit(); }
};

// Points the options at what the server decided about the character we play: the map, the position
// and the look. The tail of goOnline, also used after the front end (screens.hpp) logged us in.
std::expected<void, std::string> applyLogin(ow::app::Options& o, ow::client::Session& s, const ow::db::Database& db) {
    const auto directory = ow::app::mapDirectory(db, s.mapId());
    if (!directory) return std::unexpected(std::format("map {} is not in Map.dbc", s.mapId()));
    o.mapName = *directory;
    const auto& p = s.loginPosition();
    o.camera.position = glm::dvec3(p.x, p.y, p.z);
    o.camera.yaw = s.loginOrientation();
    o.character = ow::app::appearanceOf(s.character());
    o.equipment = ow::app::equipmentOf(s.character());
    o.creatureDisplay.reset();
    o.playerMode = true;
    // The interim HUD's chat box, --say and --whisper speak the race's language, as FrameXML's SendChatMessage
    // does (T-0258): a Horde character's Common is dropped by the server.
    if (const auto language = ow::app::raceLanguage(db, s.character().race)) {
        s.setChatLanguage(*language);
    }
    return {};
}

// Logs in and applies it. Done before the window opens, so a bad password fails without one.
std::expected<std::unique_ptr<ow::client::Session>, std::string> goOnline(ow::app::Options& o,
                                                                          const ow::db::Database& db) {
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access) main() calls goOnline only when o.login is set.
    auto session = ow::client::Session::login(*o.login);
    if (!session) return std::unexpected(session.error());
    if (auto applied = applyLogin(o, **session, db); !applied) return std::unexpected(applied.error());
    return session;
}

// The world for o.mapName at the camera; false (logged) when it cannot be shown.
bool loadMap(ow::app::Scene& scene, const ow::app::Options& o) {
    auto loaded = scene.load(o.mapName, o.camera.position, o.camera.yaw, o.camera);
    if (!loaded) ow::log::error("{}", loaded.error());
    return loaded.has_value();
}

// What a create() made, or null with its error logged.
template <class T> std::unique_ptr<T> createLogged(std::expected<std::unique_ptr<T>, std::string> created) {
    if (!created) {
        ow::log::error("{}", created.error());
        return nullptr;
    }
    return std::move(*created);
}

// What is over the world once we play online: FrameXML (game_ui.hpp) and the interim HUD under it, which still
// targets, attacks and takes the action keys but draws only with --interim-hud (and FrameXML is not loaded then).
struct WorldUi {
    std::unique_ptr<ow::app::Hud> hud;
    std::unique_ptr<ow::app::HudWorld> world; // what FrameXML's unit functions read; outlives the frames
    std::unique_ptr<ow::app::GameUi> frames;  // null with --interim-hud
    float since = 0.0f;                       // when it came up: the scripted run counts from there

    // The HUD now; FrameXML once the player's object is in (framesReady). False (logged) when the HUD cannot be made.
    bool start(SDL_Window* window, const ow::gx::Renderer& gpu, const ow::vfs::FileSystem& fs,
               const ow::db::Database& db, const ow::app::Options& o, ow::client::Session& session, float now) {
        since = now;
        hud = createLogged(ow::app::Hud::create(gpu.device(), gpu.colorFormat(), fs, db));
        if (hud == nullptr) {
            return false;
        }
        hud->setDrawn(o.interimHud);
        if (!o.interimHud) {
            world = std::make_unique<ow::app::HudWorld>(session, *hud, &db);
            pending = Pending{.window = window, .gpu = &gpu, .fs = &fs, .session = &session};
        }
        return true;
    }
    // Loads FrameXML once the player's object exists: the client fires PLAYER_ENTERING_WORLD when the player is in
    // the world, and PlayerFrame reads its unit then. False (logged) when it cannot be made.
    bool framesReady() {
        if (!pending || pending->session->objects().find(pending->session->playerGuid()) == nullptr) {
            return true;
        }
        frames =
            createLogged(ow::app::GameUi::create(pending->window, pending->gpu->device(), pending->gpu->colorFormat(),
                                                 *pending->fs, pending->session->character(), world.get()));
        pending.reset();
        if (frames != nullptr) {
            hud->setAutoLootDefault(frames->interface().cvars().find("autoLootDefault"));
            hud->setAutoInteract(frames->interface().cvars().find("autoInteract"));
            hud->setAutoStand(frames->interface().cvars().find("autoStand"));
            auto& script = frames->interface().script();
            hud->setUnitNames(world.get(), frames->interface().cvars(),
                              [&script](std::string_view key) { return script.globalText(key); });
        }
        return frames != nullptr;
    }

    struct Pending { // what framesReady makes FrameXML with; all outlive the WorldUi
        SDL_Window* window;
        const ow::gx::Renderer* gpu;
        const ow::vfs::FileSystem* fs;
        ow::client::Session* session;
    };
    std::optional<Pending> pending;
};

// The keys an unattended run presses (ScriptedRun says which are due).
void pressScripted(const ow::app::ScriptedRun::Due& due, const ow::app::Options& o, ow::app::Hud& hud,
                   ow::client::Session& session, ow::app::GameUi* frames) {
    if (due.tab) hud.pressTab();
    if (due.attackNearest) hud.pressAttackNearest();
    if (due.loot) {
        hud.pressLootNearest();
    }
    for (const auto& name : due.interacts) { // --interact-after, T-0334
        hud.pressInteract(name);
    }
    if (due.command && o.commandAfter.has_value()) {
        hud.say(session, o.commandAfter->what);
    }
    // --cast-every: with --tab-after, a fight fought with spells and no keyboard (T-0126).
    if (due.castSlot) hud.pressSlot(static_cast<std::size_t>(o.castSlot - 1));
    // --release-after: the R key, so a run can walk its ghost out of the graveyard (T-0075).
    if (due.releaseSpirit) hud.pressReleaseSpirit();
    if (due.sitStand) { // --sit-after: the X key (T-0166)
        hud.pressSitStand();
    }
    if (due.castSpell && o.castSpell) { // T-0196
        hud.castSpell(o.castSpell->what);
    }
    for (const auto& at : due.clicks) { // --click-after, T-0201: the frames first, as a real click (T-0331)
        if (frames == nullptr || !frames->clickAt(at.x, at.y)) {
            hud.clickAt(at.x, at.y);
        }
    }
    for (const auto& at : due.rightClicks) { // --right-click-after, T-0372: the world's (no frame takes it here)
        hud.rightClickAt(at.x, at.y);
    }
    for (const auto& key : due.keys) { // --press-key-after, T-0328: the frames and the bindings, as a real key
        if (frames == nullptr || !frames->pressKey(key)) {
            ow::log::info("--press-key-after {}: nothing took it", key);
        }
    }
    for (const auto& code : due.lua) { // --lua-after, T-0333
        if (frames == nullptr || !frames->interface().vm().run(code, "--lua-after")) {
            ow::log::warn("--lua-after: did not run (no game UI, or a Lua error)");
        }
    }
    for (const auto& text : due.typed) { // --type-after, T-0329: as SDL's text input
        if (frames == nullptr || !frames->typeText(text)) {
            ow::log::info("--type-after {:?}: no edit box has the focus", text);
        }
    }
    if (due.petAction && o.petAction) { // Ctrl+N, T-0196
        hud.pressPetSlot(static_cast<std::size_t>(o.petAction->what - 1));
    }
    // The chat box without a keyboard (T-0124): the same lines the box would send, once.
    if (due.speak) {
        if (o.setAction) {
            session.setActionButton(o.setAction->first, o.setAction->second);
        }
        if (o.sayText) hud.say(session, *o.sayText);
        if (o.yellText) session.say(*o.yellText, ow::net::ChatType::Yell);
        if (!o.whisperTo.first.empty()) session.whisper(o.whisperTo.first, o.whisperTo.second);
    }
}

void logFrameTimes(std::vector<float> ms) {
    if (ms.empty()) return;
    std::ranges::sort(ms);
    double sum = 0.0;
    for (const float f : ms) sum += f;
    const auto pct = [&](double p) {
        return ms[std::min(ms.size() - 1, static_cast<std::size_t>(p * static_cast<double>(ms.size())))];
    };
    ow::log::info("frame time over {} frames: avg {:.2f} ms, p50 {:.2f}, p99 {:.2f}, max {:.2f}", ms.size(),
                  sum / static_cast<double>(ms.size()), pct(0.5), pct(0.99), ms.back());
}

// One keyboard or mouse event; false when it asks to quit (Escape outside the front end with nothing targeted).
// While the front end is up it owns the keyboard and mouse: Escape means "one screen back". In the world the HUD
// takes clicks, Tab and the first Escape that FrameXML did not take.
bool handleInput(const SDL_Event& e, float& wheel, ow::app::FrontEnd* ui, ow::app::GlueScreen* glue,
                 const WorldUi& world) {
    if (ui != nullptr) {
        return ui->handle(e);
    }
    if (glue != nullptr) {
        return glue->handle(e);
    }
    // The frames first; the world (WorldFrame, under all of them) gets what none took (game_ui.cpp).
    if (world.frames != nullptr && world.frames->handle(e)) {
        return true;
    }
    ow::app::Hud* hud = world.hud.get();
    if (e.type == SDL_EVENT_MOUSE_WHEEL) {
        // Shift+wheel pages the action bar (SHIFT-MOUSEWHEELUP is PREVIOUSACTIONPAGE); otherwise it zooms.
        if (hud != nullptr && (SDL_GetModState() & SDL_KMOD_SHIFT) != 0 && e.wheel.y != 0.0f) {
            hud->stepActionPage(e.wheel.y > 0.0f ? -1 : 1);
        } else {
            wheel += e.wheel.y;
        }
        return true;
    }
    if (hud != nullptr && hud->handle(e)) {
        return true;
    }
    if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE) {
        ow::log::debug("quit: Escape");
        return false;
    }
    return true;
}

// Window events; false once the user asked to quit (window closed, or handleInput). `input` false (--no-input,
// T-0272): the keyboard and mouse are ignored; closing the window still quits.
bool pumpEvents(ow::gx::Renderer& gpu, float& wheel, ow::app::FrontEnd* ui, ow::app::GlueScreen* glue,
                const WorldUi& world, bool input) {
    bool running = true;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) {
            ow::log::debug("quit: the window was closed");
            running = false;
        } else if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
            gpu.notifyResized();
        } else if (input && !handleInput(e, wheel, ui, glue, world)) {
            running = false;
        }
    }
    return running;
}

// What happens in the world this frame: the server's part, then the player (or the free camera).
std::expected<void, std::string> stepWorld(const ow::app::Frame& f, const ow::app::Options& o, SDL_Window* window,
                                           ow::app::Scene& scene, ow::client::Session* session,
                                           ow::app::ObjectPresenter& presenter, const ow::db::Database& db,
                                           ow::world::Camera& camera, float& wheel, const WorldUi& ui) {
    ow::app::Hud* hud = ui.hud.get();
    if (session != nullptr) {
        if (auto r = ow::app::applyServer(*session, scene, presenter, db, camera); !r) return r;
    }
    if (scene.player() != nullptr) {
        const bool automate = f.t >= o.autoDelay;
        ow::app::HeldKeys held{
            .forward = o.autorun && automate, .jump = o.autojump && automate, .sink = o.autosink && automate};
        for (const auto& e : o.keyScript) { // --keys: the events up to now, in order
            if (e.time > f.t) break;
            if (bool* key = held.named(e.key)) {
                *key = e.down;
            }
        }
        // While the chat line is open the keys belong to it: the character stands still, as it does
        // in the client while the chat frame has the keyboard.
        auto input = (hud != nullptr && hud->chatOpen())
                         ? ow::world::PlayerInput{}
                         : ow::app::playerInput(window, held, wheel, !o.noInput.value_or(false), ui.frames.get());
        if ((session != nullptr) && (hud != nullptr)) {
            hud->clickToMove(*session, *scene.player(), input);
        }
        int width = 0;
        int height = 0;
        SDL_GetWindowSizeInPixels(window, &width, &height);
        const float aspect = height > 0 ? static_cast<float>(width) / static_cast<float>(height) : 1.0f;
        scene.updatePlayer(f.dt, input, camera, aspect);
        wheel = 0.0f;
        if (session != nullptr) {
            ow::app::publishPlayer(*session, scene, presenter);
        }
        if ((session != nullptr) && (hud != nullptr)) {
            hud->update(*session, scene.player(), *scene.world(), presenter, camera);
        }
        if (ui.frames != nullptr) {
            ui.frames->update(f.dt);
        }
    } else if (scene.world() != nullptr) {
        ow::app::updateFreeCamera(camera, f.dt, window, !o.noInput.value_or(false));
        if (o.flySpeed != 0.0f) camera.position += glm::dvec3(camera.forward() * o.flySpeed * f.dt);
        scene.updatePreview(camera.position);
    }
    return {};
}

// What the HUD draws over the world: the session's objects as the presenter shows them.
struct HudView {
    ow::app::Hud* hud = nullptr;
    ow::app::GameUi* frames = nullptr; // FrameXML, over everything
    ow::client::Session* session = nullptr;
    const ow::app::ObjectPresenter* presenter = nullptr;
};

// Draws the frame: the front end's 2D overlay while it is up, the world (and the HUD) otherwise.
std::expected<void, std::string> render(ow::gx::Renderer& gpu, ow::app::Scene& scene, const ow::world::Camera& camera,
                                        float t, ow::app::FrontEnd* ui, HudView hud = {}) {
    ow::gx::RecordFn record;
    if (ui != nullptr)
        record = [ui](const ow::gx::FrameContext& frame) { ui->draw(frame); };
    else if (auto* world = scene.world())
        record = [world, &camera, hud](const ow::gx::FrameContext& frame) {
            world->draw(frame, camera);
            if (hud.hud && hud.session && hud.presenter)
                hud.hud->draw(frame, *hud.session, *world, *hud.presenter, camera);
            if (hud.frames != nullptr) {
                hud.frames->draw(frame);
            }
        };
    // Boundary 3 of the error policy in docs/ARCHITECTURE.md: a driver-level failure
    // (vk::SystemError from anywhere under here) ends the run with a message instead of
    // unwinding out of main. Everything below returns std::expected.
    try {
        return gpu.renderFrame(t, record);
    } catch (const vk::SystemError& vkErr) {
        return std::unexpected(std::format("vulkan: {}", vkErr.what()));
    }
}

// The online frame: the world with the HUD and FrameXML over it (main passes the pieces `render` takes as a HudView).
std::expected<void, std::string> renderWorld(ow::gx::Renderer& gpu, ow::app::Scene& scene, const ow::app::Options& o,
                                             float t, const WorldUi& ui, ow::client::Session* session,
                                             const ow::app::ObjectPresenter& presenter) {
    return render(gpu, scene, o.camera, t, nullptr,
                  {.hud = ui.hud.get(), .frames = ui.frames.get(), .session = session, .presenter = &presenter});
}

// --screenshot: the last frame of --frames N, or with --shot-every a series to watch something happen (a
// cast, a missile): out.ppm -> out-00120.ppm, ...
void requestShots(ow::gx::Renderer& gpu, const ow::app::Options& o, std::uint64_t frames, bool settled) {
    if (o.screenshot.empty()) {
        return;
    }
    if (o.maxFrames && frames == *o.maxFrames) {
        gpu.requestScreenshot(o.screenshot);
    } else if (o.shotEvery != 0 && settled && frames % o.shotEvery == 0) {
        auto numbered = std::filesystem::path(o.screenshot);
        numbered.replace_filename(
            std::format("{}-{:05}{}", numbered.stem().string(), frames, numbered.extension().string()));
        gpu.requestScreenshot(numbered);
    }
}

// --glue: the login screen from GlueXML (glue_screen.hpp) for the window's size, into `glue`; false (logged)
// when it cannot be made. Without --glue, nothing.
bool startGlue(SDL_Window* window, const ow::gx::Renderer& gpu, const ow::vfs::FileSystem& fs,
               const ow::db::Database& db, const ow::app::Options& o, std::unique_ptr<ow::app::GlueScreen>& glue) {
    if (!o.glue) {
        return true;
    }
    auto created = ow::app::GlueScreen::create(window, gpu.device(), gpu.colorFormat(), fs, db, o.login.value_or({}));
    if (!created) {
        ow::log::error("{}", created.error());
        return false;
    }
    glue = std::move(*created);
    if (!o.glueType.empty()) {
        glue->type(o.glueType);
    }
    return true;
}

// The frame for --glue: the GlueXML screen's update (its input, OnUpdate, the login), then it alone drawn.
std::expected<void, std::string> renderGlue(ow::gx::Renderer& gpu, const ow::app::Frame& f, ow::app::GlueScreen& glue) {
    glue.update(f.dt);
    try {
        return gpu.renderFrame(f.t, [&glue](const ow::gx::FrameContext& frame) { glue.draw(frame); });
    } catch (const vk::SystemError& vkErr) {
        return std::unexpected(std::format("vulkan: {}", vkErr.what()));
    }
}

// Mounts the client data and turns --map into its directory (resolveMap); false (logged) when the run needs the data
// and it is not there, or the map is unknown.
bool mountClient(ow::vfs::FileSystem& fs, const ow::db::Database& db, ow::app::Options& o) {
    const bool mounted = !o.clientDir.empty() && fs.mountClient(o.clientDir) > 0;
    if ((o.login || !o.mapName.empty()) && !mounted) {
        ow::log::error("--map and --login need the client data: pass --client or set OPENWOW_CLIENT_DIR");
        return false;
    }
    if (!o.mapName.empty()) {
        auto directory = ow::app::resolveMap(db, o.mapName);
        if (!directory) {
            ow::log::error("{}", directory.error());
            return false;
        }
        o.mapName = std::move(*directory);
    }
    if (o.frontEnd() && !mounted) {
        ow::log::warn("no client data: the screens work, but entering the world will fail "
                      "(pass --client or set OPENWOW_CLIENT_DIR)");
    }
    return true;
}

// The front end handed us `session` in the world: its map and character, loaded. False (logged) when that fails.
bool enterWorld(ow::app::Options& o, ow::client::Session& session, const ow::db::Database& db, ow::app::Scene& scene) {
    if (auto applied = applyLogin(o, session, db); !applied) {
        ow::log::error("{}", applied.error());
        return false;
    }
    if (!loadMap(scene, o)) {
        return false;
    }
    if (scene.player() != nullptr) {
        session.resetMover(ow::app::moverState(*scene.player()));
    }
    ow::log::info("front end: in the world as '{}' on map {}", session.character().name, o.mapName);
    return true;
}

// The session of the front end or the GlueXML screen once its character is in the world, the screen gone with
// it (text input off, its 2D layer's GPU resources dropped); else null.
std::unique_ptr<ow::client::Session> enteredSession(std::unique_ptr<ow::app::FrontEnd>& ui,
                                                    std::unique_ptr<ow::app::GlueScreen>& glue) {
    std::unique_ptr<ow::client::Session> session;
    if (ui != nullptr && ui->finished()) {
        session = ui->takeSession();
        ui.reset();
    } else if (glue != nullptr && glue->finished()) {
        session = glue->takeSession();
        glue.reset();
    }
    return session;
}

// --face DEG points the character that way once, the mouse's stand-in: with --autorun the run then walks in that
// direction, which is how it reaches water it cannot steer into.
void faceOnce(ow::app::Scene& scene, ow::app::ScriptedRun& script) {
    if (const auto face = scene.player() != nullptr ? script.faceOnce() : std::nullopt) {
        ow::log::debug("--face {} deg (was {:.0f})", *face, glm::degrees(scene.player()->orientation()));
        scene.player()->faceToward(glm::radians(*face));
    }
}

// Holds the loop to the original's frame rate caps (maxFPS; maxFPSBk while the window has no keyboard focus,
// is covered or is minimised) and, in the background, lets the renderer skip frames rather than wait for a
// compositor that hands a hidden window an image about once a second (T-0254).
void pace(SDL_Window* window, ow::gx::Renderer& gpu, const ow::app::Options& o, ow::app::FrameLimiter& limiter) {
    const auto flags = SDL_GetWindowFlags(window);
    const bool minimised = (flags & SDL_WINDOW_MINIMIZED) != 0;
    const bool background = minimised || (flags & SDL_WINDOW_OCCLUDED) != 0 || (flags & SDL_WINDOW_INPUT_FOCUS) == 0;
    gpu.setNonBlocking(background);
    auto fps = ow::app::FrameLimiter::cap(o.maxFps.value_or(0), o.maxFpsBk.value_or(0), background);
    if (fps == 0 && minimised) {
        fps = ow::app::FrameLimiter::kMaxFpsBk; // nothing to draw: don't spin
    }
    const auto now = std::chrono::steady_clock::now();
    const auto wake = limiter.next(now, fps);
    if (wake > now) {
        std::this_thread::sleep_until(wake);
    }
}

// The end of a run: log out, report, and the exit code (3 when the validation layers complained).
int finish(const ow::gx::Renderer& gpu, ow::client::Session* session, const ow::app::Options& o,
           std::vector<float> frameTimes) {
    if (session != nullptr) {
        session->logout();
    }
    if (o.stats) {
        logFrameTimes(std::move(frameTimes));
    }
    const auto issues = gpu.device().validationIssues();
    ow::log::info("exiting after {} frames, {} validation issue(s)", gpu.frameIndex(), issues);
    return issues == 0 ? 0 : 3;
}

// The debug status line every two seconds: fps, the online state and the player.
class StatusReport {
public:
    explicit StatusReport(std::chrono::steady_clock::time_point start) : m_last(start) {}

    // `presented`: the renderer's frames presented so far.
    void frame(std::chrono::steady_clock::time_point now, std::uint64_t presented, ow::app::Scene& scene,
               const ow::client::Session* session, const ow::app::ObjectPresenter& presenter) {
        ++m_frames;
        if (now - m_last < std::chrono::seconds(2)) return;
        const double secs = std::chrono::duration<double>(now - m_last).count();
        // Frames drawn: in the background (T-0254) the loop may run on without a swapchain image.
        const auto drawn = presented - m_presented;
        ow::log::debug("{:.1f} fps{}", static_cast<double>(m_frames) / secs,
                       drawn == m_frames ? "" : std::format(", {:.1f} drawn", static_cast<double>(drawn) / secs));
        m_presented = presented;
        if (session != nullptr) {
            ow::app::logOnlineStatus(*session, presenter);
        }
        if (const auto* player = scene.player()) {
            // Water: the surface under us and the state it puts us in (T-0125), so a capture's log says
            // whether we are wading, floating or diving without needing the screenshot.
            const char* water = [&] {
                switch (player->swimState()) {
                case ow::world::SwimState::Land: return ", on land";
                case ow::world::SwimState::Wade: return ", wading";
                case ow::world::SwimState::Surface: return ", swimming at the surface";
                case ow::world::SwimState::Under: return ", swimming under";
                }
                return "";
            }();
            // The terrain under us too, so a dive can be checked against the lake bed (T-0155).
            const auto terrain = (scene.world() != nullptr)
                                     ? scene.world()->terrainHeight(player->position().x, player->position().y)
                                     : std::nullopt;
            ow::log::debug(
                "player at ({:.1f}, {:.1f}, {:.2f}) facing {:.0f} deg, animation {}{}{}{}", player->position().x,
                player->position().y, player->position().z, glm::degrees(player->orientation()), player->animation(),
                player->airborne() ? " (airborne)" : "", terrain ? std::format(", terrain at {:.2f}", *terrain) : "",
                player->liquidHeight() ? std::format(", water at {:.1f}{}", *player->liquidHeight(), water) : "");
        }
        m_last = now;
        m_frames = 0;
    }

private:
    std::chrono::steady_clock::time_point m_last;
    std::uint64_t m_frames = 0;
    std::uint64_t m_presented = 0;
};

// Online with a map: our mover starts where the scene put the player.
void startMover(ow::client::Session* session, ow::app::Scene& scene) {
    if (session != nullptr && scene.player() != nullptr) {
        session->resetMover(ow::app::moverState(*scene.player()));
    }
}

} // namespace

// NOLINTNEXTLINE(misc-const-correctness) the standard fixes main's signature
int main(int argc, char** argv) {
    auto parsed = ow::app::parseOptions(argc, argv);
    if (!parsed) {
        ow::log::error("{}", parsed.error());
        return ow::app::usage();
    }
    ow::app::Options o = std::move(*parsed);

    ow::vfs::FileSystem fs;
    const ow::db::Database db(fs); // DBC tables, loaded on first use; outlives the scene
    if (!mountClient(fs, db, o)) {
        return 1;
    }
    const bool online = o.login && !o.frontEnd() && !o.glue; // before the window: a bad password fails without one
    std::unique_ptr<ow::client::Session> session = online ? createLogged(goOnline(o, db)) : nullptr;
    if (online && !session) {
        return 1;
    }

    SdlSession const sdl;
    if (!sdl.ok) {
        ow::log::error("SDL_Init: {}", SDL_GetError());
        return 1;
    }
    std::unique_ptr<SDL_Window, WindowDeleter> window(
        SDL_CreateWindow("openwow", o.width, o.height,
                         SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE |
                             (o.noInput.value_or(false) ? SDL_WINDOW_NOT_FOCUSABLE : SDL_WindowFlags{0})));
    if (!window) {
        ow::log::error("SDL_CreateWindow: {}", SDL_GetError());
        return 1;
    }
    const auto renderer = createLogged(ow::gx::Renderer::create(window.get(), o.renderer));
    if (!renderer) {
        return 1;
    }
    auto& gpu = *renderer;

    // Declared after the renderer so it is destroyed first: its GPU resources need the device.
    ow::app::Scene scene(gpu, fs, db, o);
    if (!o.mapName.empty() && !loadMap(scene, o)) return 1;
    ow::app::ObjectPresenter presenter(db);
    startMover(session.get(), scene);

    // The glue front end (screens.hpp): login, realm and character select before the world.
    std::unique_ptr<ow::app::FrontEnd> ui =
        o.frontEnd() ? createLogged(ow::app::FrontEnd::create(window.get(), gpu.device(), gpu.colorFormat(), fs, db, o))
                     : nullptr;
    if (o.frontEnd() && !ui) {
        return 1;
    }

    std::unique_ptr<ow::app::GlueScreen> glue; // --glue, in place of the front end above
    if (!startGlue(window.get(), gpu, fs, db, o, glue)) {
        return 1;
    }

    WorldUi hud; // the HUD and FrameXML once we play online: declared after the renderer, like the scene
    ow::app::ScriptedRun script(o); // --tab-after, --attack-after, --cast-every, --say, ...
    const auto startHud = [&](float now) { return hud.start(window.get(), gpu, fs, db, o, *session, now); };
    if (session && !startHud(0.0f)) return 1;

    float wheel = 0.0f;
    const auto start = std::chrono::steady_clock::now();
    ow::app::FrameClock frameClock{o.frameMs, start};
    ow::app::FrameLimiter limiter; // maxFPS, maxFPSBk
    StatusReport report(start);
    std::vector<float> frameTimes; // ms, for --stats
    std::uint64_t frames = 0;      // counted for --frames; with --ui-step only once it settles
    while (pumpEvents(gpu, wheel, ui.get(), glue.get(), hud, !o.noInput.value_or(false))) {
        const auto now = std::chrono::steady_clock::now();
        const ow::app::Frame f = frameClock.next(now);

        // The front end keeps the frames (it shows each screen for as long as its step takes); it or the GlueXML
        // character screen hands the session over the moment the character is in the world.
        if (ui != nullptr) {
            ui->update();
        }
        if (auto entered = enteredSession(ui, glue)) {
            session = std::move(entered);
            if (!enterWorld(o, *session, db, scene) || !startHud(f.t)) {
                return 1;
            }
        }

        // --frames N with --ui-step N (or --glue): count once the steps (the login) are done (FrontEnd::settled).
        const bool settled = (ui == nullptr || ui->settled()) && (glue == nullptr || !glue->busy());
        if (settled) ++frames;
        if (o.stats && settled && frames > 10) frameTimes.push_back(f.dt * 1000.0f); // skip warm-up

        requestShots(gpu, o, frames, settled);
        std::expected<void, std::string> step;
        if (glue != nullptr) {
            step = renderGlue(gpu, f, *glue);
        } else if (ui != nullptr) {
            step = render(gpu, scene, o.camera, f.t, ui.get());
        } else {
            if (hud.hud && session) {
                pressScripted(script.due(f.t - hud.since), o, *hud.hud, *session, hud.frames.get());
            }
            if (!hud.framesReady()) {
                return 1;
            }
            step = stepWorld(f, o, window.get(), scene, session.get(), presenter, db, o.camera, wheel, hud);
            faceOnce(scene, script); // after stepWorld: the login teleport puts the server's own facing there
            step = step.and_then([&] { return renderWorld(gpu, scene, o, f.t, hud, session.get(), presenter); });
        }
        if (!step) {
            ow::log::error("{}", step.error());
            return 1;
        }
        report.frame(now, gpu.frameIndex(), scene, session.get(), presenter);
        if (o.maxFrames && frames >= *o.maxFrames) break;
        pace(window.get(), gpu, o, limiter);
    }
    return finish(gpu, session.get(), o, std::move(frameTimes));
}
