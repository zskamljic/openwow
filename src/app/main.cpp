// openwow — the client executable.
//
// Bootstrap stage: opens a window and runs the Vulkan frame loop with a test scene.
//   openwow [--validate] [--novsync] [--frames N] [--screenshot out.ppm] [--size WxH] [-v]
//   --frames N        exit after N frames (automation)
//   --screenshot F    write the last frame to F (binary PPM); implies --frames 60 if not given

#include "ow/core/log.hpp"
#include "ow/gx/renderer.hpp"

#include <SDL3/SDL.h>

#include <chrono>
#include <memory>
#include <optional>
#include <print>
#include <string>

namespace {

struct WindowDeleter {
    void operator()(SDL_Window* w) const { SDL_DestroyWindow(w); }
};

struct SdlSession {
    bool ok = SDL_Init(SDL_INIT_VIDEO);
    ~SdlSession() { SDL_Quit(); }
};

} // namespace

int main(int argc, char** argv) {
    ow::gx::RendererOptions options;
#ifndef NDEBUG
    options.device.validation = true;
#endif
    std::optional<std::uint64_t> maxFrames;
    std::string screenshot;
    int width = 1280, height = 720;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--validate") options.device.validation = true;
        else if (a == "--no-validate") options.device.validation = false;
        else if (a == "--novsync") options.vsync = false;
        else if (a == "--frames" && i + 1 < argc) maxFrames = std::stoull(argv[++i]);
        else if (a == "--screenshot" && i + 1 < argc) screenshot = argv[++i];
        else if (a == "--size" && i + 1 < argc) std::sscanf(argv[++i], "%dx%d", &width, &height);
        else if (a == "-v") ow::log::setLevel(ow::log::Level::Debug);
        else {
            std::println(stderr, "usage: openwow [--validate|--no-validate] [--novsync] [--frames N] "
                                 "[--screenshot out.ppm] [--size WxH] [-v]");
            return 2;
        }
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

    auto renderer = ow::gx::Renderer::create(window.get(), options);
    if (!renderer) {
        ow::log::error("{}", renderer.error());
        return 1;
    }

    const auto start = std::chrono::steady_clock::now();
    auto lastReport = start;
    std::uint64_t framesSinceReport = 0;
    bool running = true;
    while (running) {
        SDL_Event e;
        if (SDL_GetWindowFlags(window.get()) & SDL_WINDOW_MINIMIZED) SDL_WaitEventTimeout(nullptr, 100); // don't spin
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) running = false;
            else if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) (*renderer)->notifyResized();
            else if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE) running = false;
        }
        const auto now = std::chrono::steady_clock::now();
        const float t = std::chrono::duration<float>(now - start).count();
        if (maxFrames && !screenshot.empty() && (*renderer)->frameIndex() + 1 == *maxFrames)
            (*renderer)->requestScreenshot(screenshot);
        if (auto r = (*renderer)->renderFrame(t); !r) {
            ow::log::error("{}", r.error());
            return 1;
        }
        ++framesSinceReport;
        if (now - lastReport >= std::chrono::seconds(2)) {
            const double secs = std::chrono::duration<double>(now - lastReport).count();
            ow::log::debug("{:.1f} fps", framesSinceReport / secs);
            lastReport = now;
            framesSinceReport = 0;
        }
        if (maxFrames && (*renderer)->frameIndex() >= *maxFrames) running = false;
    }
    const auto issues = (*renderer)->device().validationIssues();
    ow::log::info("exiting after {} frames, {} validation issue(s)", (*renderer)->frameIndex(), issues);
    return issues == 0 ? 0 : 3;
}
