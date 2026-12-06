// The touchpad of a DualSense or DualShock 4 as a mouse in the game's menus and on the Purah Pad's map (input.c
// touchpad_poll). Pure helpers, no SDL: the finger's motion between two polls and its conversion to whole counts.
#pragma once
#include <stdint.h>

// How far a finger moves the pointer. A finger sample is 0..1 across the pad (x from the left, y from the top).
// TOUCHPAD_MENU_SWIPE: a swipe across the pad's width moves the menus' pointer this part of the window's width (and a
// swipe down its height the same part of the window's height).
#define TOUCHPAD_MENU_SWIPE 0.6f
// TOUCHPAD_MAP_COUNTS: the raw mouse counts of a swipe across the pad's width on the map, at mouse_sens 1 (input.c
// feeds them where the mouse's counts go, so mouse_sens scales them as it scales the mouse). 2000 counts are 6.35 cm of
// an 800 dpi mouse, about the width of a DualSense's pad, so the finger and a mouse move the map's cursor alike.
// TOUCHPAD_ASPECT: the pad's width over its height (the DualSense's 1920 x 1080; TOUCHPAD_ASPECT_DS4, the DualShock 4's
// 1920 x 942, input.c touchpad_poll picks by SDL's gamepad type), so a swipe down moves the map's cursor as far as the
// same distance across.
// TOUCHPAD_USE: how far a finger moves, summed in pad widths since the pad was last used, before it counts as the mouse
// in use (input_kbm_last): a thumb resting on the pad jitters by less.
#define TOUCHPAD_MAP_COUNTS 2000.0f
#define TOUCHPAD_ASPECT (16.0f / 9.0f)
#define TOUCHPAD_ASPECT_DS4 (1920.0f / 942.0f)
#define TOUCHPAD_USE 0.015f

typedef struct { int down; float x, y; } TouchFinger;

// The finger's motion since the previous sample, in pad fractions, and *prev becomes now. A finger that was not down
// at the previous sample (a new touch) or is not now (a lift) gives 0: a touch never jumps the pointer to where it
// lands, as on a laptop's touchpad.
void touchpad_delta(TouchFinger *prev, const TouchFinger *now, float d[2]);

// delta (pad fractions, one axis) at per_pad counts a pad's width, as whole counts: *rem keeps the fraction of a count
// for the next call, so a slow finger still moves the cursor.
int32_t touchpad_counts(float *rem, float delta, float per_pad);

// Adds the finger's motion d (pad fractions, from touchpad_delta; a swipe down counts as its height over aspect pad
// widths) to *sum, the distance travelled since the pad was last used; 1 once it is TOUCHPAD_USE or more. The caller
// zeroes *sum when the pad is used or the finger lifts, so a resting thumb's jitter never adds up to mouse use.
int touchpad_moved(float *sum, const float d[2], float aspect);

// The touchpad click's latch, called each poll with the button's state. A press that goes down where it acts (acts) and
// has no binding (bound) is the left mouse button, and any other press keeps its binding; each stays so until released,
// whatever acts and bound do meanwhile. *held and *left are the caller's state; returns *left (1: take the click out
// of the pad's buttons, it is the mouse's).
int touchpad_click(int *held, int *left, int pressed, int acts, int bound);
