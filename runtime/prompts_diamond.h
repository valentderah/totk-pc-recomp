// Live button prompts (game 1.4.3): action prompt diamond (DoCommand_00) via nn::ui2d::Layout::Calculate hook.
// Adapted from PR #1716 (IamSwan), with live input_map KBM labels.
#pragma once
#include <stdint.h>

void prompts_diamond_start(void);
void prompts_diamond_want(int variant);
void prompts_diamond_fn_hit(uint64_t addr, uint64_t x0);
