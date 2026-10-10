#pragma once

// GPU resources owned through VMA: buffers, images, and a simple synchronous uploader.
// Loading is synchronous for now (startup / map load); streaming comes later.

#include "ow/gx/vk.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

struct VmaAllocator_T;
struct VmaAllocation_T;

namespace ow::gx {

class Device;

class Buffer {
public:
    Buffer() = default;
    Buffer(const Device& device, vk::DeviceSize size, vk::BufferUsageFlags usage, bool hostVisible);
    Buffer(Buffer&& other) noexcept;
    Buffer& operator=(Buffer&& other) noexcept;
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer();

    vk::Buffer handle() const { return m_buffer; }
    vk::DeviceSize size() const { return m_size; }
    void* mapped() const { return m_mapped; } // non-null for host-visible buffers
    explicit operator bool() const { return m_buffer != vk::Buffer{}; }

private:
    void reset();
    VmaAllocator_T* m_allocator = nullptr;
    VmaAllocation_T* m_allocation = nullptr;
    vk::Buffer m_buffer;
    vk::DeviceSize m_size = 0;
    void* m_mapped = nullptr;
};

struct ImageDesc {
    vk::Format format = vk::Format::eR8G8B8A8Unorm;
    std::uint32_t width = 1, height = 1;
    std::uint32_t mipLevels = 1;
    std::uint32_t layers = 1;
    vk::ImageUsageFlags usage = vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst;
    vk::ImageAspectFlags aspect = vk::ImageAspectFlagBits::eColor;
};

class Image {
public:
    Image() = default;
    Image(const Device& device, const ImageDesc& desc);
    Image(Image&& other) noexcept;
    Image& operator=(Image&& other) noexcept;
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;
    ~Image();

    vk::Image handle() const { return m_image; }
    vk::ImageView view() const { return *m_view; }
    const ImageDesc& desc() const { return m_desc; }
    explicit operator bool() const { return m_image != vk::Image{}; }

private:
    void reset();
    VmaAllocator_T* m_allocator = nullptr;
    VmaAllocation_T* m_allocation = nullptr;
    vk::Image m_image;
    vk::raii::ImageView m_view{nullptr};
    ImageDesc m_desc;
};

// Collects uploads into one command buffer and submits them synchronously in flush().
class Uploader {
public:
    explicit Uploader(const Device& device);

    void upload(const Buffer& dst, std::span<const std::uint8_t> data, vk::DeviceSize offset = 0);
    // One region per (mip, layer) in order layer-major; `data` holds all regions back to back.
    struct Region {
        std::uint32_t mip = 0, layer = 0;
        std::size_t offset = 0, size = 0;
    };
    void upload(const Image& dst, std::span<const std::uint8_t> data, std::span<const Region> regions);

    // Submits everything recorded so far and waits; staging memory is released.
    void flush();

private:
    const Device& m_device;
    vk::raii::CommandPool m_pool{nullptr};
    vk::raii::CommandBuffer m_cmd{nullptr};
    std::vector<Buffer> m_staging;
    bool m_recording = false;
    void begin();
};

} // namespace ow::gx
