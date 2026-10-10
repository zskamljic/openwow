// The single VulkanMemoryAllocator implementation unit. Function pointers come from
// Vulkan-Hpp's dynamic dispatchers (see Device::create), never from linked prototypes.
#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#include <vk_mem_alloc.h>
