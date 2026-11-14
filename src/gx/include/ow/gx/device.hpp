#pragma once

// Vulkan instance + device + allocator. Original counterpart: CGxDevice (D3D9) — the
// client's device abstraction. Everything here is owned through RAII handles.

#include "ow/gx/vk.hpp"

#include <algorithm>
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
    static std::uint32_t validationIssues();

    // Deferred destruction, instead of waitIdle(): hand over a GPU object (buffer, image, descriptor
    // set, or anything owning them) that frames already submitted may still read; it is destroyed once
    // all of those frames have finished. Main thread only. Logically const: the device is shared by
    // const reference and this only extends lifetimes.
    template <typename T> void retire(T&& object) const {
        m_retired.push_back({m_frame, std::make_unique<Retired<std::decay_t<T>>>(std::forward<T>(object))});
    }
    // Renderer, at the start of `frame` (after waiting for that frame slot's fence, so every frame
    // before frame - framesInFlight + 1 has finished): destroys what is no longer in use.
    void beginFrame(std::uint64_t frame, std::uint32_t framesInFlight) const;
    // Destroys everything retired, now. Only after waitIdle(), and before destroying anything a retired
    // object refers to (e.g. the descriptor pool of a retired descriptor set).
    void destroyRetired() const { m_retired.clear(); }
    // The frame being recorded (or last submitted): something last used now is free of the GPU once
    // frame() has reached this plus the frames in flight, as retire() counts.
    std::uint64_t frame() const { return m_frame; }
    std::size_t retiredCount() const { return m_retired.size(); }

    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    Device(Device&&) = delete;
    Device& operator=(Device&&) = delete;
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

    struct RetiredBase {
        RetiredBase() = default;
        virtual ~RetiredBase() = default;
        RetiredBase(const RetiredBase&) = delete;
        RetiredBase& operator=(const RetiredBase&) = delete;
        RetiredBase(RetiredBase&&) = delete;
        RetiredBase& operator=(RetiredBase&&) = delete;
    };
    template <typename T> struct Retired final : RetiredBase {
        explicit Retired(T&& v) : value(std::move(v)) {}
        T value;
    };
    struct RetiredEntry {
        std::uint64_t frame; // the frame being recorded or last submitted when it was retired
        std::unique_ptr<RetiredBase> object;
    };
    mutable std::uint64_t m_frame = 0;
    mutable std::vector<RetiredEntry> m_retired; // after m_allocator: destroyed before it
};

// Moves the elements of `container` that match `pred` into the device's retire queue.
template <typename Container, typename Pred> void retireIf(const Device& device, Container& container, Pred pred) {
    const auto gone = std::ranges::stable_partition(container, [&](const auto& e) { return !pred(e); });
    for (auto& e : gone) {
        device.retire(std::move(e));
    }
    container.erase(gone.begin(), gone.end());
}

} // namespace ow::gx
