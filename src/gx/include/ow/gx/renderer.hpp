#pragma once

// Frame loop: swapchain management, per-frame command recording and presentation.
// Bootstrap stage: clears and draws a test triangle; real scene rendering plugs in
// through the record callback.

#include "ow/gx/device.hpp"
#include "ow/gx/glow.hpp"
#include "ow/gx/resources.hpp"
#include "ow/gx/swapchain.hpp"

#include <array>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>

struct SDL_Window;

namespace ow::gx {

struct RendererOptions {
    DeviceOptions device;
    bool vsync = true;
    bool glow = true; // full-screen glow post-process (the original's ffxGlow, on by default)
    std::array<float, 4> clearColor{0.02f, 0.05f, 0.08f, 1.0f};
};

// What a scene gets to record into, inside an active dynamic-rendering pass with one colour
// attachment (Renderer::colorFormat()) and a depth attachment (Renderer::kDepthFormat,
// cleared to 1.0, standard less-or-equal depth).
struct FrameContext {
    const vk::raii::CommandBuffer& cmd;
    vk::Extent2D extent;
    std::uint32_t frameSlot{}; // 0..kFramesInFlight-1, for per-frame resources
    float time{};
    FfxParams* glow{}; // the scene sets this frame's effect and its params here (starts at "no glow")
    // Ends the 3D scene: the full-screen effect (glow, death) is applied to what was drawn so far, and what is drawn
    // after (the UI) goes on top unaffected, as the original brackets only its world render (and the glue model's)
    // with the effect (orig: 0x008C1770 / 0x008C1010 in 0x004F8EA0 and 0x004E6190). Starts a new rendering pass
    // with the colour and depth kept; viewport and scissor are the full frame again, bound pipelines must be bound
    // again. Once per frame, later calls do nothing; renderFrame calls it after `record` if nobody did.
    const std::function<void()>* endScene = nullptr;
};
using RecordFn = std::function<void(const FrameContext&)>;

struct FrameStats {
    std::uint64_t frameIndex = 0;
    double cpuFrameMs = 0;
};

class Renderer {
public:
    // Whether full-screen effects run (the glow pipeline exists: not --no-glow); the client's *(*0x00D45774 + 0x30).
    [[nodiscard]] bool fullScreenEffects() const { return m_glow != nullptr; }
    static std::expected<std::unique_ptr<Renderer>, std::string> create(SDL_Window* window,
                                                                        const RendererOptions& options);

    // Renders and presents one frame. Without `record`, draws the bootstrap test triangle
    // (animated by `time`). Does nothing (successfully) while the window is minimised.
    std::expected<void, std::string> renderFrame(float time, const RecordFn& record = {});

    static constexpr vk::Format kDepthFormat = vk::Format::eD32Sfloat;
    static constexpr std::uint32_t kFramesInFlight = 2;
    [[nodiscard]] vk::Format colorFormat() const { return m_swapchain->format(); }

    // Writes the next presented frame to `path` (binary PPM, RGB).
    void requestScreenshot(std::filesystem::path path) { m_screenshotPath = std::move(path); }

    // Call when the window size changed; the swapchain is rebuilt before the next frame.
    void notifyResized() { m_resized = true; }

    // While set, renderFrame does not wait for a swapchain image: when none is free it draws nothing and
    // returns (counted in skippedFrames()). For a window in the background, whose compositor may hand out
    // images about once a second (T-0254).
    void setNonBlocking(bool nonBlocking) { m_nonBlocking = nonBlocking; }

    [[nodiscard]] const Device& device() const { return *m_device; }
    [[nodiscard]] const Swapchain& swapchain() const { return *m_swapchain; }
    [[nodiscard]] std::uint64_t frameIndex() const { return m_frameIndex; } // frames presented so far
    [[nodiscard]] std::uint64_t skippedFrames() const { return m_skippedFrames; }

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    Renderer(Renderer&&) = delete;
    Renderer& operator=(Renderer&&) = delete;
    ~Renderer();

private:
    struct Frame {
        vk::raii::CommandPool pool{nullptr};
        vk::raii::CommandBuffer cmd{nullptr};
        vk::raii::Semaphore imageAvailable{nullptr};
        vk::raii::Fence inFlight{nullptr};
    };

    Renderer() = default;
    std::expected<void, std::string> recreateSwapchain();
    void createPipeline();
    // renderFrame()'s parts: the frame's swapchain image once the window can show one and the frame's fence is
    // free (nothing: skip this frame), and the read-back pixels written to the screenshot path.
    std::expected<std::optional<std::uint32_t>, std::string> acquireImage(const Frame& frame);
    void writeScreenshot(std::span<const std::uint8_t> pixels, vk::Extent2D extent, float time);

    SDL_Window* m_window = nullptr;
    RendererOptions m_options;
    std::unique_ptr<Device> m_device;
    std::unique_ptr<Swapchain> m_swapchain;
    std::unique_ptr<Image> m_depth;
    std::unique_ptr<Glow> m_glow;                      // the scene renders into its image when set
    std::vector<vk::raii::Semaphore> m_renderFinished; // per swapchain image
    std::array<Frame, kFramesInFlight> m_frames;
    vk::raii::PipelineLayout m_pipelineLayout{nullptr};
    vk::raii::Pipeline m_pipeline{nullptr};
    std::uint64_t m_frameIndex = 0;
    std::uint64_t m_skippedFrames = 0; // renderFrame calls that found no free image (setNonBlocking)
    bool m_resized = false;
    bool m_nonBlocking = false;
    std::optional<std::filesystem::path> m_screenshotPath;
};

} // namespace ow::gx
