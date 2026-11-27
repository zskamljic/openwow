#include "ow/gx/renderer.hpp"
#include "ow/core/file.hpp"
#include "ow/gx/pipelines.hpp"

#include "ow/core/log.hpp"

#include "shaders/triangle_frag.hpp"
#include "shaders/triangle_vert.hpp"

#include <SDL3/SDL_video.h>
#include <vk_mem_alloc.h>

#include <chrono>
#include <cmath>
#include <fstream>
#include <span>

namespace ow::gx {
namespace {

// Host-visible readback buffer owned through VMA.
class ReadbackBuffer {
public:
    ReadbackBuffer(VmaAllocator allocator, vk::DeviceSize size) : m_allocator(allocator) {
        VkBufferCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size = size;
        info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo result{};
        // Leaves the object empty on failure; the caller checks ok(). See the error policy in
        // docs/ARCHITECTURE.md - this used to throw from inside renderFrame.
        m_ok = vmaCreateBuffer(allocator, &info, &alloc, &m_buffer, &m_allocation, &result) == VK_SUCCESS;
        if (m_ok) {
            m_mapped = result.pMappedData;
        }
    }
    [[nodiscard]] bool ok() const { return m_ok; }
    ~ReadbackBuffer() {
        if (m_ok) {
            vmaDestroyBuffer(m_allocator, m_buffer, m_allocation);
        }
    }
    ReadbackBuffer(const ReadbackBuffer&) = delete;
    ReadbackBuffer& operator=(const ReadbackBuffer&) = delete;
    ReadbackBuffer(ReadbackBuffer&&) = delete;
    ReadbackBuffer& operator=(ReadbackBuffer&&) = delete;

    [[nodiscard]] vk::Buffer buffer() const { return m_buffer; }
    const void* data() {
        vmaInvalidateAllocation(m_allocator, m_allocation, 0, VK_WHOLE_SIZE);
        return m_mapped;
    }

private:
    VmaAllocator m_allocator;
    VkBuffer m_buffer = VK_NULL_HANDLE;
    VmaAllocation m_allocation = nullptr;
    void* m_mapped = nullptr;
    bool m_ok = false;
};

// Begins dynamic rendering into `colorView` and the depth image over the whole extent, with the viewport and
// scissor set to it.
struct PassTargets {
    vk::ImageView color;
    vk::AttachmentLoadOp colorLoad;
    vk::ClearValue clearColor{}; // unused when colorLoad is eLoad
    vk::ImageView depth;
    vk::AttachmentLoadOp depthLoad;
    vk::AttachmentStoreOp depthStore;
};
void beginPass(const vk::raii::CommandBuffer& cmd, const PassTargets& t, vk::Extent2D extent) {
    const vk::RenderingAttachmentInfo color{
        .imageView = t.color,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = t.colorLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue = t.clearColor,
    };
    const vk::RenderingAttachmentInfo depth{
        .imageView = t.depth,
        .imageLayout = vk::ImageLayout::eDepthAttachmentOptimal,
        .loadOp = t.depthLoad,
        .storeOp = t.depthStore,
        .clearValue = vk::ClearValue{.depthStencil = vk::ClearDepthStencilValue{.depth = 1.0f, .stencil = 0}},
    };
    cmd.beginRendering({
        .renderArea = {.offset = {.x = 0, .y = 0}, .extent = extent},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color,
        .pDepthAttachment = &depth,
    });
    cmd.setViewport(0, vk::Viewport{
                           .x = 0,
                           .y = 0,
                           .width = static_cast<float>(extent.width),
                           .height = static_cast<float>(extent.height),
                           .minDepth = 0,
                           .maxDepth = 1,
                       });
    cmd.setScissor(0, vk::Rect2D{.offset = {.x = 0, .y = 0}, .extent = extent});
}

// The frame's image into the readback buffer, then on to present.
void copyToReadback(const vk::raii::CommandBuffer& cmd, vk::Image image, vk::Extent2D extent, vk::Buffer buffer) {
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    transitionImage(cmd, image, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eTransferSrcOptimal,
                    Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite, Stage::eCopy, Access::eTransferRead);
    const vk::BufferImageCopy region{
        .imageSubresource =
            {
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .mipLevel = 0,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        .imageExtent = {.width = extent.width, .height = extent.height, .depth = 1},
    };
    cmd.copyImageToBuffer(image, vk::ImageLayout::eTransferSrcOptimal, buffer, region);
    transitionImage(cmd, image, vk::ImageLayout::eTransferSrcOptimal, vk::ImageLayout::ePresentSrcKHR, Stage::eCopy,
                    Access::eTransferRead, Stage::eBottomOfPipe, {});
}

// The read-back BGRA or RGBA pixels as a binary PPM. False when a write failed.
bool writePpm(std::ofstream& out, std::span<const std::uint8_t> src, vk::Extent2D extent, bool bgr) {
    out << "P6\n" << extent.width << " " << extent.height << "\n255\n";
    std::vector<std::uint8_t> row(std::size_t{extent.width} * 3);
    for (std::uint32_t y = 0; y < extent.height; ++y) {
        for (std::uint32_t x = 0; x < extent.width; ++x) {
            const auto p = src.subspan(((static_cast<std::size_t>(y) * extent.width) + x) * 4, 4);
            row[x * 3 + 0] = bgr ? p[2] : p[0];
            row[x * 3 + 1] = p[1];
            row[x * 3 + 2] = bgr ? p[0] : p[2];
        }
        if (!core::writeBytes(out, row)) {
            return false;
        }
    }
    return static_cast<bool>(out.flush());
}

} // namespace

// NOLINTNEXTLINE(bugprone-exception-escape) waitIdle throws only on a lost device at shutdown; terminating then is fine
Renderer::~Renderer() {
    if (m_device) {
        m_device->device().waitIdle(); // lint: allow(wait-idle) shutdown
    }
}

std::expected<std::unique_ptr<Renderer>, std::string> Renderer::create(SDL_Window* window,
                                                                       const RendererOptions& options) try {
    std::unique_ptr<Renderer> r(new Renderer());
    r->m_window = window;
    r->m_options = options;
    auto device = Device::create(window, options.device);
    if (!device) {
        return std::unexpected(device.error());
    }
    r->m_device = std::move(*device);

    const auto& dev = r->m_device->device();
    for (auto& f : r->m_frames) {
        f.pool = vk::raii::CommandPool(dev, {
                                                .flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
                                                .queueFamilyIndex = r->m_device->queueFamily(),
                                            });
        f.cmd = std::move(vk::raii::CommandBuffers(
            dev, {.commandPool = *f.pool, .level = vk::CommandBufferLevel::ePrimary, .commandBufferCount = 1})[0]);
        f.imageAvailable = vk::raii::Semaphore(dev, vk::SemaphoreCreateInfo{});
        f.inFlight = vk::raii::Fence(dev, {.flags = vk::FenceCreateFlagBits::eSignaled});
    }
    if (auto rc = r->recreateSwapchain(); !rc) {
        return std::unexpected(rc.error());
    }
    r->createPipeline();
    return r;
} catch (const std::exception& e) {
    return std::unexpected(std::format("renderer: {}", e.what()));
}

std::expected<void, std::string> Renderer::recreateSwapchain() {
    int w = 0;
    int h = 0;
    SDL_GetWindowSizeInPixels(m_window, &w, &h);
    m_device->device().waitIdle(); // lint: allow(wait-idle) the swapchain is being replaced
    auto next = std::make_unique<Swapchain>(
        *m_device, vk::Extent2D{.width = static_cast<std::uint32_t>(w), .height = static_cast<std::uint32_t>(h)},
        m_options.vsync, m_swapchain.get());
    m_swapchain = std::move(next);
    auto depth = Image::create(*m_device, ImageDesc{
                                              .format = kDepthFormat,
                                              .width = m_swapchain->extent().width,
                                              .height = m_swapchain->extent().height,
                                              .usage = vk::ImageUsageFlagBits::eDepthStencilAttachment,
                                              .aspect = vk::ImageAspectFlagBits::eDepth,
                                          });
    if (!depth) {
        return std::unexpected("swapchain: depth image allocation failed: " + depth.error());
    }
    m_depth = std::make_unique<Image>(std::move(*depth));
    m_glow.reset();
    if (m_options.glow) {
        // The glow is an effect, not a requirement: without its images the scene renders straight to
        // the swapchain as with --no-glow.
        if (auto glow = Glow::create(*m_device, m_swapchain->format(), m_swapchain->extent())) {
            m_glow = std::move(*glow);
        } else {
            log::warn("gx: glow disabled: {}", glow.error());
        }
    }
    m_renderFinished.clear();
    for (std::uint32_t i = 0; i < m_swapchain->imageCount(); ++i) {
        m_renderFinished.emplace_back(m_device->device(), vk::SemaphoreCreateInfo{});
    }
    m_resized = false;
    log::debug("gx: swapchain {}x{}, {} images, present mode {}", m_swapchain->extent().width,
               m_swapchain->extent().height, m_swapchain->imageCount(), vk::to_string(m_swapchain->presentMode()));
    return {};
}

void Renderer::createPipeline() {
    const auto& dev = m_device->device();
    const vk::PushConstantRange push{
        .stageFlags = vk::ShaderStageFlagBits::eVertex,
        .offset = 0,
        .size = sizeof(float),
    };
    m_pipelineLayout = vk::raii::PipelineLayout(dev, {.pushConstantRangeCount = 1, .pPushConstantRanges = &push});
    m_pipeline = createMeshPipeline(dev, {
                                             .vertexShader = kTriangleVert,
                                             .fragmentShader = kTriangleFrag,
                                             .bindings = {},
                                             .attributes = {},
                                             .layout = *m_pipelineLayout,
                                             .colorFormat = m_swapchain->format(),
                                             .depthFormat = kDepthFormat,
                                             .depthTest = false,
                                         }); // test triangle: no depth test
}

std::expected<std::optional<std::uint32_t>, std::string> Renderer::acquireImage(const Frame& frame) {
    // A minimised window has a 0x0 surface; no swapchain can exist then. Skip frames.
    int w = 0;
    int h = 0;
    SDL_GetWindowSizeInPixels(m_window, &w, &h);
    if (w == 0 || h == 0 || ((SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED) != 0)) {
        m_resized = true;
        return std::nullopt;
    }
    if (m_resized) {
        if (auto rc = recreateSwapchain(); !rc) {
            return std::unexpected(rc.error());
        }
    }
    const auto& dev = m_device->device();
    if (dev.waitForFences(*frame.inFlight, vk::True, UINT64_MAX) != vk::Result::eSuccess) {
        return std::unexpected("fence wait failed");
    }
    m_device->beginFrame(m_frameIndex, kFramesInFlight); // frees what earlier frames retired

    // In the background a compositor that thinks the window is hidden may hand out an image about once a
    // second; waiting for it would hold the whole client at 1 fps (T-0254). Then skip the frame instead: the
    // caller's logic keeps running and draws again once an image is free. A pending screenshot waits.
    const bool block = !m_nonBlocking || m_screenshotPath.has_value();
    auto [acquire, imageIndex] = m_swapchain->handle().acquireNextImage(block ? UINT64_MAX : 0, *frame.imageAvailable);
    if (acquire == vk::Result::eErrorOutOfDateKHR) {
        if (auto rc = recreateSwapchain(); !rc) {
            return std::unexpected(rc.error());
        }
        return std::nullopt;
    }
    if (acquire == vk::Result::eNotReady || acquire == vk::Result::eTimeout) {
        ++m_skippedFrames;
        return std::nullopt;
    }
    return imageIndex;
}

void Renderer::writeScreenshot(std::span<const std::uint8_t> pixels, vk::Extent2D extent, float time) {
    if (!m_screenshotPath) {
        return;
    }
    const std::filesystem::path path = *m_screenshotPath; // one screenshot per request
    m_screenshotPath.reset();
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        log::error("gx: cannot create screenshot {}", path.string());
        return;
    }
    const bool bgr =
        m_swapchain->format() == vk::Format::eB8G8R8A8Srgb || m_swapchain->format() == vk::Format::eB8G8R8A8Unorm;
    if (writePpm(out, pixels, extent, bgr)) {
        log::info("gx: screenshot written to {} (frame {}, {:.2f}s)", path.string(), m_frameIndex,
                  static_cast<double>(time));
    } else {
        log::error("gx: failed writing screenshot to {}", path.string());
    }
}

std::expected<void, std::string> Renderer::renderFrame(float time, const RecordFn& record) try {
    const auto& frame = m_frames[m_frameIndex % kFramesInFlight];
    const auto acquired = acquireImage(frame);
    if (!acquired) {
        return std::unexpected(acquired.error());
    }
    if (!*acquired) {
        return {};
    }
    const std::uint32_t imageIndex = **acquired;
    const auto& dev = m_device->device();
    dev.resetFences(*frame.inFlight);

    const auto extent = m_swapchain->extent();
    const auto image = m_swapchain->image(imageIndex);
    std::unique_ptr<ReadbackBuffer> readback;
    if (m_screenshotPath) {
        readback = std::make_unique<ReadbackBuffer>(m_device->allocator(),
                                                    static_cast<vk::DeviceSize>(extent.width) * extent.height * 4);
        if (!readback->ok()) {
            return std::unexpected("screenshot: readback buffer allocation failed");
        }
    }

    const auto& cmd = frame.cmd;
    cmd.reset();
    cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
    using Stage = vk::PipelineStageFlagBits2;
    using Access = vk::AccessFlagBits2;
    transitionImage(cmd, image, vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
                    Stage::eColorAttachmentOutput, {}, Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite);
    {
        const vk::ImageMemoryBarrier2 depthBarrier{
            .srcStageMask = Stage::eLateFragmentTests,
            .srcAccessMask = Access::eDepthStencilAttachmentWrite,
            .dstStageMask = Stage::eEarlyFragmentTests | Stage::eLateFragmentTests,
            .dstAccessMask = Access::eDepthStencilAttachmentRead | Access::eDepthStencilAttachmentWrite,
            .oldLayout = vk::ImageLayout::eUndefined,
            .newLayout = vk::ImageLayout::eDepthAttachmentOptimal,
            .image = m_depth->handle(),
            .subresourceRange =
                {
                    .aspectMask = vk::ImageAspectFlagBits::eDepth,
                    .baseMipLevel = 0,
                    .levelCount = 1,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
        };
        cmd.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &depthBarrier});
    }

    FfxParams effect; // filled in by the scene's record callback
    auto clear = m_options.clearColor;
    if (!record) {
        clear[1] += 0.05f * (0.5f + 0.5f * std::sin(time * 0.5f)); // test scene: pulsing, so a frozen frame shows
    }
    if (m_glow) { // the scene goes to the glow's input; the swapchain image is written by the composite
        transitionImage(cmd, m_glow->sceneImage().handle(), vk::ImageLayout::eUndefined,
                        vk::ImageLayout::eColorAttachmentOptimal,
                        Stage::eFragmentShader | Stage::eColorAttachmentOutput, {}, Stage::eColorAttachmentOutput,
                        Access::eColorAttachmentWrite);
    }
    beginPass(cmd,
              {
                  .color = m_glow ? m_glow->sceneImage().view() : *m_swapchain->view(imageIndex),
                  .colorLoad = vk::AttachmentLoadOp::eClear,
                  .clearColor = vk::ClearValue{.color = vk::ClearColorValue(clear)},
                  .depth = m_depth->view(),
                  .depthLoad = vk::AttachmentLoadOp::eClear,
                  .depthStore = m_glow ? vk::AttachmentStoreOp::eStore : vk::AttachmentStoreOp::eDontCare, // for the UI
              },
              extent);
    // The effect reads the scene image and writes the swapchain image; the rest of the frame is drawn there.
    bool sceneEnded = false;
    const std::function<void()> endScene = [&] {
        if (sceneEnded) {
            return;
        }
        sceneEnded = true;
        if (!m_glow) {
            return; // nothing to apply: the pass goes on
        }
        cmd.endRendering();
        m_glow->record(cmd, *m_swapchain->view(imageIndex), effect);
        beginPass(cmd,
                  {
                      .color = *m_swapchain->view(imageIndex),
                      .colorLoad = vk::AttachmentLoadOp::eLoad,
                      .depth = m_depth->view(),
                      .depthLoad = vk::AttachmentLoadOp::eLoad,
                      .depthStore = vk::AttachmentStoreOp::eDontCare,
                  },
                  extent);
    };
    if (record) {
        record(FrameContext{
            .cmd = cmd,
            .extent = extent,
            .frameSlot = static_cast<std::uint32_t>(m_frameIndex % kFramesInFlight),
            .time = time,
            .glow = &effect,
            .endScene = &endScene,
        });
    } else {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *m_pipeline);
        cmd.pushConstants<float>(*m_pipelineLayout, vk::ShaderStageFlagBits::eVertex, 0, time);
        cmd.draw(3, 1, 0, 0);
    }
    endScene();
    cmd.endRendering();

    if (readback) {
        copyToReadback(cmd, image, extent, readback->buffer());
    } else {
        transitionImage(cmd, image, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::ePresentSrcKHR,
                        Stage::eColorAttachmentOutput, Access::eColorAttachmentWrite, Stage::eBottomOfPipe, {});
    }
    cmd.end();

    const vk::SemaphoreSubmitInfo wait{.semaphore = *frame.imageAvailable, .stageMask = Stage::eColorAttachmentOutput};
    const vk::SemaphoreSubmitInfo signal{.semaphore = *m_renderFinished[imageIndex], .stageMask = Stage::eAllGraphics};
    const vk::CommandBufferSubmitInfo cmdInfo{.commandBuffer = *cmd};
    m_device->queue().submit2(
        vk::SubmitInfo2{
            .waitSemaphoreInfoCount = 1,
            .pWaitSemaphoreInfos = &wait,
            .commandBufferInfoCount = 1,
            .pCommandBufferInfos = &cmdInfo,
            .signalSemaphoreInfoCount = 1,
            .pSignalSemaphoreInfos = &signal,
        },
        *frame.inFlight);

    const vk::SwapchainKHR swapchain = *m_swapchain->handle();
    const vk::Semaphore renderFinished = *m_renderFinished[imageIndex];
    const auto present = m_device->queue().presentKHR({
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &renderFinished,
        .swapchainCount = 1,
        .pSwapchains = &swapchain,
        .pImageIndices = &imageIndex,
    });
    if (present == vk::Result::eErrorOutOfDateKHR || present == vk::Result::eSuboptimalKHR) {
        m_resized = true;
    }

    if (readback) {
        (void)dev.waitForFences(*frame.inFlight, vk::True, UINT64_MAX);
        writeScreenshot(
            {static_cast<const std::uint8_t*>(readback->data()), std::size_t{extent.width} * extent.height * 4}, extent,
            time);
    }
    ++m_frameIndex;
    return {};
} catch (const vk::SystemError& e) {
    return std::unexpected(std::format("vulkan: {}", e.what()));
}

} // namespace ow::gx
