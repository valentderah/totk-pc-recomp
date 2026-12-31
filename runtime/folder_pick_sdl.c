// The SDL front end of folder_pick.h: SDL_ShowOpenFolderDialog (the desktop portal, else zenity), started on the window
// thread, which runs SDL's event loop that delivers the portal's answer.
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "folder_pick.h"
#include "host.h"
#include "input_sdl.h"

static SDL_Window *g_cfg_win;

void folder_pick_set_sdl_window(SDL_Window *win) { g_cfg_win = win; }

typedef struct {
    char start[PATH_MAX];                // absolute, or empty: the dialog's own default
    char filter_name[64];
    char filter_ext[64];
    SDL_DialogFileFilter filter;         // must stay alive until the async dialog callback runs
    int pick_file;
    FolderPickDone done;
    void *ctx;
} PickReq;

static void SDLCALL on_pick(void *userdata, const char *const *list, int filter) {
    (void)filter;
    PickReq *r = userdata;
    if (!list) rt_log("folder_pick: the dialog failed (%s)", SDL_GetError());
    r->done(list && list[0] ? list[0] : NULL, r->ctx);
    free(r);
}

static void show(void *arg) {
    PickReq *r = arg;
    SDL_Window *win = gfx_window_sdl();
    if (!win) win = g_cfg_win;
    if (r->pick_file) {
        r->filter.name = r->filter_name[0] ? r->filter_name : "Files";
        r->filter.pattern = r->filter_ext[0] ? r->filter_ext : "*";
        SDL_ShowOpenFileDialog(on_pick, r, win, r->filter_ext[0] ? &r->filter : NULL, r->filter_ext[0] ? 1 : 0,
                               r->start[0] ? r->start : NULL, false);
    } else {
        SDL_ShowOpenFolderDialog(on_pick, r, win, r->start[0] ? r->start : NULL, false);
    }
}

void folder_pick(const char *start, FolderPickDone done, void *ctx) {
    PickReq *r = calloc(1, sizeof *r);
    if (!r) {
        done(NULL, ctx);
        return;
    }
    r->done = done;
    r->ctx = ctx;
    if (start && *start && !realpath(start, r->start)) r->start[0] = 0;
    if (gfx_window_sdl()) gfx_window_sdl_run(show, r);
    else show(r);
}

void file_pick(const char *start, const char *filter_name, const char *filter_ext, FolderPickDone done, void *ctx) {
    PickReq *r = calloc(1, sizeof *r);
    if (!r) {
        done(NULL, ctx);
        return;
    }
    r->pick_file = 1;
    r->done = done;
    r->ctx = ctx;
    if (filter_name) snprintf(r->filter_name, sizeof r->filter_name, "%s", filter_name);
    if (filter_ext) {
        if (filter_ext[0] == '*' && filter_ext[1] == '.') filter_ext += 2;
        snprintf(r->filter_ext, sizeof r->filter_ext, "%s", filter_ext);
    }
    if (start && *start && !realpath(start, r->start)) r->start[0] = 0;
    if (gfx_window_sdl()) gfx_window_sdl_run(show, r);
    else show(r);
}
