// Live button prompts (game 1.4.3): the action prompt's diamond. The layout DoCommand_00 draws the button the prompt names
// in a diamond with the three other face buttons' letters around it; the live prompts' variant (prompts_live.h) decides
// which letters those are (A B X Y, the swapped ones of the Xbox prompts, the PlayStation shapes, the keyboard's keys) and
// whether the diamond is laid out as a Switch's or as an Xbox pad's, as the fixed prompt folders do
// (tools/make_romfs_patches.py bflyt_xbox_diamond). The game sets the letters once, when it makes the layout, so the
// panes are changed in guest memory: at the entry of nn::ui2d::Layout::Calculate (a `hook` line of
// recomp/patches-v143.txt), on the thread that calculates the layout, where the panes are not being read for that frame.
// Nothing here runs unless prompts_live.c started it (the live folder's prompts-live.bin has the diamond's data).
#pragma once
#include <stdint.h>

#include "prompts_live_file.h"

// prompts_live.c, when live prompts start: the diamond's data of every variant; switches the function-entry hook on
// (FNPROF_DIAMOND). A file without the data (version 1) leaves the diamond alone.
void prompts_diamond_start(const PromptsLiveFile *f);

// prompts_live.c, at each switch: the variant the diamond shows from the next calculation of the layout on. Any thread.
void prompts_diamond_want(int variant);

// main.c fnprof_hit: the entry of a hooked function of the game, x0 its first argument.
void prompts_diamond_fn_hit(uint64_t addr, uint64_t x0);
