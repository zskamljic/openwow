#pragma once

// Frame loop: swapchain management, per-frame command recording and presentation.
// Bootstrap stage: clears and draws a test triangle; real scene rendering plugs in
// through the record callback.

#include "ow/gx/device.hpp"
#include "ow/gx/swapchain.hpp"

#include <array>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

struct SDL_Window;

namespace ow::gx {

struct RendererOptions {
    DeviceOptions device;
    bool vsync = true;
};

struct FrameStats {
    std::uint64_t frameIndex = 0;
    double cpuFrameMs = 0;
};

class Renderer {
public:
    static std::expected<std::unique_ptr<Renderer>, std::string> create(SDL_Window* window,
                                                                        const RendererOptions& options);

    // Renders and presents one frame. `time` drives the test scene's animation.
    // Does nothing (successfully) while the window is minimised.
    std::expected<void, std::string> renderFrame(float time);

    // Writes the next presented frame to `path` (binary PPM, RGB).
    void requestScreenshot(std::filesystem::path path) { m_screenshotPath = std::move(path); }

    // Call when the window size changed; the swapchain is rebuilt before the next frame.
    void notifyResized() { m_resized = true; }

    const Device& device() const { return *m_device; }
    const Swapchain& swapchain() const { return *m_swapchain; }
    std::uint64_t frameIndex() const { return m_frameIndex; }

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    ~Renderer();

private:
    static constexpr std::uint32_t kFramesInFlight = 2;

    struct Frame {
        vk::raii::CommandPool pool{nullptr};
        vk::raii::CommandBuffer cmd{nullptr};
        vk::raii::Semaphore imageAvailable{nullptr};
        vk::raii::Fence inFlight{nullptr};
    };

    Renderer() = default;
    void recreateSwapchain();
    void createPipeline();
    void writeScreenshot(std::uint32_t imageIndex);

    SDL_Window* m_window = nullptr;
    RendererOptions m_options;
    std::unique_ptr<Device> m_device;
    std::unique_ptr<Swapchain> m_swapchain;
    std::vector<vk::raii::Semaphore> m_renderFinished; // per swapchain image
    std::array<Frame, kFramesInFlight> m_frames;
    vk::raii::PipelineLayout m_pipelineLayout{nullptr};
    vk::raii::Pipeline m_pipeline{nullptr};
    std::uint64_t m_frameIndex = 0;
    bool m_resized = false;
    std::optional<std::filesystem::path> m_screenshotPath;
};

} // namespace ow::gx
