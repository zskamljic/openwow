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
    b.m_allocation = {allocation, {.allocator = device.allocator(), .buffer = raw}};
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
    info.extent = {.width = desc.width, .height = desc.height, .depth = 1};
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
    img.m_allocation = {allocation, {.allocator = device.allocator(), .image = raw}};
    img.m_desc = desc;
    img.m_view = vk::raii::ImageView(
        device.device(), vk::ImageViewCreateInfo{
                             .image = raw,
                             .viewType = desc.layers > 1 ? vk::ImageViewType::e2DArray : vk::ImageViewType::e2D,
                             .format = desc.format,
                             .subresourceRange =
                                 {
                                     .aspectMask = desc.aspect,
                                     .baseMipLevel = 0,
                                     .levelCount = desc.mipLevels,
                                     .baseArrayLayer = 0,
                                     .layerCount = desc.layers,
                                 },
                         });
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
    auto const* staging = stagingFor(data);
    if (staging == nullptr) {
        return;
    }
    m_cmd.copyBuffer(staging->handle(), dst.handle(),
                     vk::BufferCopy{.srcOffset = 0, .dstOffset = offset, .size = data.size()});
}

void Uploader::upload(const Image& dst, std::span<const std::uint8_t> data, std::span<const Region> regions) {
    begin();
    auto const* staging = stagingFor(std::as_bytes(data));
    if (staging == nullptr) {
        return;
    }
    const auto& d = dst.desc();
    const vk::ImageSubresourceRange all{
        .aspectMask = d.aspect,
        .baseMipLevel = 0,
        .levelCount = d.mipLevels,
        .baseArrayLayer = 0,
        .layerCount = d.layers,
    };

    vk::ImageMemoryBarrier2 const toDst{.srcStageMask = vk::PipelineStageFlagBits2::eNone,
                                        .dstStageMask = vk::PipelineStageFlagBits2::eCopy,
                                        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                        .oldLayout = vk::ImageLayout::eUndefined,
                                        .newLayout = vk::ImageLayout::eTransferDstOptimal,
                                        .image = dst.handle(),
                                        .subresourceRange = all};
    m_cmd.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &toDst});

    std::vector<vk::BufferImageCopy> copies;
    for (const auto& r : regions) {
        copies.push_back({
            .bufferOffset = r.offset,
            .imageSubresource = {.aspectMask = d.aspect, .mipLevel = r.mip, .baseArrayLayer = r.layer, .layerCount = 1},
            .imageExtent =
                {
                    .width = std::max(1u, d.width >> r.mip),
                    .height = std::max(1u, d.height >> r.mip),
                    .depth = 1,
                },
        });
    }
    m_cmd.copyBufferToImage(staging->handle(), dst.handle(), vk::ImageLayout::eTransferDstOptimal, copies);

    vk::ImageMemoryBarrier2 const toRead{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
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
    vk::raii::Fence const fence(m_device.device(), vk::FenceCreateInfo{});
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
        .subresourceRange =
            {
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
    };
    cmd.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier});
}

} // namespace ow::gx
