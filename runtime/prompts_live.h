// Live button prompts (game 1.4.3, opt-in prompts = live):
// - Text glyphs (scft/External.bfotf): 3 nn::fontll::ScalableFontEngine observers remap U+E040..E068
//   to variant blocks (U+F000 + 0x40 * v) or live keycap glyphs (U+E900 + KEY_*), and ScreenMgr's
//   glyph-cache reset flag (+0x3e) cleanly rebuilds the cache on the game's main thread.
// - HUD R8 textures (Nt_KeyTex*): Vulkan-only upload replacement via prompts_hud.c (no guest RAM writes).
// - Action prompt diamond (DoCommand_00): Layout::Calculate hook via prompts_diamond.c.
#pragma once
#include <stdint.h>

enum {
    PL_VAR_NINTENDO = 0,
    PL_VAR_XBOX = 1,
    PL_VAR_XBOX_LABEL = 2,
    PL_VAR_PS = 3,
    PL_VAR_PS_XBOX = 4,
    PL_VAR_PC = 5,
    PL_VAR_COUNT = 6,
};

// Fast relaxed load; 1 once romfs-patches-live loaded cleanly on 1.4.3.
int prompts_live_active(void);
// Called by romfs.c overlay_init once romfs-patches-live is loaded and kept.
void prompts_live_loaded(void);
// Called once per game-thread input_poll when prompts_live_active().
void prompts_live_poll(void);
// Maps (PROMPTS_* style, PAD_LAYOUT_* layout) to PL_VAR_*.
int prompts_live_variant_for(int style, int pad_layout);
// Current active variant (0..5).
int prompts_live_variant(void);
