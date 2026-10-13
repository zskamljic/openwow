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
// All options: options.cpp (usage()).

#include "input.hpp"
#include "online.hpp"
#include "options.hpp"
#include "scene.hpp"

#include "ow/client/session.hpp"
#include "ow/core/log.hpp"
#include "ow/db/database.hpp"
#include "ow/gx/renderer.hpp"
#include "ow/vfs/filesystem.hpp"
#include "ow/world/world.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <vector>

namespace {

struct WindowDeleter {
    void operator()(SDL_Window* w) const { SDL_DestroyWindow(w); }
};

struct SdlSession {
    bool ok = SDL_Init(SDL_INIT_VIDEO);
    ~SdlSession() { SDL_Quit(); }
};

// Logs in and points the options at what the server decided: the map, the position and the
// character we play. Done before the window opens, so a bad password fails without one.
std::expected<std::unique_ptr<ow::client::Session>, std::string> goOnline(ow::app::Options& o,
                                                                          const ow::db::Database& db) {
    auto session = ow::client::Session::login(*o.login);
    if (!session) return std::unexpected(session.error());
    const auto& s = **session;
    const auto directory = ow::app::mapDirectory(db, s.mapId());
    if (!directory) return std::unexpected(std::format("map {} is not in Map.dbc", s.mapId()));
    o.mapName = *directory;
    const auto& p = s.loginPosition();
    o.camera.position = glm::dvec3(p.x, p.y, p.z);
    o.camera.yaw = s.loginOrientation();
    o.character = ow::app::appearanceOf(s.character());
    for (std::size_t slot = 0; slot < o.equipment.displayIds.size(); ++slot) {
        o.equipment.displayIds[slot] = s.character().equipment[slot].displayId;
        o.equipment.inventoryTypes[slot] = s.character().equipment[slot].inventoryType;
    }
    o.creatureDisplay.reset();
    o.playerMode = true;
    return session;
}

void logFrameTimes(std::vector<float> ms) {
    if (ms.empty()) return;
    std::ranges::sort(ms);
    double sum = 0.0;
    for (const float f : ms) sum += f;
    const auto pct = [&](double p) { return ms[std::min(ms.size() - 1, static_cast<std::size_t>(p * ms.size()))]; };
    ow::log::info("frame time over {} frames: avg {:.2f} ms, p50 {:.2f}, p99 {:.2f}, max {:.2f}", ms.size(),
                  sum / static_cast<double>(ms.size()), pct(0.5), pct(0.99), ms.back());
}

} // namespace

int main(int argc, char** argv) {
    auto parsed = ow::app::parseOptions(argc, argv);
    if (!parsed) {
        ow::log::error("{}", parsed.error());
        return ow::app::usage();
    }
    ow::app::Options o = std::move(*parsed);

    ow::vfs::FileSystem fs;
    const ow::db::Database db(fs); // DBC tables, loaded on first use; outlives the scene
    if ((o.login || !o.mapName.empty()) && (o.clientDir.empty() || fs.mountClient(o.clientDir) == 0)) {
        ow::log::error("--map and --login need the client data: pass --client or set OPENWOW_CLIENT_DIR");
        return 1;
    }
    std::unique_ptr<ow::client::Session> session;
    if (o.login) {
        auto online = goOnline(o, db);
        if (!online) {
            ow::log::error("{}", online.error());
            return 1;
        }
        session = std::move(*online);
    }

    SdlSession sdl;
    if (!sdl.ok) {
        ow::log::error("SDL_Init: {}", SDL_GetError());
        return 1;
    }
    std::unique_ptr<SDL_Window, WindowDeleter> window(
        SDL_CreateWindow("openwow", o.width, o.height, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE));
    if (!window) {
        ow::log::error("SDL_CreateWindow: {}", SDL_GetError());
        return 1;
    }
    auto renderer = ow::gx::Renderer::create(window.get(), o.renderer);
    if (!renderer) {
        ow::log::error("{}", renderer.error());
        return 1;
    }
    auto& gpu = **renderer;

    // Declared after the renderer so it is destroyed first: its GPU resources need the device.
    ow::app::Scene scene(gpu, fs, db, o);
    if (!o.mapName.empty() && !scene.load(o.mapName, o.camera.position, o.camera.yaw, o.camera)) return 1;
    ow::app::ObjectPresenter presenter(db);
    if (session && scene.player()) session->resetMover(ow::app::moverState(*scene.player()));

    auto& camera = o.camera;
    float wheel = 0.0f;
    const auto start = std::chrono::steady_clock::now();
    auto last = start, lastReport = start;
    std::uint64_t framesSinceReport = 0;
    std::vector<float> frameTimes; // ms, for --stats
    bool running = true;
    while (running) {
        SDL_Event e;
        if (SDL_GetWindowFlags(window.get()) & SDL_WINDOW_MINIMIZED) SDL_WaitEventTimeout(nullptr, 100); // don't spin
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT || (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE))
                running = false;
            else if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
                gpu.notifyResized();
            else if (e.type == SDL_EVENT_MOUSE_WHEEL)
                wheel += e.wheel.y;
        }
        const auto now = std::chrono::steady_clock::now();
        const float t = std::chrono::duration<float>(now - start).count();
        const float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        if (o.stats && gpu.frameIndex() >= 10) frameTimes.push_back(dt * 1000.0f); // skip warm-up

        if (session) {
            if (auto r = ow::app::applyServer(*session, scene, presenter, db, camera); !r) {
                ow::log::error("{}", r.error());
                return 1;
            }
        }
        if (scene.player()) {
            const bool automate = t >= o.autoDelay;
            scene.updatePlayer(
                dt, ow::app::playerInput(window.get(), o.autorun && automate, o.autojump && automate, wheel), camera);
            wheel = 0.0f;
            if (session) ow::app::publishPlayer(*session, scene, presenter);
        } else if (auto* world = scene.world()) {
            ow::app::updateFreeCamera(camera, dt, window.get());
            if (o.flySpeed != 0.0f) camera.position += glm::dvec3(camera.forward() * o.flySpeed * dt);
            world->update(camera.position);
        }

        if (o.maxFrames && !o.screenshot.empty() && gpu.frameIndex() + 1 == *o.maxFrames)
            gpu.requestScreenshot(o.screenshot);
        ow::gx::RecordFn record;
        if (auto* world = scene.world())
            record = [world, &camera](const ow::gx::FrameContext& frame) { world->draw(frame, camera); };
        // Boundary 3 of the error policy in docs/ARCHITECTURE.md: a driver-level failure
        // (vk::SystemError from anywhere under here) ends the run with a message instead of
        // unwinding out of main. Everything below returns std::expected.
        try {
            if (auto r = gpu.renderFrame(t, record); !r) {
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
            if (session) ow::app::logOnlineStatus(*session, presenter);
            if (const auto* player = scene.player())
                ow::log::debug("player at ({:.1f}, {:.1f}, {:.2f}) facing {:.0f} deg, animation {}{}",
                               player->position().x, player->position().y, player->position().z,
                               glm::degrees(player->orientation()), player->animation(),
                               player->airborne() ? " (airborne)" : "");
            lastReport = now;
            framesSinceReport = 0;
        }
        if (o.maxFrames && gpu.frameIndex() >= *o.maxFrames) running = false;
    }
    if (session) session->logout();
    if (o.stats) logFrameTimes(std::move(frameTimes));
    const auto issues = gpu.device().validationIssues();
    ow::log::info("exiting after {} frames, {} validation issue(s)", gpu.frameIndex(), issues);
    return issues == 0 ? 0 : 3;
}
