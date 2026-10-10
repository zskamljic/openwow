#pragma once

// Single include point for Vulkan in openwow. We use Vulkan-Hpp's RAII wrappers
// (vk::raii::*), which own every handle and load the Vulkan loader at runtime, so
// nothing links against libvulkan directly.

#define VULKAN_HPP_NO_CONSTRUCTORS       // designated initialisers for create-info structs
#define VULKAN_HPP_NO_STRUCT_SETTERS
#define VULKAN_HPP_HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS // swapchain out-of-date is a result, not an exception
#include <vulkan/vulkan_raii.hpp>
