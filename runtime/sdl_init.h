// SDL's subsystem start and quit under one process-wide lock.
#pragma once
#include <SDL3/SDL.h>
#include <stdbool.h>

bool sdl_init_subsystem(SDL_InitFlags flags);
void sdl_quit_subsystem(SDL_InitFlags flags);
