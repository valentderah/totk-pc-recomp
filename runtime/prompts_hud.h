// Vulkan-only HUD button texture replacement (Nt_KeyTexA/B/X/Y/L/ZL/LSt_00/01, 108x108 R8_UNORM on 1.4.3).
// Adapted from SavageWindRecomp runtime/nvn/glyphs.c (MIT, Copyright (c) 2026 Revivedx and contributors).
#pragma once
#include <stdint.h>

// Match a deswizzled R8_UNORM level-0 image against TotK's HUD button guide textures.
// Returns 1..8 on match, 0 otherwise.
int prompts_hud_match(uint32_t w, uint32_t h, const uint8_t *lin);
// The image of glyph_id (1..8) for the prompts in effect (style, family, layout, input_map bindings) into dst
// (w * h R8 bytes). 1 when dst holds it; 0 when the game's own image stays (its drawing is the game's glyph of that
// very button, or there is none), dst then undefined. Render thread (vk_texture.c upload_hud_glyph); no file I/O.
int prompts_hud_draw(int glyph_id, uint32_t w, uint32_t h, uint8_t *dst);
// Read <dir>/hud_glyphs.bin (tools/button_icons.py live_hud_glyphs) made for images of side x side; the number of
// variants it holds, 0 when it is missing or unusable (the images are then drawn with SDF shapes and Roboto). Once, from
// prompts_live_loaded on the thread that loads the RomFS overlays, before any upload asks for an image.
int prompts_hud_load(const char *dir, uint32_t side);
