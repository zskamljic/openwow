#include "ow/gx/resources.hpp"

#include "ow/gx/device.hpp"

#include <vk_mem_alloc.h>

#include <cstring>
#include <format>
#include <utility>

namespace ow::gx {

// --- Buffer ---------------------------------------------------------------------

void detail::BufferRelease::operator()(VmaAllocation_T* allocation) const {
    vmaDestroyBuffer(allocator, buffer, allocation);
}

std::expected<Buffer, std::string> Buffer::create(const Device& device, vk::DeviceSize size, vk::BufferUsageFlags usage,
                                                  bool hostVisible) {
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size;
    info.usage = static_cast<VkBufferUsageFlags>(usage);
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO;
    if (hostVisible)
        alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo result{};
    VkBuffer raw = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    if (vmaCreateBuffer(device.allocator(), &info, &alloc, &raw, &allocation, &result) != VK_SUCCESS)
        return std::unexpected(std::format("buffer allocation failed ({} bytes)", size));
    Buffer b;
    b.m_allocation = {allocation, {device.allocator(), raw}};
    b.m_size = size;
    if (result.pMappedData != nullptr) {
        b.m_mapped = {static_cast<std::byte*>(result.pMappedData), static_cast<std::size_t>(size)};
    }
    return b;
}

// --- Image ----------------------------------------------------------------------

void detail::ImageRelease::operator()(VmaAllocation_T* allocation) const {
    vmaDestroyImage(allocator, image, allocation);
}

std::expected<Image, std::string> Image::create(const Device& device, const ImageDesc& desc) {
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = static_cast<VkFormat>(desc.format);
    info.extent = {desc.width, desc.height, 1};
    info.mipLevels = desc.mipLevels;
    info.arrayLayers = desc.layers;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = static_cast<VkImageUsageFlags>(desc.usage);
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO;
    VkImage raw = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    if (vmaCreateImage(device.allocator(), &info, &alloc, &raw, &allocation, nullptr) != VK_SUCCESS)
        return std::unexpected(std::format("image allocation failed ({}x{})", desc.width, desc.height));
    Image img;
    img.m_allocation = {allocation, {device.allocator(), raw}};
    img.m_desc = desc;
    img.m_view = vk::raii::ImageView(
        device.device(),
        vk::ImageViewCreateInfo{.image = raw,
                                .viewType = desc.layers > 1 ? vk::ImageViewType::e2DArray : vk::ImageViewType::e2D,
                                .format = desc.format,
                                .subresourceRange = {desc.aspect, 0, desc.mipLevels, 0, desc.layers}});
    return img;
}

// --- Uploader -------------------------------------------------------------------

Uploader::Uploader(const Device& device) : m_device(device) {
    m_pool = vk::raii::CommandPool(device.device(), {.flags = vk::CommandPoolCreateFlagBits::eTransient,
                                                     .queueFamilyIndex = device.queueFamily()});
}

void Uploader::begin() {
    if (m_recording) return;
    m_cmd = std::move(vk::raii::CommandBuffers(
        m_device.device(),
        {.commandPool = *m_pool, .level = vk::CommandBufferLevel::ePrimary, .commandBufferCount = 1})[0]);
    m_cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
    m_recording = true;
}

Buffer* Uploader::stagingFor(std::span<const std::byte> data) {
    auto buf = Buffer::create(m_device, data.size(), vk::BufferUsageFlagBits::eTransferSrc, true);
    if (!buf) {
        m_ok = false;
        m_error = std::format("staging buffer allocation failed ({} bytes)", data.size());
        return nullptr;
    }
    auto& staging = m_staging.emplace_back(std::move(*buf));
    std::memcpy(staging.mapped().data(), data.data(), data.size());
    return &staging;
}

void Uploader::upload(const Buffer& dst, std::span<const std::byte> data, vk::DeviceSize offset) {
    begin();
    auto* staging = stagingFor(data);
    if (staging == nullptr) {
        return;
    }
    m_cmd.copyBuffer(staging->handle(), dst.handle(), vk::BufferCopy{0, offset, data.size()});
}

void Uploader::upload(const Image& dst, std::span<const std::uint8_t> data, std::span<const Region> regions) {
    begin();
    auto* staging = stagingFor(std::as_bytes(data));
    if (staging == nullptr) {
        return;
    }
    const auto& d = dst.desc();
    const vk::ImageSubresourceRange all{d.aspect, 0, d.mipLevels, 0, d.layers};

    vk::ImageMemoryBarrier2 toDst{.srcStageMask = vk::PipelineStageFlagBits2::eNone,
                                  .dstStageMask = vk::PipelineStageFlagBits2::eCopy,
                                  .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                  .oldLayout = vk::ImageLayout::eUndefined,
                                  .newLayout = vk::ImageLayout::eTransferDstOptimal,
                                  .image = dst.handle(),
                                  .subresourceRange = all};
    m_cmd.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &toDst});

    std::vector<vk::BufferImageCopy> copies;
    for (const auto& r : regions) {
        copies.push_back({.bufferOffset = r.offset,
                          .imageSubresource = {d.aspect, r.mip, r.layer, 1},
                          .imageExtent = {std::max(1u, d.width >> r.mip), std::max(1u, d.height >> r.mip), 1}});
    }
    m_cmd.copyBufferToImage(staging->handle(), dst.handle(), vk::ImageLayout::eTransferDstOptimal, copies);

    vk::ImageMemoryBarrier2 toRead{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                   .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                   .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
                                   .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
                                   .oldLayout = vk::ImageLayout::eTransferDstOptimal,
                                   .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
                                   .image = dst.handle(),
                                   .subresourceRange = all};
    m_cmd.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &toRead});
}

void Uploader::flush() {
    if (!m_recording) return;
    m_cmd.end();
    vk::raii::Fence fence(m_device.device(), vk::FenceCreateInfo{});
    const vk::CommandBufferSubmitInfo cmdInfo{.commandBuffer = *m_cmd};
    m_device.queue().submit2(vk::SubmitInfo2{.commandBufferInfoCount = 1, .pCommandBufferInfos = &cmdInfo}, *fence);
    (void)m_device.device().waitForFences(*fence, vk::True, UINT64_MAX);
    m_cmd = vk::raii::CommandBuffer(nullptr);
    m_staging.clear();
    m_recording = false;
    m_ok = true;
    m_error.clear();
}

void transitionImage(const vk::raii::CommandBuffer& cmd, vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                     vk::PipelineStageFlags2 srcStage, vk::AccessFlags2 srcAccess, vk::PipelineStageFlags2 dstStage,
                     vk::AccessFlags2 dstAccess) {
    const vk::ImageMemoryBarrier2 barrier{
        .srcStageMask = srcStage,
        .srcAccessMask = srcAccess,
        .dstStageMask = dstStage,
        .dstAccessMask = dstAccess,
        .oldLayout = from,
        .newLayout = to,
        .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
        .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
        .image = image,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    };
    cmd.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier});
}

} // namespace ow::gx
