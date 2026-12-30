// Sage Covenant overlay (ui/sage_wheel.cpp): the full-screen four-sage wheel drawn with Dear ImGui over the frozen
// native hold-L ability wheel. The read side lives in sage_covenant.h; menu.cpp calls these hooks from the overlay
// frame and Vulkan back end teardown. C-callable so it can sit beside the C runtime.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#include "ui/menu.h"

// Draw the Map-slot badge or expanded sage wheel between ImGui::NewFrame and ImGui::Render.
void sage_wheel_frame(const MenuTarget *t);

// Join any atlas worker and reset loading state. ach_icons_vk_down releases the GPU texture.
void sage_wheel_vk_reset(void);

#ifdef __cplusplus
}
#endif
