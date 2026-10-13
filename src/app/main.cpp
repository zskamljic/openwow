// openwow — the client executable.
//
//   openwow [--validate|--no-validate] [--novsync] [--frames N] [--screenshot out.ppm] [--size WxH] [-v]
//           [--client DIR] [--map NAME --pos X Y Z [--yaw DEG] [--pitch DEG] [--radius N] [--time HH:MM]]
//
// Without --map: the bootstrap test scene. With --map: renders that map's terrain around the
// given world position (WoW coordinates: x north, y west, z up; yaw 0 = north, like the
// server's orientation). Fly with WASD/QE, look with the right mouse button, Shift = fast.
// With --login: logs in to a server (default 127.0.0.1:3724), enters the world with the
// character (--char NAME, default the first) and plays it: our movement goes to the server and
// every unit and player around is drawn where the server says it is.
//   --frames N        exit after N frames (automation)
//   --screenshot F    write the last frame to F (binary PPM); implies --frames 60 if not given

#include "online.hpp"

#include "ow/client/session.hpp"
#include "ow/core/args.hpp"
#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/camera.hpp"
#include "ow/world/character.hpp"
#include "ow/world/player.hpp"
#include "ow/world/world.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <vector>

namespace {

struct WindowDeleter {
    void operator()(SDL_Window* w) const { SDL_DestroyWindow(w); }
};

struct SdlSession {
    bool ok = SDL_Init(SDL_INIT_VIDEO);
    ~SdlSession() { SDL_Quit(); }
};

int usage() {
    std::println(
        stderr,
        "usage: openwow [--validate|--no-validate] [--novsync] [--frames N] [--screenshot out.ppm] [--stats] [--fly "
        "SPEED]\n"
        "               [--size WxH] [-v] [--client DIR]\n"
        "               [--map NAME --pos X Y Z [--yaw DEG] [--pitch DEG] [--radius N] [--time HH:MM]\n"
        "                [--ground-density 0|16..256] [--ground-dist YARDS]\n"
        "                [--character RACE,GENDER,SKIN,FACE,HAIR,HAIRCOLOR,FACIAL | --creature DISPLAYID]\n"
        "                [--unit-at X Y Z ORIENTATION_DEG] [--player [--autorun] [--autojump] [--autorun-delay S]]]\n"
        "               [--login USER:PASS [--server HOST[:PORT]] [--realm NAME] [--char NAME] [--capture FILE.owpk]]");
    return 2;
}

// Player input from the keyboard/mouse state: W/S forward/back, A/D turn (strafe while steering),
// Q/E strafe, Space jump, / walk, left drag orbits the camera, right drag steers, wheel zooms.
ow::world::PlayerInput playerInput(SDL_Window* window, bool autorun, bool autojump, float wheel) {
    const bool* keys = SDL_GetKeyboardState(nullptr);
    ow::world::PlayerInput in;
    in.forward = keys[SDL_SCANCODE_W] || autorun;
    in.backward = keys[SDL_SCANCODE_S];
    in.turnLeft = keys[SDL_SCANCODE_A];
    in.turnRight = keys[SDL_SCANCODE_D];
    in.strafeLeft = keys[SDL_SCANCODE_Q];
    in.strafeRight = keys[SDL_SCANCODE_E];
    in.jump = keys[SDL_SCANCODE_SPACE] || autojump;
    in.walk = keys[SDL_SCANCODE_SLASH] || keys[SDL_SCANCODE_KP_DIVIDE];
    float mx = 0, my = 0;
    const auto buttons = SDL_GetRelativeMouseState(&mx, &my);
    const bool dragging = (buttons & (SDL_BUTTON_LMASK | SDL_BUTTON_RMASK)) != 0;
    SDL_SetWindowRelativeMouseMode(window, dragging);
    in.steer = (buttons & SDL_BUTTON_RMASK) != 0;
    if (in.steer && (buttons & SDL_BUTTON_LMASK)) in.forward = true; // both buttons: run
    if (dragging) {
        in.lookX = mx;
        in.lookY = my;
    }
    in.zoom = wheel;
    return in;
}

// Moves the free camera from the keyboard/mouse state.
void updateCamera(ow::world::Camera& cam, float dt, SDL_Window* window) {
    const bool* keys = SDL_GetKeyboardState(nullptr);
    float speed = keys[SDL_SCANCODE_LSHIFT] ? 120.0f : 25.0f;
    const glm::vec3 fwd = cam.forward(), right = cam.right();
    glm::vec3 move(0.0f);
    if (keys[SDL_SCANCODE_W]) move += fwd;
    if (keys[SDL_SCANCODE_S]) move -= fwd;
    if (keys[SDL_SCANCODE_D]) move += right;
    if (keys[SDL_SCANCODE_A]) move -= right;
    if (keys[SDL_SCANCODE_E]) move.z += 1.0f;
    if (keys[SDL_SCANCODE_Q]) move.z -= 1.0f;
    cam.position += glm::dvec3(move * speed * dt);

    float mx = 0, my = 0;
    const auto buttons = SDL_GetRelativeMouseState(&mx, &my);
    const bool looking = (buttons & SDL_BUTTON_RMASK) != 0;
    SDL_SetWindowRelativeMouseMode(window, looking);
    if (looking) {
        cam.yaw -= mx * 0.003f;
        cam.pitch = glm::clamp(cam.pitch - my * 0.003f, -1.5f, 1.5f);
    }
}

} // namespace

// Everything the command line can set. parseOptions fills one in; nothing else touches argv.
struct Options {
    ow::gx::RendererOptions renderer;
    std::optional<std::uint64_t> maxFrames;
    std::string screenshot, mapName, clientDir;
    ow::world::Camera camera;
    int width = 1280, height = 720, radius = 1;
    float timeOfDay = 0.5f;
    std::uint32_t groundDensity = 16; // the client's CVar defaults
    float groundDistance = 70.0f;
    bool stats = false;
    // --fly: yards per second along the view direction (automated streaming tests)
    float flySpeed = 0.0f;
    std::optional<ow::world::CharacterAppearance> character; // --character: preview a character
    std::optional<std::uint32_t> creatureDisplay;            // --creature: preview a CreatureDisplayInfo id
    std::optional<glm::dvec4> unitAt;                        // --unit-at x y z orientation(deg)
    bool playerMode = false;                                 // --player: control the --character in third person
    bool autorun = false;                                    // --autorun: hold forward (automated tests)
    bool autojump = false;                                   // --autojump: hold jump (automated tests)
    float autoDelay = 0.0f;                        // --autorun-delay: seconds before --autorun/--autojump start
    std::optional<ow::client::LoginOptions> login; // --login: play online
};

// Parses argv into Options. Returns the error to print instead of throwing or aborting: a bad
// number used to reach std::stoi, which threw std::invalid_argument straight out of main.
std::expected<Options, std::string> parseOptions(int argc, char** argv) {
    Options o;
    o.clientDir = std::getenv("OPENWOW_CLIENT_DIR") ? std::getenv("OPENWOW_CLIENT_DIR") : "";
#ifndef NDEBUG
    o.renderer.device.validation = true;
#endif

    ow::core::ArgParser args(argc, argv);
    while (args.next()) {
        const auto a = args.flag();
        if (a == "--validate")
            o.renderer.device.validation = true;
        else if (a == "--no-validate")
            o.renderer.device.validation = false;
        else if (a == "--novsync")
            o.renderer.vsync = false;
        else if (a == "--frames")
            o.maxFrames = args.asUInt();
        else if (a == "--screenshot")
            o.screenshot = args.text();
        else if (a == "--size") {
            if (const auto size = args.asSize()) {
                o.width = size->first;
                o.height = size->second;
            }
        } else if (a == "--client")
            o.clientDir = args.text();
        else if (a == "--map")
            o.mapName = args.text();
        else if (a == "--pos") {
            o.camera.position.x = args.asDouble();
            o.camera.position.y = args.asDouble();
            o.camera.position.z = args.asDouble();
        } else if (a == "--yaw")
            o.camera.yaw = glm::radians(args.asFloat());
        else if (a == "--pitch")
            o.camera.pitch = glm::radians(args.asFloat());
        else if (a == "--radius")
            o.radius = args.asInt32();
        else if (a == "--time") { // HH:MM
            if (const auto clock = args.asClock())
                o.timeOfDay = static_cast<float>(clock->first * 60 + clock->second) / 1440.0f;
        } else if (a == "--ground-density")
            o.groundDensity = static_cast<std::uint32_t>(args.asUInt(o.groundDensity));
        else if (a == "--ground-dist")
            o.groundDistance = args.asFloat(o.groundDistance);
        else if (a == "--stats")
            o.stats = true;
        else if (a == "--fly")
            o.flySpeed = args.asFloat();
        else if (a == "--character") { // race,gender,skin,face,hairStyle,hairColor,facialHair
            if (const auto v = args.asUIntList(7))
                o.character = ow::world::CharacterAppearance{
                    static_cast<std::uint8_t>((*v)[0]), static_cast<std::uint8_t>((*v)[1]),
                    static_cast<std::uint8_t>((*v)[2]), static_cast<std::uint8_t>((*v)[3]),
                    static_cast<std::uint8_t>((*v)[4]), static_cast<std::uint8_t>((*v)[5]),
                    static_cast<std::uint8_t>((*v)[6])};
        } else if (a == "--creature")
            o.creatureDisplay = static_cast<std::uint32_t>(args.asUInt());
        else if (a == "--player")
            o.playerMode = true;
        else if (a == "--autorun")
            o.autorun = true;
        else if (a == "--autojump")
            o.autojump = true;
        else if (a == "--autorun-delay")
            o.autoDelay = args.asFloat();
        else if (a == "--unit-at") { // x y z orientation(deg)
            glm::dvec4 at;
            for (int k = 0; k < 4; ++k) at[k] = args.asDouble();
            o.unitAt = at;
        } else if (a == "--login") {
            const auto credentials = args.text();
            const auto colon = credentials.find(':');
            if (colon == std::string::npos) {
                args.fail("expected USER:PASSWORD");
                break;
            }
            if (!o.login) o.login.emplace();
            o.login->user = credentials.substr(0, colon);
            o.login->password = credentials.substr(colon + 1);
        } else if (a == "--server") {
            const auto server = args.text();
            const auto colon = server.rfind(':');
            if (!o.login) o.login.emplace();
            if (colon == std::string::npos) {
                o.login->host = server;
            } else {
                o.login->host = server.substr(0, colon);
                o.login->port = args.asPort(o.login->port);
            }
        } else if (a == "--realm") {
            if (!o.login) o.login.emplace();
            o.login->realm = args.text();
        } else if (a == "--char") {
            if (!o.login) o.login.emplace();
            o.login->character = args.text();
        } else if (a == "--capture") {
            if (!o.login) o.login.emplace();
            o.login->capturePath = args.text();
        } else if (a == "-v")
            ow::log::setLevel(ow::log::Level::Debug);
        else
            args.fail("unknown option");
    }

    // Report once, after the loop, so the message names the first thing the user got wrong.
    if (args.failed()) return std::unexpected(args.what());
    if (!o.screenshot.empty() && !o.maxFrames) o.maxFrames = 60;
    if (o.login && o.login->user.empty()) return std::unexpected("--login needs USER:PASSWORD");
    return o;
}

int main(int argc, char** argv) {
    auto parsed = parseOptions(argc, argv);
    if (!parsed) {
        ow::log::error("{}", parsed.error());
        return usage();
    }
    Options opts = std::move(*parsed);
    ow::gx::RendererOptions& options = opts.renderer;
    auto& maxFrames = opts.maxFrames;
    auto& screenshot = opts.screenshot;
    auto& mapName = opts.mapName;
    auto& clientDir = opts.clientDir;
    auto& camera = opts.camera;
    const int width = opts.width, height = opts.height, radius = opts.radius;
    const float timeOfDay = opts.timeOfDay;
    const std::uint32_t groundDensity = opts.groundDensity;
    const float groundDistance = opts.groundDistance;
    const bool stats = opts.stats;
    const float flySpeed = opts.flySpeed;
    auto& character = opts.character;
    auto& creatureDisplay = opts.creatureDisplay;
    auto& unitAt = opts.unitAt;
    bool& playerMode = opts.playerMode;
    const bool autorun = opts.autorun, autojump = opts.autojump;
    const float autoDelay = opts.autoDelay;
    auto& login = opts.login;

    ow::vfs::FileSystem fs;
    const ow::db::Database db(fs); // DBC tables, loaded on first use; outlives the world
    bool mounted = false;
    const auto mount = [&] { return mounted || (mounted = !clientDir.empty() && fs.mountClient(clientDir) != 0); };

    // Online: log in first (so a bad password fails before a window opens); the server decides the
    // map, the position and the character.
    std::unique_ptr<ow::client::Session> session;
    if (login) {
        if (!mount()) {
            ow::log::error("--login needs the client data: pass --client or set OPENWOW_CLIENT_DIR");
            return 1;
        }
        auto s = ow::client::Session::login(*login);
        if (!s) {
            ow::log::error("{}", s.error());
            return 1;
        }
        session = std::move(*s);
        auto directory = ow::app::mapDirectory(db, session->mapId());
        if (!directory) {
            ow::log::error("map {} is not in Map.dbc", session->mapId());
            return 1;
        }
        mapName = *directory;
        const auto& p = session->loginPosition();
        camera.position = glm::dvec3(p.x, p.y, p.z);
        camera.yaw = session->loginOrientation();
        character = ow::app::appearanceOf(session->character());
        creatureDisplay.reset();
        playerMode = true;
    }

    SdlSession sdl;
    if (!sdl.ok) {
        ow::log::error("SDL_Init: {}", SDL_GetError());
        return 1;
    }
    std::unique_ptr<SDL_Window, WindowDeleter> window(
        SDL_CreateWindow("openwow", width, height, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE));
    if (!window) {
        ow::log::error("SDL_CreateWindow: {}", SDL_GetError());
        return 1;
    }

    auto renderer = ow::gx::Renderer::create(window.get(), options);
    if (!renderer) {
        ow::log::error("{}", renderer.error());
        return 1;
    }

    // Declared after the renderer so it is destroyed first: its GPU resources need the device.
    std::unique_ptr<ow::world::World> world;
    std::optional<ow::world::PlayerController> player;
    std::uint32_t playerUnit = 0;
    float unitScale = 1.0f;
    float wheel = 0.0f;
    std::optional<ow::core::RandomTable> randomTable;
    // Creates the world for `map` around `position` and spawns the --character/--creature (as the
    // player in player mode). Also used to switch maps when the server moves us.
    const auto loadWorld = [&](const std::string& map, glm::dvec3 position, float yaw) -> bool {
        world.reset();
        player.reset();
        if (!randomTable) {
            // The clutter generator's random table comes from the player's own Wow.exe; never shipped.
            randomTable = ow::core::loadRandomTable(std::filesystem::path(clientDir) / "Wow.exe");
            if (!randomTable) {
                ow::log::warn("Wow.exe not usable: ground clutter won't match the original's placement");
                randomTable = ow::core::fallbackRandomTable();
            }
        }
        world = std::make_unique<ow::world::World>((*renderer)->device(), fs, db, (*renderer)->colorFormat(),
                                                   ow::gx::Renderer::kDepthFormat, *randomTable);
        world->timeOfDay = timeOfDay;
        world->setGroundEffects(groundDensity == 0 ? 0 : std::clamp(groundDensity, 16u, 256u), groundDistance);
        world->setStreamDistance(radius * ow::formats::kTileSize);
        auto loaded = world->loadAround(map, position.x, position.y);
        if (!loaded) {
            ow::log::error("{}", loaded.error());
            return false;
        }
        if (*loaded == 0) ow::log::warn("no terrain tiles around ({}, {})", position.x, position.y);

        if ((character || creatureDisplay) && world->characters()) {
            auto look = character ? world->characters()->character(*character)
                                  : world->characters()->creature(*creatureDisplay);
            if (!look) {
                ow::log::error("{}", look.error());
                return false;
            }
            const auto id = world->addUnit(*look);
            unitScale = look->scale;
            if (playerMode) {
                // Offline the player starts on the highest ground below --pos; online the server's
                // height is right but may sit a little under our ground.
                glm::dvec3 start = position;
                if (const auto g = world->groundHeight(start, session ? 1.0 : 0.0)) start.z = *g;
                player.emplace(start, yaw);
                playerUnit = id;
            } else {
                // Default: 5 yards in front of the camera, facing it.
                const glm::dvec4 at =
                    unitAt
                        ? *unitAt
                        : glm::dvec4(camera.position + glm::dvec3(camera.forward()) * 5.0 - glm::dvec3(0.0, 0.0, 1.7),
                                     glm::degrees(camera.yaw) + 180.0);
                world->setUnitTransform(id, glm::dvec3(at), glm::radians(static_cast<float>(at.w)), look->scale);
            }
            ow::log::info("unit {}: {}", id, look->model);
        }
        return true;
    };
    if (!mapName.empty()) {
        if (!mount()) {
            ow::log::error("--map needs the client data: pass --client or set OPENWOW_CLIENT_DIR");
            return 1;
        }
        if (!loadWorld(mapName, camera.position, camera.yaw)) return 1;
    }
    ow::app::UnitPresenter units;
    if (session && player) session->resetMover(ow::app::moverState(*player));

    const auto start = std::chrono::steady_clock::now();
    auto last = start, lastReport = start;
    std::uint64_t framesSinceReport = 0;
    std::vector<float> frameTimes; // ms, for --stats
    bool running = true;
    while (running) {
        SDL_Event e;
        if (SDL_GetWindowFlags(window.get()) & SDL_WINDOW_MINIMIZED) SDL_WaitEventTimeout(nullptr, 100); // don't spin
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT)
                running = false;
            else if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
                (*renderer)->notifyResized();
            else if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE)
                running = false;
            else if (e.type == SDL_EVENT_MOUSE_WHEEL)
                wheel += e.wheel.y;
        }
        const auto now = std::chrono::steady_clock::now();
        const float t = std::chrono::duration<float>(now - start).count();
        const float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        if (stats && (*renderer)->frameIndex() >= 10) frameTimes.push_back(dt * 1000.0f); // skip warm-up
        if (session) {
            if (!session->update()) {
                ow::log::error("disconnected: {}", session->disconnectReason());
                return 1;
            }
            if (auto tp = session->takeTeleport()) {
                const glm::dvec3 to(tp->position.x, tp->position.y, tp->position.z);
                if (tp->newMap) {
                    auto directory = ow::app::mapDirectory(db, tp->mapId);
                    if (!directory) {
                        ow::log::error("map {} is not in Map.dbc", tp->mapId);
                        return 1;
                    }
                    ow::log::info("moving to map {} ({})", tp->mapId, *directory);
                    (*renderer)->device().device().waitIdle();
                    units.clear();
                    if (!loadWorld(*directory, to, tp->orientation)) return 1;
                    session->finishWorldPort();
                } else if (player) {
                    player->teleport(to, tp->orientation);
                }
                if (player) session->resetMover(ow::app::moverState(*player));
            }
            if (player) {
                // The server's speeds for us; PlayerController's own defaults are the client's.
                const auto& speeds = session->moverSpeeds();
                player->walkSpeed = speeds.walk;
                player->runSpeed = speeds.run;
                player->backwardSpeed = speeds.runBack;
                player->turnRate = speeds.turnRate;
                player->rooted = session->moverRooted();
            }
        }
        if (world && player) {
            const auto ground = [&](const glm::dvec3& p, double stepUp) { return world->groundHeight(p, stepUp); };
            const auto terrain = [&](double x, double y) { return world->terrainHeight(x, y); };
            const bool automate = t >= autoDelay;
            player->update(dt, playerInput(window.get(), autorun && automate, autojump && automate, wheel), ground,
                           terrain);
            wheel = 0.0f;
            world->setUnitTransform(playerUnit, player->position(), player->orientation(), unitScale);
            world->setUnitAnimation(playerUnit, player->animation(), player->animationLoops());
            const float fovY = camera.fovY, farPlane = camera.farPlane;
            camera = player->camera(ground);
            camera.fovY = fovY;
            camera.farPlane = farPlane;
            world->update(player->position());
            if (session) {
                session->updateMover(ow::app::moverState(*player));
                units.sync(session->objects(), *world, session->playerGuid(), session->now());
            }
        } else if (world) {
            updateCamera(camera, dt, window.get());
            if (flySpeed != 0.0f) camera.position += glm::dvec3(camera.forward() * flySpeed * dt);
            world->update(camera.position);
        }

        if (maxFrames && !screenshot.empty() && (*renderer)->frameIndex() + 1 == *maxFrames)
            (*renderer)->requestScreenshot(screenshot);
        ow::gx::RecordFn record;
        if (world) record = [&](const ow::gx::FrameContext& frame) { world->draw(frame, camera); };
        // Boundary 3 of the error policy in docs/ARCHITECTURE.md: a driver-level failure
        // (vk::SystemError from anywhere under here) ends the run with a message instead of
        // unwinding out of main. Everything below returns std::expected.
        try {
            if (auto r = (*renderer)->renderFrame(t, record); !r) {
                ow::log::error("{}", r.error());
                return 1;
            }
        } catch (const vk::SystemError& vkErr) {
            ow::log::error("vulkan: {}", vkErr.what());
            return 1;
        }
        ++framesSinceReport;
        if (now - lastReport >= std::chrono::seconds(2)) {
            const double secs = std::chrono::duration<double>(now - lastReport).count();
            ow::log::debug("{:.1f} fps", framesSinceReport / secs);
            if (session) {
                ow::log::debug("online: {} objects, {} units shown, {} packets in, {} out ({} moves)",
                               session->objects().size(), units.count(), session->stats().received,
                               session->stats().sent, session->stats().moveSent);
                session->objects().forEach([&](const ow::object::Object& o) {
                    if (o.type() != ow::net::ObjectTypeId::Player || o.guid() == session->playerGuid()) return;
                    const auto est = o.estimate(session->now());
                    ow::log::debug("  player {:#x} at ({:.2f}, {:.2f}, {:.2f}) facing {:.3f}{}", o.guid(),
                                   est.position.x, est.position.y, est.position.z, est.orientation,
                                   est.moving ? " moving" : "");
                });
            }
            if (player)
                ow::log::debug("player at ({:.1f}, {:.1f}, {:.2f}) facing {:.0f} deg, animation {}{}",
                               player->position().x, player->position().y, player->position().z,
                               glm::degrees(player->orientation()), player->animation(),
                               player->airborne() ? " (airborne)" : "");
            lastReport = now;
            framesSinceReport = 0;
        }
        if (maxFrames && (*renderer)->frameIndex() >= *maxFrames) running = false;
    }
    if (session) session->logout();
    if (stats && !frameTimes.empty()) {
        std::vector<float> sorted = frameTimes;
        std::ranges::sort(sorted);
        double sum = 0.0;
        for (const float f : sorted) sum += f;
        const auto pct = [&](double p) {
            return sorted[std::min(sorted.size() - 1, static_cast<std::size_t>(p * sorted.size()))];
        };
        ow::log::info("frame time over {} frames: avg {:.2f} ms, p50 {:.2f}, p99 {:.2f}, max {:.2f}", sorted.size(),
                      sum / static_cast<double>(sorted.size()), pct(0.5), pct(0.99), sorted.back());
    }
    const auto issues = (*renderer)->device().validationIssues();
    ow::log::info("exiting after {} frames, {} validation issue(s)", (*renderer)->frameIndex(), issues);
    return issues == 0 ? 0 : 3;
}
