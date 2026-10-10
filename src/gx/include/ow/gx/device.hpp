#pragma once

// Vulkan instance + device + allocator. Original counterpart: CGxDevice (D3D9) — the
// client's device abstraction. Everything here is owned through RAII handles.

#include "ow/gx/vk.hpp"

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

struct SDL_Window;
struct VmaAllocator_T;

namespace ow::gx {

struct DeviceOptions {
    bool validation = false; // VK_LAYER_KHRONOS_validation + debug messenger
    std::string applicationName = "openwow";
};

struct AllocatorDeleter {
    void operator()(VmaAllocator_T* allocator) const;
};
using AllocatorHandle = std::unique_ptr<VmaAllocator_T, AllocatorDeleter>;

class Device {
public:
    static std::expected<std::unique_ptr<Device>, std::string> create(SDL_Window* window, const DeviceOptions& options);

    const vk::raii::Instance& instance() const { return m_instance; }
    const vk::raii::PhysicalDevice& physicalDevice() const { return m_physicalDevice; }
    const vk::raii::Device& device() const { return m_device; }
    const vk::raii::SurfaceKHR& surface() const { return m_surface; }
    const vk::raii::Queue& queue() const { return m_queue; }
    std::uint32_t queueFamily() const { return m_queueFamily; }
    VmaAllocator_T* allocator() const { return m_allocator.get(); }
    const std::string& name() const { return m_name; }

    // Validation messages of severity warning+ seen so far (0 when validation is off).
    std::uint32_t validationIssues() const;

    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    ~Device();

private:
    Device() = default;

    vk::raii::Context m_context;
    vk::raii::Instance m_instance{nullptr};
    vk::raii::DebugUtilsMessengerEXT m_messenger{nullptr};
    vk::raii::SurfaceKHR m_surface{nullptr};
    vk::raii::PhysicalDevice m_physicalDevice{nullptr};
    vk::raii::Device m_device{nullptr};
    vk::raii::Queue m_queue{nullptr};
    std::uint32_t m_queueFamily = 0;
    AllocatorHandle m_allocator;
    std::string m_name;
};

} // namespace ow::gx
