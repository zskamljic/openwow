#pragma once

// GPU resources owned through VMA: buffers, images, and a simple synchronous uploader.
// Loading is synchronous for now (startup / map load); streaming comes later.

#include "ow/gx/vk.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <vector>

struct VmaAllocator_T;
struct VmaAllocation_T;

namespace ow::gx {

class Device;

namespace detail {
// Deleters that destroy a VMA buffer/image together with its allocation; they carry the allocator
// and the Vulkan handle, so Buffer and Image need no hand-written move or destructor.
struct BufferRelease {
    VmaAllocator_T* allocator = nullptr;
    vk::Buffer buffer;
    void operator()(VmaAllocation_T* allocation) const;
};
struct ImageRelease {
    VmaAllocator_T* allocator = nullptr;
    vk::Image image;
    void operator()(VmaAllocation_T* allocation) const;
};
} // namespace detail

class Buffer {
public:
    Buffer() = default;
    // Allocation can fail (VRAM exhaustion), so there is no public throwing constructor:
    // see the error policy in docs/ARCHITECTURE.md.
    [[nodiscard]] static std::expected<Buffer, std::string> create(const Device& device, vk::DeviceSize size,
                                                                   vk::BufferUsageFlags usage, bool hostVisible);

    [[nodiscard]] vk::Buffer handle() const { return m_allocation ? m_allocation.get_deleter().buffer : vk::Buffer{}; }
    [[nodiscard]] vk::DeviceSize size() const { return m_allocation ? m_size : 0; }
    // Host-visible buffers only (empty otherwise): the persistently mapped memory.
    [[nodiscard]] std::span<std::byte> mapped() const { return m_allocation ? m_mapped : std::span<std::byte>{}; }
    template <typename T> [[nodiscard]] std::span<T> mappedAs() const {
        const auto bytes = mapped();
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) mapped GPU memory viewed as the T it holds
        return {reinterpret_cast<T*>(bytes.data()), bytes.size() / sizeof(T)};
    }
    explicit operator bool() const { return m_allocation != nullptr; }

private:
    std::unique_ptr<VmaAllocation_T, detail::BufferRelease> m_allocation;
    vk::DeviceSize m_size = 0;
    std::span<std::byte> m_mapped;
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
    // As for Buffer: allocation can fail, so creation returns a result instead of throwing.
    [[nodiscard]] static std::expected<Image, std::string> create(const Device& device, const ImageDesc& desc);

    [[nodiscard]] vk::Image handle() const { return m_allocation ? m_allocation.get_deleter().image : vk::Image{}; }
    [[nodiscard]] vk::ImageView view() const { return *m_view; }
    [[nodiscard]] const ImageDesc& desc() const { return m_desc; }
    explicit operator bool() const { return m_allocation != nullptr; }

private:
    std::unique_ptr<VmaAllocation_T, detail::ImageRelease> m_allocation;
    vk::raii::ImageView m_view{nullptr}; // declared after the image: destroyed before it
    ImageDesc m_desc;
};

// Records a layout transition of the colour image's first mip and layer.
void transitionImage(const vk::raii::CommandBuffer& cmd, vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                     vk::PipelineStageFlags2 srcStage, vk::AccessFlags2 srcAccess, vk::PipelineStageFlags2 dstStage,
                     vk::AccessFlags2 dstAccess);

// Collects uploads into one command buffer and submits them synchronously in flush().
class Uploader {
public:
    explicit Uploader(const Device& device);

    // Allocating the staging buffer can fail: then ok() turns false and error() says why.
    void upload(const Buffer& dst, std::span<const std::byte> data, vk::DeviceSize offset = 0);
    template <typename T> void upload(const Buffer& dst, std::span<const T> data, vk::DeviceSize offset = 0) {
        upload(dst, std::as_bytes(data), offset);
    }
    // One region per (mip, layer) in order layer-major; `data` holds all regions back to back.
    struct Region {
        std::uint32_t mip = 0, layer = 0;
        std::size_t offset = 0, size = 0;
    };
    void upload(const Image& dst, std::span<const std::uint8_t> data, std::span<const Region> regions);

    // Submits everything recorded so far and waits; staging memory is released.
    void flush();

    // False once an upload could not allocate its staging buffer; the caller should treat the
    // destination as not written and stop uploading for this flush.
    [[nodiscard]] bool ok() const { return m_ok; }
    [[nodiscard]] const std::string& error() const { return m_error; }

private:
    const Device& m_device;
    vk::raii::CommandPool m_pool{nullptr};
    vk::raii::CommandBuffer m_cmd{nullptr};
    std::vector<Buffer> m_staging;
    bool m_recording = false;
    bool m_ok = true;
    std::string m_error;
    void begin();
    // Allocates and returns the staging buffer for this upload, or nullptr on failure.
    Buffer* stagingFor(std::span<const std::byte> data);
};

// A device-local buffer filled with `data` through `uploader`; the upload completes at
// uploader.flush(). Empty data gives a minimal (4-byte) buffer, since Vulkan has no empty buffers.
template <typename T>
std::expected<Buffer, std::string> createStaticBuffer(const Device& device, Uploader& uploader, std::span<const T> data,
                                                      vk::BufferUsageFlags usage) {
    const vk::DeviceSize size = std::max<vk::DeviceSize>(data.size_bytes(), 4);
    auto buffer = Buffer::create(device, size, usage | vk::BufferUsageFlagBits::eTransferDst, false);
    if (!buffer) {
        return buffer;
    }
    if (!data.empty()) {
        uploader.upload(*buffer, data);
    }
    if (!uploader.ok()) {
        return std::unexpected(uploader.error());
    }
    return buffer;
}

// A mesh's vertex and index buffers, created and uploaded together.
struct MeshBuffers {
    Buffer vertices, indices;
};
template <typename Vertex, typename Index>
std::expected<MeshBuffers, std::string> createMesh(const Device& device, Uploader& uploader,
                                                   std::span<const Vertex> vertices, std::span<const Index> indices) {
    auto vb = createStaticBuffer(device, uploader, vertices, vk::BufferUsageFlagBits::eVertexBuffer);
    if (!vb) {
        return std::unexpected(std::format("vertex buffer: {}", vb.error()));
    }
    auto ib = createStaticBuffer(device, uploader, indices, vk::BufferUsageFlagBits::eIndexBuffer);
    if (!ib) {
        return std::unexpected(std::format("index buffer: {}", ib.error()));
    }
    return MeshBuffers{std::move(*vb), std::move(*ib)};
}

} // namespace ow::gx
