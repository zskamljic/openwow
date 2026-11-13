#pragma once

#include "ow/gx/vk.hpp"

#include <cstdint>
#include <vector>

namespace ow::gx {

class Device;

class Swapchain {
public:
    Swapchain(const Device& device, vk::Extent2D size, bool vsync, const Swapchain* previous = nullptr);

    [[nodiscard]] const vk::raii::SwapchainKHR& handle() const { return m_swapchain; }
    [[nodiscard]] vk::Format format() const { return m_format; }
    [[nodiscard]] vk::Extent2D extent() const { return m_extent; }
    [[nodiscard]] std::uint32_t imageCount() const { return static_cast<std::uint32_t>(m_images.size()); }
    [[nodiscard]] vk::Image image(std::uint32_t i) const { return m_images[i]; }
    [[nodiscard]] const vk::raii::ImageView& view(std::uint32_t i) const { return m_views[i]; }
    [[nodiscard]] vk::PresentModeKHR presentMode() const { return m_presentMode; }

private:
    vk::raii::SwapchainKHR m_swapchain{nullptr};
    vk::Format m_format = vk::Format::eUndefined;
    vk::Extent2D m_extent;
    vk::PresentModeKHR m_presentMode = vk::PresentModeKHR::eFifo;
    std::vector<vk::Image> m_images; // owned by the swapchain
    std::vector<vk::raii::ImageView> m_views;
};

} // namespace ow::gx
