#include "ow/gx/device.hpp"

#include "ow/core/log.hpp"

#include <SDL3/SDL_vulkan.h>
#include <vk_mem_alloc.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <ranges>
#include <span>

namespace ow::gx {
namespace {

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables) counted by the Vulkan debug callback, atomic
std::atomic<std::uint32_t> g_validationIssues{0};

VKAPI_ATTR vk::Bool32 VKAPI_CALL debugCallback(vk::DebugUtilsMessageSeverityFlagBitsEXT severity,
                                               vk::DebugUtilsMessageTypeFlagsEXT /*types*/,
                                               const vk::DebugUtilsMessengerCallbackDataEXT* data, void* /*user*/) {
    const char* msg = (data != nullptr) && (data->pMessage != nullptr) ? data->pMessage : "(no message)";
    if (severity >= vk::DebugUtilsMessageSeverityFlagBitsEXT::eError) {
        ++g_validationIssues;
        log::error("vulkan: {}", msg);
    } else if (severity >= vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning) {
        ++g_validationIssues;
        log::warn("vulkan: {}", msg);
    } else {
        log::debug("vulkan: {}", msg);
    }
    return vk::False;
}

bool hasLayer(const vk::raii::Context& ctx, const char* name) {
    return std::ranges::any_of(ctx.enumerateInstanceLayerProperties(),
                               [&](const vk::LayerProperties& l) { return std::strcmp(l.layerName, name) == 0; });
}

bool hasExtension(const vk::raii::PhysicalDevice& gpu, const char* name) {
    return std::ranges::any_of(gpu.enumerateDeviceExtensionProperties(), [&](const vk::ExtensionProperties& e) {
        return std::strcmp(e.extensionName, name) == 0;
    });
}

// A GPU's score (2 discrete, 1 integrated, 0 other) and its first queue family with graphics and present support;
// nothing without Vulkan 1.3, the swapchain extension or such a family.
std::optional<std::pair<int, std::uint32_t>> gpuScore(const vk::raii::PhysicalDevice& gpu, vk::SurfaceKHR surface) {
    const auto props = gpu.getProperties();
    if (props.apiVersion < vk::ApiVersion13 || !hasExtension(gpu, vk::KHRSwapchainExtensionName)) {
        return std::nullopt;
    }
    const auto families = gpu.getQueueFamilyProperties();
    for (std::uint32_t i = 0; i < families.size(); ++i) {
        if (!(families[i].queueFlags & vk::QueueFlagBits::eGraphics) || gpu.getSurfaceSupportKHR(i, surface) == 0u) {
            continue;
        }
        int score = 0;
        if (props.deviceType == vk::PhysicalDeviceType::eDiscreteGpu) {
            score = 2;
        } else if (props.deviceType == vk::PhysicalDeviceType::eIntegratedGpu) {
            score = 1;
        }
        return std::pair{score, i};
    }
    return std::nullopt;
}

} // namespace

void AllocatorDeleter::operator()(VmaAllocator_T* allocator) const { vmaDestroyAllocator(allocator); }

std::uint32_t Device::validationIssues() { return g_validationIssues.load(); }

void Device::beginFrame(std::uint64_t frame, std::uint32_t framesInFlight) const {
    // An object retired while m_frame was F may be used by frames up to F; at the start of frame
    // F + framesInFlight the renderer has waited for frame F's fence.
    std::erase_if(m_retired, [&](const RetiredEntry& e) { return e.frame + framesInFlight <= frame; });
    m_frame = frame;
}

// NOLINTNEXTLINE(bugprone-exception-escape) waitIdle throws only on a lost device at shutdown; terminating then is fine
Device::~Device() {
    if (*m_device) {
        m_device.waitIdle(); // lint: allow(wait-idle) shutdown
    }
    m_retired.clear();   // retired buffers/images need the allocator
    m_allocator.reset(); // before the vk::raii::Device member is destroyed
}

std::expected<std::unique_ptr<Device>, std::string> Device::create(SDL_Window* window,
                                                                   const DeviceOptions& options) try {
    std::unique_ptr<Device> d(new Device());

    // --- instance ----------------------------------------------------------------
    Uint32 sdlExtCount = 0;
    const char* const* sdlExts = SDL_Vulkan_GetInstanceExtensions(&sdlExtCount);
    if (sdlExts == nullptr) {
        return std::unexpected(std::format("SDL_Vulkan_GetInstanceExtensions: {}", SDL_GetError()));
    }
    const std::span<const char* const> sdlList(sdlExts, sdlExtCount);
    std::vector<const char*> extensions(sdlList.begin(), sdlList.end());
    std::vector<const char*> layers;

    bool validation = options.validation;
    if (validation && !hasLayer(d->m_context, "VK_LAYER_KHRONOS_validation")) {
        log::warn("gx: validation requested but VK_LAYER_KHRONOS_validation is not installed");
        validation = false;
    }
    if (validation) {
        layers.push_back("VK_LAYER_KHRONOS_validation");
        extensions.push_back(vk::EXTDebugUtilsExtensionName);
    }

    const vk::ApplicationInfo appInfo{
        .pApplicationName = options.applicationName.c_str(),
        .applicationVersion = 1,
        .pEngineName = "openwow",
        .engineVersion = 1,
        .apiVersion = vk::ApiVersion13,
    };
    d->m_instance =
        vk::raii::Instance(d->m_context, vk::InstanceCreateInfo{
                                             .pApplicationInfo = &appInfo,
                                             .enabledLayerCount = static_cast<std::uint32_t>(layers.size()),
                                             .ppEnabledLayerNames = layers.data(),
                                             .enabledExtensionCount = static_cast<std::uint32_t>(extensions.size()),
                                             .ppEnabledExtensionNames = extensions.data(),
                                         });

    if (validation) {
        using Sev = vk::DebugUtilsMessageSeverityFlagBitsEXT;
        using Type = vk::DebugUtilsMessageTypeFlagBitsEXT;
        d->m_messenger = d->m_instance.createDebugUtilsMessengerEXT({
            .messageSeverity = Sev::eWarning | Sev::eError,
            .messageType = Type::eGeneral | Type::eValidation | Type::ePerformance,
            .pfnUserCallback = debugCallback,
        });
    }

    // --- surface -----------------------------------------------------------------
    VkSurfaceKHR rawSurface = VK_NULL_HANDLE;
    if (!SDL_Vulkan_CreateSurface(window, *d->m_instance, nullptr, &rawSurface)) {
        return std::unexpected(std::format("SDL_Vulkan_CreateSurface: {}", SDL_GetError()));
    }
    d->m_surface = vk::raii::SurfaceKHR(d->m_instance, rawSurface);

    // --- physical device: prefer discrete GPUs with Vulkan 1.3 + present support ---
    const char* swapchainExt = vk::KHRSwapchainExtensionName;
    int bestScore = -1;
    for (auto const& gpu : d->m_instance.enumeratePhysicalDevices()) {
        const auto scored = gpuScore(gpu, *d->m_surface);
        if (scored && scored->first > bestScore) {
            bestScore = scored->first;
            d->m_physicalDevice = gpu;
            d->m_queueFamily = scored->second;
            d->m_name = gpu.getProperties().deviceName.data();
        }
    }
    if (bestScore < 0) {
        return std::unexpected("no Vulkan 1.3 GPU with graphics+present support found");
    }

    // --- logical device -------------------------------------------------------------
    const float priority = 1.0f;
    const vk::DeviceQueueCreateInfo queueInfo{
        .queueFamilyIndex = d->m_queueFamily,
        .queueCount = 1,
        .pQueuePriorities = &priority,
    };
    // Required features fail device creation with a clear message; optional ones are enabled when present.
    const auto supported =
        d->m_physicalDevice.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan12Features,
                                         vk::PhysicalDeviceVulkan13Features>();
    const auto& has10 = supported.get<vk::PhysicalDeviceFeatures2>().features;
    const auto& has12 = supported.get<vk::PhysicalDeviceVulkan12Features>();
    const auto& has13 = supported.get<vk::PhysicalDeviceVulkan13Features>();
    if ((has13.dynamicRendering == 0u) || (has13.synchronization2 == 0u) ||
        (has13.shaderDemoteToHelperInvocation == 0u)) {
        return std::unexpected(
            std::format("{} lacks dynamicRendering/synchronization2/shaderDemoteToHelperInvocation", d->m_name));
    }
    // The world renderer's bindless texture table (world::TextureCache) needs these.
    if ((has12.descriptorBindingPartiallyBound == 0u) || (has12.descriptorBindingSampledImageUpdateAfterBind == 0u) ||
        (has12.runtimeDescriptorArray == 0u)) {
        return std::unexpected(
            std::format("{} lacks descriptor indexing (partially bound / update-after-bind)", d->m_name));
    }

    vk::StructureChain<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan12Features,
                       vk::PhysicalDeviceVulkan13Features>
        features;
    auto& f10 = features.get<vk::PhysicalDeviceFeatures2>().features;
    auto& f12 = features.get<vk::PhysicalDeviceVulkan12Features>();
    auto& f13 = features.get<vk::PhysicalDeviceVulkan13Features>();
    f10.samplerAnisotropy = has10.samplerAnisotropy;
    f10.shaderSampledImageArrayDynamicIndexing = has10.shaderSampledImageArrayDynamicIndexing;
    f10.textureCompressionBC = has10.textureCompressionBC; // all WoW textures are BC1-3; decode on CPU otherwise
    f12.descriptorIndexing = has12.descriptorIndexing;
    f12.runtimeDescriptorArray = has12.runtimeDescriptorArray;
    f12.shaderSampledImageArrayNonUniformIndexing = has12.shaderSampledImageArrayNonUniformIndexing;
    f12.descriptorBindingPartiallyBound = has12.descriptorBindingPartiallyBound;
    f12.descriptorBindingSampledImageUpdateAfterBind = has12.descriptorBindingSampledImageUpdateAfterBind;
    f12.timelineSemaphore = has12.timelineSemaphore;
    f13.dynamicRendering = vk::True;
    f13.synchronization2 = vk::True;
    f13.shaderDemoteToHelperInvocation = has13.shaderDemoteToHelperInvocation; // `discard` on a Vulkan 1.3 target
    if (has10.textureCompressionBC == 0u) {
        log::warn("gx: GPU lacks BC texture compression; textures will need CPU decoding");
    }

    d->m_device = vk::raii::Device(d->m_physicalDevice, vk::DeviceCreateInfo{
                                                            .pNext = &features.get<vk::PhysicalDeviceFeatures2>(),
                                                            .queueCreateInfoCount = 1,
                                                            .pQueueCreateInfos = &queueInfo,
                                                            .enabledExtensionCount = 1,
                                                            .ppEnabledExtensionNames = &swapchainExt,
                                                        });
    d->m_queue = d->m_device.getQueue(d->m_queueFamily, 0);

    // --- VMA ----------------------------------------------------------------------------
    VmaVulkanFunctions functions{};
    functions.vkGetInstanceProcAddr = d->m_context.getDispatcher()->vkGetInstanceProcAddr;
    functions.vkGetDeviceProcAddr = d->m_device.getDispatcher()->vkGetDeviceProcAddr;
    VmaAllocatorCreateInfo allocInfo{};
    allocInfo.vulkanApiVersion = vk::ApiVersion13;
    allocInfo.physicalDevice = *d->m_physicalDevice;
    allocInfo.device = *d->m_device;
    allocInfo.instance = *d->m_instance;
    allocInfo.pVulkanFunctions = &functions;
    VmaAllocator allocator = nullptr;
    if (vmaCreateAllocator(&allocInfo, &allocator) != VK_SUCCESS) {
        return std::unexpected("vmaCreateAllocator failed");
    }
    d->m_allocator.reset(allocator);

    log::info("gx: using {} (Vulkan {}.{}, validation {})", d->m_name,
              vk::apiVersionMajor(d->m_physicalDevice.getProperties().apiVersion),
              vk::apiVersionMinor(d->m_physicalDevice.getProperties().apiVersion), validation ? "on" : "off");
    return d;
} catch (const vk::SystemError& e) {
    return std::unexpected(std::format("Vulkan: {}", e.what()));
}

} // namespace ow::gx
