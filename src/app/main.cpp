// openwow — the client executable.
//
//   openwow [--validate|--no-validate] [--novsync] [--frames N] [--screenshot out.ppm] [--size WxH] [-v]
//           [--client DIR] [--map NAME --pos X Y Z [--yaw DEG] [--pitch DEG] [--radius N] [--time HH:MM]]
//
// Without --map: the bootstrap test scene. With --map: renders that map's terrain around the
// given world position (WoW coordinates: x north, y west, z up; yaw 0 = north, like the
// server's orientation). Fly with WASD/QE, look with the right mouse button, Shift = fast.
//   --frames N        exit after N frames (automation)
//   --screenshot F    write the last frame to F (binary PPM); implies --frames 60 if not given

#include "ow/core/log.hpp"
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
    std::println(stderr, "usage: openwow [--validate|--no-validate] [--novsync] [--frames N] [--screenshot out.ppm] [--stats] [--fly SPEED]\n"
                         "               [--size WxH] [-v] [--client DIR]\n"
                         "               [--map NAME --pos X Y Z [--yaw DEG] [--pitch DEG] [--radius N] [--time HH:MM]\n"
                         "                [--ground-density 0|16..256] [--ground-dist YARDS]\n"
                         "                [--character RACE,GENDER,SKIN,FACE,HAIR,HAIRCOLOR,FACIAL | --creature DISPLAYID]\n"
                         "                [--unit-at X Y Z ORIENTATION_DEG] [--player [--autorun] [--autojump]]]");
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

int main(int argc, char** argv) {
    ow::gx::RendererOptions options;
#ifndef NDEBUG
    options.device.validation = true;
#endif
    std::optional<std::uint64_t> maxFrames;
    std::string screenshot, mapName;
    std::string clientDir = std::getenv("OPENWOW_CLIENT_DIR") ? std::getenv("OPENWOW_CLIENT_DIR") : "";
    ow::world::Camera camera;
    int width = 1280, height = 720, radius = 1;
    float timeOfDay = 0.5f;
    std::uint32_t groundDensity = 16; // the client's CVar defaults
    float groundDistance = 70.0f;
    bool stats = false;
    float flySpeed = 0.0f; // --fly: yards per second along the view direction (automated streaming tests)
    std::optional<ow::world::CharacterAppearance> character; // --character: preview a character
    std::optional<std::uint32_t> creatureDisplay;            // --creature: preview a CreatureDisplayInfo id
    std::optional<glm::dvec4> unitAt;                         // --unit-at x y z orientation(deg)
    bool playerMode = false;                                  // --player: control the --character in third person
    bool autorun = false;                                     // --autorun: hold forward (automated tests)
    bool autojump = false;                                    // --autojump: hold jump (automated tests)
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--validate") options.device.validation = true;
        else if (a == "--no-validate") options.device.validation = false;
        else if (a == "--novsync") options.vsync = false;
        else if (a == "--frames") maxFrames = std::stoull(next());
        else if (a == "--screenshot") screenshot = next();
        else if (a == "--size") std::sscanf(next().c_str(), "%dx%d", &width, &height);
        else if (a == "--client") clientDir = next();
        else if (a == "--map") mapName = next();
        else if (a == "--pos") {
            camera.position.x = std::stod(next());
            camera.position.y = std::stod(next());
            camera.position.z = std::stod(next());
        } else if (a == "--yaw") camera.yaw = glm::radians(std::stof(next()));
        else if (a == "--pitch") camera.pitch = glm::radians(std::stof(next()));
        else if (a == "--radius") radius = std::stoi(next());
        else if (a == "--time") { // HH:MM
            int hh = 12, mm = 0;
            std::sscanf(next().c_str(), "%d:%d", &hh, &mm);
            timeOfDay = static_cast<float>(hh * 60 + mm) / 1440.0f;
        }
        else if (a == "--ground-density") groundDensity = static_cast<std::uint32_t>(std::stoul(next()));
        else if (a == "--ground-dist") groundDistance = std::stof(next());
        else if (a == "--stats") stats = true;
        else if (a == "--fly") flySpeed = std::stof(next());
        else if (a == "--character") { // race,gender,skin,face,hairStyle,hairColor,facialHair
            unsigned v[7] = {1, 0, 0, 0, 0, 0, 0};
            std::sscanf(next().c_str(), "%u,%u,%u,%u,%u,%u,%u", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]);
            character = ow::world::CharacterAppearance{
                static_cast<std::uint8_t>(v[0]), static_cast<std::uint8_t>(v[1]), static_cast<std::uint8_t>(v[2]),
                static_cast<std::uint8_t>(v[3]), static_cast<std::uint8_t>(v[4]), static_cast<std::uint8_t>(v[5]),
                static_cast<std::uint8_t>(v[6])};
        } else if (a == "--creature") creatureDisplay = static_cast<std::uint32_t>(std::stoul(next()));
        else if (a == "--player") playerMode = true;
        else if (a == "--autorun") autorun = true;
        else if (a == "--autojump") autojump = true;
        else if (a == "--unit-at") {
            glm::dvec4 at;
            for (int k = 0; k < 4; ++k) at[k] = std::stod(next());
            unitAt = at;
        }
        else if (a == "-v") ow::log::setLevel(ow::log::Level::Debug);
        else return usage();
    }
    if (!screenshot.empty() && !maxFrames) maxFrames = 60;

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

    ow::vfs::FileSystem fs;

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
    if (!mapName.empty()) {
        if (clientDir.empty() || fs.mountClient(clientDir) == 0) {
            ow::log::error("--map needs the client data: pass --client or set OPENWOW_CLIENT_DIR");
            return 1;
        }
        // The clutter generator's random table comes from the player's own Wow.exe; never shipped.
        const auto randomTable = ow::core::loadRandomTable(std::filesystem::path(clientDir) / "Wow.exe");
        if (!randomTable) ow::log::warn("Wow.exe not usable: ground clutter won't match the original's placement");
        world = std::make_unique<ow::world::World>((*renderer)->device(), fs, (*renderer)->colorFormat(),
                                                   ow::gx::Renderer::kDepthFormat,
                                                   randomTable ? *randomTable : ow::core::fallbackRandomTable());
        world->timeOfDay = timeOfDay;
        world->setGroundEffects(groundDensity == 0 ? 0 : std::clamp(groundDensity, 16u, 256u), groundDistance);
        world->setStreamDistance(radius * ow::formats::kTileSize);
        auto loaded = world->loadAround(mapName, camera.position.x, camera.position.y);
        if (!loaded) {
            ow::log::error("{}", loaded.error());
            return 1;
        }
        if (*loaded == 0) ow::log::warn("no terrain tiles around ({}, {})", camera.position.x, camera.position.y);

        if ((character || creatureDisplay) && world->characters()) {
            auto look = character ? world->characters()->character(*character)
                                  : world->characters()->creature(*creatureDisplay);
            if (!look) {
                ow::log::error("{}", look.error());
                return 1;
            }
            const auto id = world->addUnit(*look);
            unitScale = look->scale;
            if (playerMode) {
                // The player starts on the highest ground below --pos, facing --yaw.
                glm::dvec3 start = camera.position;
                if (const auto g = world->groundHeight(start, 0.0)) start.z = *g;
                player.emplace(start, camera.yaw);
                playerUnit = id;
            } else {
                // Default: 5 yards in front of the camera, facing it.
                const glm::dvec4 at = unitAt ? *unitAt
                                             : glm::dvec4(camera.position + glm::dvec3(camera.forward()) * 5.0 -
                                                              glm::dvec3(0.0, 0.0, 1.7),
                                                          glm::degrees(camera.yaw) + 180.0);
                world->setUnitTransform(id, glm::dvec3(at), glm::radians(static_cast<float>(at.w)), look->scale);
            }
            ow::log::info("unit {}: {}", id, look->model);
        }
    }

    const auto start = std::chrono::steady_clock::now();
    auto last = start, lastReport = start;
    std::uint64_t framesSinceReport = 0;
    std::vector<float> frameTimes; // ms, for --stats
    bool running = true;
    while (running) {
        SDL_Event e;
        if (SDL_GetWindowFlags(window.get()) & SDL_WINDOW_MINIMIZED) SDL_WaitEventTimeout(nullptr, 100); // don't spin
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) running = false;
            else if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) (*renderer)->notifyResized();
            else if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE) running = false;
            else if (e.type == SDL_EVENT_MOUSE_WHEEL) wheel += e.wheel.y;
        }
        const auto now = std::chrono::steady_clock::now();
        const float t = std::chrono::duration<float>(now - start).count();
        const float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        if (stats && (*renderer)->frameIndex() >= 10) frameTimes.push_back(dt * 1000.0f); // skip warm-up
        if (world && player) {
            const auto ground = [&](const glm::dvec3& p, double stepUp) { return world->groundHeight(p, stepUp); };
            player->update(dt, playerInput(window.get(), autorun, autojump, wheel), ground);
            wheel = 0.0f;
            world->setUnitTransform(playerUnit, player->position(), player->orientation(), unitScale);
            world->setUnitAnimation(playerUnit, player->animation(), player->animationLoops());
            const float fovY = camera.fovY, farPlane = camera.farPlane;
            camera = player->camera(ground);
            camera.fovY = fovY;
            camera.farPlane = farPlane;
            world->update(player->position());
        } else if (world) {
            updateCamera(camera, dt, window.get());
            if (flySpeed != 0.0f) camera.position += glm::dvec3(camera.forward() * flySpeed * dt);
            world->update(camera.position);
        }

        if (maxFrames && !screenshot.empty() && (*renderer)->frameIndex() + 1 == *maxFrames)
            (*renderer)->requestScreenshot(screenshot);
        ow::gx::RecordFn record;
        if (world) record = [&](const ow::gx::FrameContext& frame) { world->draw(frame, camera); };
        if (auto r = (*renderer)->renderFrame(t, record); !r) {
            ow::log::error("{}", r.error());
            return 1;
        }
        ++framesSinceReport;
        if (now - lastReport >= std::chrono::seconds(2)) {
            const double secs = std::chrono::duration<double>(now - lastReport).count();
            ow::log::debug("{:.1f} fps", framesSinceReport / secs);
            if (player)
                ow::log::debug("player at ({:.1f}, {:.1f}, {:.2f}) facing {:.0f} deg, animation {}{}", player->position().x,
                               player->position().y, player->position().z, glm::degrees(player->orientation()),
                               player->animation(), player->airborne() ? " (airborne)" : "");
            lastReport = now;
            framesSinceReport = 0;
        }
        if (maxFrames && (*renderer)->frameIndex() >= *maxFrames) running = false;
    }
    if (stats && !frameTimes.empty()) {
        std::vector<float> sorted = frameTimes;
        std::ranges::sort(sorted);
        double sum = 0.0;
        for (const float f : sorted) sum += f;
        const auto pct = [&](double p) { return sorted[std::min(sorted.size() - 1, static_cast<std::size_t>(p * sorted.size()))]; };
        ow::log::info("frame time over {} frames: avg {:.2f} ms, p50 {:.2f}, p99 {:.2f}, max {:.2f}", sorted.size(),
                      sum / static_cast<double>(sorted.size()), pct(0.5), pct(0.99), sorted.back());
    }
    const auto issues = (*renderer)->device().validationIssues();
    ow::log::info("exiting after {} frames, {} validation issue(s)", (*renderer)->frameIndex(), issues);
    return issues == 0 ? 0 : 3;
}
