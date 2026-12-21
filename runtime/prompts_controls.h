// Live button prompts (game 1.4.3): the Controls page (pause menu, System, Basic Controls) and the Special Controls
// tips show the device in use, after PR #1641 (dx09271, runtime/ov_controls.c), without writing the game's archive or
// its textures. The pictures go through the Vulkan upload (vk_texture.c upload_controls), the callout lines through
// the panes of the open screen (the Layout::Calculate hook prompts_diamond.c uses), and the keyboard picture is made
// on a worker thread. Data: controls.bin of the live folder (tools/controls_page.py; format in prompts_controls.c).
#pragma once
#include <stdint.h>

// Texture ids for vk_texture.c's glyph_id (prompts_hud.c uses 1..8)
enum { PC_TEX_PICTURE = 9, PC_TEX_SHADOW = 10 };

// Reads <dir>/controls.bin (the thread that loads the RomFS overlays; nowhere else does file I/O) and starts the
// worker. 1 when the Controls page follows the device from now on.
int prompts_controls_load(const char *dir);
// 1 when controls.bin is loaded (any thread)
int prompts_controls_active(void);
// The upload's match (render thread): PC_TEX_PICTURE or PC_TEX_SHADOW when the first bytes of the size bytes of
// storage are one of controls.bin's pictures or shadows (any set: the RomFS start choice may be one), else 0
int prompts_controls_match(const void *storage, uint64_t size);
// Lays the storage of texture id for the set shown now over out (size bytes, already a copy of the game's storage) and
// gives the generation it belongs to. 1 when out changed; 0 when the game's own bytes stay. Render thread: a copy
// under a short lock, no drawing, no file I/O.
int prompts_controls_storage(int id, uint8_t *out, uint64_t size, uint32_t *gen);
// The generation of the pictures shown now (non-zero); vk_texture.c uploads a matched texture again when it changes.
uint32_t prompts_controls_generation(void);
// Layout::Calculate of layout x0 (prompts_diamond_fn_hit, game threads): the Controls page's lines and the open
// Special Controls tip's callouts follow the set shown.
void prompts_controls_layout_hit(uint64_t x0);
