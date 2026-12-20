// SDL's subsystem start and quit under one process-wide lock (sdl_init.h).
#include "platform/platform.h"
#include "sdl_init.h"

static PlatMutex lock = PLAT_MUTEX_INIT;

bool sdl_init_subsystem(SDL_InitFlags flags) {
    plat_mutex_lock(&lock);
    bool ok = SDL_InitSubSystem(flags);
    plat_mutex_unlock(&lock);
    return ok;
}

void sdl_quit_subsystem(SDL_InitFlags flags) {
    plat_mutex_lock(&lock);
    SDL_QuitSubSystem(flags);
    plat_mutex_unlock(&lock);
}
