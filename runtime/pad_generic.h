// A best-guess SDL gamepad mapping for a joystick SDL3 has no mapping for (runtime/input.c, scan_pads' fallback).
// No SDL in here: the caller passes the joystick's GUID text and its axis, button and hat counts.
#pragma once
#include <stddef.h>

// rest4 and rest5 value for "the resting value of that axis is not known"
#define PAD_GENERIC_REST_UNKNOWN (-65536)

// The end of the name every mapping from pad_generic_mapping carries
#define PAD_GENERIC_SUFFIX " (generic)"

// Writes the mapping string for SDL_AddGamepadMapping into out (cap bytes): "<guid>,<name> (generic),a:b0,...". The
// buttons follow the usual DirectInput order (south, east, west, north, shoulders, back, start, stick clicks), each
// only when the joystick has that button; leftx and lefty are axes 0 and 1, rightx and righty axes 2 and 3 with four
// axes or more, the triggers axes 4 and 5 with six or more, the d-pad hat 0 when there is one. rest4 and rest5 are
// the resting values of axes 4 and 5 (SDL range -32768 to 32767, or PAD_GENERIC_REST_UNKNOWN) and pick the trigger
// form: at or below -16384 the whole range ("a4"), at or above 16384 the inverted range ("a4~"), otherwise, and when
// unknown, the positive half ("+a4"). Commas in name become spaces (SDL splits the string at them). Returns the
// length, or 0 when an argument is unusable (fewer than 2 axes or 4 buttons, no GUID text) or out is too small.
size_t pad_generic_mapping(char *out, size_t cap, const char *guid, const char *name, int axes, int buttons, int hats,
                           int rest4, int rest5);

// 1 when a gamepad name (SDL_GetGamepadNameForID gives the mapping's name) ends in PAD_GENERIC_SUFFIX, which marks a
// mapping that pad_generic_mapping wrote; 0 otherwise, also for NULL
int pad_generic_named(const char *name);
