// prompts = auto without game data: the production input_map.c mapping from the controller kind to the prompts and
// their folder, and the production input.c pad_kind_of (extracted by prompts_auto_check.py) over SDL's gamepad types.
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <SDL3/SDL_gamepad.h>
#include "cfg.h"
#include "host.h"
#include "input_map.h"
#include "pad_kind_of.h"

void rt_log(const char *fmt, ...) { (void)fmt; }
const char *cfg_get(const char *name) { (void)name; return NULL; }
double cfg_double(const char *name) { (void)name; return 0; }

static int checks;
#define CHECK(cond) do { checks++; if (!(cond)) { printf("FAIL line %d: %s\n", __LINE__, #cond); return 1; } } while (0)
#define FOLDER(kind, layout) input_prompts_folder(input_prompts_for_pad(kind), layout)
#define IS(folder, name) ((folder) && !strcmp(folder, name))

int main(void) {
    // the settings value
    CHECK(input_prompts_pick("auto", "nintendo") == PROMPTS_AUTO && input_prompts_pick("AUTO", NULL) == PROMPTS_AUTO);
    CHECK(input_prompts_pick("nintendo", "auto") == PROMPTS_NINTENDO && input_prompts_pick("", "auto") == PROMPTS_NINTENDO);
    CHECK(!input_prompts_folder(PROMPTS_AUTO, "xbox") && !input_prompts_folder(PROMPTS_AUTO, NULL));
    // the live folder is auto's on 1.4.3 (romfs.c overlay_init), no value of its own: "live" is an unknown value
    CHECK(input_prompts_pick("live", "nintendo") == PROMPTS_NINTENDO && input_prompts_pick("LIVE", NULL) == PROMPTS_NINTENDO);
    CHECK(!strcmp(input_prompts_folder(PROMPTS_LIVE, "xbox"), "romfs-patches-live") &&
          !strcmp(input_prompts_folder(PROMPTS_LIVE, NULL), "romfs-patches-live"));

    // the controller kind to the prompts
    CHECK(input_prompts_for_pad(PAD_KIND_PLAYSTATION) == PROMPTS_PLAYSTATION);
    CHECK(input_prompts_for_pad(PAD_KIND_XBOX) == PROMPTS_XBOX);
    CHECK(input_prompts_for_pad(PAD_KIND_NINTENDO) == PROMPTS_NINTENDO);
    CHECK(input_prompts_for_pad(PAD_KIND_OTHER) == PROMPTS_XBOX);
    CHECK(input_prompts_for_pad(PAD_KIND_NONE) == PROMPTS_PC);
    CHECK(input_prompts_for_pad(PAD_KIND_DISABLED) == PROMPTS_NINTENDO);
    CHECK(input_prompts_for_pad(-1) == PROMPTS_XBOX && input_prompts_for_pad(99) == PROMPTS_XBOX);
    for (int kind = PAD_KIND_NONE; kind <= PAD_KIND_OTHER; kind++) CHECK(input_prompts_for_pad(kind) != PROMPTS_AUTO);

    // ... and to the folder the game loads, for each pad layout
    CHECK(IS(FOLDER(PAD_KIND_PLAYSTATION, "auto"), "romfs-patches-playstation-xbox"));
    CHECK(IS(FOLDER(PAD_KIND_PLAYSTATION, "nintendo"), "romfs-patches-playstation"));
    CHECK(IS(FOLDER(PAD_KIND_XBOX, "auto"), "romfs-patches-xbox-label"));
    CHECK(IS(FOLDER(PAD_KIND_XBOX, "nintendo"), "romfs-patches-xbox"));
    CHECK(IS(FOLDER(PAD_KIND_OTHER, "xbox"), "romfs-patches-xbox-label"));
    CHECK(IS(FOLDER(PAD_KIND_NONE, "auto"), "romfs-patches-pc") && IS(FOLDER(PAD_KIND_NONE, "nintendo"), "romfs-patches-pc"));
    CHECK(!FOLDER(PAD_KIND_NINTENDO, "auto") && !FOLDER(PAD_KIND_DISABLED, "xbox"));

    // SDL's gamepad types to the kind (input.c pad_kind_of)
    CHECK(pad_kind_of(SDL_GAMEPAD_TYPE_PS3) == PAD_KIND_PLAYSTATION);
    CHECK(pad_kind_of(SDL_GAMEPAD_TYPE_PS4) == PAD_KIND_PLAYSTATION);
    CHECK(pad_kind_of(SDL_GAMEPAD_TYPE_PS5) == PAD_KIND_PLAYSTATION);
    CHECK(pad_kind_of(SDL_GAMEPAD_TYPE_XBOX360) == PAD_KIND_XBOX);
    CHECK(pad_kind_of(SDL_GAMEPAD_TYPE_XBOXONE) == PAD_KIND_XBOX);
    CHECK(pad_kind_of(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO) == PAD_KIND_NINTENDO);
    CHECK(pad_kind_of(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT) == PAD_KIND_NINTENDO);
    CHECK(pad_kind_of(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT) == PAD_KIND_NINTENDO);
    CHECK(pad_kind_of(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR) == PAD_KIND_NINTENDO);
    CHECK(pad_kind_of(SDL_GAMEPAD_TYPE_STANDARD) == PAD_KIND_OTHER);
    CHECK(pad_kind_of(SDL_GAMEPAD_TYPE_UNKNOWN) == PAD_KIND_OTHER);
    CHECK(pad_kind_of(SDL_GAMEPAD_TYPE_STEAM) == PAD_KIND_OTHER);
    CHECK(pad_kind_of(SDL_GAMEPAD_TYPE_GAMECUBE) == PAD_KIND_OTHER);
    CHECK(pad_kind_of((SDL_GamepadType)999) == PAD_KIND_OTHER);
    // the whole chain: a DualSense gives PlayStation prompts, a Pro Controller the game's own
    CHECK(input_prompts_for_pad(pad_kind_of(SDL_GAMEPAD_TYPE_PS5)) == PROMPTS_PLAYSTATION);
    CHECK(input_prompts_for_pad(pad_kind_of(SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO)) == PROMPTS_NINTENDO);
    CHECK(input_prompts_for_pad(pad_kind_of(SDL_GAMEPAD_TYPE_STANDARD)) == PROMPTS_XBOX);
    printf("PASS prompts = auto: %d checks\n", checks);
    return 0;
}
