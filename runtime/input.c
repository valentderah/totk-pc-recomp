// Host input for nn::hid (runtime/ov_input.c): an SDL3 gamepad (no SDL window needed), the keyboard and the mouse,
// merged into Switch npad button bits and stick axes. Button order follows libnx HidNpadButton (ISC). The key and pad
// bindings are the tables in input_map.c (totk.ini overrides them). The keyboard and the mouse come from the window
// system's back end (input_wsys.h: input_win.c with Win32, input_sdl.c with SDL), which also owns the cursor capture.
// Keys and their map: docs/controls.md.
// The gamepad also rumbles (input_rumble) and, when it has a gyro and an accelerometer, feeds the six-axis sensor from a
// thread of its own (input_motion_start).
//
// Every SDL gamepad call runs on the gamepad thread (pad_main) or under sdl_lock, never on a thread that waits for it:
// SDL_UpdateGamepads runs SDL's device detection, and a controller that connects or drops makes it open the device and
// talk to it (a Switch Pro Controller's handshake, HID enumeration) for hundreds of milliseconds, under SDL's joystick
// lock, which every other SDL gamepad call takes too. The game polls nn::hid on its own threads every frame, so it
// reads the state the gamepad thread last published (pad_now) under `lock`, which nothing holds across an SDL call. The
// rumble writes run on their own thread (rumble_main).
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "input_wsys.h"
#include "nvn_api.h"
#include "ui/menu.h"
#include "vk.h"
#include "platform/platform.h"
#include "gameplay_tweaks.h"
#if defined(_WIN32) || defined(__linux__)
#include "renhdrum_recomp_bridge.h"
#endif
#include "prompts_live.h"
#include "pad_family.h"
#include "prompts_switch.h"
#include "sdl_init.h"

enum { STICK_MAX = 32767, STICK_DIR = 16384, TRIGGER_ON = 16384, RESCAN_MS = 1000 };

static PlatMutex lock = PLAT_MUTEX_INIT;
// The gamepad's SDL objects and every SDL gamepad call (pad, motion_extra, pad_hidden, next_scan, next_motion_scan,
// sensor_pad, sensor_ok, pad_rumble). Taken before `lock`, never while holding it: a thread that holds `lock` never waits
// for SDL.
static PlatMutex sdl_lock = PLAT_MUTEX_INIT;
// 0 not started, 3 SDL starting on the gamepad thread (keyboard only until it is up), 1 running, 2 keyboard only (SDL
// failed), -1 disabled. Written under `lock` (and sdl_lock from 3 on).
static int state;
static volatile int32_t g_block, g_menu;   // text entry / host menu: 0 off, 1 open, 2 waiting for release
// The device the player used last (input_kbm_last): 1 keyboard and mouse, 0 the gamepad. A pad counts once a button is
// down or a stick is past half way (a drifting stick never switches), the mouse once it moved MOUSE_USED raw counts
// within one poll (a slow deliberate move does; a desk bump does not), the keyboard with any key or mouse button.
enum { PAD_USED = 16384, MOUSE_USED = 6 };
static volatile int32_t g_kbm_last = 1;
int input_kbm_last(void) { return __atomic_load_n(&g_kbm_last, __ATOMIC_RELAXED); }
int input_gameplay_active(void) { return !g_menu && !g_block && ikb_foreground() && ikb_captured(); }
static SDL_Gamepad *pad;
static uint64_t next_scan;
static volatile int32_t rumble_ready;   // the open gamepad has rumble motors (what input_rumble returns)
static void rumble_cancel(void);
static int pad_rumble;               // the open gamepad has rumble motors
static volatile int32_t pad_labels[4];  // ... and the labels of its south, east, west, north buttons (PAD_LABEL_*), any thread
static int pad_east_a;               // ... and labels its east face button A (Nintendo layout under TOTK_PAD_LAYOUT=auto)
static int pad_layout = -1;          // PAD_LAYOUT_* in effect for the open gamepad, -1 to pick again; live (cfg_version)
static unsigned pad_layout_seen;
static volatile int32_t pad_layout_shown = -1;   // pad_layout for the menu (any thread), -1 without a gamepad
// Live prompt switching (prompts_switch.h, PR #1716) + multi-pad / Steam Input family tracking (PR #1641).
static volatile int32_t pad_family_now;   // PAD_FAMILY_* (pad_family.h) of the open gamepad, any thread
static PromptsSwitch psw = {.style = PROMPTS_NINTENDO, .want = -1};
static int psw_inited;
static volatile int32_t g_prompts_style = PROMPTS_NINTENDO;
static volatile int32_t g_prompts_forced = -1;
static volatile int32_t g_prompts_forced_family = -1;   // PAD_FAMILY_* the live prompts keep (TOTK_PROMPTS_LIVE_FORCE)
static volatile int32_t g_prompts_family = PAD_FAMILY_XBOX;   // the family prompts_publish last published
static volatile uint32_t g_prompts_gen = 1;
static volatile int32_t g_psw_blocked;
static unsigned binds_gen;
static uint64_t next_family_check;
static uint16_t family_v, family_p;
static SDL_GamepadType family_t;
static char family_name[128];

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || !cap) return;
    snprintf(dst, cap, "%s", src ? src : "");
}

static int pad_kind_of(SDL_GamepadType type) {
    if (type == SDL_GAMEPAD_TYPE_PS3 || type == SDL_GAMEPAD_TYPE_PS4 || type == SDL_GAMEPAD_TYPE_PS5)
        return PAD_KIND_PLAYSTATION;
    if (type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO || type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT ||
        type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT || type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR)
        return PAD_KIND_NINTENDO;
    if (type == SDL_GAMEPAD_TYPE_XBOX360 || type == SDL_GAMEPAD_TYPE_XBOXONE)
        return PAD_KIND_XBOX;
    return PAD_KIND_OTHER;
}

// The table is in pad_family.h (tests/pad_family_check.py): the Steam Deck's controls and the handhelds that present
// theirs as a Deck, the Steam Controllers, PlayStation and Nintendo pads by type, everything else Xbox.
static const char *pad_family_name(int f) {
    return f == PAD_FAMILY_DECK ? "Steam Deck" : f == PAD_FAMILY_STEAM ? "Steam Controller"
           : f == PAD_FAMILY_PLAYSTATION ? "PlayStation" : f == PAD_FAMILY_NINTENDO ? "Nintendo"
           : f == PAD_FAMILY_XBOX ? "Xbox" : "none";
}

static int pad_family_of(int type, unsigned vendor, unsigned product, const char *name) {
    return pad_family_for(pad_kind_of((SDL_GamepadType)type), vendor, product, name);
}

static int pad_prompt_style_now(void) {
    int f = __atomic_load_n(&pad_family_now, __ATOMIC_RELAXED);
    if (f == PAD_FAMILY_PLAYSTATION) return PROMPTS_PLAYSTATION;
    if (f == PAD_FAMILY_NINTENDO) return PROMPTS_NINTENDO;
    return PROMPTS_XBOX;
}

static uint32_t prompts_fnv_u32(uint32_t h, uint32_t v) {
    for (int i = 0; i < 4; i++) h = (h ^ ((v >> (i * 8)) & 0xffu)) * 16777619u;
    return h;
}

// Under lock: update active style and generation hash (never 0) from psw, pad_layout and input_map.
static void prompts_publish(int layout) {
    int forced = __atomic_load_n(&g_prompts_forced, __ATOMIC_RELAXED);
    int style = forced >= 0 ? forced : psw.style;
    if (layout < 0) layout = PAD_LAYOUT_XBOX;
    // The Steam Deck and the Steam Controller show the Xbox style's face letters with their own names for the rest
    // (prompts_live.c prompts_live_variant_for); the family is part of the generation, so a change between them and an
    // Xbox pad redraws the prompts though the style stays.
    int ff = __atomic_load_n(&g_prompts_forced_family, __ATOMIC_RELAXED);
    int family = ff >= 0 ? ff : __atomic_load_n(&pad_family_now, __ATOMIC_RELAXED);
    if (family == PAD_FAMILY_NONE) family = PAD_FAMILY_XBOX;
    __atomic_store_n(&g_prompts_style, style, __ATOMIC_RELAXED);
    __atomic_store_n(&g_prompts_family, family, __ATOMIC_RELAXED);
    uint32_t h = 2166136261u;
    h = prompts_fnv_u32(h, (uint32_t)style);
    if (style != PROMPTS_PC) h = prompts_fnv_u32(h, (uint32_t)family);
    h = prompts_fnv_u32(h, (uint32_t)layout);
    h = prompts_fnv_u32(h, binds_gen);
    if (style == PROMPTS_PC) {
        for (int i = 0; i < input_map.nkeys; i++) {
            h = prompts_fnv_u32(h, (uint32_t)input_map.keys[i].key);
            h = prompts_fnv_u32(h, (uint32_t)input_map.keys[i].action);
        }
    } else {
        for (int i = 0; i < input_map.npads[layout]; i++) {
            h = prompts_fnv_u32(h, (uint32_t)input_map.pads[layout][i].pad);
            h = prompts_fnv_u32(h, (uint32_t)input_map.pads[layout][i].action);
        }
    }
    if (!h) h = 1;
    __atomic_store_n(&g_prompts_gen, h, __ATOMIC_RELEASE);
}

int input_prompts_active_style(void) { return __atomic_load_n(&g_prompts_style, __ATOMIC_RELAXED); }
int input_prompts_pad_family(void) { return __atomic_load_n(&g_prompts_family, __ATOMIC_RELAXED); }
int input_prompts_pad_layout(void) {
    int l = __atomic_load_n(&pad_layout_shown, __ATOMIC_RELAXED);
    return l >= 0 ? l : input_pad_layout_pick(cfg_value("TOTK_PAD_LAYOUT"), 0);
}
uint32_t input_prompts_generation(void) { return __atomic_load_n(&g_prompts_gen, __ATOMIC_ACQUIRE); }
void input_prompts_force_style(int style, int family) {
    __atomic_store_n(&g_prompts_forced, style, __ATOMIC_RELAXED);
    __atomic_store_n(&g_prompts_forced_family, family, __ATOMIC_RELAXED);
    plat_mutex_lock(&lock);
    prompts_publish(pad_layout >= 0 ? pad_layout : input_pad_layout_pick(cfg_value("TOTK_PAD_LAYOUT"), 0));
    plat_mutex_unlock(&lock);
}
// Steam Input: a game Steam starts gets SDL_GAMECONTROLLER_IGNORE_DEVICES, the vendor/product pairs of the controllers
// Steam reads itself, and sees Steam's virtual gamepad in their place. That pad has no motion sensors, so a Steam
// Controller, a Steam Deck or a DualSense under Steam Input gives no gyro. steam_reveal keeps the list here and clears
// the hint: the buttons and sticks still come from the virtual pad (scan_pads skips the listed devices, so Steam's
// remapping holds and nothing is read twice), and only the sensors come from the real controller (motion_source).
static uint16_t (*steam_hidden)[2];   // vendor, product
static int steam_hidden_n;
static SDL_Gamepad *motion_extra;    // the hidden controller opened for its sensors only, NULL none
static int pad_hidden;               // the open gamepad is a controller Steam hid (scan_pads' fallback)
static uint64_t next_motion_scan;
static SDL_JoystickID sensor_pad;    // the gamepad whose sensors the motion thread set up, 0 none
static int sensor_ok;                // ... and it has both sensors, enabled
static int motion_want;              // the game started the six-axis sensor (or the menu calibrates): the gamepad thread
                                     // reads the sensors; under lock
static char calib_pad_name[128];     // the controller the bias belongs to; empty when there is none

// SDL buttons of the gamepad inputs (input_map.h PAD_*), by position; PAD_ZL and PAD_ZR are the triggers (axes).
static const SDL_GamepadButton pad_sdl[PAD_COUNT] = {
    [PAD_SOUTH] = SDL_GAMEPAD_BUTTON_SOUTH, [PAD_EAST] = SDL_GAMEPAD_BUTTON_EAST, [PAD_WEST] = SDL_GAMEPAD_BUTTON_WEST,
    [PAD_NORTH] = SDL_GAMEPAD_BUTTON_NORTH, [PAD_LSTICK] = SDL_GAMEPAD_BUTTON_LEFT_STICK,
    [PAD_RSTICK] = SDL_GAMEPAD_BUTTON_RIGHT_STICK, [PAD_L] = SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
    [PAD_R] = SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, [PAD_START] = SDL_GAMEPAD_BUTTON_START, [PAD_BACK] = SDL_GAMEPAD_BUTTON_BACK,
    [PAD_DPAD_LEFT] = SDL_GAMEPAD_BUTTON_DPAD_LEFT, [PAD_DPAD_UP] = SDL_GAMEPAD_BUTTON_DPAD_UP,
    [PAD_DPAD_RIGHT] = SDL_GAMEPAD_BUTTON_DPAD_RIGHT, [PAD_DPAD_DOWN] = SDL_GAMEPAD_BUTTON_DPAD_DOWN,
    [PAD_LPADDLE1] = SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, [PAD_RPADDLE1] = SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,
    [PAD_LPADDLE2] = SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, [PAD_RPADDLE2] = SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2,
    [PAD_TOUCHPAD] = SDL_GAMEPAD_BUTTON_TOUCHPAD,
};

// The open gamepad as the gamepad thread last read it (pad_sample): inputs by position (pd[PAD_*] != 0 held),
// [PAD_GUIDE] the Home / Guide button (no Switch button), and every axis. Under lock.
#define PAD_GUIDE PAD_COUNT
typedef struct { uint8_t pd[PAD_COUNT + 1]; int16_t axis[SDL_GAMEPAD_AXIS_COUNT]; } PadState;
static PadState pad_now;
static int pad_now_on;               // a gamepad is open and connected; under lock
static int pad_pause;                // Windows with pad_background = 0 (sdl_start); gamepad thread only

// TOTK_INPUT_SCRIPT=<file>: lines "<frame> <button> [hold]", "<frame> LSTICK|RSTICK <x> <y> [hold]", "<frame> MOUSE
// <dx> <dy>" or "<frame> WHEEL <notches>" (+ away from the player), ORed into the real input.
// <frame> and its hold are 60 Hz ticks of game time since the first present (frame_step_ticks: presents at 60 fps), so
// the title menus get the presses at the same game time at any frame limit. A line "@<ms> ..." is timed instead: <ms>
// and its hold are milliseconds of the world clock (frame_step_world_us, game time since the loaded save's first
// frame), so it lands at the same game time at any frame rate and load length. A timed event shorter than a frame is
// applied once. In a script with timed lines (a recording) the untimed ones belong before the world clock: they stop
// when it starts, as the load ends at another tick in each run.
// at, hold: ticks, or microseconds of the world clock when timed.
typedef struct { uint64_t at, hold; int bit, stick, timed; int32_t x, y; int logged; char text[48]; } ScriptEv;
static const struct { const char *name; int bit; } script_buttons[] = {
    {"A", B_A}, {"B", B_B}, {"X", B_X}, {"Y", B_Y}, {"LCLICK", B_STICK_L}, {"RCLICK", B_STICK_R}, {"L", B_L}, {"R", B_R},
    {"ZL", B_ZL}, {"ZR", B_ZR}, {"PLUS", B_PLUS}, {"MINUS", B_MINUS}, {"LEFT", B_LEFT}, {"UP", B_UP}, {"RIGHT", B_RIGHT}, {"DOWN", B_DOWN},
};
static ScriptEv *script_ev;
static int script_n, script_state;   // 0 not loaded, 1 loaded
static int script_mixed;             // untimed events end where the world clock starts
static const char world_marker[] = "# TOTK_INPUT_RECORD world clock started";
static int32_t script_mouse[2];      // one-shot raw counts, consumed by the camera hook; under lock
static int32_t script_wheel;         // one-shot wheel notches, taken with the real ones (wheel_stick); under lock

// Round ticks or world milliseconds before converting. UINT64_MAX itself rounds to 2^64 as a double.
static int script_time(double value, double unit, uint64_t *out) {
    double rounded = value * unit + 0.5;
    if (!(rounded >= 0 && rounded < 0x1p64)) return 0;
    *out = (uint64_t)rounded;
    return 1;
}

// Parse in a wider type before narrowing. A long is only 32 bits on Windows.
static int script_int(char **cursor, int32_t *out) {
    char *end;
    long long value = strtoll(*cursor, &end, 10);
    if (end == *cursor || value < INT32_MIN || value > INT32_MAX) return 0;
    *cursor = end;
    *out = (int32_t)value;
    return 1;
}

static void script_load(void) {
    script_state = 1;
    const char *path = cfg_get("TOTK_INPUT_SCRIPT");
    if (!path || !*path) return;
    FILE *f = fopen(path, "r");
    if (!f) { rt_log("input: cannot open TOTK_INPUT_SCRIPT %s", path); return; }
    char line[256];
    int cap = 0, ln = 0;
    while (fgets(line, sizeof line, f)) {
        ln++;
        // Editors may save the script as UTF-8 with a BOM; it is not part of the first event's time.
        if (ln == 1 && !strncmp(line, "\xef\xbb\xbf", 3)) memmove(line, line + 3, strlen(line + 3) + 1);
        // A recording may have no timed input at all. Still stop its menu inputs on a faster load.
        if (strcspn(line, "\r\n") == sizeof world_marker - 1 && !strncmp(line, world_marker, sizeof world_marker - 1))
            script_mixed = 1;
        char *h = strchr(line, '#');
        if (h) *h = 0;
        char name[32];
        double at;
        int off = 0, timed = line[0] == '@';
        if (sscanf(line + timed, "%lf %31s%n", &at, name, &off) < 2 || at < 0) continue;
        off += timed;
        double unit = timed ? 1000.0 : 1.0;   // ms to us, or presents
        ScriptEv e = {.hold = timed ? 66667 : 4, .bit = -1, .timed = timed};
        if (!script_time(at, unit, &e.at)) {
            rt_log("input: script line %d: invalid event time", ln);
            continue;
        }
        char *args = line + off;
        double c = 0;
        if (!strcmp(name, "QUICKSAVE") || !strcmp(name, "QUICKLOAD")) {
            e.stick = name[5] == 'S' ? 5 : 6, e.hold = 1;   // once, as quicksave's keys
            snprintf(e.text, sizeof e.text, "%s", name);
        } else if (!strcmp(name, "WHEEL")) {
            if (!script_int(&args, &e.x)) { rt_log("input: script line %d: WHEEL needs notches", ln); continue; }
            e.stick = 4, e.hold = 1;   // one turn, never held
            snprintf(e.text, sizeof e.text, "WHEEL %d", e.x);
        } else if (!strcmp(name, "MOUSE") || !strcmp(name, "LSTICK") || !strcmp(name, "RSTICK")) {
            e.stick = name[0] == 'M' ? 3 : name[0] == 'L' ? 1 : 2;
            if (!script_int(&args, &e.x) || !script_int(&args, &e.y) ||
                (e.stick != 3 && (e.x < -STICK_MAX || e.x > STICK_MAX || e.y < -STICK_MAX || e.y > STICK_MAX))) {
                rt_log("input: script line %d: invalid %s coordinates", ln, name);
                continue;
            }
            sscanf(args, "%lf", &c);
            if (e.stick == 3) e.hold = 1;   // a displacement, never a held speed
            snprintf(e.text, sizeof e.text, "%s %d %d", name, e.x, e.y);
        } else {
            for (size_t i = 0; i < sizeof script_buttons / sizeof *script_buttons; i++)
                if (!strcmp(name, script_buttons[i].name)) e.bit = script_buttons[i].bit;
            if (e.bit < 0) { rt_log("input: script line %d: unknown button %s", ln, name); continue; }
            sscanf(args, "%lf", &c);
            snprintf(e.text, sizeof e.text, "%s", name);
        }
        if (!isfinite(c) || (c > 0 && !script_time(c, unit, &e.hold)) || e.hold > UINT64_MAX - e.at) {
            rt_log("input: script line %d: invalid event duration", ln);
            continue;
        }
        if (script_n == cap) {
            cap = cap ? cap * 2 : 32;
            script_ev = realloc(script_ev, (size_t)cap * sizeof *script_ev);
            if (!script_ev) { script_n = 0; fclose(f); return; }
        }
        script_ev[script_n++] = e;
        script_mixed |= timed;
    }
    fclose(f);
    rt_log("input: script %s, %d events", path, script_n);
}

// Under lock: the Switch buttons the input script pressed in the last poll, apart from the keys' and the gamepad's, so
// a gamepad combo can count a scripted press as the gamepad's without counting the keys bound to the same buttons
static uint64_t script_seen;

static void script_apply(uint64_t *b, int32_t sl[2], int32_t sr[2]) {
    if (!script_state) script_load();
    if (!script_n) return;
    uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), tick = frame_step_ticks();
    int64_t w = frame_step_world_us();
    for (int i = 0; i < script_n; i++) {
        ScriptEv *e = &script_ev[i];
        if (e->timed ? w < 0 : script_mixed && w >= 0) continue;
        uint64_t now = e->timed ? (uint64_t)w : tick;
        // A one-shot (MOUSE, WHEEL) goes in at the first poll at or after its time: a poll that skips a tick (the
        // game below 60 fps) would otherwise lose it
        if (e->stick >= 3 ? e->logged || now < e->at
                          : now < e->at || (now >= e->at + e->hold && (e->logged || !e->timed))) continue;
        if (!e->logged) {
            e->logged = 1;
            if (e->timed) rt_log("input: script frame %llu at %.1f ms: %s", (unsigned long long)fr, w / 1000.0, e->text);
            else rt_log("input: script frame %llu tick %llu: %s", (unsigned long long)fr, (unsigned long long)tick, e->text);
        }
        if (e->stick >= 5) quicksave_request(e->stick == 6);
        else if (e->stick == 4) script_wheel += e->x;
        else if (e->stick == 3) {
            int64_t x = (int64_t)script_mouse[0] + e->x, y = (int64_t)script_mouse[1] + e->y;
            script_mouse[0] = (int32_t)(x < INT32_MIN ? INT32_MIN : x > INT32_MAX ? INT32_MAX : x);
            script_mouse[1] = (int32_t)(y < INT32_MIN ? INT32_MIN : y > INT32_MAX ? INT32_MAX : y);
        } else if (e->stick) { int32_t *s = e->stick == 1 ? sl : sr; s[0] = e->x; s[1] = e->y; }
        else *b |= 1ull << e->bit;
    }
}

// TOTK_INPUT_RECORD=<file>: writes the merged input as TOTK_INPUT_SCRIPT lines, one per button press and per stick
// segment, so a played session replays as a script. A stick segment ends on a reversal or an axis change above REC_STICK_STEP.
// An event that begins on the world clock is written timed ("@<ms>", hold in ms), one before it in ticks
// (frame_step_ticks). When the world clock starts, menu holds are closed and only what is still down continues
// as a timed event. The marker line makes a replay stop those menu holds there even when nothing continues.
enum { REC_STICK_STEP = 2048 };
static FILE *rec;
static int rec_state;                // 0 not opened, 1 recording, -1 off
static uint64_t rec_down[16];        // tick + 1 at which each button went down, 0 while up
static int64_t rec_down_w[16];       // the world clock then, -1 before it started
static uint64_t rec_stick_from[2];   // tick + 1 at which the current non-zero stick segment began
static int64_t rec_stick_w[2];
static int32_t rec_stick[2][2];
static int64_t rec_last_w = -1;      // the world clock at the previous apply

// "<tick> <what> <hold>" or "@<ms> <what> <hold ms>": from tick from and world clock from_w to now.
static void rec_line(uint64_t from, int64_t from_w, uint64_t fr, int64_t w, const char *what) {
    if (from_w >= 0 && w >= from_w)
        fprintf(rec, "@%.1f %s %.1f\n", from_w / 1000.0, what, (w > from_w ? w - from_w : 1000) / 1000.0);
    else
        fprintf(rec, "%llu %s %llu\n", (unsigned long long)from, what, (unsigned long long)(fr > from ? fr - from : 1));
}

static void rec_close_stick(int s, uint64_t fr, int64_t w) {
    if (!rec_stick_from[s]) return;
    char what[48];
    snprintf(what, sizeof what, "%s %d %d", s ? "RSTICK" : "LSTICK", rec_stick[s][0], rec_stick[s][1]);
    rec_line(rec_stick_from[s] - 1, rec_stick_w[s], fr, w, what);
    rec_stick_from[s] = 0;
}

static void rec_flush_all(void) {
    if (rec_state != 1) return;
    uint64_t fr = frame_step_ticks() + 1;
    int64_t w = frame_step_world_us();
    for (int i = 0; i < 16; i++)
        if (rec_down[i]) { rec_line(rec_down[i] - 1, rec_down_w[i], fr, w, script_buttons[i].name); rec_down[i] = 0; }
    rec_close_stick(0, fr, w);
    rec_close_stick(1, fr, w);
    fflush(rec);
}

// Normal shutdown uses plat_exit, which bypasses atexit. Close under the poll lock so late input cannot add tails.
void input_record_save(void) {
    plat_mutex_lock(&lock);
    rec_flush_all();
    if (rec) fclose(rec), rec = NULL;
    rec_state = -1;
    plat_mutex_unlock(&lock);
}

static void rec_apply(uint64_t b, const int32_t sl[2], const int32_t sr[2]) {
    if (!rec_state) {
        const char *path = cfg_get("TOTK_INPUT_RECORD");   // no default: not recording when unset
        rec = path && *path ? fopen(path, "w") : NULL;
        rec_state = rec ? 1 : -1;
        if (path && *path && !rec) rt_log("input: cannot open TOTK_INPUT_RECORD %s", path);
        if (rec) { fprintf(rec, "# Recorded input (TOTK_INPUT_RECORD); frame = 60 Hz ticks of game time, @ms = world clock.\n"); atexit(input_record_save);
                   rt_log("input: recording to %s", path); }
    }
    if (rec_state != 1) return;
    uint64_t fr = frame_step_ticks();
    int64_t w = frame_step_world_us();
    int wrote = 0;
    if (w >= 0 && rec_last_w < 0) {
        // End menu holds here. Let the ordinary poll below start only what is still down, using
        // the current axes. Reopening the old state first would replay a release as a 1 ms tap.
        fprintf(rec, "%s\n", world_marker);
        for (int i = 0; i < 16; i++)
            if (rec_down[i]) {
                rec_line(rec_down[i] - 1, -1, fr, -1, script_buttons[i].name);
                rec_down[i] = 0;
            }
        for (int s = 0; s < 2; s++) {
            rec_close_stick(s, fr, -1);
            rec_stick[s][0] = rec_stick[s][1] = 0;
        }
        wrote = 1;
    }
    rec_last_w = w;
    for (int i = 0; i < 16; i++) {
        int bit = script_buttons[i].bit, down = (b >> bit & 1) != 0;
        if (down && !rec_down[i]) rec_down[i] = fr + 1, rec_down_w[i] = w;
        else if (!down && rec_down[i]) {
            rec_line(rec_down[i] - 1, rec_down_w[i], fr, w, script_buttons[i].name);
            rec_down[i] = 0;
            wrote = 1;
        }
    }
    const int32_t *st[2] = {sl, sr};
    for (int s = 0; s < 2; s++) {
        int moved = abs(st[s][0] - rec_stick[s][0]) > REC_STICK_STEP || abs(st[s][1] - rec_stick[s][1]) > REC_STICK_STEP ||
                    ((st[s][0] || st[s][1]) != (rec_stick[s][0] || rec_stick[s][1]));
        // Near center an entire reversal can fit inside the step. Compare directions so a small
        // wobble across one axis during a held turn still coalesces.
        int64_t dot = (int64_t)st[s][0] * rec_stick[s][0] + (int64_t)st[s][1] * rec_stick[s][1];
        if (!moved && dot >= 0) continue;
        if (rec_stick_from[s]) { rec_close_stick(s, fr, w); wrote = 1; }
        rec_stick[s][0] = st[s][0]; rec_stick[s][1] = st[s][1];
        if (st[s][0] || st[s][1]) rec_stick_from[s] = fr + 1, rec_stick_w[s] = w;
    }
    if (wrote) fflush(rec);
}

void input_direct_mouse_sample(int enabled, int32_t *dx, int32_t *dy) {
    plat_mutex_lock(&lock);
    // the moving free camera takes the mouse (freecam_gate)
    enabled = enabled && !g_block && !g_menu && freecam_state() != FREECAM_MOVE;
    *dx = script_mouse[0]; *dy = script_mouse[1];
    script_mouse[0] = script_mouse[1] = 0;
    if (!enabled) { *dx = *dy = 0; }
    else if (ikb_captured() && ikb_foreground() && input_cursor_allowed()) {
        int32_t x, y;
        ikb_mouse_take(&x, &y);
        int64_t sx = (int64_t)*dx + x, sy = (int64_t)*dy + y;
        *dx = (int32_t)(sx < INT32_MIN ? INT32_MIN : sx > INT32_MAX ? INT32_MAX : sx);
        *dy = (int32_t)(sy < INT32_MIN ? INT32_MIN : sy > INT32_MAX ? INT32_MAX : sy);
    }
    if (enabled && (*dx || *dy) && rec_state == 1) {
        char what[80];
        snprintf(what, sizeof what, "MOUSE %d %d", *dx, *dy);
        int64_t w = frame_step_world_us();
        uint64_t tick = frame_step_ticks();
        rec_line(tick, w, tick + 1, w, what);
        fflush(rec);
    }
    plat_mutex_unlock(&lock);
}

// A turn of the real wheel as a WHEEL line of the recording (one-shot, as a MOUSE line). Under lock.
static void rec_wheel(int32_t notches) {
    if (rec_state != 1) return;
    char what[32];
    snprintf(what, sizeof what, "WHEEL %d", notches);
    int64_t w = frame_step_world_us();
    uint64_t tick = frame_step_ticks();
    rec_line(tick, w, tick + 1, w, what);
    fflush(rec);
}

static float mouse_sens = -1;              // TOTK_MOUSE_SENS, 0 = mouse camera off; live (cfg_version)
static unsigned mouse_sens_seen;

static float mouse_sens_get(void) {
    unsigned ver = cfg_version();
    if (mouse_sens >= 0 && ver == mouse_sens_seen) return mouse_sens;
    mouse_sens_seen = ver;
    double v = cfg_double("TOTK_MOUSE_SENS");
    mouse_sens = (float)(v < 0 ? 0 : v > 10 ? 10 : v);
    return mouse_sens;
}

static int mouse_strip_vertical;           // TOTK_MOUSE_STRIP_VERTICAL; live (cfg_version)
static unsigned mouse_strip_vertical_seen = ~0u;

static int mouse_strip_vertical_get(void) {
    unsigned ver = cfg_version();
    if (ver == mouse_strip_vertical_seen) return mouse_strip_vertical;
    mouse_strip_vertical_seen = ver;
    mouse_strip_vertical = cfg_bool("TOTK_MOUSE_STRIP_VERTICAL");
    return mouse_strip_vertical;
}


// ---- walk key: the keyboard's stick samples scaled down while a key is held (TOTK_WALK_KEY, TOTK_WALK_SCALE)
// A keyboard key is all or nothing, so every keyboard-driven stick sample is +/-32767 and the game only ever sees a
// full tilt. Holding this key scales those two samples, which gives the half tilt a gamepad gets from its analog range,
// so the keyboard can walk as well as run. yuzu and eden do the same with their modifier and modifier_scale settings.
// Only the keyboard is scaled: the gamepad's axes and the mouse camera sample their own values.
static int walk_key = KEY_NONE;        // TOTK_WALK_KEY as a KEY_*, KEY_NONE = off; live (cfg_version)
static float walk_scale = 0.51f;       // TOTK_WALK_SCALE, 0.2 to 0.9; live (cfg_version)
static InputZlToggle zl_toggle;
static int toggle_zl;
static unsigned keyboard_options_seen = ~0u;

// The ini takes the key names the Controls tab writes; a hand-written line may spell them in any case.
static int name_matches(const char *name, const char *key) {
    for (; *name && *key; name++, key++) {
        unsigned char a = (unsigned char)*name, b = (unsigned char)*key;
        if (a >= 'A' && a <= 'Z') a = (unsigned char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (unsigned char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    return *name == *key;
}

static void keyboard_options_get(void) {
    unsigned ver = cfg_version();
    if (ver == keyboard_options_seen) return;
    keyboard_options_seen = ver;
    toggle_zl = cfg_bool("TOTK_TOGGLE_ZL");
    zl_toggle.latched = 0;   // a live remap must not leave a button held
    const char *name = cfg_value("TOTK_WALK_KEY");   // "none" (the default) turns the key off
    int key = KEY_NONE;
    if (*name && !name_matches(name, "none")) {
        for (int k = KEY_A; k < KEY_COUNT && key == KEY_NONE; k++)
            if (input_key_name(k) && name_matches(name, input_key_name(k))) key = k;
        if (key == KEY_NONE) rt_log("input: walk_key: unknown key '%s', the keyboard sticks keep their full tilt", name);
    }
    // 0.51 rather than 0.5: a keyboard sample is 32767, and 32767 * 0.5 = 16383 falls one short of stick_bits'
    // STICK_DIR (16384), which would leave the game's stick-direction bits clear while the walk key is held. The value
    // in the settings table carries that default; this code only rejects what the table's range does not allow.
    const char *sv = cfg_value("TOTK_WALK_SCALE");
    char *end;
    double d = strtod(sv, &end);
    double s = end == sv || *end || !(d >= 0.2 && d <= 0.9) ? strtod(cfg_meta("TOTK_WALK_SCALE")->def, NULL) : d;
    if (key != walk_key || (float)s != walk_scale) {
        walk_key = key;
        walk_scale = (float)s;
        rt_log("input: walk key %s, keyboard sticks at %.0f%% of their tilt (mouse and gamepad unchanged)",
               key != KEY_NONE ? input_key_name(key) : "off", s * 100);
    }
}

static int mouse_selector;
int input_direct_mouse_selector_active(void) { return __atomic_load_n(&mouse_selector, __ATOMIC_RELAXED) != 0; }

// A script's MOUSE line within the last 100 ms (under `lock`): mouse_camera then makes a stick of it
static uint64_t script_mouse_at;
static int input_script_mouse_recent(void) {
    uint64_t now = plat_now_ns();
    if (script_mouse[0] || script_mouse[1]) script_mouse_at = now;
    return script_mouse_at && now - script_mouse_at < 100000000ull;
}

// Selector 1 is a radial wheel, 2..4 are distinct horizontal quick lists; only a wheel retains a virtual cursor.
// Under `lock`.
static int mouse_shortcut(uint64_t b, int *kind) {
    int wheel = (b & (1ull << B_L)) != 0;
    int strip = b & (1ull << B_UP) ? 2 : b & (1ull << B_LEFT) ? 3 : b & (1ull << B_RIGHT) ? 4 : 0;
    if (!wheel && !strip) return 0;
    if (*kind == -2) *kind = menu_cursor_shortcut_kind();
    if (*kind < 0) return wheel ? 1 : strip;   // menu cursor disabled: rely on the buttons alone
    return *kind == SHORTCUT_WHEEL ? wheel : *kind == SHORTCUT_STRIP ? strip : 0;
}

static void mouse_camera(int32_t out[2], int selector) {
    static uint64_t frame = ~0ull, t0;
    static int32_t held[2];
    static int was_selector, was_vertical;
    static float cursor[2];
    static InputMouseRow row;
    uint64_t now = plat_now_ns();
    int32_t dx, dy;
    if (!input_direct_mouse_enabled() || !ikb_captured()) selector = 0;
    __atomic_store_n(&mouse_selector, selector, __ATOMIC_RELAXED);
    if (selector) {
        int vertical = selector >= 2 && mouse_strip_vertical_get();
        if (was_selector != selector) cursor[0] = cursor[1] = 0, row = (InputMouseRow){0};
        else if (was_vertical != vertical) row = (InputMouseRow){0};
        was_selector = selector;
        was_vertical = vertical;
        ikb_mouse_take(&dx, &dy);
        if (selector == 1) input_direct_mouse_radial(dx, dy, mouse_sens_get(), cursor, out);
        else input_direct_mouse_row(dx, vertical ? dy : 0, mouse_sens_get(), now, &row, out);
        held[0] = held[1] = 0; frame = ~0ull;
        return;
    }
    if (was_selector) {
        was_selector = 0; was_vertical = 0; cursor[0] = cursor[1] = 0; row = (InputMouseRow){0};
        ikb_mouse_take(&dx, &dy);   // release the wheel without sending its last movement to the camera
        held[0] = held[1] = out[0] = out[1] = 0; frame = ~0ull;
        return;
    }
    if (input_direct_mouse_active()) {
        held[0] = held[1] = out[0] = out[1] = 0;
        frame = ~0ull;
        return;   // the camera update takes the raw counts itself, once, outside the HID stick path
    }
    // A script's MOUSE lines move the stick as the mouse does, captured or not (in direct mode the camera hook takes
    // them, input_direct_mouse_sample): for 100 ms after one the stick is the mouse's, as while captured
    int scripted = input_script_mouse_recent();
    if (!ikb_captured() && !scripted) {
        ikb_mouse_take(&dx, &dy);
        held[0] = held[1] = 0;
        frame = ~0ull;
    } else {
        uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        double age = frame == ~0ull ? 0 : (double)(now - t0) / 1e9;
        if (fr != frame) {
            double dt = age < 0.004 ? 0.004 : age > 0.1 ? 0.1 : age;
            ikb_mouse_take(&dx, &dy);
            if (!ikb_captured()) dx = dy = 0;
            dx += script_mouse[0], dy += script_mouse[1];
            script_mouse[0] = script_mouse[1] = 0;
            input_mouse_stick(dx, dy, dt, mouse_sens_get(), held);
            frame = fr;
            t0 = now;
        } else if (age > 0.1) {
            held[0] = held[1] = 0;   // frames stopped: do not hold a deflection
        }
    }
    double k = cam_speed_applied(), x = held[0] / k, y = held[1] / k, len = sqrt(x * x + y * y);
    if (len > STICK_MAX) x *= STICK_MAX / len, y *= STICK_MAX / len;
    out[0] = (int32_t)lround(x);
    out[1] = (int32_t)lround(y);
}

static float stick_dead[2] = {-1, -1};     // input_pad_deadzone of the left and right stick; live (cfg_version)
static unsigned stick_dead_seen;

static float stick_dead_get(int s) {
    unsigned ver = cfg_version();
    if (stick_dead[0] < 0 || ver != stick_dead_seen) {
        stick_dead_seen = ver;
        stick_dead[0] = input_pad_deadzone(0);
        stick_dead[1] = input_pad_deadzone(1);
    }
    return stick_dead[s];
}

// One gamepad stick through the dead zone; SDL's Y grows downwards, the Switch's upwards. Under lock.
static void stick(SDL_GamepadAxis ax, SDL_GamepadAxis ay, float dead, int32_t out[2]) {
    input_pad_stick(pad_now.axis[ax], -(int32_t)pad_now.axis[ay], dead, out);
}

// Before SDL_Init: keep the controllers Steam hid (steam_hidden) and let SDL open them. The list is
// "0xVVVV/0xPPPP,..." (SDL's own format). With motion off (TOTK_MOTION=0 at start) Steam's list stays in force.
static void steam_reveal(void) {
    const char *e = getenv("SDL_GAMECONTROLLER_IGNORE_DEVICES");
    if (!e || !*e || !cfg_bool("TOTK_MOTION")) return;
    // Clearing SDL's hint exposes the whole list. Keep every pair for the lifetime of the gamepad thread,
    // or leave the hint intact so Steam still owns the buttons if allocation fails.
    if (steam_hidden) return;
    size_t count = 1;
    for (const char *s = e; *s; s++)
        if (*s == ',') count++;
    steam_hidden = calloc(count, sizeof *steam_hidden);
    if (!steam_hidden) return;
    for (const char *s = e; *s;) {
        unsigned v, p;
        int used = 0;
        if (sscanf(s, " %x/%x%n", &v, &p, &used) == 2 && used > 0) {
            steam_hidden[steam_hidden_n][0] = (uint16_t)v;
            steam_hidden[steam_hidden_n][1] = (uint16_t)p;
            steam_hidden_n++;
            s += used;
        }
        const char *c = strchr(s, ',');
        if (!c) break;
        s = c + 1;
    }
    if (!steam_hidden_n) {
        free(steam_hidden);
        steam_hidden = NULL;
        return;
    }
    // The environment outranks a hint of normal priority, so this one overrides it
    SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES, "", SDL_HINT_OVERRIDE);
    rt_log("input: Steam Input hides %d controller type(s); buttons stay on Steam's virtual gamepad, motion is read "
           "from the controller itself", steam_hidden_n);
}

// The ids the device itself reports. SDL_GetGamepadVendorForID and ...ProductForID give a Steam virtual pad the ids of
// the controller behind it, which would make it look like a controller Steam hid; the GUID keeps the device's own.
static void raw_ids(SDL_JoystickID id, uint16_t *v, uint16_t *p) {
    SDL_GetJoystickGUIDInfo(SDL_GetGamepadGUIDForID(id), v, p, NULL, NULL);
}

static int steam_hidden_id(SDL_JoystickID id) {
    uint16_t v, p;
    raw_ids(id, &v, &p);
    for (int i = 0; i < steam_hidden_n; i++)
        if (steam_hidden[i][0] == v && steam_hidden[i][1] == p) return 1;
    return 0;
}


// Steam's virtual gamepad: Valve's vendor id with product 0x11ff in the device's own ids (raw_ids; SDL's
// SDL_IsJoystickSteamVirtualGamepad is not public)
static int steam_virtual(SDL_Gamepad *g) {
    uint16_t v, p;
    raw_ids(SDL_GetGamepadID(g), &v, &p);
    return v == 0x28de && p == 0x11ff;
}

static int has_motion(SDL_Gamepad *g) {
    return SDL_GamepadHasSensor(g, SDL_SENSOR_GYRO) && SDL_GamepadHasSensor(g, SDL_SENSOR_ACCEL);
}

// A gamepad Steam did not hide is connected (Steam's virtual pad, or another controller).
static int unhidden_pad_present(void) {
    int n = 0, found = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int i = 0; ids && i < n && !found; i++) found = !steam_hidden_id(ids[i]);
    SDL_free(ids);
    return found;
}

#if defined(_WIN32) || defined(__linux__)
void hos_log(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    rt_log("%s", buf);
}

int64_t hos_now_ns(void) {
    return (int64_t)plat_now_ns();
}

int hos_sdl_init(uint32_t subsystems) {
    return SDL_InitSubSystem(subsystems) ? 1 : 0;
}
#endif

static int is_steam_virtual_pad(SDL_Gamepad *p) {
    if (!p) return 0;
    if (SDL_GetGamepadSteamHandle(p) != 0) return 1;
    return SDL_GetGamepadVendor(p) == 0x28DE && SDL_GetGamepadProduct(p) == 0x11FF;
}

// Under sdl_lock: release current open pad metadata and labels.
static void pad_release(void) {
    plat_xchg32(&rumble_ready, 0);
    rumble_cancel();
#if defined(_WIN32) || defined(__linux__)
    if (pad) rh_detach(pad);
#endif
    sensor_pad = 0; sensor_ok = 0;
    motion_bias_reset(motion_global());
    plat_mutex_lock(&lock);
    calib_pad_name[0] = 0;
    plat_mutex_unlock(&lock);
    plat_xchg32(&pad_layout_shown, -1);
    for (int i = 0; i < 4; i++) plat_xchg32(&pad_labels[i], PAD_LABEL_NONE);
    plat_xchg32(&pad_family_now, PAD_FAMILY_NONE);
}

// Under sdl_lock: the labels of the open pad's south, east, west and north buttons (pad_labels, the Controls tab's
// names for them). SDL answers them from the type the pad reports, which Steam's virtual pad changes with the
// controller behind it, so pad_family_watch reads them again too.
static void pad_labels_read(void) {
    for (int i = 0; i < 4; i++) {
        SDL_GamepadButtonLabel lb = SDL_GetGamepadButtonLabel(pad, pad_sdl[PAD_SOUTH + i]);
        plat_xchg32(&pad_labels[i], lb == SDL_GAMEPAD_BUTTON_LABEL_A          ? PAD_LABEL_A
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_B        ? PAD_LABEL_B
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_X        ? PAD_LABEL_X
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_Y        ? PAD_LABEL_Y
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_CROSS    ? PAD_LABEL_CROSS
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_CIRCLE   ? PAD_LABEL_CIRCLE
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_SQUARE   ? PAD_LABEL_SQUARE
                                            : lb == SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE ? PAD_LABEL_TRIANGLE
                                                                                      : PAD_LABEL_NONE);
    }
}

// Under sdl_lock: read identity, labels, family and capabilities of `pad`.
static void pad_adopt(void) {
    pad_hidden = steam_hidden_n && steam_hidden_id(SDL_GetGamepadID(pad));
    pad_rumble = SDL_GetBooleanProperty(SDL_GetGamepadProperties(pad), SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
    plat_xchg32(&rumble_ready, pad_rumble);
    int east_a = SDL_GetGamepadButtonLabel(pad, SDL_GAMEPAD_BUTTON_EAST) == SDL_GAMEPAD_BUTTON_LABEL_A;
    plat_mutex_lock(&lock);
    pad_east_a = east_a;
    pad_layout = -1;
    plat_mutex_unlock(&lock);
    pad_labels_read();
#if defined(_WIN32) || defined(__linux__)
    if (!is_steam_virtual_pad(pad) && !rh_is_active(pad)) rh_attach(pad);
#endif
    family_v = SDL_GetGamepadVendor(pad);
    family_p = SDL_GetGamepadProduct(pad);
    family_t = SDL_GetGamepadType(pad);
    copy_str(family_name, sizeof family_name, SDL_GetGamepadName(pad));
    int f = pad_family_of((int)family_t, family_v, family_p, family_name);
    plat_xchg32(&pad_family_now, f);
    next_family_check = plat_now_ns() + 250000000ull;
    int motion = SDL_GamepadHasSensor(pad, SDL_SENSOR_GYRO) && SDL_GamepadHasSensor(pad, SDL_SENSOR_ACCEL);
    uint16_t rv, rp;
    raw_ids(SDL_GetGamepadID(pad), &rv, &rp);
    rt_log("input: gamepad \"%s\" %04x:%04x%s (%s, %s, east button %s, %s prompts)", SDL_GetGamepadName(pad), rv, rp,
           steam_virtual(pad) ? " Steam Input" : "", pad_rumble ? "rumble" : "no rumble",
           motion ? "gyro and accelerometer" : "no motion sensors", east_a ? "labelled A" : "not labelled A", pad_family_name(f));
}

// Re-poll Steam Input virtual pad identity every 250 ms (PR #1641).
static void pad_family_watch(void) {
    if (!pad || !SDL_GamepadConnected(pad)) return;
    uint64_t now = plat_now_ns();
    if (now < next_family_check) return;
    next_family_check = now + 250000000ull;
    uint16_t v = SDL_GetGamepadVendor(pad), p = SDL_GetGamepadProduct(pad);
    SDL_GamepadType t = SDL_GetGamepadType(pad);
    const char *name = SDL_GetGamepadName(pad);
    if (v == family_v && p == family_p && t == family_t && !strcmp(family_name, name ? name : "")) return;
    family_v = v; family_p = p; family_t = t;
    copy_str(family_name, sizeof family_name, name);
    int f = pad_family_of((int)t, v, p, family_name);
    int was = plat_xchg32(&pad_family_now, f);
    int east_a = SDL_GetGamepadButtonLabel(pad, SDL_GAMEPAD_BUTTON_EAST) == SDL_GAMEPAD_BUTTON_LABEL_A;
    plat_mutex_lock(&lock);
    pad_east_a = east_a;
    pad_layout = -1;
    plat_mutex_unlock(&lock);
    pad_labels_read();
    // Each change is logged, for a report of prompts that stay on another controller
    rt_log("input: the gamepad in use reports \"%s\" %04x:%04x, SDL type %d, %s prompts%s (east button %s)", family_name,
           v, p, (int)t, pad_family_name(f), f != was ? ", they change" : "", east_a ? "labelled A" : "not labelled A");
}

// Keep up to 8 connected pads open and switch active `pad` on button/axis press (PR #1641).
#define OTHER_PADS 8
static SDL_Gamepad *other_pads[OTHER_PADS];
static uint8_t other_pad_held[OTHER_PADS];
static int n_other_pads;
static uint64_t next_other_scan;

static void remove_other_pad(int i) {
    other_pads[i] = other_pads[--n_other_pads];
    other_pad_held[i] = other_pad_held[n_other_pads];
}

static int pad_pressed(SDL_Gamepad *g) {
    for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; b++)
        if (b != SDL_GAMEPAD_BUTTON_GUIDE && SDL_GetGamepadButton(g, (SDL_GamepadButton)b)) return 1;
    for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT; a++) {
        int v = SDL_GetGamepadAxis(g, (SDL_GamepadAxis)a);
        if (v > 24000 || v < -24000) return 1;
    }
    return 0;
}

static void other_pads_check(void) {
    if (pad_hidden) return;
    uint64_t now = plat_now_ns();
    if (now >= next_other_scan) {
        next_other_scan = now + 1000000000ull;
        for (int i = 0; i < n_other_pads;) {
            if (!SDL_GamepadConnected(other_pads[i])) {
                SDL_CloseGamepad(other_pads[i]);
                remove_other_pad(i);
            } else i++;
        }
        int n = 0;
        SDL_JoystickID *ids = SDL_GetGamepads(&n);
        for (int i = 0; ids && i < n && n_other_pads < OTHER_PADS; i++) {
            if (steam_hidden_id(ids[i]) || (pad && SDL_GetGamepadID(pad) == ids[i])) continue;
            int open = 0;
            for (int k = 0; k < n_other_pads && !open; k++) open = SDL_GetGamepadID(other_pads[k]) == ids[i];
            if (open || (motion_extra && SDL_GetGamepadID(motion_extra) == ids[i])) continue;
            SDL_Gamepad *g = SDL_OpenGamepad(ids[i]);
            if (g) {
                other_pad_held[n_other_pads] = (uint8_t)pad_pressed(g);
                other_pads[n_other_pads++] = g;
            }
        }
        SDL_free(ids);
    }
    int active_pressed = pad && SDL_GamepadConnected(pad) && pad_pressed(pad);
    for (int i = 0; i < n_other_pads; i++) {
        SDL_Gamepad *g = other_pads[i];
        int pressed = SDL_GamepadConnected(g) && pad_pressed(g);
        int edge = pressed && !other_pad_held[i];
        other_pad_held[i] = (uint8_t)pressed;
        if (!edge || active_pressed) continue;
        if (pad && SDL_GamepadConnected(pad)) {
            pad_release();
            other_pads[i] = pad;
            other_pad_held[i] = 0;   // active_pressed was 0: allow immediate switch back on next press
        } else {
            if (pad) { pad_release(); SDL_CloseGamepad(pad); }
            remove_other_pad(i);
        }
        pad = g;
        pad_adopt();
        break;
    }
}

// Bounded boot probe for PROMPTS_AUTO before the gamepad thread starts (PR #1716).
static int pad_kind_probe(char *name, size_t cap) {
    if (!sdl_init_subsystem(SDL_INIT_GAMEPAD)) return PAD_KIND_NONE;
    uint64_t end = plat_now_ns() + 400000000ull;
    int kind = PAD_KIND_NONE;
    for (;;) {
        SDL_UpdateGamepads();
        int n = 0;
        SDL_JoystickID *ids = SDL_GetGamepads(&n);
        if (ids && n > 0) {
            SDL_JoystickID id = ids[0];
            for (int i = 0; i < n; i++)
                if (!steam_hidden_id(ids[i])) { id = ids[i]; break; }
            kind = pad_kind_of(SDL_GetGamepadTypeForID(id));
            copy_str(name, cap, SDL_GetGamepadNameForID(id));
            SDL_free(ids);
            break;
        }
        SDL_free(ids);
        if (plat_now_ns() >= end) break;
        plat_wait_ns(10000000ull);
    }
#ifdef _WIN32
    sdl_quit_subsystem(SDL_INIT_GAMEPAD);
#endif
    return kind;
}

int input_pad_kind_now(char *name, size_t cap) {
    if (name && cap) name[0] = 0;
    plat_mutex_lock(&lock);
    int st = state;
    plat_mutex_unlock(&lock);
    if (st < 0) return PAD_KIND_DISABLED;
    if (st == 0) return pad_kind_probe(name, cap);
    int kind = PAD_KIND_NONE;
    plat_mutex_lock(&sdl_lock);
    if (pad && SDL_GamepadConnected(pad)) {
        kind = pad_kind_of(SDL_GetGamepadType(pad));
        copy_str(name, cap, SDL_GetGamepadName(pad));
    }
    plat_mutex_unlock(&sdl_lock);
    return kind;
}

// Open the first gamepad when none is open or the open one went away; logs once per change. A controller Steam hid
// (steam_hidden) is taken only when no other gamepad is there, e.g. while Steam's virtual pad is not up yet, and gives
// way to the virtual pad once it is (pad_physical looks again every RESCAN_MS while pad_hidden): otherwise Steam's
// remapping would be lost for the session. The hidden controller then stays open for its sensors (motion_extra), so
// its bias and orientation go on. Under sdl_lock.
static void scan_pads(void) {
    if (pad && SDL_GamepadConnected(pad)) {
        if (!pad_hidden || !unhidden_pad_present()) return;
        rt_log("input: Steam Input's virtual gamepad is up: buttons move to it from \"%s\"", SDL_GetGamepadName(pad));
#if defined(_WIN32) || defined(__linux__)
        rh_detach(pad);
#endif
        if (!motion_extra && has_motion(pad)) motion_extra = pad;
        else SDL_CloseGamepad(pad);
        pad = NULL;
        pad_hidden = 0;
        pad_release();
    }
    if (pad) {
        pad_release();
        SDL_CloseGamepad(pad); pad = NULL;
        rt_log("input: gamepad disconnected");
    }
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int pass = 0; pass < 2 && !pad; pass++)
        for (int i = 0; ids && i < n && !pad; i++)
            if (steam_hidden_id(ids[i]) == pass) {
                // The controller motion_source holds for its sensors serves as the pad too: one open handle
                if (motion_extra && SDL_GetGamepadID(motion_extra) == ids[i]) { pad = motion_extra; motion_extra = NULL; }
                // A rescan after disconnect can select a gamepad already open for handoff.
                // Transfer its handle so it cannot also occupy a standby slot.
                for (int j = 0; j < n_other_pads && !pad; j++) {
                    if (SDL_GetGamepadID(other_pads[j]) != ids[i]) continue;
                    pad = other_pads[j];
                    remove_other_pad(j);
                }
                if (!pad) pad = SDL_OpenGamepad(ids[i]);
            }
    SDL_free(ids);
    if (!pad) return;
    pad_adopt();
}

// Under lock: the layout of the open gamepad, picked again when a setting or the gamepad changed; logs each change.
static int pad_layout_get(void) {
    unsigned ver = cfg_version();
    if (pad_layout >= 0 && ver == pad_layout_seen) return pad_layout;
    pad_layout_seen = ver;
    int was = pad_layout;
    const char *set = cfg_value("TOTK_PAD_LAYOUT");
    pad_layout = input_pad_layout_pick(set, pad_east_a);
    if (pad_layout != was)
        rt_log("input: gamepad layout %s (pad_layout = %s)", pad_layout == PAD_LAYOUT_XBOX ? "xbox" : "nintendo", set);
    plat_xchg32(&pad_layout_shown, pad_layout);
    return pad_layout;
}

// The parser's bounded prefix of each TOTK_BIND_* value last applied; the tables are built again when one changes
// (the menu's remapping rows write them while the game runs). Under lock.
static unsigned binds_seen = ~0u;
static int binds_ready;
static char binds_applied[ACTION_COUNT][INPUT_BINDING_TEXT_MAX];

// Keep the text buffer off the unchanged configuration's polling stack.
static __attribute__((noinline)) void binds_refresh_changed(void) {
    char now[INPUT_BINDING_TEXT_MAX];
    int changed = !binds_ready;
    for (int a = 0; a < ACTION_COUNT; a++) {
        char var[32];
        snprintf(var, sizeof var, "TOTK_BIND_%s", input_action_name(a));
        const char *s = cfg_get(var);
        snprintf(now, sizeof now, "%s", s ? s : "");
        if (strcmp(now, binds_applied[a])) {
            memcpy(binds_applied[a], now, strlen(now) + 1);
            changed = 1;
        }
    }
    if (!changed) return;
    binds_ready = 1;
    binds_gen++;
    input_map_configure();
}

static void binds_refresh(void) {
    unsigned v = cfg_version();
    if (binds_ready && v == binds_seen) return;
    binds_seen = v;
    binds_refresh_changed();
}

// TOTK_TEST_PAD=<lx>,<ly>,<rx>,<ry> (test runs): an SDL virtual gamepad whose sticks rest at these raw SDL axis values
// (-32768..32767, down is +y), attached before the first scan so it is the gamepad the game reads: drift and full
// deflection go through the same mapping and dead zone as a real pad.
// TOTK_TEST_PAD_RUMBLE_MS=<n>: the test gamepad has rumble and each write to it takes n ms (a slow Bluetooth HID write),
// to show that input_rumble does not wait for it. Read with cfg_get, as TOTK_TEST_PAD is: a test variable has no row in
// the settings table, and cfg_int stops the game on a name without one.
static int test_pad_rumble_ms(void) {
    const char *e = cfg_get("TOTK_TEST_PAD_RUMBLE_MS");
    return e ? atoi(e) : 0;
}

static bool test_pad_rumble(void *userdata, Uint16 low, Uint16 high) {
    (void)userdata; (void)low; (void)high;
    plat_wait_ns((uint64_t)test_pad_rumble_ms() * 1000000ull);
    return true;
}

// TOTK_TEST_PAD_STALL=<ms>,<s>: every <s> seconds one update of the test gamepad (inside SDL_UpdateGamepads, under SDL's
// joystick lock) takes <ms> ms, as SDL's device detection does when a controller connects or drops (a Switch Pro
// Controller's handshake), to show that the game's poll does not wait for it.
static void test_pad_update(void *userdata) {
    (void)userdata;
    static int ms = -1, every;
    static uint64_t next;
    if (ms < 0) {
        const char *e = cfg_get("TOTK_TEST_PAD_STALL");
        if (!e || sscanf(e, "%d,%d", &ms, &every) != 2 || every <= 0) ms = 0;
        next = plat_now_ns() + (uint64_t)every * 1000000000ull;
    }
    if (ms <= 0 || plat_now_ns() < next) return;
    next = plat_now_ns() + (uint64_t)every * 1000000000ull;
    rt_log("input: test gamepad update stalls %d ms", ms);
    plat_wait_ns((uint64_t)ms * 1000000ull);
}

// Under sdl_lock, on the gamepad thread.
static void test_pad_attach(void) {
    static SDL_Joystick *joy;   // kept open: a virtual joystick's axes are set through an open handle
    const char *e = cfg_get("TOTK_TEST_PAD");
    int v[4];
    if (!e || !*e) return;
    if (sscanf(e, "%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3]) != 4) {
        rt_log("input: TOTK_TEST_PAD=%s is not <lx>,<ly>,<rx>,<ry>; no test gamepad", e);
        return;
    }
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.name = "TotK test gamepad";
    if (test_pad_rumble_ms() > 0) d.Rumble = test_pad_rumble;
    d.Update = test_pad_update;
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    joy = id ? SDL_OpenJoystick(id) : NULL;
    if (!joy) {
        rt_log("input: test gamepad not attached (%s)", SDL_GetError());
        return;
    }
    static const SDL_GamepadAxis axes[4] = {SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, SDL_GAMEPAD_AXIS_RIGHTX,
                                            SDL_GAMEPAD_AXIS_RIGHTY};
    for (int i = 0; i < 4; i++)
        SDL_SetJoystickVirtualAxis(joy, axes[i], (Sint16)(v[i] < -32768 ? -32768 : v[i] > 32767 ? 32767 : v[i]));
    rt_log("input: test gamepad attached, sticks at %d,%d %d,%d", v[0], v[1], v[2], v[3]);
}

static void pad_main(void *arg);

// Under lock, from the first poll: SDL starts on the gamepad thread, so the game's thread does not wait for SDL_Init
// and the first device scan; the keyboard works meanwhile.
static void start(void) {
    binds_refresh();
    const char *e = cfg_get("TOTK_INPUT");
    if (e && !strcmp(e, "none")) { state = -1; rt_log("input: disabled (TOTK_INPUT=none)"); return; }
    state = 3;
    if (!plat_thread_spawn(pad_main, NULL, "gamepad", 0)) rt_fatal("input: cannot start the gamepad thread");
}

// Under sdl_lock, on the gamepad thread: SDL's gamepad support; 1 if it is up.
static int sdl_start(void) {
    steam_reveal();
    // SDL drops gamepad button presses and stick movements (and leaves the polled state unchanged) while its own
    // window lacks keyboard focus (SDL_PrivateJoystickShouldIgnoreEvent in SDL_joystick.c; centring and releases
    // pass). That applies where the window is SDL's (Linux); the Win32 window on Windows is not an SDL window. The
    // game keeps running out of focus by default (TOTK_ASSUME_FOCUS, ov_system.c oe_set_focus), so the gamepad has to
    // keep working there (#971). With the setting off the game's main thread waits while unfocused and reads no input,
    // so the hint can stay on for the whole run. A game Steam started is the exception (input_pad_background_pick):
    // Steam's overlay and menus take the focus while they are open, and the presses meant for them reached the game
    // too (#1462). Steam sets SteamGameId for its own games and for non-Steam shortcuts, SteamOverlayGameId with the
    // overlay. TOTK_PAD_BACKGROUND = 1 or 0 decides it either way. On Windows the game window is not SDL's, so SDL never
    // drops events for focus there and the Steam check is left out: auto and 1 keep the gamepad playing, and for 0 the
    // gamepad thread clears what it read while another program is in front (pad_main).
#ifdef _WIN32
    int under_steam = 0;
#else
    const char *gid = getenv("SteamGameId"), *ogid = getenv("SteamOverlayGameId");
    int under_steam = (gid && *gid) || (ogid && *ogid);
#endif
    const char *bg = cfg_value("TOTK_PAD_BACKGROUND");
    if (input_pad_background_pick(bg, under_steam)) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    else {
        rt_log("input: the gamepad pauses while the window has no focus (%s)",
               strcmp(bg, "0") ? "Steam started the game; pad_background = 1 keeps it" : "pad_background = 0");
#ifdef _WIN32
        pad_pause = 1;   // here only for an explicit 0
#endif
    }
#ifdef _WIN32
    if (!SDL_GetHint(SDL_HINT_JOYSTICK_DIRECTINPUT) && !plat_directinput_works()) {
        rt_log("input: DirectInput failed to start: controllers will use XInput without it");
        SDL_SetHint(SDL_HINT_JOYSTICK_DIRECTINPUT, "0");
    }
#endif
#if defined(_WIN32) || defined(__linux__)
    if (cfg_bool("TOTK_HD_RUMBLE")) rh_sdl_hints();
#endif
    if (!sdl_init_subsystem(SDL_INIT_GAMEPAD)) {
        rt_log("input: SDL gamepad init failed (%s), keyboard only", SDL_GetError());
        return 0;
    }
#if defined(_WIN32) || defined(__linux__)
    rh_set_switch_gen(1);
    rh_load();
    rh_set_enabled(cfg_bool("TOTK_HD_RUMBLE"));
#endif
    test_pad_attach();
    scan_pads();
    if (!pad) rt_log("input: no gamepad (keyboard only until one is connected)");
    return 1;
}

static void stick_bits(uint64_t *b, int32_t x, int32_t y, int first) {
    if (x < -STICK_DIR) *b |= 1ull << (first + 0);
    if (y > STICK_DIR) *b |= 1ull << (first + 1);
    if (x > STICK_DIR) *b |= 1ull << (first + 2);
    if (y < -STICK_DIR) *b |= 1ull << (first + 3);
}

static void pick(int32_t *x, int32_t *y, int32_t kx, int32_t ky) {
    int64_t a = (int64_t)*x * *x + (int64_t)*y * *y, b = (int64_t)kx * kx + (int64_t)ky * ky;
    if (b > a) { *x = kx; *y = ky; }
}

// The shake key (B_SHAKE): the game detaches a part fused to what Ultrahand holds when the right stick swings left and
// right a few times. A press swings it for SHAKE_NS, holding keeps it swinging; each side lasts SHAKE_SIDE_NS, two
// frames at the game's 30 fps, so every side is read even at 20 fps. Returns the stick x, 0 while not shaking.
// Under lock.
#define SHAKE_NS 800000000ull
#define SHAKE_SIDE_NS 66666667ull
static int32_t shake_stick(int held) {
    static int was;
    static uint64_t from, until;
    uint64_t now = plat_now_ns();
    if (held && !was && now >= until) from = now;
    if (held && !was) until = now + SHAKE_NS;
    if (held && until < now) until = now;
    was = held;
    if (now >= until && !held) return 0;
    return (now - from) / SHAKE_SIDE_NS % 2 ? STICK_MAX : -STICK_MAX;
}

// The scroll wheel (ikb_wheel_take, and an input script's WHEEL lines) as the stick a gamepad player would move:
//  - on the Purah Pad's map it zooms: the right stick's y, away from the player zooming in;
//  - while a D-pad strip (weapons, shields, bows, materials) is held open it steps the choice: the right stick's x, away
//    from the player to the left, towards the player to the right;
//  - in a menu with the game's focus box (the inventory, shops, Options, the save list; menu_cursor_menu) it steps the
//    focus: the left stick's y, away from the player up;
//  - in the Purah Pad's camera (menu_cursor_camera) it zooms: the D-pad's up (away from the player, in) or down, the
//    buttons its guide shows for the zoom.
// Each notch is a full-tilt pulse with neutral after it (wheel_timing), so the game sees one notch as one step, and a
// fast scroll's notches wait their turn (at most WHEEL_QUEUE); a turn the other way drops them. A strip's pulse is the
// mouse's (input_direct_mouse_row: 32 ms each way); a menu takes the stick on its own update, a frame of the game's
// 30 Hz or less, so its pulse covers two. Elsewhere, and while the settings menu is open, the notches are dropped.
enum { WHEEL_NONE, WHEEL_MAP, WHEEL_STRIP, WHEEL_MENU, WHEEL_CAMERA };
static const struct { uint64_t pulse_ns, gap_ns; } wheel_timing[] = {
    [WHEEL_MAP] = {100000000ull, 50000000ull}, [WHEEL_STRIP] = {32000000ull, 32000000ull},
    [WHEEL_MENU] = {70000000ull, 50000000ull}, [WHEEL_CAMERA] = {100000000ull, 50000000ull}};
#define WHEEL_QUEUE 4
#define WHEEL_GAP_NS 300000000ull   // a menu's focus gap (a tab switch): queued notches wait this long for its next screen

// The stick value for this poll at the place `where` (WHEEL_*): -STICK_MAX, 0 or STICK_MAX. Under lock.
static int32_t wheel_stick(int32_t notches, int where) {
    static int32_t queued, dir;
    static int place;
    static uint64_t until, none_since;   // until: the end of the pulse (dir != 0) or of the neutral after it
    uint64_t now = plat_now_ns();
    if (where == WHEEL_NONE) {
        if (!none_since) none_since = now;
        if (now - none_since > WHEEL_GAP_NS) queued = 0, place = WHEEL_NONE;
        dir = 0;
        return 0;
    }
    none_since = 0;
    if (where != place) queued = dir = 0, until = 0, place = where;
    if (notches) {
        if (queued && (notches > 0) != (queued > 0)) queued = 0;
        queued += notches;
        queued = queued > WHEEL_QUEUE ? WHEEL_QUEUE : queued < -WHEEL_QUEUE ? -WHEEL_QUEUE : queued;
    }
    if (dir) {
        if (now < until) return dir * STICK_MAX;
        dir = 0, until = now + wheel_timing[where].gap_ns;
        return 0;
    }
    if (now < until || !queued) return 0;
    dir = queued > 0 ? 1 : -1;
    queued -= dir;
    until = now + wheel_timing[where].pulse_ns;
    return dir * STICK_MAX;
}

// With shortcut keys held, scroll only the visible strip. It can also stay open after key release.
static int scroll_strip(uint64_t b, int *kind) {
    if (b & (1ull << B_L | 1ull << B_UP | 1ull << B_LEFT | 1ull << B_RIGHT)) return mouse_shortcut(b, kind) >= 2;
    return menu_cursor_strip();
}

// After the keys, the gamepad and the script: where the wheel goes this poll (b holds the script's D-pad too, so a
// scripted strip takes scripted notches). Under lock.
static void wheel_route(uint64_t *bp, int32_t sl[2], int32_t sr[2], int *kind) {
    uint64_t b = *bp;
    int32_t real = state > 0 ? ikb_wheel_take() : 0, notches = real + script_wheel;   // the script's under TOTK_INPUT=none too
    script_wheel = 0;
    if (menu_is_open()) notches = 0;
    if (real && notches) {
        __atomic_store_n(&g_kbm_last, 1, __ATOMIC_RELAXED);   // the pointer comes to a menu the wheel turns in
        rec_wheel(real);
    }
    int strip = scroll_strip(b, kind);
    int where = menu_cursor_map()      ? WHEEL_MAP
                : strip                ? WHEEL_STRIP
                : menu_cursor_camera() ? WHEEL_CAMERA
                : menu_cursor_menu()   ? WHEEL_MENU
                                       : WHEEL_NONE;
    if (where == WHEEL_MAP && gameplay_tweaks_map_zoom()) where = WHEEL_NONE;
    else if (where == WHEEL_STRIP && gameplay_tweaks_strip_wheel(b)) where = WHEEL_NONE;
    int32_t v = wheel_stick(notches, where);
    if (!v) return;
    if (where == WHEEL_CAMERA) *bp |= 1ull << (v > 0 ? B_UP : B_DOWN);
    else if (where == WHEEL_MAP) pick(&sr[0], &sr[1], 0, v);
    else if (where == WHEEL_STRIP) pick(&sr[0], &sr[1], -v, 0);
    else pick(&sl[0], &sl[1], 0, v);
}

// Under sdl_lock, on the gamepad thread: the open gamepad read into s (scanning for one when none is open, or while the
// open one is a controller Steam hid); 0 without a connected gamepad.
static int pad_sample(PadState *s) {
    int disconnected = pad && !SDL_GamepadConnected(pad);
    if (!pad || disconnected || pad_hidden) {
        uint64_t now = plat_now_ns() / 1000000u;
        if (now >= next_scan || (disconnected && n_other_pads)) {
            next_scan = now + RESCAN_MS;
            scan_pads();
        }
    }
    SDL_UpdateGamepads();
    other_pads_check();
    pad_family_watch();
    if (!pad || !SDL_GamepadConnected(pad)) return 0;
    for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT; a++) s->axis[a] = SDL_GetGamepadAxis(pad, (SDL_GamepadAxis)a);
    for (int p = PAD_SOUTH; p < PAD_ZL; p++) s->pd[p] = SDL_GetGamepadButton(pad, pad_sdl[p]);
    s->pd[PAD_ZL] = s->axis[SDL_GAMEPAD_AXIS_LEFT_TRIGGER] > TRIGGER_ON;
    s->pd[PAD_ZR] = s->axis[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER] > TRIGGER_ON;
    for (int p = PAD_ZR + 1; p < PAD_COUNT; p++) s->pd[p] = SDL_GetGamepadButton(pad, pad_sdl[p]);   // false without paddles or touchpad
    s->pd[PAD_GUIDE] = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_GUIDE);
    return 1;
}

// Under lock, state 1: the open gamepad's inputs by position (pd[PAD_*] != 0 held), as the gamepad thread last read
// them; 0 without a connected gamepad.
static int pad_physical(uint8_t pd[PAD_COUNT]) {
    if (!pad_now_on) return 0;
    memcpy(pd, pad_now.pd, PAD_COUNT);
    return 1;
}

// Under lock, state 1: the open gamepad's buttons (Switch bits after TOTK_PAD_LAYOUT and the TOTK_BIND_* lines) and
// sticks; 0 without a connected gamepad.
// Under lock: the last pad_read's inputs by position, [PAD_GUIDE] the Home / Guide button (no Switch button), and its
// left and right trigger axes, 0..32767: what the gamepad combos and the free camera read
static uint8_t pad_seen[PAD_COUNT + 1];
static int16_t trigger_seen[2];

static int pad_read(uint64_t *b, int32_t sl[2], int32_t sr[2]) {
    uint8_t pd[PAD_COUNT] = {0};
    if (!pad_physical(pd)) {
        memset(pad_seen, 0, sizeof pad_seen);
        memset(trigger_seen, 0, sizeof trigger_seen);
        return 0;
    }
    memcpy(pad_seen, pd, sizeof pd);
    pad_seen[PAD_GUIDE] = pad_now.pd[PAD_GUIDE];
    trigger_seen[0] = pad_now.axis[SDL_GAMEPAD_AXIS_LEFT_TRIGGER];
    trigger_seen[1] = pad_now.axis[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER];
    *b |= input_map_pad_buttons(pd, pad_layout_get());
    stick(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, stick_dead_get(0), sl);
    stick(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, stick_dead_get(1), sr);
    return 1;
}

uint32_t input_pad_combo(const char *env, const char *s) {
    uint32_t mask = 0;
    char name[32];
    size_t n = 0;
    for (const char *c = s;; c++) {
        if (*c && *c != '+' && *c != ' ') {
            if (n < sizeof name - 1) name[n++] = *c;
            continue;
        }
        if (n) {
            name[n] = 0;
            int p = !strcasecmp(name, "guide") || !strcasecmp(name, "home") ? PAD_GUIDE : input_pad_id(name);
            if (p == PAD_NONE) {
                rt_log("input: %s=%s: %s is not a gamepad button (south east west north lstick rstick "
                       "l r zl zr start back guide dpad_*, paddles)", env, s, name);
                return 0;
            }
            mask |= 1u << p;
            n = 0;
        }
        if (!*c) break;
    }
    return mask;
}

// TOTK_FREECAM_PAD (live): the combo that switches the free camera (freecam.c), for example zl+zr+lstick (LT+RT+L3);
// none, the default (the settings table), for no combo. Under lock.
static uint32_t freecam_pad_mask(void) {
    static unsigned seen;
    static int read;
    static uint32_t mask;
    unsigned v = cfg_version();
    if (read && v == seen) return mask;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_FREECAM_PAD");
    mask = *s && strcasecmp(s, "none") ? input_pad_combo("TOTK_FREECAM_PAD", s) : 0;
    return mask;
}

// TOTK_FREECAM_KEY (live): the key that switches the free camera; none, the default (the settings table), for no key.
// Under lock.
static int freecam_key(void) {
    static unsigned seen;
    static int read, key;
    unsigned v = cfg_version();
    if (read && v == seen) return key;
    read = 1, seen = v;
    const char *s = cfg_value("TOTK_FREECAM_KEY");
    key = !*s || !strcasecmp(s, "none") ? KEY_NONE : input_key_id(s);
    if (key == KEY_NONE && *s && strcasecmp(s, "none"))
        rt_log("input: TOTK_FREECAM_KEY=%s is not a key name (docs/controls.md)", s);
    return key;
}

// Live host shortcut key lists (window thread or input thread, lock-free 128-bit mask keyed by cfg_version).
enum { SHORTCUT_KEYS_MAX = 8, PAD_COMBO_ALT_MAX = 4 };
_Static_assert(KEY_COUNT <= 128, "shortcut key mask fits in 128 bits");

typedef struct {
    unsigned seen;
    int read;
    uint64_t lo, hi;
} KeyMaskCache;

static void key_mask_set(uint64_t *lo, uint64_t *hi, int k) {
    if (k <= KEY_NONE || k >= KEY_COUNT) return;
    if (k < 64) *lo |= 1ull << k;
    else *hi |= 1ull << (k - 64);
}

static int key_mask_test(uint64_t lo, uint64_t hi, int k) {
    if (k <= KEY_NONE || k >= KEY_COUNT) return 0;
    return k < 64 ? (int)((lo >> k) & 1u) : (int)((hi >> (k - 64)) & 1u);
}

static int cached_key_match(const char *name, int fallback, KeyMaskCache *c, int key) {
    if (key <= KEY_NONE || key >= KEY_COUNT) return 0;
    unsigned v = cfg_version();
    if (__atomic_load_n(&c->read, __ATOMIC_ACQUIRE) && __atomic_load_n(&c->seen, __ATOMIC_ACQUIRE) == v) {
        return key_mask_test(__atomic_load_n(&c->lo, __ATOMIC_RELAXED),
                             __atomic_load_n(&c->hi, __ATOMIC_RELAXED), key);
    }
    const char *s = cfg_value(name);
    uint64_t lo = 0, hi = 0;
    int saw_none = 0, saw_any = 0, count = 0;
    char buf[256];
    snprintf(buf, sizeof buf, "%s", s ? s : "");
    for (char *save = NULL, *tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        while (*tok == ' ' || *tok == '\t') tok++;
        char *e = tok + strlen(tok);
        while (e > tok && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = 0;
        if (!*tok) continue;
        saw_any = 1;
        if (!strcasecmp(tok, "none")) {
            saw_none = 1;
            continue;
        }
        int k = input_key_id(tok);
        if (k == KEY_NONE) {
            rt_log("input: %s: '%s' is not a key name (docs/controls.md)", name, tok);
            continue;
        }
        if (count < SHORTCUT_KEYS_MAX && !key_mask_test(lo, hi, k)) {
            key_mask_set(&lo, &hi, k);
            count++;
        }
    }
    if (!count && saw_any && !saw_none) key_mask_set(&lo, &hi, fallback);
    __atomic_store_n(&c->lo, lo, __ATOMIC_RELAXED);
    __atomic_store_n(&c->hi, hi, __ATOMIC_RELAXED);
    __atomic_store_n(&c->seen, v, __ATOMIC_RELEASE);
    __atomic_store_n(&c->read, 1, __ATOMIC_RELEASE);
    return key_mask_test(lo, hi, key);
}

int input_menu_key_match(int key) {
    static KeyMaskCache cache;
    return cached_key_match("TOTK_MENU_KEY", KEY_F1, &cache, key);
}

int input_menu_esc_enabled(void) {
    return cfg_bool("TOTK_MENU_ESC");
}

int input_perf_overlay_key_match(int key) {
    static KeyMaskCache cache;
    return cached_key_match("TOTK_PERF_OVERLAY_KEY", KEY_F10, &cache, key);
}

// Live host gamepad shortcut combo lists (under lock). Comma-separated alternatives, each a '+'-joined combo.
typedef struct {
    unsigned seen;
    int read, count;
    uint32_t masks[PAD_COMBO_ALT_MAX];
} PadComboCache;

static int cached_pad_combos(const char *name, uint32_t def_mask, PadComboCache *c, uint32_t out[PAD_COMBO_ALT_MAX]) {
    unsigned v = cfg_version();
    if (!c->read || v != c->seen) {
        c->read = 1, c->seen = v, c->count = 0;
        const char *s = cfg_value(name);
        if (!s || !*s) {
            c->masks[c->count++] = def_mask;
        } else {
            char buf[256];
            snprintf(buf, sizeof buf, "%s", s);
            for (char *save = NULL, *tok = strtok_r(buf, ",", &save); tok && c->count < PAD_COMBO_ALT_MAX;
                 tok = strtok_r(NULL, ",", &save)) {
                while (*tok == ' ' || *tok == '\t') tok++;
                char *e = tok + strlen(tok);
                while (e > tok && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = 0;
                if (!*tok || !strcasecmp(tok, "none")) continue;
                uint32_t m = !strcasecmp(tok, "default") ? def_mask : input_pad_combo(name, tok);
                if (!m) continue;
                int dup = 0;
                for (int i = 0; i < c->count; i++)
                    if (c->masks[i] == m) dup = 1;
                if (!dup) c->masks[c->count++] = m;
            }
        }
    }
    for (int i = 0; i < c->count; i++) out[i] = c->masks[i];
    for (int i = c->count; i < PAD_COMBO_ALT_MAX; i++) out[i] = 0;
    return c->count;
}

static int menu_pad_masks(uint32_t out[PAD_COMBO_ALT_MAX]) {
    static PadComboCache cache;
    return cached_pad_combos("TOTK_MENU_PAD", (1u << PAD_BACK) | (1u << PAD_START), &cache, out);
}

static int overlay_pad_masks(uint32_t out[PAD_COMBO_ALT_MAX]) {
    static PadComboCache cache;
    return cached_pad_combos("TOTK_PERF_OVERLAY_PAD", (1u << PAD_LSTICK) | (1u << PAD_RSTICK), &cache, out);
}

static int pad_combo_list_eval(const uint32_t masks[PAD_COMBO_ALT_MAX], int held[PAD_COMBO_ALT_MAX],
                               uint32_t prev[PAD_COMBO_ALT_MAX], uint64_t *b, int layout) {
    int fired = 0;
    uint64_t clear_all = 0;
    for (int i = 0; i < PAD_COMBO_ALT_MAX; i++) {
        uint32_t mask = masks[i];
        uint32_t raw = 0;
        uint64_t clear = 0;
        for (int p = PAD_SOUTH; p <= PAD_GUIDE; p++) {
            if (!(mask >> p & 1)) continue;
            uint64_t mapped = 0;
            if (p < PAD_COUNT) {
                uint8_t one[PAD_COUNT] = {0};
                one[p] = 1;
                mapped = input_map_pad_buttons(one, layout);
            }
            if (pad_seen[p] || (mapped && (script_seen & mapped))) raw |= 1u << p;
            clear |= mapped;
        }
        if (mask != prev[i]) {
            held[i] = raw ? -1 : 0;
            prev[i] = mask;
        }
        if (input_pad_combo_gate(mask, &held[i], raw)) fired = 1;
        if (held[i] > 0) clear_all |= clear;
    }
    *b &= ~clear_all;
    return fired;
}

static float trigger_unit(int16_t v) {   // 0..1 past a 5 % dead zone
    float t = v / 32767.0f;
    return t < 0.05f ? 0 : (t - 0.05f) / 0.95f;
}

// The free camera combo, latched like Minus+Plus (input_map.c, chord): once every button of it is down (on the gamepad,
// or pressed by an input script) the free camera steps once (off, move, lock), and the buttons stay hidden from the
// game until all are released; the free camera key steps it on its press. While the free camera moves it gets the
// input and the game gets nothing, so Link stands still: the sticks (the keys' sticks merged into sl and sr), the
// trigger axes or else ZL and ZR as buttons, a press of L or R as a speed click, and the mouse's motion, which
// input_direct_mouse_sample then keeps from the game's camera. ZL, ZR, L and R are the merged Switch buttons, so the
// keys bound to them count. Locked, the game gets the input as it is (freecam.c: the game steers Link by the camera it
// draws). Off for other updates and with the freecam patch set off. Under lock.
static void freecam_gate(uint64_t *b, int32_t sl[2], int32_t sr[2], const uint8_t *sampled, int blocked) {
    static int held, key_held, available = -1, shoulder[2];
    if (available < 0) available = freecam_available();
    uint32_t mask = available ? freecam_pad_mask() : 0, raw = 0;
    int layout = pad_layout_get();
    for (int p = PAD_SOUTH; p <= PAD_GUIDE; p++) {
        if (!(mask >> p & 1)) continue;
        // A position counts as down on the gamepad or when the input script presses the Switch buttons it stands for,
        // as a gamepad would; the keys bound to those buttons do not (the free camera key is theirs). Home has no
        // Switch button: gamepad only.
        uint8_t one[PAD_COUNT] = {0};
        if (p < PAD_COUNT) one[p] = 1;
        if (pad_seen[p] || (p < PAD_COUNT && script_seen & input_map_pad_buttons(one, layout))) raw |= 1u << p;
    }
    if (!mask) held = 0;
    else if (held) held = raw != 0;
    else if (raw == mask) {
        held = 1;
        if (!blocked) freecam_cycle();
    }
    int key = available ? freecam_key() : KEY_NONE;
    // Keyboard taps are consumed into sampled[] by this poll, so the physical bit is already up.
    // Mouse buttons are not buffered, and capture may have cleared them there while held.
    int key_down = 0;
    if (key > KEY_NONE && key < KEY_COUNT && ikb_foreground())
        key_down = (key >= KEY_MOUSE_L && key <= KEY_MOUSE_X2) ? ikb_down(key) : sampled[key];
    if (!blocked && key_down && !key_held) freecam_cycle();
    key_held = key_down;
    // Track shortcut edges through the menu and text entry, including their release wait. Leave their inputs
    // intact and stop the last flight command until play resumes.
    if (blocked) {
        if (available && freecam_state() == FREECAM_MOVE) freecam_pad(&(FreecamPad){0});
        shoulder[0] = shoulder[1] = 1;
        return;
    }
    if (available && freecam_state() == FREECAM_MOVE) {
        float lt = trigger_unit(trigger_seen[0]), rt = trigger_unit(trigger_seen[1]);
        if (*b >> B_ZL & 1) lt = 1;
        if (*b >> B_ZR & 1) rt = 1;
        FreecamPad fp = {sl[0] / (float)STICK_MAX, sl[1] / (float)STICK_MAX, sr[0] / (float)STICK_MAX,
                         sr[1] / (float)STICK_MAX, lt, rt};
        freecam_pad(&fp);
        for (int k = 0; k < 2; k++) {
            int down = (int)(*b >> (k ? B_R : B_L) & 1);
            if (down && !shoulder[k]) freecam_speed_click(k);
            shoulder[k] = down;
        }
        if (ikb_captured() && ikb_foreground() && input_cursor_allowed()) {
            int32_t x, y;
            ikb_mouse_take(&x, &y);   // what the stick emulation left (none in that mode: it is in sr already)
            float deg = 0.08f * mouse_sens_get();   // the game camera's rate a count (mouse_direct.c DEG_PER_COUNT)
            if (x || y) freecam_mouse(x * deg, y * deg);
        }
        *b = 0;
        sl[0] = sl[1] = sr[0] = sr[1] = 0;
        return;
    }
    shoulder[0] = shoulder[1] = 1;   // a shoulder held when the free camera starts is no click
    if (!held) return;
    uint8_t sub[PAD_COUNT] = {0};
    for (int p = PAD_SOUTH; p < PAD_COUNT; p++) sub[p] = mask >> p & 1;
    *b &= ~input_map_pad_buttons(sub, pad_layout_get());
}

int input_pad_stick_percent(double pct[2]) {
    int ok = 0;
    pct[0] = pct[1] = 0;
    plat_mutex_lock(&lock);
    if (state == 1 && pad_now_on) {   // the gamepad thread keeps the state fresh
        pct[0] = input_stick_percent(pad_now.axis[SDL_GAMEPAD_AXIS_LEFTX], pad_now.axis[SDL_GAMEPAD_AXIS_LEFTY]);
        pct[1] = input_stick_percent(pad_now.axis[SDL_GAMEPAD_AXIS_RIGHTX], pad_now.axis[SDL_GAMEPAD_AXIS_RIGHTY]);
        ok = 1;
    }
    plat_mutex_unlock(&lock);
    return ok;
}

static uint64_t g_buttons_last;   // the merged buttons of the last poll (input_buttons_last)

static void poll_merged(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    int keyboard_items = 0;
    uint64_t b = 0;
    int32_t sl[2] = {0, 0}, sr[2] = {0, 0};
    uint8_t down[KEY_COUNT] = {0};   // sampled keys for this poll; freecam_gate reads them after the tap is consumed
    plat_mutex_lock(&lock);
    // Motion and scrolling must agree even if the guest changes screens between them.
    int shortcut = -2;   // no shortcut screen read yet this poll
    if (!state) start();
    if (state > 0) {
        if (!psw_inited) { psw_inited = 1; prompts_switch_init(&psw, PROMPTS_PC); }
        prompts_switch_block(&psw, __atomic_load_n(&g_psw_blocked, __ATOMIC_RELAXED));
        uint64_t now_ns = plat_now_ns();
        binds_refresh();
        int pad_ok = state == 1 && pad_read(&b, sl, sr);
        if (pad_ok) {
            PromptsPad pp = {0};
            for (int p = PAD_SOUTH; p < PAD_COUNT; p++)
                if (pad_seen[p]) pp.buttons |= 1u << p;
            pp.trigger[0] = trigger_seen[0];
            pp.trigger[1] = trigger_seen[1];
            int alx = abs(pad_now.axis[SDL_GAMEPAD_AXIS_LEFTX]), aly = abs(pad_now.axis[SDL_GAMEPAD_AXIS_LEFTY]);
            int arx = abs(pad_now.axis[SDL_GAMEPAD_AXIS_RIGHTX]), ary = abs(pad_now.axis[SDL_GAMEPAD_AXIS_RIGHTY]);
            pp.stick[0] = alx > aly ? alx : aly;
            pp.stick[1] = arx > ary ? arx : ary;
            prompts_switch_pad(&psw, pad_prompt_style_now(), &pp, now_ns);
        } else {
            prompts_switch_pad_lost(&psw);
        }
        int pad_used = b || abs(sl[0]) > PAD_USED || abs(sl[1]) > PAD_USED || abs(sr[0]) > PAD_USED ||
                       abs(sr[1]) > PAD_USED, kbm_used = 0;
        if (ikb_foreground()) {
            // Mouse buttons count only while the cursor is captured, and a button already held when the capture began
            // (the click that refocused the window) is ignored until it is released. While a game menu has the pointer
            // (menu_cursor.c) and it is over the window, the left and right buttons are that menu's A and B, and the
            // middle and side buttons keep their bindings: bound to L and R they turn the menu's tabs.
            // Focus can leave and return between polls, so the backend reports each capture rather than its state alone.
            static unsigned capture_seen;
            static uint8_t mouse_ignore[KEY_COUNT];
            int cap = ikb_captured();
            unsigned capture = ikb_capture_generation();
            float pointer_x, pointer_y;
            int menu_pointer = !cap && menu_cursor_pointer() && ikb_pointer(&pointer_x, &pointer_y);
            int taps = !g_menu && !g_block;
            for (int k = 1; k < KEY_COUNT; k++) {
                down[k] = ikb_sample(k, taps);
                kbm_used |= down[k];
                if (k < KEY_MOUSE_L || k > KEY_MOUSE_X2) continue;
                if (cap && capture != capture_seen) mouse_ignore[k] = down[k];
                if (!down[k]) mouse_ignore[k] = 0;
                int counts = cap || (menu_pointer && k != KEY_MOUSE_L && k != KEY_MOUSE_R);
                if (!counts || mouse_ignore[k]) down[k] = 0;
            }
            // A complete focus transition can also race the button reads above. Do not use that mixed snapshot
            // or consume its generation: the next stable captured poll will suppress any activation buttons.
            if (cap != ikb_captured() || capture != ikb_capture_generation()) {
                for (int k = KEY_MOUSE_L; k <= KEY_MOUSE_X2; k++) down[k] = 0;
            } else if (cap) capture_seen = capture;
            // On the Purah Pad's map (menu_cursor.c finds it, TOTK_MAP_CLICK) the left mouse button presses A at the
            // map's cursor, which the mouse moves there, instead of its binding (Y by default). A press is one or the
            // other from the moment it goes down until it is released, so a button held as the map opens or closes
            // keeps what it pressed.
            static int map_held, map_a;
            if (!down[KEY_MOUSE_L]) map_held = map_a = 0;
            else if (!map_held) map_held = 1, map_a = menu_cursor_map() && cfg_bool("TOTK_MAP_CLICK");
            if (map_a) down[KEY_MOUSE_L] = 0, b |= 1ull << B_A;
            // While a dialogue box is on screen (menu_cursor.c, TOTK_DIALOGUE_CLICK) the left mouse button presses B,
            // which advances the text and also shows the rest of a line at once, and the right one presses A, instead
            // of their bindings: Y by default, which opens the dialogue log there, and ZL. A press is one or the other
            // from the moment it goes down until it is released, so a click that closes the last box does not turn
            // into an attack while it is still held, and a button held as the box opens does not skip its first line.
            // Dialogue choices have the pointer, and their clicks are menu_cursor.c's: a left click there is A.
            static const uint8_t click_key[2] = {KEY_MOUSE_L, KEY_MOUSE_R}, click_btn[2] = {B_B, B_A};
            static int click_held[2], click_talk[2];
            for (int i = 0; i < 2; i++) {
                int key = click_key[i];
                if (!down[key]) click_held[i] = click_talk[i] = 0;
                else if (!click_held[i]) click_held[i] = 1, click_talk[i] = menu_cursor_dialogue();
                if (click_talk[i]) down[key] = 0, b |= 1ull << click_btn[i];
            }
            // The quick save and quick load keys are quicksave's while it is on (quicksave.c): they reach no binding
            // then, and do nothing while the settings menu or a text entry is open
            if (quicksave_on()) quicksave_keys(down, !g_menu && !g_block);
            // With the camera and wheel controls off, A/D item selection still works without grabbing the mouse.
            keyboard_items = !cap && !g_menu && !g_block && mouse_sens_get() == 0 && !gameplay_tweaks_capture_needed();
            if (keyboard_items || (cap && !g_menu && !g_block)) gameplay_tweaks_prepare_keys(down, b);
            else gameplay_tweaks_reset();
            keyboard_options_get();
            // Toggle only mapped keyboard/mouse input, after dialogue remapping and before merging the pad.
            int active = toggle_zl && !pad_used && !g_menu && !g_block && (cap || keyboard_items) &&
                         !menu_cursor_menu() && !menu_cursor_map() && !menu_cursor_dialogue() && !quicksave_busy();
            b |= input_toggle_zl(&zl_toggle, input_map_buttons(down), active, capture);
            int32_t k[2];
            int walk = walk_key != KEY_NONE && down[walk_key];
            input_map_stick(down, 0, k);
            if (walk) k[0] = (int32_t)(k[0] * walk_scale), k[1] = (int32_t)(k[1] * walk_scale);
            pick(&sl[0], &sl[1], k[0], k[1]);
            input_map_stick(down, 1, k);
            if (walk) k[0] = (int32_t)(k[0] * walk_scale), k[1] = (int32_t)(k[1] * walk_scale);
            pick(&sr[0], &sr[1], k[0], k[1]);
            // A second key can be pressed while a shortcut is open. Keep the mouse on the visible selector.
            int selector = mouse_shortcut(b, &shortcut);
            mouse_camera(k, selector);
            // On the map the left stick moves the cursor and the right one zooms: the mouse moves the cursor there
            // (the scroll wheel zooms, wheel_route)
            if (menu_cursor_map()) pick(&sl[0], &sl[1], k[0], k[1]);
            else pick(&sr[0], &sr[1], k[0], k[1]);
            int32_t shake = shake_stick(input_map_held(down, B_SHAKE));
            if (shake) sr[0] = shake, sr[1] = 0;
            // A mouse shake (mouse_direct.c) moves the stick with the mouse, side by side, and lets go when it rests
            else if (input_direct_mouse_shake()) sr[0] = input_direct_mouse_shake() * STICK_MAX, sr[1] = 0;
            static uint32_t travel_seen;
            uint32_t travel = ikb_mouse_travel();
            uint32_t delta = travel - travel_seen;
            if (delta >= MOUSE_USED) kbm_used = 1;
            travel_seen = travel;
            prompts_switch_keys(&psw, down, now_ns);
            prompts_switch_mouse(&psw, delta, now_ns);
        } else {
            prompts_switch_keys_lost(&psw);
            zl_toggle.latched = 0;
            zl_toggle.held = 1;   // require a release after focus returns
        }
        // A gamepad open at the start, with no key or mouse used yet, shows its own prompts from the first frame: the
        // rule above starts on the keyboard's, and the player's first press would switch them (the game redraws its
        // text on a switch, a blink on the title screen). Once a key or the mouse was used first, the keyboard's stay.
        static int psw_seeded;
        if (!psw_seeded) {
            if (kbm_used) psw_seeded = 1;
            else if (pad_ok && __atomic_load_n(&pad_family_now, __ATOMIC_RELAXED) != PAD_FAMILY_NONE) {
                psw_seeded = 1;
                prompts_switch_set(&psw, pad_prompt_style_now());
            }
        }
        prompts_publish(pad_layout);
        // A press or a full-way stick on the pad wins over keys held in the same poll: the player picked it up
        if (pad_used) __atomic_store_n(&g_kbm_last, 0, __ATOMIC_RELAXED);
        else if (kbm_used) __atomic_store_n(&g_kbm_last, 1, __ATOMIC_RELAXED);
    }
    // Without the keyboard and mouse poll above (TOTK_INPUT=none in scripted runs, or the window in the background), a
    // script's MOUSE lines still move the right stick wherever the mouse would (mouse_camera)
    if (!(state > 0 && ikb_foreground()) && input_script_mouse_recent() && !input_direct_mouse_active()) {
        int32_t k[2];
        mouse_camera(k, 0);
        pick(&sr[0], &sr[1], k[0], k[1]);
    }
    script_seen = 0;
    script_apply(&script_seen, sl, sr);
    b |= script_seen;
    wheel_route(&b, sl, sr, &shortcut);
    gameplay_tweaks_apply(__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), keyboard_items || input_gameplay_active(),
                          &b, &sl[0], &sl[1], &sr[0], &sr[1]);
    rec_apply(b, sl, sr);
    // Track configured gamepad shortcuts before the menu clears the buttons. A hold through menu close is not a new press.
    int layout = pad_layout_get();
    static int overlay_held[PAD_COMBO_ALT_MAX];
    static uint32_t overlay_prev[PAD_COMBO_ALT_MAX];
    uint32_t overlay_masks[PAD_COMBO_ALT_MAX];
    overlay_pad_masks(overlay_masks);
    int overlay = pad_combo_list_eval(overlay_masks, overlay_held, overlay_prev, &b, layout);
    static int combo_held[PAD_COMBO_ALT_MAX];
    static uint32_t combo_prev[PAD_COMBO_ALT_MAX];
    uint32_t menu_masks[PAD_COMBO_ALT_MAX];
    menu_pad_masks(menu_masks);
    int toggle = pad_combo_list_eval(menu_masks, combo_held, combo_prev, &b, layout);
    if (menu_is_open()) {
        b = 0;
        sl[0] = sl[1] = sr[0] = sr[1] = 0;
    }
    if (toggle || g_menu || g_block) overlay = 0;
    freecam_gate(&b, sl, sr, down, toggle || g_menu || g_block);   // free camera takes the pad while moving; the key reads this poll's sample (freecam.c)
    plat_mutex_unlock(&lock);
    if (toggle) menu_toggle();
    if (overlay) menu_perf_cycle();
    stick_bits(&b, sl[0], sl[1], B_SL_LEFT);
    stick_bits(&b, sr[0], sr[1], B_SR_LEFT);
    __atomic_store_n(&g_buttons_last, b, __ATOMIC_RELAXED);
    *buttons = b; *lx = sl[0]; *ly = sl[1]; *rx = sr[0]; *ry = sr[1];
}

uint64_t input_buttons_last(void) { return __atomic_load_n(&g_buttons_last, __ATOMIC_RELAXED); }

// Text entry (swkbd_*.c): while it is open the game reads no input, as behind the keyboard applet; after it closes
// the game reads none until every button and stick direction is released, so the press that closed it stays there.
// g_block: 0 off, 1 text entry open, 2 closed, waiting for the release. The cursor is released while it is open.
// When g_block and g_menu last went to 2 (plat_now_ns). The wait for the release ends after RELEASE_WAIT_NS even with
// something held: an input that never reads as released (a button another program holds down, a key whose release
// went to another window, a stick that rests outside its dead zone) would otherwise keep the game deaf until restart
// (#462, #494). A press that closed the menu is let go well within the wait; one still held after it is meant.
static volatile uint64_t g_block_closed, g_menu_closed;
#define RELEASE_WAIT_NS 1000000000ull

int input_cursor_allowed(void) {
    const char *in = cfg_get("TOTK_INPUT");
    return g_block != 1 && g_menu != 1 && (gameplay_tweaks_capture_needed() || mouse_sens_get() > 0) &&
           !(in && !strcmp(in, "none")) && !menu_cursor_pointer();
}

void input_block(int on) {
    if (on) gameplay_tweaks_reset();
    __atomic_store_n(&g_psw_blocked, on ? 1 : 0, __ATOMIC_RELAXED);
    if (!on) __atomic_store_n(&g_block_closed, plat_now_ns(), __ATOMIC_RELEASE);
    plat_xchg32(&g_block, on ? 1 : 2);
    ikb_cursor_update();
}

// The in-game menu (ui/menu.cpp) blocks the game's input the same way: g_menu 0 closed, 1 open, 2 closed, waiting for
// the release. The cursor is released while it is open, for the menu's mouse.
void input_menu(int open) {
    if (open) gameplay_tweaks_reset();
    if (!open) __atomic_store_n(&g_menu_closed, plat_now_ns(), __ATOMIC_RELEASE);
    plat_xchg32(&g_menu, open ? 1 : 2);
    if (!open) ikb_menu_closed();   // the capture before Esc comes back
    ikb_cursor_update();
}

// 1 while flag (g_block, g_menu) blocks the game's input; state 2 ends at the first poll with nothing held, or with
// something still held RELEASE_WAIT_NS after closed. A stick axis counts as held as well: with the walk key the
// keyboard's sticks move part way without setting a direction bit, so a gate that watched the buttons alone would let
// that movement through the moment the menu or the text entry closes.
static int blocked(volatile int32_t *flag, volatile uint64_t *closed, const char *what, uint64_t buttons,
                   const int32_t *axes) {
    int32_t k = *flag;
    if (k != 2) return k != 0;
    int held = buttons != 0;
    for (int i = 0; i < 4; i++) held |= axes[i] != 0;
    if (held && plat_now_ns() - __atomic_load_n(closed, __ATOMIC_ACQUIRE) < RELEASE_WAIT_NS) return 1;
    if (plat_cas32(flag, 0, 2) != 2) return *flag != 0;   // reopened meanwhile
    if (held)
        rt_log("input: the %s closed 1 s ago and input is still held (buttons %#llx, sticks %d %d %d %d); the game "
               "gets it from now on", what, (unsigned long long)buttons, axes[0], axes[1], axes[2], axes[3]);
    return 0;
}

void input_poll(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    poll_merged(buttons, lx, ly, rx, ry);
    if (prompts_live_active()) prompts_live_poll();
    // While quick load drives the game's load menu the pointer leaves it alone and the game gets only its presses
    if (!g_block && !g_menu && !quicksave_busy()) menu_cursor_poll(buttons);
    // A quick load under way goes on while the settings menu or a text entry opens: the held picture ends with it
    if ((quicksave_busy() || (!g_block && !g_menu)) && quicksave_poll(buttons, lx, ly, rx, ry)) return;
    const int32_t axes[4] = {*lx, *ly, *rx, *ry};
    int text = blocked(&g_block, &g_block_closed, "text entry", *buttons, axes),
        menu = blocked(&g_menu, &g_menu_closed, "menu", *buttons, axes);
    if (!text && !menu) return;
    *buttons = 0; *lx = *ly = *rx = *ry = 0;
}

void input_poll_ui(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    poll_merged(buttons, lx, ly, rx, ry);
}

int input_pad_read(uint64_t *buttons, int32_t *lx, int32_t *ly) {
    uint64_t b = 0;
    int32_t sl[2] = {0, 0}, sr[2] = {0, 0};
    plat_mutex_lock(&lock);
    if (!state) start();
    if (state > 0) binds_refresh();
    int ok = state == 1 && pad_read(&b, sl, sr);
    plat_mutex_unlock(&lock);
    *buttons = b;
    *lx = sl[0];
    *ly = sl[1];
    return ok;
}

uint16_t rumble_motor(float a, float curve, float strength) {
    if (!(a > 0) || !(strength > 0)) return 0;
    float v = powf(a > 1 ? 1 : a, curve) * strength * 65535.0f + 0.5f;
    return v >= 65535.0f ? 65535 : (uint16_t)v;
}

int input_pad_layout(void) {
    return (int)plat_cas32(&pad_layout_shown, 0, 0);
}

int input_pad_label(int pad_id) {
    if (pad_id < PAD_SOUTH || pad_id > PAD_NORTH) return PAD_LABEL_NONE;
    return (int)plat_cas32(&pad_labels[pad_id - PAD_SOUTH], 0, 0);
}

void input_map_snapshot(InputMap *m) {
    plat_mutex_lock(&lock);
    if (!state) start();
    if (state > 0) binds_refresh();
    *m = input_map;
    plat_mutex_unlock(&lock);
}

int input_capture(int reset, int *id) {
    static uint8_t prev_k[KEY_COUNT], prev_p[PAD_COUNT];
    static int prev_esc;
    uint8_t k[KEY_COUNT] = {0}, p[PAD_COUNT] = {0};
    int fg = ikb_foreground();
    for (int i = 1; i < KEY_COUNT; i++) k[i] = fg && ikb_down(i);
    int esc = fg && ikb_escape();
    plat_mutex_lock(&lock);
    if (!state) start();
    if (state == 1) pad_physical(p);
    plat_mutex_unlock(&lock);
    int got = INPUT_CAPTURE_NONE;
    if (!reset) {
        if (esc && !prev_esc) got = INPUT_CAPTURE_CANCEL;
        for (int i = 1; i < KEY_COUNT && !got; i++)
            if (k[i] && !prev_k[i]) got = INPUT_CAPTURE_KEY, *id = i;
        for (int i = 1; i < PAD_COUNT && !got; i++)
            if (p[i] && !prev_p[i]) got = INPUT_CAPTURE_PAD, *id = i;
    }
    memcpy(prev_k, k, sizeof k);
    memcpy(prev_p, p, sizeof p);
    prev_esc = esc;
    return got;
}

int input_rumble_triggers_enabled(void) {
    return cfg_bool("TOTK_RUMBLE_TRIGGERS");
}

// The rumble worker. input_rumble only stores the newest request (rq) and wakes the worker; the worker sends it to the
// gamepad. A Bluetooth HID write can block for tens of milliseconds, and the callers are the guest thread that runs
// SendVibrationValue and the gamepad thread, so no SDL rumble call is made on them. Requests that pile up
// while the worker is in a write are dropped except the newest (Savage Wind Recomp, commit a8ad674, does the same for
// issue #730).
//
// The worker takes its own handle on the open gamepad under sdl_lock (SDL_OpenGamepad of an open pad's id returns the
// same object with its reference count raised) and releases sdl_lock before the write, so a scan_pads close of `pad`
// meanwhile only drops one reference and the object lives until the worker's SDL_CloseGamepad. SDL itself serialises
// the write with its other joystick calls (SDL_RumbleJoystick runs under the joystick lock), so the gamepad thread's
// SDL_UpdateGamepads that lands inside a slow write still waits for it; the thread that sends rumble and the game's
// poll, which reads pad_now, do not.
typedef struct { uint16_t low, high; uint32_t ms; int pending; } RumbleReq;
static PlatMutex rq_lock = PLAT_MUTEX_INIT;   // guards rq, rumble_stop and rumble_thread; taken after `lock` or sdl_lock,
                                              // never before them
static PlatCond rq_cond = PLAT_COND_INIT;
static RumbleReq rq;
static int rumble_stop;
static PlatThread *rumble_thread;

static void rumble_write(uint16_t low, uint16_t high, uint32_t ms) {
    SDL_Gamepad *g = NULL;
    int triggers = input_rumble_triggers_enabled();
    plat_mutex_lock(&sdl_lock);
    if (state == 1 && pad && pad_rumble) g = SDL_OpenGamepad(SDL_GetGamepadID(pad));
    plat_mutex_unlock(&sdl_lock);
    if (!g) return;
    SDL_RumbleGamepad(g, low, high, ms);
    if (triggers) SDL_RumbleGamepadTriggers(g, high, high, ms);   // unsupported pads return false: ignored
    SDL_CloseGamepad(g);
}

static void rumble_main(void *arg) {
    (void)arg;
    plat_mutex_lock(&rq_lock);
    for (;;) {
        while (!rq.pending && !rumble_stop) plat_cond_wait(&rq_cond, &rq_lock);
        if (!rq.pending) break;
        RumbleReq r = rq;
        rq.pending = 0;
        plat_mutex_unlock(&rq_lock);
        rumble_write(r.low, r.high, r.ms);
        plat_mutex_lock(&rq_lock);
    }
    plat_mutex_unlock(&rq_lock);
}

// Stops the motors and the worker at exit: a pad keeps its last request running for its duration otherwise.
static void rumble_exit(void) {
    plat_mutex_lock(&rq_lock);
    PlatThread *t = rumble_thread;
    rq = (RumbleReq){0, 0, 0, 1};
    rumble_stop = 1;
    plat_cond_signal(&rq_cond);
    plat_mutex_unlock(&rq_lock);
    if (t) plat_thread_join_ns(t, 300000000ull);   // a write stuck past this is left to the exit
}

// Drops the request that has not been sent yet (the gamepad it was for went away). A request in flight holds its own
// handle and ends by itself. Under lock.
static void rumble_cancel(void) {
    plat_mutex_lock(&rq_lock);
    rq.pending = 0;
    plat_mutex_unlock(&rq_lock);
}

int input_rumble(uint16_t low, uint16_t high, uint32_t ms) {
    int ok = __atomic_load_n(&rumble_ready, __ATOMIC_ACQUIRE);
    if (!ok) return 0;
    plat_mutex_lock(&rq_lock);
    if (!rumble_thread && !rumble_stop) {
        rumble_thread = plat_thread_new(rumble_main, NULL, "rumble");
        if (!rumble_thread) rt_fatal("input: cannot start the rumble thread");
        atexit(rumble_exit);
    }
    rq = (RumbleReq){low, high, ms, 1};
    plat_cond_signal(&rq_cond);
    plat_mutex_unlock(&rq_lock);
    return ok;
}

// SDL gamepad sensor axes (SDL_sensor.h, a gamepad held in front of you): x to the right, y up out of the face (lying
// flat face up, +y points at the ceiling), z toward the player (out of the bottom edge). The accelerometer reads the
// push against gravity in m/s^2 (lying flat: y = +9.81); the gyro reads rad/s, counter-clockwise positive (right hand).
// Switch six-axis axes (nn::hid, as MacNativeGames' GCMotion feed and its Pro Controller HID path use them): x to the
// right, y toward the top edge (away from the player), z out of the face; acceleration as gravity reads (lying flat:
// z = -1 G). So Switch x = SDL x, Switch y = -SDL z, Switch z = SDL y: a rotation (right-handed to right-handed), so the
// gyro keeps its sense, while the acceleration is also negated (push -> gravity) and scaled to G.
void input_motion_axes(const float a[3], const float g[3], double acc[3], double gyro[3]) {
    acc[0] = -a[0] / SDL_STANDARD_GRAVITY;
    acc[1] = a[2] / SDL_STANDARD_GRAVITY;
    acc[2] = -a[1] / SDL_STANDARD_GRAVITY;
    gyro[0] = g[0];
    gyro[1] = -g[2];
    gyro[2] = g[1];
}

// Copy a controller name into cap bytes without splitting a UTF-8 sequence: a name cut mid-character would show as
// garbage in the menu and be written to totk.ini the same way.
static void copy_name(char *dst, size_t cap, const char *src) {
    if (!src) src = "";
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--;   // back off to the start of the character
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}

// Under sdl_lock: the identity of src (motion_source) for the saved bias. Its name, plus a hash of SDL's serial when the pad
// reports one (Switch and PlayStation pads report their Bluetooth address), so two controllers of one model keep their
// own bias; the hash keeps the address out of totk.ini and the log, which players post with bug reports.
static void pad_identity(SDL_Gamepad *src, char *dst, size_t cap) {
    const char *name = SDL_GetGamepadName(src), *serial = SDL_GetGamepadSerial(src);
    char id[160];
    if (serial && *serial) {
        uint32_t h = 2166136261u;   // FNV-1a
        for (const char *c = serial; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
        snprintf(id, sizeof id, "%s #%08x", name ? name : "", h);
    } else snprintf(id, sizeof id, "%s", name ? name : "");
    // Steam's virtual pad takes the name of the controller behind it but sends Steam's corrected motion: its bias
    // is its own (pad_bias_select would otherwise load the raw controller's)
    // A controller read past Steam Input sends what Steam set it to: on the Steam Controller that is motion the
    // controller already corrected, so the bias of the same controller read with Steam closed does not apply either
    if (steam_virtual(src)) strncat(id, " (Steam Input)", sizeof id - strlen(id) - 1);
    else if (steam_hidden_n && steam_hidden_id(SDL_GetGamepadID(src)))
        strncat(id, " (under Steam)", sizeof id - strlen(id) - 1);
    copy_name(dst, cap, id);
}

// Under sdl_lock, for each gamepad the sensor code sees (a first one, or one connected after another went away): the
// previous controller's bias and any attempt still collecting from it are dropped, then the bias saved in totk.ini is
// taken when gyro_bias_pad names this controller. It is taken with gyro_calibration off too: the switch only decides
// whether motion_feed subtracts it, so turning the switch on mid-run applies the saved bias.
static void pad_bias_select(SDL_Gamepad *src) {
    char id[128];
    pad_identity(src, id, sizeof id);
    motion_bias_reset(motion_global());
    const char *saved = cfg_get("TOTK_GYRO_BIAS_PAD");
    int load = saved && !strcmp(saved, id);
    const char *name = load ? SDL_GetGamepadName(src) : NULL;
    plat_mutex_lock(&lock);
    calib_pad_name[0] = 0;
    if (load) copy_name(calib_pad_name, sizeof calib_pad_name, name);
    plat_mutex_unlock(&lock);
    if (load) {
        motion_bias_load(motion_global());
        rt_log("input: gyro bias loaded from totk.ini for %s", name);
    }
}

// Under sdl_lock: the gamepad the sensors are read from, NULL without one. The open pad when it has a gyro and an
// accelerometer, or when Steam hid nothing. Otherwise (Steam's virtual pad, which has neither) the first controller
// Steam hid that has both, looked for once a RESCAN_MS; one without them is not opened again until it reconnects.
static SDL_Gamepad *motion_source(void) {
    static SDL_JoystickID rejected[8];
    if (motion_extra && !SDL_GamepadConnected(motion_extra)) {
        rt_log("input: \"%s\" (motion only) disconnected", SDL_GetGamepadName(motion_extra));
        SDL_CloseGamepad(motion_extra);
        motion_extra = NULL;
    }
    int pad_on = pad && SDL_GamepadConnected(pad);
    // Newer Steam clients give the virtual pad motion too, but already corrected by Steam (and gated by the layout's
    // gyro settings), so the bias calibrated on the raw controller would count twice and the camera drift. Under
    // Steam Input the real controller's raw sensors come first; the virtual pad's are the fallback.
    if (pad_on && has_motion(pad) && !(steam_hidden_n && steam_virtual(pad))) {
        if (motion_extra) { SDL_CloseGamepad(motion_extra); motion_extra = NULL; }
        return pad;
    }
    if (!motion_extra && steam_hidden_n && plat_now_ns() / 1000000u >= next_motion_scan) {
        next_motion_scan = plat_now_ns() / 1000000u + RESCAN_MS;
        int n = 0;
        SDL_JoystickID *ids = SDL_GetGamepads(&n), skip = pad_on ? SDL_GetGamepadID(pad) : 0;
        for (int i = 0; ids && i < n && !motion_extra; i++) {
            int seen = 0;
            for (int r = 0; r < 8; r++) seen |= rejected[r] == ids[i];
            if (ids[i] == skip || seen || !steam_hidden_id(ids[i])) continue;
            SDL_Gamepad *g = SDL_OpenGamepad(ids[i]);
            if (g && has_motion(g)) {
                motion_extra = g;
                rt_log("input: motion from \"%s\" (%04x:%04x), the controller behind Steam Input's virtual gamepad",
                       SDL_GetGamepadName(g), SDL_GetGamepadVendor(g), SDL_GetGamepadProduct(g));
            } else {
                if (g) SDL_CloseGamepad(g);
                memmove(rejected + 1, rejected, sizeof rejected - sizeof rejected[0]);
                rejected[0] = ids[i];
            }
        }
        SDL_free(ids);
    }
    return motion_extra ? motion_extra : pad_on ? pad : NULL;
}

// Under sdl_lock. A controller that has both sensors may fail to enable them while connecting.
// Retry at the discovery cadence without reselecting the calibration or logging on every poll.
static int sensors_ready(SDL_Gamepad *src) {
    static uint64_t retry_at;
    SDL_JoystickID id = SDL_GetGamepadID(src);
    int changed = id != sensor_pad;
    if (!changed) {
        if (sensor_ok || !retry_at || plat_now_ns() < retry_at) return sensor_ok;
    } else {
        sensor_pad = id;
        pad_bias_select(src);
        if (!has_motion(src)) {
            retry_at = 0;
            rt_log("input: \"%s\" has no gyro and accelerometer: the six-axis sensor reads a controller at rest",
                   SDL_GetGamepadName(src));
            sensor_ok = 0;
            return 0;
        }
        // Nothing drains the SDL event queue: no event per sample (the data still updates, SDL_SendJoystickSensor)
        SDL_SetEventEnabled(SDL_EVENT_GAMEPAD_SENSOR_UPDATE, false);
    }
    sensor_ok = SDL_SetGamepadSensorEnabled(src, SDL_SENSOR_GYRO, true) &&
                SDL_SetGamepadSensorEnabled(src, SDL_SENSOR_ACCEL, true);
    if (sensor_ok) {
        retry_at = 0;
        rt_log("input: motion sensors on (gyro %.0f Hz, accelerometer %.0f Hz)",
               (double)SDL_GetGamepadSensorDataRate(src, SDL_SENSOR_GYRO),
               (double)SDL_GetGamepadSensorDataRate(src, SDL_SENSOR_ACCEL));
        motion_restart(motion_global());   // another controller: its own orientation, from its first reading
    } else {
        retry_at = plat_now_ns() + RESCAN_MS * 1000000ull;
        if (changed)
            rt_log("input: \"%s\" has a gyro and an accelerometer but SDL could not turn them on (%s): retrying",
                   SDL_GetGamepadName(src), SDL_GetError());
    }
    return sensor_ok;
}

int input_motion_enabled(void) {
    static int on = -1;
    static unsigned seen;
    unsigned v = cfg_version();
    if (on < 0 || v != seen) {
        seen = v;
        on = cfg_bool("TOTK_MOTION");
    }
    return on;
}

// The gamepad thread: starts SDL, then every PAD_POLL_NS reads the gamepad (scanning for one, opening and closing
// controllers, SDL's device detection) and publishes it in pad_now, and every second pass (250 Hz) feeds the newest gyro
// and accelerometer sample into the fusion. Without a gamepad with sensors, or with motion off (TOTK_MOTION=0, live),
// nothing is fed and the six-axis sensor reads at rest. The game reads pad_now when it polls, so its input is at most
// one pass old.
// With pad_pause, and another program in front, the gamepad stays connected but is published with nothing pressed and
// the sticks centred, and the sensors are not fed: SDL on Linux drops sensor samples then too. Rumble goes on, as SDL
// does not stop it for focus. A button or trigger held when the game is back in front does nothing until it is
// released, like a mouse button held as the capture begins (poll_merged).
#define PAD_POLL_NS 2000000ull
static void pad_main(void *arg) {
    (void)arg;
    plat_mutex_lock(&sdl_lock);
    int ok = sdl_start();
    plat_mutex_lock(&lock);
    state = ok ? 1 : 2;
    plat_mutex_unlock(&lock);
    plat_mutex_unlock(&sdl_lock);
    if (!ok) return;
    int motion = 0;
    uint8_t held[PAD_COUNT + 1] = {0};   // input_pad_pause_gate
    for (unsigned n = 0;; n++) {
        PadState s = {0};
        float a[3], g[3];
        int have = 0;
        plat_mutex_lock(&sdl_lock);
        int on = pad_sample(&s);
        if (motion && !(n & 1)) {
            SDL_Gamepad *src = motion_source();
            have = src && sensors_ready(src) && SDL_GetGamepadSensorData(src, SDL_SENSOR_ACCEL, a, 3) &&
                   SDL_GetGamepadSensorData(src, SDL_SENSOR_GYRO, g, 3);
        }
        plat_mutex_unlock(&sdl_lock);
        int paused = pad_pause && ikb_other_program();
        input_pad_pause_gate(paused, s.pd, held, PAD_COUNT + 1);
        if (paused) memset(s.axis, 0, sizeof s.axis);
        if (held[PAD_ZL]) s.axis[SDL_GAMEPAD_AXIS_LEFT_TRIGGER] = 0;   // the combos and the free camera read the axis
        if (held[PAD_ZR]) s.axis[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER] = 0;
        plat_mutex_lock(&lock);
        pad_now = s;
        pad_now_on = on;
        motion = motion_want;
        plat_mutex_unlock(&lock);
        if (have && !paused && input_motion_enabled()) {
            double acc[3], gyro[3];
            input_motion_axes(a, g, acc, gyro);
            motion_feed(motion_global(), acc, gyro, kern_now_ns());
        }
        plat_wait_ns(PAD_POLL_NS);
    }
}

// Under lock: the sensors are read from now on (the gamepad thread starts with the first poll).
static void motion_request(void) {
    if (!state) start();
    if (motion_want) return;
    motion_want = 1;
    if (!input_motion_enabled()) rt_log("input: motion off (TOTK_MOTION=0); it can be turned on while the game runs");
}

void input_motion_start(void) {
    plat_mutex_lock(&lock);
    motion_request();
    plat_mutex_unlock(&lock);
}

// From the menu: takes sdl_lock (the menu may wait for an SDL call in progress, the game does not).
void input_motion_calibrate(void) {
    plat_mutex_lock(&lock);
    // The menu can run before the game starts the six-axis sensor (the title screen): the sensors start here then.
    if (input_gyro_calibration_enabled() && input_motion_enabled()) motion_request();
    int want = motion_want;
    plat_mutex_unlock(&lock);
    plat_mutex_lock(&sdl_lock);
    const char *why = NULL;
    SDL_Gamepad *src = want && state == 1 ? motion_source() : NULL;
    if (!input_gyro_calibration_enabled()) why = "gyro_calibration is off";
    else if (!input_motion_enabled()) why = "motion is off (TOTK_MOTION=0)";
    else if (state == 3) why = "the gamepad support is still starting";
    else if (state != 1) why = "no SDL gamepad support";
    else if (!src) why = "no gamepad";
    // sensors_ready here, not at the gamepad thread's next look at a new pad: that look selects the pad's bias and
    // would cancel the attempt that starts below.
    else if (!sensors_ready(src))
        why = has_motion(src) ? "motion sensors are not ready yet" : "the gamepad has no gyro and accelerometer";
    if (why) rt_log("input: calibrate gyro ignored: %s", why);
    else {
        char id[128], name[128];
        pad_identity(src, id, sizeof id);
        copy_name(name, sizeof name, SDL_GetGamepadName(src));
        plat_mutex_lock(&lock);
        memcpy(calib_pad_name, name, sizeof calib_pad_name);
        plat_mutex_unlock(&lock);
        motion_calibrate_start(motion_global(), id, kern_now_ns());
        rt_log("input: gyro calibration started on %s", name);
    }
    plat_mutex_unlock(&sdl_lock);
}

int input_gyro_calibration_enabled(void) { return motion_calibration_enabled(); }

int input_motion_calib_state(char *pad, size_t cap) {
    plat_mutex_lock(&lock);
    int st = motion_want && state == 1 ? motion_calib_poll(motion_global(), kern_now_ns()) : MOTION_CALIB_NONE;
    if (pad && cap) snprintf(pad, cap, "%s", calib_pad_name);
    plat_mutex_unlock(&lock);
    return st;
}

void input_shutdown(void) {
    plat_mutex_lock(&sdl_lock);
#if defined(_WIN32) || defined(__linux__)
    rh_shutdown();
#endif
    if (pad) {
        SDL_CloseGamepad(pad);
        pad = NULL;
        sensor_pad = 0;
        sensor_ok = 0;
        plat_xchg32(&pad_layout_shown, -1);
        for (int i = 0; i < 4; i++) plat_xchg32(&pad_labels[i], PAD_LABEL_NONE);
    }
    plat_mutex_unlock(&sdl_lock);
}

int input_hd_vibration(int side, float al, float fl, float ah, float fh) {
#if defined(_WIN32) || defined(__linux__)
    return rh_vibration(side, al, fl, ah, fh);
#else
    (void)side; (void)al; (void)fl; (void)ah; (void)fh;
    return 0;
#endif
}

void input_hd_permit(int on) {
#if defined(_WIN32) || defined(__linux__)
    rh_permit(on);
#else
    (void)on;
#endif
}

void input_hd_set_enabled(int on) {
#if defined(_WIN32) || defined(__linux__)
    rh_set_enabled(on);
    if (on) {
        plat_mutex_lock(&sdl_lock);
        if (state == 1 && pad && !is_steam_virtual_pad(pad) && !rh_is_active(pad)) rh_attach(pad);
        plat_mutex_unlock(&sdl_lock);
    }
#else
    (void)on;
#endif
}

int input_hd_active(void) {
#if defined(_WIN32) || defined(__linux__)
    int active = 0;
    plat_mutex_lock(&sdl_lock);
    if (state == 1 && pad) active = rh_is_active(pad);
    plat_mutex_unlock(&sdl_lock);
    return active;
#else
    return 0;
#endif
}

int input_hd_available(void) {
#if defined(_WIN32) || defined(__linux__)
    return rh_load() != 0;
#else
    return 0;
#endif
}

const char *input_hd_status(void) {
#if defined(_WIN32) || defined(__linux__)
    return rh_status_line();
#else
    return "HD Rumble is not supported on this platform";
#endif
}

static uint32_t hd_dev_mask_for_ids(uint16_t vid, uint16_t pid, SDL_GamepadType gtype) {
    if (vid == 0x057E && (pid == 0x2009 || pid == 0x2069)) return INPUT_HD_DEV_SWITCH;
    if (vid == 0x054C && (pid == 0x0CE6 || pid == 0x0DF2)) return INPUT_HD_DEV_DUALSENSE;
    if (vid == 0x054C && (pid == 0x05C4 || pid == 0x09CC || pid == 0x0BA0)) return INPUT_HD_DEV_DS4;
    if (vid == 0x37D7 && pid == 0x2501) return INPUT_HD_DEV_FLYDIGI;
    if (vid == 0x28DE && (pid == 0x1205 || pid == 0x1302 || pid == 0x1303 || pid == 0x1304)) return INPUT_HD_DEV_STEAM;
    if (gtype == SDL_GAMEPAD_TYPE_XBOXONE || vid == 0x045E) return INPUT_HD_DEV_XBOX;
    return 0;
}

void input_hd_pad_info(uint32_t *dev_mask, int *link, char *name, size_t name_cap) {
    uint32_t mask = 0;
    int lk = INPUT_HD_LINK_NONE;
    if (name && name_cap) name[0] = 0;
    plat_mutex_lock(&sdl_lock);
    if (state == 1 && pad && SDL_GamepadConnected(pad)) {
        uint16_t vid = SDL_GetGamepadVendor(pad);
        uint16_t pid = SDL_GetGamepadProduct(pad);
        SDL_GamepadType gtype = SDL_GetGamepadType(pad);
        int bt = SDL_GetGamepadConnectionState(pad) == SDL_JOYSTICK_CONNECTION_WIRELESS;
        if (!is_steam_virtual_pad(pad)) {
            mask = hd_dev_mask_for_ids(vid, pid, gtype);
        }
        if (mask) {
            lk = bt ? INPUT_HD_LINK_BT : INPUT_HD_LINK_USB;
            if (name && name_cap) copy_name(name, name_cap, SDL_GetGamepadName(pad));
        }
    }
    plat_mutex_unlock(&sdl_lock);
    if (dev_mask) *dev_mask = mask;
    if (link) *link = lk;
}

uint32_t input_hd_connected_devs(void) {
    uint32_t mask = 0;
    plat_mutex_lock(&sdl_lock);
    if (state == 1) {
        if (pad && SDL_GamepadConnected(pad) && !is_steam_virtual_pad(pad)) {
            mask |= hd_dev_mask_for_ids(SDL_GetGamepadVendor(pad), SDL_GetGamepadProduct(pad), SDL_GetGamepadType(pad));
        }
        int n = 0;
        SDL_JoystickID *ids = SDL_GetGamepads(&n);
        for (int i = 0; ids && i < n; i++) {
            uint16_t rv = 0, rp = 0;
            raw_ids(ids[i], &rv, &rp);
            if (rv == 0x28DE && rp == 0x11FF) continue;
            mask |= hd_dev_mask_for_ids(SDL_GetGamepadVendorForID(ids[i]), SDL_GetGamepadProductForID(ids[i]),
                                        SDL_GetGamepadTypeForID(ids[i]));
        }
        SDL_free(ids);
    }
    plat_mutex_unlock(&sdl_lock);
    return mask;
}

void input_hd_test_rumble(void) {
#if defined(_WIN32) || defined(__linux__)
    if (cfg_bool("TOTK_HD_RUMBLE") && rh_test_rumble(220u)) return;
#endif
    input_rumble(32768, 32768, 220);
}
