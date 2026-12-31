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
    PL_VAR_DECK = 6,          // the Steam Deck's names (L1 R1 L2 R2, View, Menu), face letters by position
    PL_VAR_DECK_LABEL = 7,    // ... face letters by label
    PL_VAR_STEAM = 8,         // the Steam Controller's own set, face letters by position
    PL_VAR_STEAM_LABEL = 9,   // ... face letters by label
    PL_VAR_COUNT = 10,
};

// Fast relaxed load; 1 once romfs-patches-live loaded cleanly on 1.4.3.
int prompts_live_active(void);
// Called by romfs.c overlay_init once romfs-patches-live is loaded and kept; dir: the folder it was loaded from.
void prompts_live_loaded(const char *dir);
// Called once per game-thread input_poll when prompts_live_active().
void prompts_live_poll(void);
// Maps (PROMPTS_* style, PAD_LAYOUT_* layout, PAD_FAMILY_* family of pad_family.h) to PL_VAR_*. The family picks the
// Steam Deck's or the Steam Controller's set under PROMPTS_XBOX; other families follow the style alone.
int prompts_live_variant_for(int style, int pad_layout, int family);
// v, or the variant the live folder's font has in its place (an older setup's font has no Steam Deck or Steam
// Controller blocks: their Xbox counterparts).
int prompts_live_variant_usable(int v);
// The button code point (U+E040..) of pad button pad (PAD_*) in a pad layout, 0 for none; what remap_cp shows.
uint32_t prompts_live_cp_for_pad(int pad, int layout);
// Current active variant (0..PL_VAR_COUNT - 1).
int prompts_live_variant(void);
