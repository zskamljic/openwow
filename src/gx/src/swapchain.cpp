#include "ow/gx/swapchain.hpp"

#include "ow/gx/device.hpp"

#include <algorithm>
#include <ranges>

namespace ow::gx {

Swapchain::Swapchain(const Device& device, vk::Extent2D size, bool vsync, const Swapchain* previous) {
    const auto& gpu = device.physicalDevice();
    const auto caps = gpu.getSurfaceCapabilitiesKHR(*device.surface());
    const auto formats = gpu.getSurfaceFormatsKHR(*device.surface());
    const auto modes = gpu.getSurfacePresentModesKHR(*device.surface());

    // UNORM swapchain: like the original's D3D9 back buffer, colours are written without sRGB
    // encoding; textures are sampled as UNORM too, so blending/lighting happens in gamma space
    // exactly as in the original client.
    auto const chosen = std::ranges::find_if(formats, [](const vk::SurfaceFormatKHR& f) {
        return f.format == vk::Format::eB8G8R8A8Unorm && f.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear;
    });
    const auto surfaceFormat = chosen != formats.end() ? *chosen : formats.front();
    m_format = surfaceFormat.format;

    m_presentMode = vk::PresentModeKHR::eFifo; // always available
    if (!vsync) {
        for (auto const want : {vk::PresentModeKHR::eMailbox, vk::PresentModeKHR::eImmediate}) {
            if (std::ranges::contains(modes, want)) {
                m_presentMode = want;
                break;
            }
        }
    }

    if (caps.currentExtent.width != UINT32_MAX) {
        m_extent = caps.currentExtent;
    } else {
        m_extent.width = std::clamp(size.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        m_extent.height = std::clamp(size.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }

    std::uint32_t imageCount = std::max(caps.minImageCount + 1, 3u);
    if (caps.maxImageCount != 0) {
        imageCount = std::min(imageCount, caps.maxImageCount);
    }

    m_swapchain = vk::raii::SwapchainKHR(
        device.device(),
        vk::SwapchainCreateInfoKHR{
            .surface = *device.surface(),
            .minImageCount = imageCount,
            .imageFormat = m_format,
            .imageColorSpace = surfaceFormat.colorSpace,
            .imageExtent = m_extent,
            .imageArrayLayers = 1,
            .imageUsage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc,
            .imageSharingMode = vk::SharingMode::eExclusive,
            .preTransform = caps.currentTransform,
            .compositeAlpha = vk::CompositeAlphaFlagBitsKHR::eOpaque,
            .presentMode = m_presentMode,
            .clipped = vk::True,
            .oldSwapchain = (previous != nullptr) ? *previous->m_swapchain : vk::SwapchainKHR{},
        });

    m_images = m_swapchain.getImages();
    for (auto const image : m_images) {
        m_views.emplace_back(device.device(), vk::ImageViewCreateInfo{
                                                  .image = image,
                                                  .viewType = vk::ImageViewType::e2D,
                                                  .format = m_format,
                                                  .subresourceRange =
                                                      {
                                                          .aspectMask = vk::ImageAspectFlagBits::eColor,
                                                          .baseMipLevel = 0,
                                                          .levelCount = 1,
                                                          .baseArrayLayer = 0,
                                                          .layerCount = 1,
                                                      },
                                              });
    }
}

} // namespace ow::gx
