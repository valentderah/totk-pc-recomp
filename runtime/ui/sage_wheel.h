// Sage Covenant overlay (ui/sage_wheel.cpp): the full-screen four-sage wheel drawn with Dear ImGui over the frozen
// native hold-L ability wheel. The read side lives in sage_covenant.h; menu.cpp calls these hooks from the overlay
// frame, the Vulkan back end teardown and the font atlas builder. C-callable so it can sit beside the C runtime.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#include "ui/menu.h"

// Draw the Map-slot badge or expanded sage wheel between ImGui::NewFrame and ImGui::Render.
void sage_wheel_frame(const MenuTarget *t);

// Drops the atlas texture's descriptor set and its Vulkan objects. Call this before ImGui_ImplVulkan_Shutdown (in
// vk_down) so the descriptor set is freed while the backend's pool still exists. The next sage frame reloads the
// atlas from disk. Safe when the screen never ran.
void sage_wheel_vk_reset(void);

// Visits the Chinese strings the screen draws that the menu catalog does not hold, so fonts_up can add their glyphs
// to the merged system CJK fonts. cb has the same shape as the ui_text_visit callback.
void sage_wheel_add_font_glyphs(void (*add)(void *ctx, const char *text), void *ctx);

#ifdef __cplusplus
}
#endif
