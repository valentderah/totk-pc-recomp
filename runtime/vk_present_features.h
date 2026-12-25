// Both presentation paths draw the menu with dynamic rendering and use barrier2 for image transitions.
#pragma once
#include <vulkan/vulkan.h>

static inline const char *vk_missing_present_feature(const VkPhysicalDeviceVulkan13Features *features) {
    if (!features->dynamicRendering) return "dynamicRendering";
    if (!features->synchronization2) return "synchronization2";
    return NULL;
}
