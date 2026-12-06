// Live button prompts (game 1.4.3, every prompts value): the game's button glyphs and the button
// guide's images switch between six prompt variants while it runs: prompts = auto follows the input the player uses
// (runtime/input.c input_prompts_active), the other values pin their variant for the pad layout in effect
// (prompts_live_file.h prompts_live_variant_for). The overlay folder romfs-patches-live[-<w>x<h>] holds every variant's
// glyphs (button font, U+F000 + 0x40 * variant + (code - U+E040)) and prompts-live.bin the guide's images
// (prompts_live_file.h); this module sends the glyph requests to the variant's block, rewrites the images in guest
// memory and makes the game's font manager drop its glyph cache. On when romfs.c overlay_init loaded the live folder
// (the folder, its side file and the game's glyph calls are all there; prompts = nintendo shows variant 0, the game's own); off otherwise
// (one branch per call). live_prompts = 0 (TOTK_LIVE_PROMPTS) keeps it off: the folder is never asked for, so nothing here
// records an image, remaps a glyph request or sets the diamond's hook.
#pragma once
#include <stddef.h>
#include <stdint.h>

// romfs.c overlay_init, before it loads the live folder dir: whether live prompts can run with it (the game is 1.4.3,
// prompts-live.bin is there and valid, main imports the nn::fontll glyph calls). ROMFS_PROMPTS_OK (0) when they can;
// else ROMFS_PROMPTS_FAILED for a missing or damaged side file (run the setup again) or ROMFS_PROMPTS_LIVE for any other
// reason, and why holds it in words (cap bytes).
int prompts_live_prepare(const char *dir, char *why, size_t cap);

// romfs.c: 1 when dir (a live folder) holds a prompts-live.bin that parses and passes its checks. A folder without one
// counts as missing, so the setup's generator makes it again.
int prompts_live_folder_ok(const char *dir);

// romfs.c overlay_init, once the live folder is in use for good (loaded, and the mods check kept it): the guide's images
// are recorded from now on, as the game loads them, which is before the first pad read.
void prompts_live_loaded(void);

// Once per pad read on the game thread (input.c input_poll): follows what the prompts setting calls for (the style the
// player's input calls for under auto, input_prompts_active; the pinned style otherwise, with the pad layout in effect)
// or the forced variant, and switches when it changed. prompts = nintendo, set while live runs, shows variant 0.
void prompts_live_poll(void);

// Forces variant v (0..5) from now on, as the input script's PROMPTS line and TOTK_PROMPTS_LIVE_FORCE do (a test's way to
// pin a style under TOTK_INPUT=none). Any thread.
void prompts_live_force(int v);

// vk_texture.c upload: a texture of the given format and shape is about to be read from guest memory at addr. The ones
// that hold one of the side file's guide images are remembered and rewritten at each switch.
void prompts_live_texture_seen(int nvn_format, uint32_t width, uint32_t height, uint32_t levels, uint64_t addr,
                               uint64_t size);
