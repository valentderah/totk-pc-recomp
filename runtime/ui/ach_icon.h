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
extern "C" void ach_icon_predecode(const StatsAch *a);
void ach_icon_draw(ImDrawList *dl, ImVec2 center, float radius, const StatsAch *a, float alpha = 1.0f);
