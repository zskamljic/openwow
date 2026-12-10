// openwow — the client executable.
//
//   openwow [--client DIR]                      # the GlueXML login and character screens
//   openwow [--validate|--no-validate] [--novsync] [--max-fps N] [--max-fps-bk N] [--no-glow]
//           [--size WxH] [-v] [--script F.lua] ...
//
// Without --map the app shows the GlueXML screens (glue_screen.hpp), unless a test script logs in first:
// log in (--server and --realm say where), pick a character and enter the world. A script's key() and type()
// drive them, and its frame() counts once their login is done, so a screenshot captures a step deterministically.
// With --map: renders that map's
// terrain around the given world position (WoW coordinates: x north, y west, z up; yaw 0 = north,
// like the server's orientation). Fly with WASD/QE, look with the right mouse button, Shift = fast.
// A test script's login(user, password, character) logs in to a server (--server, default 127.0.0.1:3724),
// enters the world with the character and plays it: our movement goes to the server and every unit and player
// around is drawn where the server says it is.
//   --script F.lua    a Lua test script: login, sleep, click, key, cast, screenshot, quit (test_script.hpp)
// All options: options.cpp (usage()).

#include "ow/app/client_config.hpp"
#include "ow/app/frame_clock.hpp"
#include "ow/app/game_ui.hpp"
#include "ow/app/glue_screen.hpp"
#include "ow/app/hud.hpp"
#include "ow/app/input.hpp"
#include "ow/app/minimap_party.hpp"
#include "ow/app/minimap_poi.hpp"
#include "ow/app/minimap_tracked.hpp"
#include "ow/app/online.hpp"
#include "ow/app/options.hpp"
#include "ow/app/saved_camera.hpp"
#include "ow/app/scene.hpp"
#include "ow/app/sound_feed.hpp"
#include "ow/app/test_script.hpp"
#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/core/scope.hpp"
#include "ow/db/database.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/net/account_data.hpp"
#include "ow/net/update_fields.hpp"
#include "ow/sound/sound_system.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/world.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

struct WindowDeleter {
    void operator()(SDL_Window* w) const { SDL_DestroyWindow(w); }
};

struct SdlSession {
    bool ok = SDL_Init(SDL_INIT_VIDEO);
    SdlSession() = default;
    ~SdlSession() { SDL_Quit(); }
    SdlSession(const SdlSession&) = delete;
    SdlSession& operator=(const SdlSession&) = delete;
    SdlSession(SdlSession&&) = delete;
    SdlSession& operator=(SdlSession&&) = delete;
};

// Points the options at what the server decided about the character we play: the map, the position
// and the look, once the glue screens or a test script's login() logged us in (enterWorld).
std::expected<void, std::string> applyLogin(ow::app::Options& o, ow::client::Session& s, const ow::db::Database& db) {
    const auto directory = ow::app::mapDirectory(db, s.mapId());
    if (!directory) {
        return std::unexpected(std::format("map {} is not in Map.dbc", s.mapId()));
    }
    o.mapName = *directory;
    const auto& p = s.loginPosition();
    o.camera.position = glm::dvec3(p.x, p.y, p.z);
    o.camera.yaw = s.loginOrientation();
    o.character = ow::app::appearanceOf(s.character());
    o.equipment = ow::app::equipmentOf(s.character());
    o.creatureDisplay.reset();
    o.playerMode = true;
    // The interim HUD's chat box and a test script's say() and whisper() speak the race's language, as FrameXML's
    // SendChatMessage does (T-0258): a Horde character's Common is dropped by the server.
    if (const auto language = ow::app::raceLanguage(db, s.character().race)) {
        s.setChatLanguage(*language);
    }
    return {};
}

// The world for o.mapName at the camera; false (logged) when it cannot be shown.
bool loadMap(ow::app::Scene& scene, const ow::app::Options& o) {
    auto loaded = scene.load(o.mapName, o.camera.position, o.camera.yaw, o.camera);
    if (!loaded) {
        ow::log::error("{}", loaded.error());
    }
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
// Leaving the world (orig: CGGameUI_Shutdown 0x00528F00 -> 0x006B9BE0, the account's config and then the character's,
// each written by 0x00512890; the character's after the camera, 0x005FF320). Only once they were loaded into the
// CVars (FrameXML is up): a file written from the defaults alone would replace the server's.
void saveConfigCaches(ow::client::Session& session, ow::core::CVarRegistry& cvars,
                      const ow::world::PlayerController* player) {
    constexpr std::uint32_t kAccountGroup = 1;   // CVar flags 0x10
    constexpr std::uint32_t kCharacterGroup = 2; // 0x20
    session.saveConfigCache(ow::net::account_data::kGlobalConfig, cvars.groupText(kAccountGroup));
    if (player != nullptr) {
        ow::app::saveCamera(cvars, *player);
    }
    session.saveConfigCache(ow::net::account_data::kCharacterConfig, cvars.groupText(kCharacterGroup));
}

struct WorldUi {
    std::unique_ptr<ow::app::Hud> hud;
    std::unique_ptr<ow::app::HudWorld> world; // what FrameXML's unit functions read; outlives the frames
    std::unique_ptr<ow::app::GameUi> frames;  // null with --interim-hud
    ow::app::MinimapPois pois;                // the minimap's AreaPOI rows of our map, a cache the draw fills (T-0527)
    std::optional<ow::app::MinimapView> minimap; // reused across frames, filled in place (T-0537)
    float since = 0.0f;                          // when it came up: a test script counts from there
    ow::sound::SoundSystem* sound = nullptr;     // what FrameXML's PlaySound and friends play through
    ow::app::HeldKeys held;                      // the movement keys a test script holds (hold/unhold)

    // The HUD now; FrameXML once the player's object is in (framesReady). False (logged) when the HUD cannot be made.
    bool start(SDL_Window* window, const ow::gx::Renderer& gpu, const ow::vfs::FileSystem& fs,
               const ow::db::Database& db, ow::core::CVarRegistry& cvars, const ow::app::Options& o,
               ow::client::Session& session, float now) {
        since = now;
        hud = createLogged(ow::app::Hud::create(gpu.device(), gpu.colorFormat(), fs, db));
        if (hud == nullptr) {
            return false;
        }
        hud->setDrawn(o.interimHud);
        if (!o.interimHud) {
            world = std::make_unique<ow::app::HudWorld>(session, *hud, &db);
            // The add-ons' AddOns.txt and saved variables live in our WTF beside Config.wtf, for a run a person drives.
            const auto config = ow::app::configFileFor(o);
            pending = Pending{
                .window = window,
                .gpu = &gpu,
                .fs = &fs,
                .cvars = &cvars,
                .session = &session,
                .wtf = config.empty() ? std::filesystem::path{} : config.parent_path(),
                .installedAddOns = !config.empty() || o.installedAddOns,
            };
        }
        return true;
    }
    // Loads FrameXML once the player's object exists: the client fires PLAYER_ENTERING_WORLD when the player is in
    // the world, and PlayerFrame reads its unit then. And once the account's and the character's config caches are
    // known: the client's VARIABLES_LOADED waits for them (0x00518BF0), which are parsed into the CVars after
    // FrameXML loads, the character's camera with them (applySavedCamera). False (logged) when it cannot be made.
    bool framesReady(ow::world::PlayerController* player) {
        if (!pending || pending->session->objects().find(pending->session->playerGuid()) == nullptr) {
            return true;
        }
        const auto account = pending->session->configCache(ow::net::account_data::kGlobalConfig);
        const auto character = pending->session->configCache(ow::net::account_data::kCharacterConfig);
        if (!account || !character) {
            return true;
        }
        auto* cvars = pending->cvars;
        const auto loadVariables = [&] {
            cvars->loadConfigText(*account); // orig: 0x00518BF0 -> ConsoleVar_ParseConfigFile, account (0x10) first
            cvars->loadConfigText(*character);
            if (player != nullptr) {
                ow::app::applySavedCamera(*cvars, *player);
            }
        };
        ow::ui::AddOnFiles addOnFiles;
        addOnFiles.installed = pending->installedAddOns;
        if (!pending->wtf.empty() && !pending->session->accountName().empty()) {
            addOnFiles = {
                .wtf = pending->wtf,
                .account = pending->session->accountName(),
                .realm = pending->session->realmName(),
                .character = pending->session->character().name,
                .installed = pending->installedAddOns,
            };
        }
        frames = createLogged(ow::app::GameUi::create(
            pending->window, pending->gpu->device(), pending->gpu->colorFormat(), *pending->fs, *pending->cvars,
            pending->session->character(), world.get(), loadVariables, std::move(addOnFiles)));
        auto* session = pending->session;
        pending.reset();
        if (frames != nullptr) {
            session->setGameUiInWorld(); // GameUI_EnterWorld's flag (0x00BD0792)
            frames->interface().script().environment().sound = sound;
            hud->setAutoLootDefault(frames->interface().cvars().find("autoLootDefault"));
            hud->setAutoInteract(frames->interface().cvars().find("autoInteract"));
            hud->setAutoStand(frames->interface().cvars().find("autoStand"));
            hud->setStopAutoAttackOnTargetChange(frames->interface().cvars().find("stopAutoAttackOnTargetChange"));
            hud->setAutoRangedCombat(frames->interface().cvars().find("autoRangedCombat"));
            // The refusals go to UIErrorsFrame (UI_ERROR_MESSAGE), not the interim HUD's error line.
            hud->spellBar().setErrorSink(
                [w = world.get()](std::string text) { w->postChatLine(ow::ui::uiErrorLine({}, std::move(text))); });
            auto& script = frames->interface().script();
            hud->setUnitNames(world.get(), frames->interface().cvars(),
                              [&script](std::string_view key) { return script.globalText(key); });
        }
        return frames != nullptr;
    }

    // Leaving the world (a logout): FrameXML first (it reads the HUD's world), then the rest.
    void stop() {
        frames.reset();
        world.reset();
        hud.reset();
        pending.reset();
        held = {};
    }

    struct Pending { // what framesReady makes FrameXML with; all outlive the WorldUi
        SDL_Window* window;
        const ow::gx::Renderer* gpu;
        const ow::vfs::FileSystem* fs;
        ow::core::CVarRegistry* cvars;
        ow::client::Session* session;
        std::filesystem::path wtf; // empty: add-on files are neither read nor written
        bool installedAddOns = false;
    };
    std::optional<Pending> pending;
};

using Script = ow::app::TestScript;

// A test script's clicks, keys, text and Lua for the world's frames, as the mouse and keyboard would deliver them
// (the world's when no frame takes a click). False when `call` is not one of them.
bool deliverWorldInput(const Script::Action& call, ow::app::Hud& hud, ow::app::GameUi* frames) {
    if (const auto* c = std::get_if<Script::Click>(&call)) { // T-0201: the frames first, as a real click (T-0331)
        if (frames == nullptr || !frames->clickAt(c->at.x, c->at.y)) {
            hud.clickAt(c->at.x, c->at.y);
        }
    } else if (const auto* r = std::get_if<Script::RightClick>(&call)) { // T-0372: the world's
        hud.rightClickAt(r->at.x, r->at.y);
    } else if (const auto* h = std::get_if<Script::Hover>(&call)) { // T-0259; the frames too (T-0347)
        if (frames != nullptr) {
            frames->hoverAt(h->at.x, h->at.y);
        }
        hud.hoverAt(h->at.x, h->at.y);
    } else if (const auto* w = std::get_if<Script::Wheel>(&call)) { // T-0420: through the event queue, as a wheel
        SDL_Event e{};
        e.type = SDL_EVENT_MOUSE_WHEEL;
        e.wheel.y = w->steps;
        SDL_GetMouseState(&e.wheel.mouse_x, &e.wheel.mouse_y); // where hover() left the pointer
        if (!SDL_PushEvent(&e)) {
            ow::log::warn("script wheel(): {}", SDL_GetError());
        }
    } else if (const auto* k = std::get_if<Script::Key>(&call)) { // T-0328: the frames and the bindings
        if (frames == nullptr || !frames->pressKey(k->name)) {
            ow::log::info("script key({}): nothing took it", k->name);
        }
    } else if (const auto* t = std::get_if<Script::Type>(&call)) { // T-0329: as SDL's text input
        if (frames == nullptr || !frames->typeText(t->text)) {
            ow::log::info("script type({:?}): no edit box has the focus", t->text);
        }
    } else if (const auto* u = std::get_if<Script::Ui>(&call)) { // T-0333
        if (frames == nullptr || !frames->interface().vm().run(u->code, "script ui()")) {
            ow::log::warn("script ui(): did not run (no game UI, or a Lua error)");
        }
    } else {
        return false;
    }
    return true;
}

// tab(), attack(), loot(), release(), sit(): the keys they stand for.
void pressScripted(Script::Press press, ow::app::Hud& hud) {
    switch (press) {
    case Script::Press::Tab: hud.pressTab(); break;
    case Script::Press::Attack: hud.pressAttackNearest(); break;
    case Script::Press::Loot: hud.pressLootNearest(); break;
    case Script::Press::Release: hud.pressReleaseSpirit(); break; // the R key: a ghost walks out (T-0075)
    case Script::Press::Sit: hud.pressSitStand(); break;          // the X key (T-0166)
    }
}

// One of a test script's calls in the world, in the order the script made them (T-0448).
void deliverScripted(const Script::Action& call, ow::app::Hud& hud, ow::client::Session& session,
                     ow::app::GameUi* frames) {
    if (deliverWorldInput(call, hud, frames)) {
        return;
    }
    if (const auto* say = std::get_if<Script::Say>(&call)) { // the chat box's lines (T-0124); a GM command too
        ow::app::Hud::say(session, say->text);
    } else if (const auto* yell = std::get_if<Script::Yell>(&call)) {
        session.say(yell->text, ow::net::ChatType::Yell);
    } else if (const auto* whisper = std::get_if<Script::Whisper>(&call)) {
        session.whisper(whisper->name, whisper->text);
    } else if (const auto* interact = std::get_if<Script::Interact>(&call)) { // T-0334
        hud.pressInteract(interact->name);
    } else if (const auto* guid = std::get_if<Script::InteractGuid>(&call)) { // T-0374 test-only
        hud.pressInteractGuid(guid->guid);
    } else if (const auto* cast = std::get_if<Script::Cast>(&call)) { // T-0196
        hud.castSpell(cast->spell);
    } else if (const auto* slot = std::get_if<Script::Slot>(&call)) { // T-0126: a fight with spells, no keyboard
        hud.pressSlot(static_cast<std::size_t>(slot->n - 1));
    } else if (const auto* pet = std::get_if<Script::Pet>(&call)) { // Ctrl+N, T-0196
        hud.pressPetSlot(static_cast<std::size_t>(pet->n - 1));
    } else if (const auto* set = std::get_if<Script::SetAction>(&call)) {
        session.setActionButton(set->slot, set->action);
    } else if (const auto* press = std::get_if<Script::Press>(&call)) {
        pressScripted(*press, hud);
    }
}

// One of a test script's calls at the glue screens (T-0448): clicks, keys, text and Lua. False for one that needs
// the world.
bool deliverGlue(const Script::Action& call, ow::app::GlueScreen& glue) {
    if (const auto* c = std::get_if<Script::Click>(&call)) {
        glue.clickAt(c->at.x, c->at.y);
    } else if (const auto* k = std::get_if<Script::Key>(&call)) {
        if (!glue.pressKey(k->name)) {
            ow::log::info("script key({}): nothing took it", k->name);
        }
    } else if (const auto* t = std::get_if<Script::Type>(&call)) {
        if (!glue.typeText(t->text)) {
            ow::log::info("script type({:?}): no edit box has the focus", t->text);
        }
    } else if (const auto* u = std::get_if<Script::Ui>(&call)) {
        if (!glue.runLua(u->code)) {
            ow::log::warn("script ui(): a Lua error at the glue screens");
        }
    } else {
        return false;
    }
    return true;
}

void logFrameTimes(std::vector<float> ms) {
    if (ms.empty()) {
        return;
    }
    std::ranges::sort(ms);
    double sum = 0.0;
    for (const float f : ms) {
        sum += f;
    }
    const auto pct = [&](double p) {
        return ms[std::min(ms.size() - 1, static_cast<std::size_t>(p * static_cast<double>(ms.size())))];
    };
    ow::log::info("frame time over {} frames: avg {:.2f} ms, p50 {:.2f}, p99 {:.2f}, max {:.2f}", ms.size(),
                  sum / static_cast<double>(ms.size()), pct(0.5), pct(0.99), ms.back());
}

// One keyboard or mouse event; false when it asks to quit (Escape in the world with nothing targeted, QuitGame
// at the glue screens). While the glue screens are up they own the keyboard and mouse. In the world the HUD
// takes clicks, Tab and the first Escape that FrameXML did not take.
bool handleInput(const SDL_Event& e, float& wheel, ow::app::GlueScreen* glue, const WorldUi& world) {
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

// Window events; false once the user asked to quit (window closed, or handleInput). `input` false (a
// script, T-0272): the keyboard and mouse are ignored; closing the window still quits.
bool pumpEvents(ow::gx::Renderer& gpu, float& wheel, ow::app::GlueScreen* glue, const WorldUi& world, bool input) {
    bool running = true;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) {
            ow::log::debug("quit: the window was closed");
            running = false;
        } else if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
            gpu.notifyResized();
        } else if (input && !handleInput(e, wheel, glue, world)) {
            running = false;
        }
    }
    return running;
}

// --stats: where a frame's time went, for the frames that take over kSlowFrameMs (the spikes; docs/perf.md).
struct FramePhases {
    enum class Phase : std::uint8_t { Server, Player, Publish, Hud, Ui, Render, Report };
    static constexpr std::array<std::string_view, 7> kNames{
        "server", "player+world", "publish", "hud", "framexml", "render", "report",
    };
    static constexpr double kSlowFrameMs = 33.0;
    std::array<double, kNames.size()> ms{};

    // Runs fn, adding its wall time to `phase`.
    template <class Fn> decltype(auto) time(Phase phase, Fn&& fn) {
        const auto t0 = std::chrono::steady_clock::now();
        const ow::core::ScopeExit add{
            [&into = ms[std::to_underlying(phase)], t0] {
                into += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            },
        };
        return std::forward<Fn>(fn)();
    }
    // Logs the frame that began at `start` by phase when it took over kSlowFrameMs.
    void logIfSlow(std::uint64_t frame, std::chrono::steady_clock::time_point start) const {
        const double total =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (total <= kSlowFrameMs) {
            return;
        }
        std::string parts;
        double timed = 0.0;
        for (std::size_t i = 0; i < ms.size(); ++i) {
            parts += std::format(", {} {:.1f}", kNames[i], ms[i]);
            timed += ms[i];
        }
        ow::log::info("slow frame {}: {:.1f} ms{}, untimed {:.1f}", frame, total, parts, total - timed);
    }
};

// The movement keys a test script holds (hold/unhold), as HeldKeys.
ow::app::HeldKeys heldKeys(const ow::app::TestScript& script) {
    ow::app::HeldKeys held;
    for (const auto& name : script.held()) {
        if (bool* key = held.named(name)) {
            *key = true;
        }
    }
    return held;
}

float windowAspect(SDL_Window* window) {
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window, &width, &height);
    return height > 0 ? static_cast<float>(width) / static_cast<float>(height) : 1.0f;
}

// What happens in the world this frame: the server's part, then the player (or the free camera).
// FlipCameraYaw's turn since the last frame (GameWorld::turnCamera) on the player's camera.
void applyCameraTurn(ow::app::Scene& scene, const WorldUi& ui) {
    if (ui.world != nullptr && scene.player() != nullptr) {
        scene.player()->turnCamera(ui.world->takeCameraTurn());
    }
}

std::expected<void, std::string> stepWorld(const ow::app::Frame& f, const ow::app::Options& o, SDL_Window* window,
                                           ow::app::Scene& scene, ow::client::Session* session,
                                           ow::app::ObjectPresenter& presenter, const ow::db::Database& db,
                                           ow::world::Camera& camera, float& wheel, const WorldUi& ui,
                                           FramePhases& phases) {
    ow::app::Hud* hud = ui.hud.get();
    if (hud != nullptr) {
        hud->setScene(&scene);
    }
    if (session != nullptr) {
        if (auto r = phases.time(FramePhases::Phase::Server,
                                 [&] { return ow::app::applyServer(*session, scene, presenter, db, camera); });
            !r) {
            return r;
        }
    }
    if (scene.player() != nullptr) {
        const ow::app::HeldKeys& held = ui.held;
        // While the chat line is open the keys belong to it: the character stands still, as it does
        // in the client while the chat frame has the keyboard.
        auto input = (hud != nullptr && hud->chatOpen())
                         ? ow::world::PlayerInput{}
                         : ow::app::playerInput(window, held, wheel, !o.noInput, ui.frames.get());
        if ((session != nullptr) && (hud != nullptr)) {
            hud->clickToMove(*session, *scene.player(), input);
        }
        const float aspect = windowAspect(window);
        phases.time(FramePhases::Phase::Player, [&] { scene.updatePlayer(f.dt, input, camera, aspect); });
        wheel = 0.0f;
        if (session != nullptr) {
            phases.time(FramePhases::Phase::Publish, [&] {
                ow::app::publishPlayer(*session, scene, presenter, hud != nullptr ? &hud->spellBar().book() : nullptr,
                                       camera);
            });
        }
        if ((session != nullptr) && (hud != nullptr)) {
            phases.time(FramePhases::Phase::Hud,
                        [&] { hud->update(*session, scene.player(), *scene.world(), presenter, camera); });
            scene.world()->setGroundCircle(hud->groundCircle());
        }
        if (ui.frames != nullptr) {
            phases.time(FramePhases::Phase::Ui, [&] { ui.frames->update(f.dt); });
        }
        applyCameraTurn(scene, ui);
    } else if (scene.world() != nullptr) {
        ow::app::updateFreeCamera(camera, f.dt, window, !o.noInput);
        if (o.flySpeed != 0.0f) {
            camera.position += glm::dvec3(camera.forward() * o.flySpeed * f.dt);
        }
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
    const ow::db::Database* db = nullptr;                   // the minimap's party members (AreaTable)
    ow::app::MinimapPois* pois = nullptr;                   // the minimap's static POIs (AreaPOI)
    const ow::app::HudWorld* world = nullptr;               // the tracked objects' reaction and creature type
    std::optional<ow::app::MinimapView>* minimap = nullptr; // the view kept across frames (T-0537)
};

// Fill the minimap's view this frame: where the player is, the light, and what goes on it (T-0425, T-0516, T-0527).
// The view and all three of its vectors outlive the frame (T-0537): only their contents change, never their storage.
const ow::app::MinimapView* updateMinimapView(const HudView& hud, const ow::world::World& world,
                                              const ow::world::PlayerController* player) {
    if (player == nullptr || hud.minimap == nullptr) {
        return nullptr;
    }
    if (!hud.minimap->has_value()) {
        hud.minimap->emplace();
    }
    ow::app::MinimapView& view = **hud.minimap;
    const ow::world::LightState& light = world.drawnLight();
    view.mapDirectory = world.mapDirectory();
    view.position = player->position();
    view.facing = player->orientation();
    view.ambient = light.color(ow::world::LightColor::Ambient);
    view.direct = light.color(ow::world::LightColor::Direct);
    view.blips.clear();
    view.pois = {};
    view.indoors = false;
    view.indoorRadius = 0.0f;
    view.indoorTiles.clear();
    view.trackedBlips.clear();
    // Indoors (T-0528, T-0650; orig: Minimap_PlaceTiles 0x007F5BA0): linked to a WMO group that WMOAreaTable's flags
    // or the group's own make indoors, the WMO's own tiles at the minimapInsideZoom radius.
    const auto link = world.wmoAreaLink(player->position());
    if (link != view.indoorLink) {
        view.indoorLink = link;
        view.indoorRule =
            link && hud.db != nullptr ? ow::app::minimapIndoorRule(*hud.db, *link) : ow::app::MinimapIndoorRule{};
    }
    if (hud.frames != nullptr && view.indoorRule.indoors) {
        const float inside = ow::ui::minimapInsideRadius(hud.frames->minimapInsideZoom());
        view.indoors = world.indoorMinimap(player->position(), inside, view.indoorRule.wholeWmo, view.indoorTiles);
        // orig: 0x00581290 draws the tiles over +/-1.5 radii into the render target and 0x00581740 shows a third of
        // its texture coordinates -1..1 about the player: the square spans one inside radius each way.
        view.indoorRadius = inside;
    }
    if (hud.session == nullptr) {
        return &view;
    }
    // Party members: in sight or from their stats packets.
    ow::app::partyMinimapBlips(*hud.session, hud.db, hud.session->now(), view.blips);
    if (hud.pois != nullptr) { // AreaPOI's static POIs of our map, our corpse, the spirit healer
        view.pois = hud.pois->update(hud.db, hud.session->mapId(), hud.session->worldStateInfo().states,
                                     ow::app::minimapDynamicPois(*hud.session));
    }
    if (hud.world != nullptr) { // tracked resources, creatures and quest givers
        ow::app::trackedMinimapBlips(*hud.session, *hud.world, hud.db, view.trackedBlips);
    }
    return &view;
}

// Draws the frame: the world (and the HUD), or nothing before there is one.
std::expected<void, std::string> render(ow::gx::Renderer& gpu, ow::app::Scene& scene, const ow::world::Camera& camera,
                                        float t, HudView hud = {}) {
    ow::gx::RecordFn record;
    if (auto* world = scene.world()) {
        record = [world, &camera, hud, &effect = scene.frameEffect(),
                  player = scene.player()](const ow::gx::FrameContext& frame) {
            world->draw(frame, camera);
            effect.apply(*frame.glow);
            (*frame.endScene)(); // the HUD and the UI are drawn over the effect
            if (hud.hud && hud.session && hud.presenter) {
                hud.hud->draw(frame, *hud.session, *world, *hud.presenter, camera);
            }
            if (hud.frames != nullptr) {
                hud.frames->setMinimapView(updateMinimapView(hud, *world, player));
                hud.frames->draw(frame);
            }
        };
    }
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
                                             float t, WorldUi& ui, ow::client::Session* session,
                                             const ow::app::ObjectPresenter& presenter, const ow::db::Database& db) {
    return render(gpu, scene, o.camera, t,
                  {
                      .hud = ui.hud.get(),
                      .frames = ui.frames.get(),
                      .session = session,
                      .presenter = &presenter,
                      .db = &db,
                      .pois = &ui.pois,
                      .world = ui.world.get(),
                      .minimap = &ui.minimap,
                  });
}

// The GlueXML login screen (glue_screen.hpp) for the window's size, into `glue`, or with `existingSession` (back from
// the world after a logout) its character screen; false (logged) when it cannot be made.
bool startGlue(SDL_Window* window, const ow::gx::Renderer& gpu, const ow::vfs::FileSystem& fs,
               const ow::db::Database& db, const ow::app::Options& o, ow::app::ClientConfig& config,
               std::unique_ptr<ow::app::GlueScreen>& glue, ow::sound::SoundSystem* sound,
               std::unique_ptr<ow::client::Session> existingSession = nullptr) {
    // The local server unless --server says otherwise (LoginOptions' default; realmList is not read, T-0393).
    auto created = ow::app::GlueScreen::create(window, gpu.device(), gpu.colorFormat(), fs, db, config,
                                               o.login.value_or({}), std::move(existingSession));
    if (!created) {
        ow::log::error("{}", created.error());
        return false;
    }
    glue = std::move(*created);
    glue->interface().script().environment().sound = sound; // GlueXML's PlaySound
    return true;
}

// The frame at the glue screens: the GlueXML screen's update (its input, OnUpdate, the login), then it alone drawn.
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
    if ((o.hasScript() || !o.mapName.empty() || o.glueScreens()) && !mounted) {
        ow::log::error("the client data is needed (the GlueXML screens, --map, --script): pass --client or set "
                       "OPENWOW_CLIENT_DIR");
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
    return true;
}

// The glue screens handed us `session` in the world: its map and character, loaded. False (logged) when that fails.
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
    ow::log::info("world: map {} loaded for '{}'", o.mapName, session.character().name);
    return true;
}

// The GlueXML screens' session once its character is in the world, the screens gone with it (text input off,
// their 2D layer's GPU resources dropped); else null.
std::unique_ptr<ow::client::Session> enteredSession(std::unique_ptr<ow::app::GlueScreen>& glue) {
    std::unique_ptr<ow::client::Session> session;
    if (glue != nullptr && glue->finished()) {
        session = glue->takeSession();
        glue.reset();
    }
    return session;
}

// A test script's face(deg): the character turned that way, the mouse's stand-in (after stepWorld: the login
// teleport puts the server's own facing there).
void faceScripted(ow::app::Scene& scene, std::optional<float>& face) {
    if (face && scene.player() != nullptr) {
        ow::log::debug("script face({}) (was {:.0f} deg)", *face, glm::degrees(scene.player()->orientation()));
        scene.player()->faceToward(glm::radians(*face));
        face.reset();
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
    const auto issues = ow::gx::Device::validationIssues();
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
        if (now - m_last < std::chrono::seconds(2)) {
            return;
        }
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
                player->liquidHeight() ? std::format(", water at {:.2f}{}", *player->liquidHeight(), water) : "");
        }
        m_last = now;
        m_frames = 0;
    }

private:
    std::chrono::steady_clock::time_point m_last;
    std::uint64_t m_frames = 0;
    std::uint64_t m_presented = 0;
};

// A test script between frames (--script, --script-string).
struct ScriptState {
    std::optional<ow::app::TestScript> script;
    std::uint64_t shotEvery = 0; // shot_every(n, path): a numbered screenshot every n-th frame
    std::filesystem::path shotPath;
    std::optional<float> face; // face(deg) waiting for the player
    bool quit = false;         // quit() or an error: the run ends after this frame
};

// One frame of the test script, `t` seconds after it started: what it asks for goes to the HUD and the frames (online
// only), its screenshots to the renderer; a login() comes back for the caller to make.
std::optional<ow::app::TestScript::Login> stepScript(ScriptState& s, float t, std::uint64_t frame, WorldUi& ui,
                                                     ow::client::Session* session, ow::app::GlueScreen* glue,
                                                     ow::gx::Renderer& gpu, ow::app::Options& options,
                                                     SDL_Window* window) {
    if (!s.script || s.script->finished()) {
        return std::nullopt;
    }
    const auto a = s.script->step(t, frame);
    ui.held = heldKeys(*s.script);
    for (const auto& path : a.screenshots) {
        gpu.requestScreenshot(path);
    }
    if (a.shotEvery) {
        s.shotEvery = a.shotEvery->first;
        s.shotPath = a.shotEvery->second;
    }
    if (a.face) {
        s.face = a.face;
    }
    if (a.input) { // input(on): the keyboard and mouse, and the focus a window without them refuses (T-0446)
        options.noInput = !*a.input;
        SDL_SetWindowFocusable(window, *a.input);
        if (*a.input) {
            SDL_RaiseWindow(window);
        }
        ow::log::info("script: input {}", *a.input ? "on" : "off");
    }
    if (a.addOns) { // addons(on): the installed add-ons at the next world entry (T-0577)
        options.installedAddOns = *a.addOns;
        ow::log::info("script: installed add-ons {}", *a.addOns ? "on" : "off");
    }
    bool ignored = false;
    for (const auto& call : a.calls) {
        if (glue != nullptr) { // the login screens take the clicks, keys, text and Lua (T-0448)
            ignored = !deliverGlue(call, *glue) || ignored;
        } else if (ui.hud != nullptr && session != nullptr) {
            deliverScripted(call, *ui.hud, *session, ui.frames.get());
        } else {
            ignored = true;
        }
    }
    if (glue != nullptr) {
        s.quit = s.quit || glue->quitAsked();
    }
    if (ignored) {
        ow::log::warn("script: calls that need the world (login() first, or the world UI) were ignored");
    }
    s.quit = s.quit || a.quit || s.script->error().has_value();
    return a.login;
}

// shot_every(n, path): out.ppm -> out-00120.ppm on every n-th counted frame, as --shot-every did (a cast, a missile
// watched frame by frame).
void requestSeries(const ScriptState& s, ow::gx::Renderer& gpu, std::uint64_t frames, bool settled) {
    if (s.shotEvery == 0 || !settled || frames % s.shotEvery != 0) {
        return;
    }
    auto numbered = s.shotPath;
    numbered.replace_filename(
        std::format("{}-{:05}{}", s.shotPath.stem().string(), frames, s.shotPath.extension().string()));
    gpu.requestScreenshot(numbered);
}

// The per-frame loop: the front end, GlueXML and the world take turns rendering. It borrows runWindow's locals
// (all outlive it); pointers rather than references because clang-tidy rejects reference members.
struct FrameLoop {
    ow::app::Options* m_options;
    ow::gx::Renderer* m_gpu;
    SDL_Window* m_window;
    ow::app::Scene* m_scene;
    std::unique_ptr<ow::client::Session>* m_session;
    ow::app::ObjectPresenter* m_presenter;
    const ow::vfs::FileSystem* m_fs;
    const ow::db::Database* m_db;
    std::unique_ptr<ow::app::GlueScreen>* m_glue;
    WorldUi* m_ui;
    ScriptState* m_script;
    ow::app::ClientConfig* m_config;
    float* m_wheel;
    std::vector<float>* m_frameTimes;
    ow::sound::SoundSystem* m_sound;
    ow::app::SoundFeed* m_soundFeed;

    bool run() {
        const auto& options = *m_options;
        auto& gpu = *m_gpu;
        auto& scene = *m_scene;
        auto& session = *m_session;
        auto& presenter = *m_presenter;
        auto& glue = *m_glue;
        const auto& ui = *m_ui;
        auto& wheel = *m_wheel;
        auto& frameTimes = *m_frameTimes;
        SDL_Window* window = m_window;
        const auto start = std::chrono::steady_clock::now();
        ow::app::FrameClock frameClock{options.frameMs, start};
        ow::app::FrameLimiter limiter; // maxFPS, maxFPSBk
        StatusReport report(start);
        std::uint64_t frames = 0; // a script's frame(); at the glue screens counted only while no login step runs
        FramePhases phases;
        while (pumpEvents(gpu, wheel, glue.get(), ui, !options.noInput)) {
            const auto now = std::chrono::steady_clock::now();
            phases.ms = {};
            const ow::app::Frame frame = frameClock.next(now);
            if (!enterIfReady(frame)) {
                return false;
            }
            // frame() at the glue screens: count once the login's steps are done.
            const bool settled = glue == nullptr || !glue->busy();
            if (settled) {
                ++frames;
            }
            if (options.stats && settled && frames > 10) {
                frameTimes.push_back(frame.dt * 1000.0f); // skip warm-up
            }
            if (!render(frame, frames, settled, phases)) {
                return false;
            }
            phases.time(FramePhases::Phase::Report,
                        [&] { report.frame(now, gpu.frameIndex(), scene, session.get(), presenter); });
            if (options.stats && settled && frames > 10 && glue == nullptr) {
                phases.logIfSlow(frames, now);
            }
            if (m_script->quit) {
                break;
            }
            pace(window, gpu, options, limiter);
        }
        return true;
    }

private:
    [[nodiscard]] bool enterIfReady(const ow::app::Frame& frame) const {
        auto& options = *m_options;
        auto& session = *m_session;
        auto& ui = *m_ui;
        // The GlueXML character screen hands the session over the moment the character is in the world.
        if (auto entered = enteredSession(*m_glue)) {
            session = std::move(entered);
            return enterWorld(options, *session, *m_db, *m_scene) &&
                   ui.start(m_window, *m_gpu, *m_fs, *m_db, m_config->cvars(), options, *session, frame.t);
        }
        return true;
    }

    // A test script's login(): straight into the world, as the glue screens hand a session over (enterIfReady). A
    // refused login fails the script (the run ends with exit 1); false (logged) when the world cannot be shown.
    [[nodiscard]] bool loginScripted(const ow::app::TestScript::Login& request, float now) const {
        auto& options = *m_options;
        auto& script = *m_script->script; // NOLINT(bugprone-unchecked-optional-access) only a script asks
        if (*m_session != nullptr) {
            script.fail("login(): already in the world");
            return true;
        }
        if (*m_glue != nullptr) { // login() from the glue screens: they close and the login goes straight in
            m_glue->reset();
        }
        auto& login = options.login ? *options.login : options.login.emplace(); // --server, --realm, --capture
        login.user = request.user;
        login.password = request.password;
        login.character = request.character;
        auto session = ow::client::Session::login(login);
        if (!session) {
            script.fail(std::format("login(): {}", session.error()));
            return true;
        }
        *m_session = std::move(*session);
        if (!enterWorld(options, **m_session, *m_db, *m_scene) ||
            !m_ui->start(m_window, *m_gpu, *m_fs, *m_db, m_config->cvars(), options, **m_session, now)) {
            return false;
        }
        script.worldUp();
        return true;
    }

    // The sound's frame: in the world the area and screen effect under the player (SoundFeed), then the tick.
    void updateSound() const {
        auto& scene = *m_scene;
        const auto& session = *m_session;
        const bool inWorld = *m_glue == nullptr && session != nullptr;
        if (const auto* player = scene.player(); inWorld && player != nullptr && scene.world() != nullptr) {
            const auto area = m_soundFeed->update(*m_sound, *m_db, *scene.world(), player->position(), session->mapId(),
                                                  scene.screenEffectId());
            // The same tenth-frame area the sound uses names the zone text (orig: 0x0078F020 writes both).
            if (area && m_ui->world != nullptr) {
                m_ui->world->setAreaUnderPlayer(area);
            }
        }
        m_sound->tick(inWorld, m_ui->world != nullptr ? m_ui->world->gameTime() : std::nullopt, false);
    }

    bool render(const ow::app::Frame& frame, std::uint64_t frames, bool settled, FramePhases& phases) const {
        auto& options = *m_options;
        auto& gpu = *m_gpu;
        auto& scene = *m_scene;
        auto& session = *m_session;
        auto& presenter = *m_presenter;
        auto& script = *m_script;
        auto& ui = *m_ui;
        auto& wheel = *m_wheel;
        requestSeries(script, gpu, frames, settled);
        if (const auto login =
                stepScript(script, frame.t, frames, ui, session.get(), m_glue->get(), gpu, options, m_window)) {
            if (!loginScripted(*login, frame.t)) {
                return false;
            }
            script.quit = script.quit || (script.script && script.script->error()); // a refused login ends the run
        }
        // Without --map the glue screens come up on the first frame, unless the script's first step logged in.
        if (frames == 1 && *m_glue == nullptr && session == nullptr && options.glueScreens() &&
            !startGlue(m_window, gpu, *m_fs, *m_db, options, *m_config, *m_glue, m_sound)) {
            return false;
        }
        std::expected<void, std::string> step;
        if (*m_glue != nullptr) {
            step = renderGlue(gpu, frame, **m_glue);
        } else {
            if (!ui.framesReady(scene.player())) {
                return false;
            }
            if (ui.frames != nullptr && ui.frames->quitAsked()) {
                script.quit = true;
                return true;
            }
            step = stepWorld(frame, options, m_window, scene, session.get(), presenter, *m_db, options.camera, wheel,
                             ui, phases);
            // orig: SMSG_LOGOUT_COMPLETE (0x006B2180): the world is left for the character screen (0x00406510 with
            // "charselect"), and after Quit() the client closes.
            if (const auto done = session != nullptr ? session->takeLogoutComplete() : std::nullopt) {
                if (ui.frames != nullptr) {
                    ui.frames->saveCharacterState();
                    saveConfigCaches(*session, m_config->cvars(), scene.player());
                }
                ui.stop();
                m_sound->leaveWorld();
                presenter.clear();
                auto atCharacters = session->leaveWorld();
                session.reset();
                if (done->quit) {
                    script.quit = true;
                    return true;
                }
                return startGlue(m_window, gpu, *m_fs, *m_db, options, *m_config, *m_glue, m_sound,
                                 std::move(atCharacters));
            }
            scene.updateScreenEffect(frame.dt, options.camera, m_config->cvars());
            faceScripted(scene, script.face);
            step = step.and_then([&] {
                return phases.time(FramePhases::Phase::Render, [&] {
                    return renderWorld(gpu, scene, options, frame.t, ui, session.get(), presenter, *m_db);
                });
            });
        }
        updateSound();
        if (!step) {
            ow::log::error("{}", step.error());
        }
        return step.has_value();
    }
};

int runWindow(ow::app::Options& o, const ow::vfs::FileSystem& fs, const ow::db::Database& db,
              ow::app::ClientConfig& config, ScriptState& script) {
    const std::unique_ptr<SDL_Window, WindowDeleter> window(SDL_CreateWindow(
        "openwow", o.width, o.height,
        SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | (o.noInput ? SDL_WINDOW_NOT_FOCUSABLE : SDL_WindowFlags{0})));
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
    if (!o.mapName.empty() && !loadMap(scene, o)) {
        return 1;
    }
    ow::app::ObjectPresenter presenter(db);

    // The sound: before the UIs, which play through it, so it outlives them.
    ow::sound::SoundSystem sound(fs, db, config.cvars());
    ow::app::SoundFeed soundFeed;
    // Spell kits play their SoundId through the same sound system (T-0150).
    // violenceLevel's callback (0x007F39B0): String_ToInt (0 for a value that is not a number), at least 0.
    if (auto* level = config.cvars().find("violenceLevel")) {
        presenter.visualCatalog().setVisualLevel(std::max(level->getInt(), 0));
        level->setCallback([&presenter](ow::core::CVar& var, std::string_view) {
            presenter.visualCatalog().clearCache();
            presenter.visualCatalog().setVisualLevel(std::max(var.getInt(), 0));
            return true;
        });
    }
    presenter.spells().setKitSound([&sound](std::uint32_t id) { return sound.playGameKit(id).value; },
                                   [&sound](std::uint32_t voice, float seconds) {
                                       sound.mixer().stop(ow::sound::VoiceId{.value = voice}, seconds);
                                   });

    std::unique_ptr<ow::app::GlueScreen> glue; // the login and character screens: FrameLoop starts them on frame 1

    WorldUi hud; // the HUD and FrameXML once we play online: declared after the renderer, like the scene
    hud.sound = &sound;
    std::unique_ptr<ow::client::Session> session; // from the glue screens or a test script's login()

    float wheel = 0.0f;
    std::vector<float> frameTimes; // ms, for --stats
    FrameLoop loop{
        .m_options = &o,
        .m_gpu = &gpu,
        .m_window = window.get(),
        .m_scene = &scene,
        .m_session = &session,
        .m_presenter = &presenter,
        .m_fs = &fs,
        .m_db = &db,
        .m_glue = &glue,
        .m_ui = &hud,
        .m_script = &script,
        .m_config = &config,
        .m_wheel = &wheel,
        .m_frameTimes = &frameTimes,
        .m_sound = &sound,
        .m_soundFeed = &soundFeed,
    };
    if (!loop.run()) {
        return 1;
    }
    config.save(); // orig: the console's shutdown 0x007673F0 (and the game UI's, 0x00528F00) save Config.wtf
    const int code = finish(gpu, session.get(), o, std::move(frameTimes));
    return script.script && script.script->error() ? 1 : code; // a failed test script fails the run
}

int runApplication(ow::app::Options o) {
    ow::vfs::FileSystem fs;
    const ow::db::Database db(fs); // DBC tables, loaded on first use; outlives the scene
    if (!mountClient(fs, db, o)) {
        return 1;
    }
    // The client's CVars for both UIs, with Config.wtf for a run a person drives.
    ow::app::ClientConfig config(ow::app::configFileFor(o));
    ScriptState script; // compiled before anything else, so a typo fails at once
    if (o.hasScript()) {
        auto loaded = o.scriptPath.empty() ? ow::app::TestScript::load(o.scriptCode, "--script-string")
                                           : ow::app::TestScript::loadFile(o.scriptPath);
        if (!loaded) {
            ow::log::error("{}", loaded.error());
            return 1;
        }
        script.script = std::move(*loaded);
    }
    SdlSession const sdl;
    if (!sdl.ok) {
        ow::log::error("SDL_Init: {}", SDL_GetError());
        return 1;
    }
    return runWindow(o, fs, db, config, script);
}

} // namespace

// NOLINTNEXTLINE(bugprone-exception-escape, misc-const-correctness) CLI setup may allocate; main has the C signature
int main(int argc, char** argv) {
    auto parsed = ow::app::parseOptions(argc, argv);
    if (!parsed) {
        ow::log::error("{}", parsed.error());
        return ow::app::usage();
    }
    return runApplication(std::move(*parsed));
}
