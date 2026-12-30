// Real TotK RomFS game icons (.bntx.zs ASTC 4x4 -> Vulkan -> Dear ImGui) for achievements,
// with procedural neutral/gold fallback badges when RomFS is unavailable (ach_icon.cpp).
#pragma once
#include <stdint.h>
#include <vulkan/vulkan.h>

#include "imgui.h"

extern "C" {
#include "stats.h"
}

void ach_icons_vk_up(VkPhysicalDevice phys, VkDevice device, uint32_t queue_family, VkQueue queue);
void ach_icons_vk_down(void);
// On the render thread, supply pixels once and pass nullptr on later frames to poll upload completion.
// The menu owns this single atlas until ach_icons_vk_down.
ImTextureID menu_icon_atlas(const uint8_t *rgba, uint32_t w, uint32_t h);
// Decode the first mip of a RomFS icon. The caller frees the RGBA8 pixels.
uint8_t *romfs_icon_rgba(const char *rel, uint32_t *out_w, uint32_t *out_h);
extern "C" void ach_icon_predecode(const StatsAch *a);
void ach_icon_draw(ImDrawList *dl, ImVec2 center, float radius, const StatsAch *a, float alpha = 1.0f);
