// SDL's subsystem start and quit under one process-wide lock. Any thread.
#pragma once
#include <SDL3/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

// SDL_InitSubSystem(flags) with every other caller of this function excluded: SDL 3.4 changes its subsystem reference
// counts (and makes the first SDL_Init's shared state) without a lock, and input (a gamepad look at boot and its
// start, input.c input_pad_kind_now and start), the window thread (gfx_window_sdl.c) and the audio mixer
// (audio_mixer.c) start theirs on different threads. Every start of an SDL subsystem in the runtime goes through here.
// Holds no other lock of ours: call it with none held that a thread inside SDL's init could wait for (input.c holds
// only input's own, which nothing in here takes).
bool sdl_init_subsystem(SDL_InitFlags flags);

// SDL_QuitSubSystem(flags) under the same lock, for the same reasons. Every quit of an SDL subsystem in the runtime goes
// through here. Quit on the thread that started it where SDL ties state to the thread (on Windows the HIDAPI
// device-change window of the gamepad subsystem, SDL_hidapi.c): input.c input_pad_kind_now starts and quits within one
// call.
void sdl_quit_subsystem(SDL_InitFlags flags);

#ifdef __cplusplus
}
#endif
