// Vulkan-only HUD button texture replacement (Nt_KeyTexA/B/X/Y/L/ZL/LSt_00/01, 108x108 R8_UNORM on 1.4.3).
// Adapted from SavageWindRecomp runtime/nvn/glyphs.c (MIT, Copyright (c) 2026 Revivedx and contributors).
#pragma once
#include <stdint.h>

// Match a deswizzled R8_UNORM level-0 image against TotK's HUD button guide textures.
// Returns 1..8 on match, 0 otherwise.
int prompts_hud_match(uint32_t w, uint32_t h, const uint8_t *lin);
// Render the active style (and live input_map bindings) for glyph_id (1..8) into dst (w * h R8 bytes).
void prompts_hud_draw(int glyph_id, uint32_t w, uint32_t h, uint8_t *dst);
