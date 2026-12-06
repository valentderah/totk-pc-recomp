// Host input for nn::hid (runtime/ov_input.c): an SDL3 gamepad (no SDL window needed), the keyboard and the mouse,
// merged into Switch npad button bits and stick axes. Button order follows libnx HidNpadButton (ISC). The key and pad
// bindings are the tables in input_map.c (totk.ini overrides them). The keyboard and the mouse come from the window
// system's back end (input_wsys.h: input_win.c with Win32, input_sdl.c with SDL), which also owns the cursor capture.
// Keys and their map: docs/controls.md.
// The gamepad also rumbles (input_rumble) and, when it has a gyro and an accelerometer, feeds the six-axis sensor from a
// thread of its own (input_motion_start). Every SDL call on the gamepad is made under `lock`, except the rumble writes (rumble_main).
// A DualSense's right trigger is a bowstring while the bow is in hand (triggers_update): that effect is sent under `lock`
// too, as SDL queues it for its own HID thread and does not wait for the device.
#include <math.h>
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
#include "pad_generic.h"
#include "pad_trigger_effect.h"
#include "prompts_live.h"
#include "prompts_live_file.h"
#include "prompts_switch.h"
#include "ui/menu.h"
#include "vk.h"
#include "platform/platform.h"
#include "sdl_init.h"
#include "gameplay_tweaks.h"
#include "touchpad.h"

enum { STICK_MAX = 32767, STICK_DIR = 16384, TRIGGER_ON = 16384, RESCAN_MS = 1000 };

static PlatMutex lock = PLAT_MUTEX_INIT;
static int state;                    // 0 not started, 1 running, -1 disabled or SDL failed
static volatile int32_t g_block, g_menu;   // text entry / host menu: 0 off, 1 open, 2 waiting for release
// The device the player used last (input_kbm_last): 1 keyboard and mouse, 0 the gamepad. A pad counts once a button is
// down or a stick is past half way (a drifting stick never switches), the mouse once it moved MOUSE_USED raw counts
// within one poll (a slow deliberate move does; a desk bump does not), the keyboard with any key or mouse button.
enum { PAD_USED = 16384, MOUSE_USED = 6 };
static volatile int32_t g_kbm_last = 1;
int input_kbm_last(void) { return __atomic_load_n(&g_kbm_last, __ATOMIC_RELAXED); }
int input_gameplay_active(void) { return !g_menu && !g_block && ikb_foreground() && ikb_captured(); }
static SDL_Gamepad *pad;
static int pad_kind_of(SDL_GamepadType type);
static SDL_GamepadType pad_type_for_id(SDL_JoystickID id);

// The prompt style the input method the player activated last calls for (prompts_switch.h). The poll feeds it, under
// `lock`: the open pad's presses, trigger and stick crossings and touchpad finger (pad_read), the keyboard and the
// mouse's buttons and real motion (poll_merged). Any thread reads the result (input_prompts_active); the live prompts
// follow it (prompts_live.c). While a text entry is open the switch is blocked (prompts_switch_block): the style stays
// what it was when it opened. The settings menu does not block it: keys, mouse and pad used in the menu count, so the menu's
// "now:" note follows them (window keys never count, prompts_switch.h).
static PromptsSwitch psw = {.style = PROMPTS_NINTENDO, .want = -1};
static volatile int32_t g_prompts_style = PROMPTS_NINTENDO;
static volatile int32_t psw_on;            // the live prompts run (input_prompts_initial): the poll feeds psw and logs its changes
static int psw_pad_style = PROMPTS_XBOX;   // the open gamepad's style (input_prompts_for_pad), set where it is opened
static int psw_travel_valid;               // psw_travel_seen follows the mouse while the window is in front
static uint32_t psw_travel_seen;
// The touchpad moves the pointer through ikb_pointer_move, which the SDL back end warps: SDL reports a warp as mouse
// motion (input_sdl.c, mouse_travel). For this long after the finger moved it the mouse's counts are not fed.
static uint64_t psw_inject_until;
enum { PSW_INJECT_NS = 100000000 };

int input_prompts_active(void) { return __atomic_load_n(&g_prompts_style, __ATOMIC_RELAXED); }

// Under lock, after a call into psw: a change goes to the readers and, at most once a second, to the log.
static void psw_note(int changed) {
    if (!changed) return;
    __atomic_store_n(&g_prompts_style, psw.style, __ATOMIC_RELAXED);
    static uint64_t logged;
    uint64_t now = plat_now_ns();
    if (logged && now - logged < 1000000000ull) return;
    logged = now;
    static const char *const names[] = {"nintendo", "xbox", "playstation", "pc"};
    rt_log("input: prompts follow %s (%s)", names[psw.style],
           psw.style == PROMPTS_PC ? "keyboard and mouse" : pad ? SDL_GetGamepadName(pad) : "gamepad");
}

// The style shown before any use: the one prompts = auto picked at start (runtime/romfs.c romfs_prompts_pick), else
// Nintendo's. PROMPTS_AUTO and values outside the four styles are ignored. Any thread. romfs.c overlay_init calls this
// only when the live folder stays loaded, and from then on the poll feeds the switch: without the live prompts nothing
// follows the input in use, so nothing is tracked or logged.
void input_prompts_initial(int style) {
    if (style < PROMPTS_NINTENDO || style > PROMPTS_PC) return;
    plat_mutex_lock(&lock);
    prompts_switch_set(&psw, style);
    __atomic_store_n(&g_prompts_style, psw.style, __ATOMIC_RELAXED);
    __atomic_store_n(&psw_on, 1, __ATOMIC_RELAXED);
    plat_mutex_unlock(&lock);
}
static uint64_t next_scan;
static volatile int32_t rumble_ready;   // the open gamepad has rumble motors (what input_rumble returns)
static void rumble_cancel(void);
static void triggers_release(void);
static int triggers_snapshot(void);
static void triggers_update(int snapshot);
static int pad_rumble;               // the open gamepad has rumble motors
static int pad_ds;                   // ... and is a DualSense (SDL's PS5 type: also the Edge) that takes the trigger effect
static int trig_sent = -1;           // the right trigger's effect sent to the open gamepad: -1 unknown, 0 off, 1 bowstring
static int trig_closed;              // input_exit ran: the trigger gets no effect any more
static volatile int32_t pad_labels[4];  // ... and the labels of its south, east, west, north buttons (PAD_LABEL_*), any thread
static int pad_east_a;               // ... and labels its east face button A (Nintendo layout under TOTK_PAD_LAYOUT=auto)
static int pad_layout = -1;          // PAD_LAYOUT_* in effect for the open gamepad, -1 to pick again; live (cfg_version)
static unsigned pad_layout_seen;
static volatile int32_t pad_layout_shown = -1;   // pad_layout for the menu (any thread), -1 without a gamepad
// Steam Input: a game Steam starts gets SDL_GAMECONTROLLER_IGNORE_DEVICES, the vendor/product pairs of the controllers
// Steam reads itself, and sees Steam's virtual gamepad in their place. That pad has no motion sensors, so a Steam
// Controller, a Steam Deck or a DualSense under Steam Input gives no gyro. steam_reveal keeps the list here and clears
// the hint: the buttons and sticks still come from the virtual pad (scan_pads skips the listed devices, so Steam's
// remapping holds and nothing is read twice), and only the sensors come from the real controller (motion_source).
enum { STEAM_HIDDEN_MAX = 64 };
static uint16_t steam_hidden[STEAM_HIDDEN_MAX][2];   // vendor, product
static int steam_hidden_n;
static SDL_Gamepad *motion_extra;    // the hidden controller opened for its sensors only, NULL none
static int pad_hidden;               // the open gamepad is a controller Steam hid (scan_pads' fallback)
static int pad_generic;              // the open gamepad has a generic mapping (open_generic_pad); scan_pads looks for a real one
static uint64_t next_motion_scan;
static SDL_JoystickID sensor_pad;    // the gamepad whose sensors the motion thread set up, 0 none
static int sensor_ok;                // ... and it has both sensors, enabled
static int motion_thread;            // 0 not started, 1 running, -1 off (TOTK_MOTION=0, no SDL)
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
static int script_mixed;             // the script has timed lines: its untimed ones end where the world clock starts
static int32_t script_mouse[2];      // one-shot raw counts (a script's MOUSE lines, the touchpad on the map), consumed by the camera hook; under lock
static int32_t script_wheel;         // one-shot wheel notches, taken with the real ones (wheel_stick); under lock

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
        char *h = strchr(line, '#');
        if (h) *h = 0;
        char name[32];
        double at;
        int off = 0, timed = line[0] == '@';
        if (sscanf(line + timed, "%lf %31s%n", &at, name, &off) < 2 || at < 0) continue;
        off += timed;
        double unit = timed ? 1000.0 : 1.0;   // ms to us, or presents
        ScriptEv e = {.at = (uint64_t)(at * unit + 0.5), .hold = timed ? 66667 : 4, .bit = -1, .timed = timed};
        long a, b;
        double c;
        if (!strcmp(name, "QUICKSAVE") || !strcmp(name, "QUICKLOAD")) {
            e.stick = name[5] == 'S' ? 5 : 6, e.hold = 1;   // once, as quicksave's keys
            snprintf(e.text, sizeof e.text, "%s", name);
        } else if (!strcmp(name, "PROMPTS")) {   // forces a live prompts variant (prompts_live.c) from then on
            char style[32];
            int v = sscanf(line + off, "%31s", style) == 1 ? prompts_live_variant_by_name(style) : -1;
            if (v < 0) { rt_log("input: script line %d: PROMPTS needs nintendo, xbox, xbox-label, playstation, playstation-xbox or pc", ln); continue; }
            e.stick = 7, e.x = v, e.hold = 1;
            snprintf(e.text, sizeof e.text, "PROMPTS %s", prompts_live_variant_name(v));
        } else if (!strcmp(name, "WHEEL")) {
            if (sscanf(line + off, "%ld", &a) != 1) { rt_log("input: script line %d: WHEEL needs notches", ln); continue; }
            e.stick = 4, e.x = (int32_t)a, e.hold = 1;   // one turn, never held
            snprintf(e.text, sizeof e.text, "WHEEL %d", e.x);
        } else if (!strcmp(name, "MOUSE") || !strcmp(name, "LSTICK") || !strcmp(name, "RSTICK")) {
            int n = sscanf(line + off, "%ld %ld %lf", &a, &b, &c);
            if (n < 2) { rt_log("input: script line %d: %s needs x y [hold]", ln, name); continue; }
            e.stick = name[0] == 'M' ? 3 : name[0] == 'L' ? 1 : 2; e.x = (int32_t)a; e.y = (int32_t)b;
            if (e.stick == 3) e.hold = 1;   // a displacement, never a held speed
            if (n >= 3 && c > 0) e.hold = (uint64_t)(c * unit + 0.5);
            snprintf(e.text, sizeof e.text, "%s %d %d", name, e.x, e.y);
        } else {
            for (size_t i = 0; i < sizeof script_buttons / sizeof *script_buttons; i++)
                if (!strcmp(name, script_buttons[i].name)) e.bit = script_buttons[i].bit;
            if (e.bit < 0) { rt_log("input: script line %d: unknown button %s", ln, name); continue; }
            if (sscanf(line + off, "%lf", &c) == 1 && c > 0) e.hold = (uint64_t)(c * unit + 0.5);
            snprintf(e.text, sizeof e.text, "%s", name);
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
        if (e->stick == 7) prompts_live_force(e->x);
        else if (e->stick >= 5) quicksave_request(e->stick == 6);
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
// segment, so a played session replays as a script. A stick segment ends when an axis moves by more than REC_STICK_STEP.
// An event that begins on the world clock is written timed ("@<ms>", hold in ms), one before it in ticks
// (frame_step_ticks). When the world clock starts, held buttons and sticks are cut there and go on as timed events.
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
    if (w >= 0 && rec_last_w < 0) {   // the world clock starts: what is held goes on as timed events from @0
        for (int i = 0; i < 16; i++)
            if (rec_down[i]) {
                rec_line(rec_down[i] - 1, -1, fr, -1, script_buttons[i].name);
                rec_down[i] = fr + 1, rec_down_w[i] = w;
                wrote = 1;
            }
        for (int s = 0; s < 2; s++)
            if (rec_stick_from[s]) {
                rec_close_stick(s, fr, -1);
                rec_stick_from[s] = fr + 1, rec_stick_w[s] = w;
                wrote = 1;
            }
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
        if (!moved) continue;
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


// ---- walk key: the keyboard's stick samples scaled down while a key is held (TOTK_WALK_KEY, TOTK_WALK_SCALE)
// A keyboard key is all or nothing, so every keyboard-driven stick sample is +/-32767 and the game only ever sees a
// full tilt. Holding this key scales those two samples, which gives the half tilt a gamepad gets from its analog range,
// so the keyboard can walk as well as run. yuzu and eden do the same with their modifier and modifier_scale settings.
// Only the keyboard is scaled: the gamepad's axes and the mouse camera sample their own values.
static int walk_key = KEY_NONE;        // TOTK_WALK_KEY as a KEY_*, KEY_NONE = off; live (cfg_version)
static float walk_scale = 0.51f;       // TOTK_WALK_SCALE, 0.2 to 0.9; live (cfg_version)
static unsigned walk_seen = ~0u;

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

static void walk_get(void) {
    unsigned ver = cfg_version();
    if (ver == walk_seen) return;
    walk_seen = ver;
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
static void mouse_camera(int32_t out[2], int selector) {
    static uint64_t frame = ~0ull, t0;
    static int32_t held[2];
    static int was_selector;
    static float cursor[2];
    static InputMouseRow row;
    uint64_t now = plat_now_ns();
    int32_t dx, dy;
    if (!input_direct_mouse_enabled() || !ikb_captured()) selector = 0;
    __atomic_store_n(&mouse_selector, selector, __ATOMIC_RELAXED);
    if (selector) {
        if (was_selector != selector) cursor[0] = cursor[1] = 0, row = (InputMouseRow){0};
        was_selector = selector;
        ikb_mouse_take(&dx, &dy);
        if (selector == 1) input_direct_mouse_radial(dx, dy, mouse_sens_get(), cursor, out);
        else input_direct_mouse_row(dx, mouse_sens_get(), now, &row, out);
        held[0] = held[1] = 0; frame = ~0ull;
        return;
    }
    if (was_selector) {
        was_selector = 0; cursor[0] = cursor[1] = 0; row = (InputMouseRow){0};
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

// One gamepad stick through the dead zone; SDL's Y grows downwards, the Switch's upwards.
static void stick(SDL_GamepadAxis ax, SDL_GamepadAxis ay, float dead, int32_t out[2]) {
    input_pad_stick(SDL_GetGamepadAxis(pad, ax), -(int32_t)SDL_GetGamepadAxis(pad, ay), dead, out);
}

// Before SDL_Init: keep the controllers Steam hid (steam_hidden) and let SDL open them. The list is
// "0xVVVV/0xPPPP,..." (SDL's own format). With motion off (TOTK_MOTION=0 at start) Steam's list stays in force.
static void steam_reveal(void) {
    const char *e = getenv("SDL_GAMECONTROLLER_IGNORE_DEVICES");
    if (!e || !*e || !cfg_bool("TOTK_MOTION")) return;
    for (const char *s = e; *s && steam_hidden_n < STEAM_HIDDEN_MAX;) {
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
    if (!steam_hidden_n) return;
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

static int steam_hidden_ids(uint16_t v, uint16_t p) {
    for (int i = 0; i < steam_hidden_n; i++)
        if (steam_hidden[i][0] == v && steam_hidden[i][1] == p) return 1;
    return 0;
}

static int steam_hidden_id(SDL_JoystickID id) {
    uint16_t v, p;
    raw_ids(id, &v, &p);
    return steam_hidden_ids(v, p);
}


// Steam's virtual gamepad: Valve's vendor id with product 0x11ff in the device's own ids (raw_ids; SDL's
// SDL_IsJoystickSteamVirtualGamepad is not public)
static int steam_virtual_id(SDL_JoystickID id) {
    uint16_t v, p;
    raw_ids(id, &v, &p);
    return v == 0x28de && p == 0x11ff;
}

static int steam_virtual(SDL_Gamepad *g) {
    return steam_virtual_id(SDL_GetGamepadID(g));
}

static int has_motion(SDL_Gamepad *g) {
    return SDL_GamepadHasSensor(g, SDL_SENSOR_GYRO) && SDL_GamepadHasSensor(g, SDL_SENSOR_ACCEL);
}

// SDL lists as gamepads only the joysticks it has a mapping for (its built-in list, SDL_GAMECONTROLLERCONFIG and
// gamecontrollerdb.txt), so an older DirectInput or HID pad stays unopened. When scan_pads found no mapped gamepad,
// open_generic_pad takes the first joystick that could be a gamepad (type unknown or gamepad, at least 2 axes and 4
// buttons; wheels and flight sticks SDL knows as such, guitars, drums and the like stay out), registers a guessed
// mapping for it (pad_generic_mapping) and opens it. Steam-hidden controllers stay with scan_pads. A joystick that
// fails once is not tried again (ids are not reused), so the rescan every RESCAN_MS stays quiet; a registered mapping
// stays, so the joystick is a plain gamepad from then on, also after a reconnect, and pad_generic_named knows it by
// the name the mapping gives it.
//
// A device SDL types as unknown can also be a flight stick or a wheel with pedals; the usual sign is an axis that
// rests off centre (a throttle at one end, pedals at -32768), which as a stick would hold the camera or Link at full
// tilt. generic_pad_try therefore refuses a joystick whose axes 0 to 3 do not rest within AXIS_REST_MAX (a quarter of
// full tilt) of the centre. A device that rests centred passes that check.
enum { REFUSED_MAX = 64, OPEN_FAILED_MAX = 16, AXIS_REST_MAX = 8192 };
static SDL_JoystickID refused[REFUSED_MAX];          // joysticks open_generic_pad turned down, newest first
static SDL_JoystickID open_failed[OPEN_FAILED_MAX];  // gamepads SDL_OpenGamepad failed on, newest first

static int ring_has(const SDL_JoystickID *ring, int len, SDL_JoystickID id) {
    for (int k = 0; k < len; k++)
        if (ring[k] == id) return 1;
    return 0;
}

static void ring_add(SDL_JoystickID *ring, int len, SDL_JoystickID id) {
    memmove(ring + 1, ring, (size_t)(len - 1) * sizeof ring[0]);
    ring[0] = id;
}

static int id_refused(SDL_JoystickID id) { return ring_has(refused, REFUSED_MAX, id); }
static int id_open_failed(SDL_JoystickID id) { return ring_has(open_failed, OPEN_FAILED_MAX, id); }

// The gamepad has the generic mapping this file registered (once registered, SDL lists it among the gamepads).
static int generic_pad_id(SDL_JoystickID id) { return pad_generic_named(SDL_GetGamepadNameForID(id)); }

// The registering and opening for one joystick; NULL when it is not shaped like a gamepad, rests off centre or SDL
// refuses. The caller remembers the id as refused then.
static SDL_Gamepad *generic_pad_try(SDL_JoystickID id, SDL_GUID guid, uint16_t v, uint16_t p) {
    const char *name = SDL_GetJoystickNameForID(id);
    // SDL_OpenJoystick runs the driver's first update (a DirectInput device reads its full state there), so the
    // initial state of each axis is its rest position. The handle stays open until SDL_OpenGamepad has its own: SDL
    // reuses an open joystick, where a second open of a DirectInput device would take the device again.
    SDL_Joystick *joy = SDL_OpenJoystick(id);
    if (!joy) return NULL;
    int axes = SDL_GetNumJoystickAxes(joy), buttons = SDL_GetNumJoystickButtons(joy), hats = SDL_GetNumJoystickHats(joy);
    int rest[6], off = -1;
    for (int i = 0; i < 6; i++) {
        Sint16 s;
        rest[i] = i < axes && SDL_GetJoystickAxisInitialState(joy, i, &s) ? s : i < 4 ? 0 : PAD_GENERIC_REST_UNKNOWN;
        if (i < 4 && off < 0 && (rest[i] > AXIS_REST_MAX || rest[i] < -AXIS_REST_MAX)) off = i;
    }
    char text[33], mapping[1024];
    SDL_GUIDToString(guid, text, sizeof text);
    SDL_Gamepad *g = NULL;
    if (off >= 0) {
        rt_log("input: \"%s\" %04x:%04x is not taken as a gamepad: axis %d rests at %d (a flight stick, wheel or similar)",
               name ? name : "?", v, p, off, rest[off]);
    } else if (pad_generic_mapping(mapping, sizeof mapping, text, name, axes, buttons, hats, rest[4], rest[5])) {
        if (SDL_AddGamepadMapping(mapping) < 0 || !(g = SDL_OpenGamepad(id)))
            rt_log("input: \"%s\" %04x:%04x: the generic mapping was not accepted (%s)", name ? name : "?", v, p, SDL_GetError());
        else
            rt_log("input: \"%s\" %04x:%04x has no SDL mapping; using a generic one: %s (if it is wrong, add this "
                   "controller's line to gamecontrollerdb.txt next to totk.exe, or move buttons with bind_ lines; "
                   "docs/controls.md, \"Other controllers\")", name ? name : "?", v, p, mapping);
    }
    SDL_CloseJoystick(joy);
    return g;
}

static SDL_Gamepad *open_generic_pad(void) {
    SDL_Gamepad *g = NULL;
    int n = 0;
    SDL_JoystickID *ids = SDL_GetJoysticks(&n);
    for (int i = 0; ids && i < n && !g; i++) {
        SDL_JoystickID id = ids[i];
        SDL_JoystickType type = SDL_GetJoystickTypeForID(id);
        if (SDL_IsGamepad(id) || (type != SDL_JOYSTICK_TYPE_UNKNOWN && type != SDL_JOYSTICK_TYPE_GAMEPAD)) continue;
        SDL_GUID guid = SDL_GetJoystickGUIDForID(id);
        uint16_t v, p;
        SDL_GetJoystickGUIDInfo(guid, &v, &p, NULL, NULL);
        if (id_refused(id) || steam_hidden_ids(v, p)) continue;
        g = generic_pad_try(id, guid, v, p);
        if (!g) ring_add(refused, REFUSED_MAX, id);
    }
    SDL_free(ids);
    return g;
}

// 0 for a gamepad SDL has a mapping for, 1 for one Steam hid (scan_pads' fallback), 2 for a joystick that has the
// generic mapping open_generic_pad registered: scan_pads takes them in this order.
static int pad_rank(SDL_JoystickID id) { return generic_pad_id(id) ? 2 : steam_hidden_id(id); }

// A gamepad Steam did not hide is connected (Steam's virtual pad, or another controller), not one with a generic mapping.
static int unhidden_pad_present(void) {
    int n = 0, found = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int i = 0; ids && i < n && !found; i++) found = pad_rank(ids[i]) == 0 && !id_refused(ids[i]);
    SDL_free(ids);
    return found;
}

// A gamepad with a real mapping (or Steam's) is connected and opens: the generic pad gives way to it. One that failed
// to open does not count, or the generic pad would be closed for nothing every second.
static int mapped_pad_present(void) {
    int n = 0, found = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int i = 0; ids && i < n && !found; i++) found = pad_rank(ids[i]) < 2 && !id_refused(ids[i]) && !id_open_failed(ids[i]);
    SDL_free(ids);
    return found;
}

// gamecontrollerdb.txt next to totk.exe: SDL GameControllerDB lines the player added for controllers SDL lacks. Read
// after SDL_Init, which has taken SDL_GAMECONTROLLERCONFIG already; a line for the same controller replaces SDL's.
// SDL_AddGamepadMappingsFromFile returns the number of new mappings: a line that replaces a mapping SDL had (its
// built-in ones included) is applied but not counted, and a line without a comma after its platform field is skipped.
static void load_mapping_file(void) {
    static const char file[] = "gamecontrollerdb.txt";
    char path[PLAT_PATH_MAX];
    if (!plat_exe_path(path, sizeof path)) return;
    char *cut = plat_last_sep(path);
    if (!cut || cut + 1 + sizeof file > path + sizeof path) return;
    memcpy(cut + 1, file, sizeof file);
    if (!plat_file_exists(path)) return;
    int n = SDL_AddGamepadMappingsFromFile(path);
    if (n < 0) rt_log("input: %s could not be read (%s)", file, SDL_GetError());
    else rt_log("input: %d new gamepad mapping(s) from %s", n, file);
}

// Open the first gamepad when none is open or the open one went away; logs once per change. A controller Steam hid
// (steam_hidden) is taken only when no other gamepad is there, e.g. while Steam's virtual pad is not up yet, and gives
// way to the virtual pad once it is (pad_physical looks again every RESCAN_MS while pad_hidden): otherwise Steam's
// remapping would be lost for the session. The hidden controller then stays open for its sensors (motion_extra), so
// its bias and orientation go on. A pad that open_generic_pad gave a guessed mapping (pad_generic) likewise gives way to
// a gamepad with a real mapping that shows up later (a Bluetooth pad, Steam's virtual pad): the generic one is closed
// like a disconnected pad below, and the loop opens the newcomer, since it takes the generic joysticks last.
static void scan_pads(void) {
    int gave_way = 0;
    if (pad && SDL_GamepadConnected(pad)) {
        if (pad_generic) {
            if (!mapped_pad_present()) return;
            gave_way = 1;
            rt_log("input: a gamepad with a mapping is connected: buttons move to it from the generic \"%s\"",
                   SDL_GetGamepadName(pad));
        } else {
            if (!pad_hidden || !unhidden_pad_present()) return;
            rt_log("input: Steam Input's virtual gamepad is up: buttons move to it from \"%s\"", SDL_GetGamepadName(pad));
            triggers_release();
            if (!motion_extra && has_motion(pad)) motion_extra = pad;
            else SDL_CloseGamepad(pad);
            pad = NULL;
            pad_hidden = 0;
            plat_xchg32(&rumble_ready, 0);
            rumble_cancel();
        }
    }
    if (pad) {
        pad_generic = 0;
        plat_xchg32(&rumble_ready, 0);
        rumble_cancel();
        triggers_release();
        SDL_CloseGamepad(pad); pad = NULL; sensor_pad = 0; sensor_ok = 0;
        // Its bias and an attempt collecting from it go with it; the next pad gets its own in pad_bias_select.
        motion_bias_reset(motion_global());
        calib_pad_name[0] = 0;
        plat_xchg32(&pad_layout_shown, -1);
        for (int i = 0; i < 4; i++) plat_xchg32(&pad_labels[i], PAD_LABEL_NONE);
        if (!gave_way) rt_log("input: gamepad disconnected");
    }
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int pass = 0; pass < 3 && !pad; pass++)
        for (int i = 0; ids && i < n && !pad; i++)
            if (pad_rank(ids[i]) == pass && !id_refused(ids[i])) {
                // The controller motion_source holds for its sensors serves as the pad too: one open handle
                if (motion_extra && SDL_GetGamepadID(motion_extra) == ids[i]) { pad = motion_extra; motion_extra = NULL; }
                else pad = SDL_OpenGamepad(ids[i]);
                if (!pad && !id_open_failed(ids[i])) {
                    // Tried again at each rescan while no pad is open, but logged once
                    rt_log("input: gamepad \"%s\" could not be opened (%s)", SDL_GetGamepadNameForID(ids[i]), SDL_GetError());
                    ring_add(open_failed, OPEN_FAILED_MAX, ids[i]);
                }
            }
    SDL_free(ids);
    if (!pad) pad = open_generic_pad();
    if (!pad) {
        pad_east_a = 0;   // no gamepad: east is not labelled A, so layout_effect_update picks the Xbox layout again
        return;
    }
    pad_hidden = steam_hidden_n && steam_hidden_id(SDL_GetGamepadID(pad));
    pad_generic = generic_pad_id(SDL_GetGamepadID(pad));
    pad_rumble = SDL_GetBooleanProperty(SDL_GetGamepadProperties(pad), SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
    plat_xchg32(&rumble_ready, pad_rumble);
    pad_ds = SDL_GetGamepadType(pad) == SDL_GAMEPAD_TYPE_PS5;
    psw_pad_style = input_prompts_for_pad(pad_kind_of(pad_type_for_id(SDL_GetGamepadID(pad))));
    prompts_switch_pad_lost(&psw);   // what this pad holds as it opens is no press
    trig_sent = -1;
    pad_east_a = SDL_GetGamepadButtonLabel(pad, SDL_GAMEPAD_BUTTON_EAST) == SDL_GAMEPAD_BUTTON_LABEL_A;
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
    pad_layout = -1;
    int motion = SDL_GamepadHasSensor(pad, SDL_SENSOR_GYRO) && SDL_GamepadHasSensor(pad, SDL_SENSOR_ACCEL);
    uint16_t rv, rp;
    raw_ids(SDL_GetGamepadID(pad), &rv, &rp);
    rt_log("input: gamepad \"%s\" %04x:%04x%s (%s, %s, east button %s)", SDL_GetGamepadName(pad), rv, rp,
           steam_virtual(pad) ? " Steam Input" : "", pad_rumble ? "rumble" : "no rumble",
           motion ? "gyro and accelerometer" : "no motion sensors", pad_east_a ? "labelled A" : "not labelled A");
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

// The layout pad_layout_get picks, kept for input_pad_layout_in_effect (the live prompts read it every poll) without
// pad_layout_get's other effects: no log, and pad_layout_shown stays -1 without a gamepad. Under lock, each poll; the
// pick is made again when a setting or the open pad's east label changed.
static volatile int32_t layout_effect = -1;
static unsigned layout_effect_seen = ~0u;
static int layout_effect_east = -1;
static void layout_effect_update(void) {
    unsigned ver = cfg_version();
    if (ver == layout_effect_seen && layout_effect_east == pad_east_a) return;
    layout_effect_seen = ver, layout_effect_east = pad_east_a;
    plat_xchg32(&layout_effect, input_pad_layout_pick(cfg_value("TOTK_PAD_LAYOUT"), pad_east_a));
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

static int input_off(void) {
    const char *e = cfg_get("TOTK_INPUT");
    return e && !strcmp(e, "none");
}

// What SDL needs set before its gamepad subsystem starts, for start() and for the look input_pad_kind_now takes before
// input starts (which quits the subsystem again). Runs once: a second call would read the Steam list into steam_hidden
// twice. What it sets outlives that quit: SDL_QuitSubSystem leaves the hints, only SDL_Quit clears them (SDL.c). Under
// lock.
static void sdl_prepare(void) {
    static int done;
    if (done) return;
    done = 1;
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
    // drops events for focus there and the Steam check is left out: the hint stays as it was.
#ifdef _WIN32
    int under_steam = 0;
#else
    const char *gid = getenv("SteamGameId"), *ogid = getenv("SteamOverlayGameId");
    int under_steam = (gid && *gid) || (ogid && *ogid);
#endif
    const char *bg = cfg_value("TOTK_PAD_BACKGROUND");
    if (input_pad_background_pick(bg, under_steam)) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    else
        rt_log("input: the gamepad pauses while the window has no focus (%s)",
               strcmp(bg, "0") ? "Steam started the game; pad_background = 1 keeps it" : "pad_background = 0");
}

static void start(void) {
    binds_refresh();
    if (input_off()) { state = -1; rt_log("input: disabled (TOTK_INPUT=none)"); return; }
    sdl_prepare();
    if (!sdl_init_subsystem(SDL_INIT_GAMEPAD)) { state = -1; rt_log("input: SDL gamepad init failed (%s), keyboard only", SDL_GetError()); }
    else state = 1;
    if (state == 1) load_mapping_file();
    if (state == 1) test_pad_attach();
    if (state == 1) {
        scan_pads();
        if (!pad) rt_log("input: no gamepad (keyboard only until one is connected)");
    }
    if (state == -1) state = 2;   // keyboard only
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

// After the keys, the gamepad and the script: where the wheel goes this poll (b holds the script's D-pad too, so a
// scripted strip takes scripted notches). Under lock.
static void wheel_route(uint64_t *bp, int32_t sl[2], int32_t sr[2]) {
    uint64_t b = *bp;
    int32_t real = state > 0 ? ikb_wheel_take() : 0, notches = real + script_wheel;   // the script's under TOTK_INPUT=none too
    script_wheel = 0;
    if (menu_is_open()) notches = 0;
    if (real && notches) {
        __atomic_store_n(&g_kbm_last, 1, __ATOMIC_RELAXED);   // the pointer comes to a menu the wheel turns in
        rec_wheel(real);
    }
    // A strip is its D-pad direction held with its screen open; with the menu cursor off (the screens not read,
    // menu_cursor_shortcut -1) the buttons alone decide, as for the mouse's selectors
    int sc = b & (1ull << B_UP | 1ull << B_LEFT | 1ull << B_RIGHT) && !(b & 1ull << B_L) ? menu_cursor_shortcut() : 0;
    int strip = sc == -1 || sc == 1 || (sc == 0 && menu_cursor_strip());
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

// ---- touchpad as a mouse (TOTK_TOUCHPAD_MOUSE, docs/controls.md "Mouse in the game's menus")
// The touchpad of a DualSense or DualShock 4 moves the pointer of the game's menus and the map's cursor as the mouse
// does, and its click is the left mouse button there. It acts only where the mouse has a use (menu_cursor.c finds the
// screens): in a menu with the focus box, and on the Purah Pad's map. Elsewhere it does nothing, and the click keeps its
// binding. All of it under `lock`, inside the gamepad's poll (pad_read).
static TouchFinger tp_prev;      // the finger at the previous poll
static float tp_rem[2];          // the parts of a count the map's motion has not given yet
static int tp_held, tp_left;     // the click is down; it went down where it is the left mouse button, until released
static int tp_moved;             // the finger has travelled TOUCHPAD_USE since the pad was last used, where it acts: the mouse is in use (input_kbm_last)
static float tp_sum;             // how far it has travelled (touchpad_moved); zeroed by a lift and by pad use (poll_merged)
static float tp_pad_sum;         // the same for the pad in use (psw): zeroed by a lift and each time it counts, wherever the touchpad acts
static int tp_pad_moved;         // the finger moved TOUCHPAD_USE at this poll: a use of the pad (touchpad_poll, read by pad_read)
static volatile int32_t g_tp_left;   // tp_left for menu_cursor.c, which reads the mouse's buttons on the game thread
int input_touchpad_left(void) { return __atomic_load_n(&g_tp_left, __ATOMIC_RELAXED); }

static int touchpad_mouse_on(void) {
    static int on = -1;
    static unsigned seen;
    unsigned v = cfg_version();
    if (on < 0 || v != seen) {
        seen = v;
        on = cfg_bool("TOTK_TOUCHPAD_MOUSE");
    }
    return on;
}

static void touchpad_reset(void) {
    memset(&tp_prev, 0, sizeof tp_prev);
    tp_held = tp_left = tp_moved = tp_pad_moved = 0;
    tp_sum = tp_pad_sum = 0;
    __atomic_store_n(&g_tp_left, 0, __ATOMIC_RELAXED);
}

// After SDL_UpdateGamepads, before the buttons are mapped: moves what the finger moves, and takes the touchpad click
// out of pd while it is the left mouse button (poll_merged and menu_cursor_poll read it as that). A click that went down
// elsewhere keeps its binding until it is released, and one that went down here keeps being the mouse's. A touchpad that
// has a binding (bind_touchpad) is never the left button: its click stays on the binding, only the motion acts.
// Menus: the pointer moves through the window system (ikb_pointer_move), so menu_cursor.c sees it as the mouse's.
// Map: raw counts like the mouse's go where its counts go (script_mouse, taken by mouse_camera), so the map's cursor
// moves as with the mouse and mouse_sens scales them.
static void touchpad_poll(uint8_t pd[PAD_COUNT]) {
    TouchFinger now = {0};
    bool down = false;
    float x = 0, y = 0, pressure = 0;
    if (SDL_GetNumGamepadTouchpads(pad) > 0 && SDL_GetGamepadTouchpadFinger(pad, 0, 0, &down, &x, &y, &pressure))
        now = (TouchFinger){down, x, y};
    float d[2];
    touchpad_delta(&tp_prev, &now, d);
    int map = menu_cursor_map(), pointer = menu_cursor_pointer();
    int on = touchpad_mouse_on() && !g_menu && !g_block && !quicksave_busy() && ikb_foreground() &&
             (map || menu_cursor_menu());
    // Motion moves the pointer and the map's cursor however small, but only a finger that has travelled TOUCHPAD_USE
    // counts as the mouse in use: a resting thumb's jitter would otherwise bring the pointer back and take the focus
    // from the d-pad. The pad's height is shorter on a DualShock 4.
    float aspect = SDL_GetGamepadType(pad) == SDL_GAMEPAD_TYPE_PS4 ? TOUCHPAD_ASPECT_DS4 : TOUCHPAD_ASPECT;
    int moving = on && (d[0] || d[1]);
    if (!tp_prev.down) tp_sum = tp_pad_sum = 0;
    tp_moved = moving && touchpad_moved(&tp_sum, d, aspect);
    // The finger on the touchpad is the pad in use wherever the touchpad acts, and keeps PlayStation prompts
    tp_pad_moved = (d[0] || d[1]) && touchpad_moved(&tp_pad_sum, d, aspect);
    if (tp_pad_moved) tp_pad_sum = 0;
    if (moving) {
        if (map) {
            if (ikb_captured()) {
                script_mouse[0] += touchpad_counts(&tp_rem[0], d[0], TOUCHPAD_MAP_COUNTS);
                script_mouse[1] += touchpad_counts(&tp_rem[1], d[1], TOUCHPAD_MAP_COUNTS / aspect);
            }
        } else if (pointer) {
            ikb_pointer_move(d[0] * TOUCHPAD_MENU_SWIPE, d[1] * TOUCHPAD_MENU_SWIPE);
            psw_inject_until = plat_now_ns() + PSW_INJECT_NS;
        }
    }
    // The click is the mouse's only where a mouse click acts: with the menu's pointer shown (a pad player's first
    // touch brings it) or on the map with the cursor captured (poll_merged ignores the left button otherwise); while the
    // pointer is hidden, or the touchpad has a binding, it is whatever it is bound to, as the mouse's is
    uint8_t one[PAD_COUNT] = {0};
    one[PAD_TOUCHPAD] = 1;
    int bound = pd[PAD_TOUCHPAD] && input_map_pad_buttons(one, pad_layout_get()) != 0;
    if (touchpad_click(&tp_held, &tp_left, pd[PAD_TOUCHPAD], on && ((map && ikb_captured()) || pointer), bound))
        pd[PAD_TOUCHPAD] = 0;
    __atomic_store_n(&g_tp_left, tp_left, __ATOMIC_RELAXED);
}

// Under lock, state 1: the open gamepad's inputs by position (pd[PAD_*] != 0 held); 0 without a connected gamepad.
static int pad_physical(uint8_t pd[PAD_COUNT]) {
    if ((!pad || !SDL_GamepadConnected(pad) || pad_hidden || pad_generic) && plat_now_ns() / 1000000u >= next_scan) { next_scan = plat_now_ns() / 1000000u + RESCAN_MS; scan_pads(); }
    SDL_UpdateGamepads();
    if (!pad || !SDL_GamepadConnected(pad)) return 0;
    for (int p = PAD_SOUTH; p < PAD_ZL; p++) pd[p] = SDL_GetGamepadButton(pad, pad_sdl[p]);
    pd[PAD_ZL] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > TRIGGER_ON;
    pd[PAD_ZR] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > TRIGGER_ON;
    for (int p = PAD_ZR + 1; p < PAD_COUNT; p++) pd[p] = SDL_GetGamepadButton(pad, pad_sdl[p]);   // false without paddles or touchpad
    return 1;
}

// Under lock, state 1: the open gamepad's buttons (Switch bits after TOTK_PAD_LAYOUT and the TOTK_BIND_* lines) and
// sticks; 0 without a connected gamepad.
// Under lock: the last pad_read's inputs by position, [PAD_GUIDE] the Home / Guide button (no Switch button), and its
// left and right trigger axes, 0..32767: what the gamepad combos and the free camera read
#define PAD_GUIDE PAD_COUNT
static uint8_t pad_seen[PAD_COUNT + 1];
static int16_t trigger_seen[2];

// Under lock: one report of the open pad to the prompt switch. raw is the pad's inputs as the pad reports them (the
// touchpad click too, though it may be the left mouse button), sl and sr its sticks.
static void psw_pad(const uint8_t raw[PAD_COUNT], const int32_t sl[2], const int32_t sr[2]) {
    if (!__atomic_load_n(&psw_on, __ATOMIC_RELAXED)) return;
    PromptsPad r = {.trigger = {trigger_seen[0], trigger_seen[1]}, .touch_moved = tp_pad_moved};
    for (int p = PAD_SOUTH; p < PAD_COUNT; p++)
        if (raw[p]) r.buttons |= 1u << p;
    r.stick[0] = abs(sl[0]) > abs(sl[1]) ? abs(sl[0]) : abs(sl[1]);
    r.stick[1] = abs(sr[0]) > abs(sr[1]) ? abs(sr[0]) : abs(sr[1]);
    prompts_switch_block(&psw, g_block);
    psw_note(prompts_switch_pad(&psw, psw_pad_style, &r, plat_now_ns()));
}

static int pad_read(uint64_t *b, int32_t sl[2], int32_t sr[2]) {
    uint8_t pd[PAD_COUNT] = {0}, raw[PAD_COUNT];
    if (!pad_physical(pd)) {
        memset(pad_seen, 0, sizeof pad_seen);
        memset(trigger_seen, 0, sizeof trigger_seen);
        touchpad_reset();
        prompts_switch_pad_lost(&psw);
        return 0;
    }
    memcpy(raw, pd, sizeof raw);
    touchpad_poll(pd);   // before pad_seen: a click that is the left mouse button does not also count in a free camera combo
    memcpy(pad_seen, pd, sizeof pd);
    pad_seen[PAD_GUIDE] = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_GUIDE);
    trigger_seen[0] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    trigger_seen[1] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    *b |= input_map_pad_buttons(pd, pad_layout_get());
    stick(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, stick_dead_get(0), sl);
    stick(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, stick_dead_get(1), sr);
    psw_pad(raw, sl, sr);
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
static void freecam_gate(uint64_t *b, int32_t sl[2], int32_t sr[2]) {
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
        freecam_cycle();
    }
    int key = available ? freecam_key() : KEY_NONE;
    int key_down = key != KEY_NONE && ikb_foreground() && ikb_down(key);
    if (key_down && !key_held) freecam_cycle();
    key_held = key_down;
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
    if (state == 1 && pad && SDL_GamepadConnected(pad)) {   // the game's poll keeps the state fresh (SDL_UpdateGamepads)
        pct[0] = input_stick_percent(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX),
                                     SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY));
        pct[1] = input_stick_percent(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX),
                                     SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY));
        ok = 1;
    }
    plat_mutex_unlock(&lock);
    return ok;
}

static uint64_t g_buttons_last;   // the merged buttons of the last poll (input_buttons_last)

// trig, when given, receives triggers_snapshot() taken in the same critical section.
static void poll_merged(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry, int *trig) {
    uint64_t b = 0;
    int32_t sl[2] = {0, 0}, sr[2] = {0, 0};
    plat_mutex_lock(&lock);
    if (!state) start();
    layout_effect_update();
    if (state > 0) {
        binds_refresh();
        if (state == 1) pad_read(&b, sl, sr);
        int pad_used = b || abs(sl[0]) > PAD_USED || abs(sl[1]) > PAD_USED || abs(sr[0]) > PAD_USED ||
                       abs(sr[1]) > PAD_USED, kbm_used = 0;
        if (ikb_foreground()) {
            uint8_t down[KEY_COUNT] = {0};
            // Mouse buttons count only while the cursor is captured, and a button already held when the capture began
            // (the click that refocused the window) is ignored until it is released. While a game menu has the pointer
            // (menu_cursor.c) and it is over the window, the left and right buttons are that menu's A and B, and the
            // middle and side buttons keep their bindings: bound to L and R they turn the menu's tabs. The touchpad's
            // click is the left button where touchpad_poll made it so (TOTK_TOUCHPAD_MOUSE), and its motion is mouse use.
            kbm_used = tp_moved;
            static int was_captured;
            static uint8_t mouse_ignore[KEY_COUNT];
            int cap = ikb_captured();
            float pointer_x, pointer_y;
            int menu_pointer = !cap && menu_cursor_pointer() && ikb_pointer(&pointer_x, &pointer_y);
            // psw_keys: what the prompt switch counts as the keyboard and the mouse in use: the keys as held, and a mouse
            // button as pressed by the mouse itself (not the touchpad click) where its click acts (the cursor captured, or
            // a game menu's pointer, or the settings menu is open: its clicks are the mouse's use), not the click that
            // captures the window
            uint8_t psw_keys[KEY_COUNT] = {0};
            for (int k = 1; k < KEY_COUNT; k++) {
                int raw = ikb_down(k);
                down[k] = raw || (k == KEY_MOUSE_L && tp_left);
                kbm_used |= down[k];
                if (k < KEY_MOUSE_L || k > KEY_MOUSE_X2) { psw_keys[k] = (uint8_t)raw; continue; }
                if (cap && !was_captured) mouse_ignore[k] = down[k];
                if (!down[k]) mouse_ignore[k] = 0;
                psw_keys[k] = (uint8_t)(raw && !mouse_ignore[k] && (cap || menu_pointer || g_menu == 1));
                int counts = cap || (menu_pointer && k != KEY_MOUSE_L && k != KEY_MOUSE_R);
                if (!counts || mouse_ignore[k]) down[k] = 0;
            }
            uint64_t psw_now = plat_now_ns();
            const int psw_live = __atomic_load_n(&psw_on, __ATOMIC_RELAXED);
            if (psw_live) {
                prompts_switch_block(&psw, g_block);
                psw_note(prompts_switch_keys(&psw, psw_keys, psw_now));
            }
            was_captured = cap;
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
            if (cap && !g_menu && !g_block) gameplay_tweaks_prepare_keys(down, b);
            else gameplay_tweaks_reset();
            b |= input_map_buttons(down);
            int32_t k[2];
            walk_get();
            int walk = walk_key != KEY_NONE && down[walk_key];
            input_map_stick(down, 0, k);
            if (walk) k[0] = (int32_t)(k[0] * walk_scale), k[1] = (int32_t)(k[1] * walk_scale);
            pick(&sl[0], &sl[1], k[0], k[1]);
            input_map_stick(down, 1, k);
            if (walk) k[0] = (int32_t)(k[0] * walk_scale), k[1] = (int32_t)(k[1] * walk_scale);
            pick(&sr[0], &sr[1], k[0], k[1]);
            int selector = b & (1ull << B_L) ? 1 : b & (1ull << B_UP) ? 2 :
                           b & (1ull << B_LEFT) ? 3 : b & (1ull << B_RIGHT) ? 4 : 0;
            // Only while the wheel or a strip is on screen (menu_cursor.c reads the focused screen): L also soothes the
            // horse and turns menu tabs, the D-pad does other things too, and then the mouse stays on the camera.
            // Before the screens were read (the menu cursor off) the buttons alone decide, as before.
            if (selector && menu_cursor_shortcut() == 0) selector = 0;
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
            if (travel - travel_seen >= MOUSE_USED) kbm_used = 1;
            travel_seen = travel;
            // The real mouse's counts (ikb_mouse_travel counts the device's own motion: not the touchpad's, nor a
            // script's MOUSE lines, which go through script_mouse); the first sample after the window came to the front
            // only takes the count
            uint32_t counts = psw_travel_valid ? travel - psw_travel_seen : 0;
            psw_travel_seen = travel, psw_travel_valid = 1;
            if (psw_live) psw_note(prompts_switch_mouse(&psw, psw_now < psw_inject_until ? 0 : counts, psw_now));
        } else {
            prompts_switch_keys_lost(&psw);
            psw_travel_valid = 0;
        }
        // A press or a full-way stick on the pad wins over keys held in the same poll: the player picked it up
        if (pad_used) __atomic_store_n(&g_kbm_last, 0, __ATOMIC_RELAXED), tp_sum = 0;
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
    wheel_route(&b, sl, sr);
    gameplay_tweaks_apply(__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), input_gameplay_active(), &b, &sl[0], &sl[1], &sr[0], &sr[1]);
    rec_apply(b, sl, sr);
    // Minus and Plus held together (gamepad or keys) open or close the menu and never reach the game
    static int combo_held;
    int32_t st[4] = {sl[0], sl[1], sr[0], sr[1]};
    int toggle = input_menu_gate(&combo_held, menu_is_open(), &b, st);
    static int overlay_held;   // L3+R3 step the performance overlay (F10)
    int overlay = input_overlay_gate(&overlay_held, &b);
    sl[0] = st[0], sl[1] = st[1], sr[0] = st[2], sr[1] = st[3];
    freecam_gate(&b, sl, sr);   // TOTK_FREECAM_PAD steps the free camera, which takes the pad while moving (freecam.c)
    if (trig) *trig = triggers_snapshot();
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
    int trig;
    poll_merged(buttons, lx, ly, rx, ry, &trig);
    triggers_update(trig);
    prompts_live_poll();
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
    poll_merged(buttons, lx, ly, rx, ry, NULL);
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

int input_pad_layout_in_effect(void) {
    int layout = (int)plat_cas32(&layout_effect, 0, 0);
    if (layout >= 0) return layout;
    plat_mutex_lock(&lock);   // before the first poll
    layout_effect_update();
    plat_mutex_unlock(&lock);
    return (int)plat_cas32(&layout_effect, 0, 0);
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
// SendVibrationValue and every path that takes `lock`, so no SDL rumble call is made on them. Requests that pile up
// while the worker is in a write are dropped except the newest (Savage Wind Recomp, commit a8ad674, does the same for
// issue #730).
//
// The worker takes its own handle on the open gamepad under `lock` (SDL_OpenGamepad of an open pad's id returns the same
// object with its reference count raised) and releases `lock` before the write, so a scan_pads close of `pad` meanwhile
// only drops one reference and the object lives until the worker's SDL_CloseGamepad. SDL itself serialises the write
// with its other joystick calls (SDL_RumbleJoystick runs under the joystick lock), so a poll or motion_main's
// SDL_UpdateGamepads that lands inside a slow write still waits for it; the thread that sends rumble and the other
// `lock` users that make no SDL gamepad call do not.
typedef struct { uint16_t low, high; uint32_t ms; int pending; } RumbleReq;
static PlatMutex rq_lock = PLAT_MUTEX_INIT;   // guards rq, rumble_stop and rumble_thread; taken after `lock`, never before it
static PlatCond rq_cond = PLAT_COND_INIT;
static RumbleReq rq;
static RumbleReq rq_last;       // the request the worker took last (ms as asked), taken at rq_last_at (plat_now_ns); under rq_lock
static uint64_t rq_last_at;
static int rumble_stop;
static PlatThread *rumble_thread;

static void rumble_write(uint16_t low, uint16_t high, uint32_t ms) {
    SDL_Gamepad *g = NULL;
    int triggers = input_rumble_triggers_enabled();
    plat_mutex_lock(&lock);
    if (state == 1 && pad && pad_rumble) g = SDL_OpenGamepad(SDL_GetGamepadID(pad));
    plat_mutex_unlock(&lock);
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
        rq_last = r;
        rq_last_at = plat_now_ns();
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
    rq_last = (RumbleReq){0};
    plat_mutex_unlock(&rq_lock);
}

// Has the worker send its last request again, for the time it has left, after a packet of ours that sets no rumble
// bits (triggers_sync). SDL_RumbleJoystick skips values equal to the ones it holds, so the low motor value flips its
// lowest bit, which the PS5 driver drops (it sends the top byte), and flips back the next time. Under lock.
static void rumble_refresh(void) {
    plat_mutex_lock(&rq_lock);
    if (rumble_thread && !rumble_stop && !rq.pending && (rq_last.low || rq_last.high)) {
        uint64_t used = (plat_now_ns() - rq_last_at) / 1000000ull;
        if (!rq_last.ms || used < rq_last.ms) {
            rq = (RumbleReq){(uint16_t)(rq_last.low ^ 1), rq_last.high, rq_last.ms ? (uint32_t)(rq_last.ms - used) : 0, 1};
            plat_cond_signal(&rq_cond);
        }
    } else if (rq.pending && (rq.low || rq.high) && rq.low == rq_last.low && rq.high == rq_last.high) {
        rq.low ^= 1;   // the game's renewal with the same values: SDL would skip it as unchanged
    }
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

// DualSense adaptive triggers (pad_trigger_effect.c, TOTK_ADAPTIVE_TRIGGERS, live): while the bow is in hand
// (input_direct_player_bow: game 1.4.3) the right trigger, the Switch's ZR, pushes back like a bowstring and gives way
// near the point where ZR counts as pressed (TRIGGER_ON); otherwise it is the controller's own. The effect is sent
// when the bow, the setting, the host menu or the gamepad changes, and goes back to off when the setting is turned off,
// the menu opens, the gamepad is replaced and at exit (input_exit, after which none is sent). A gamepad that is new
// to us (trig_sent unknown) gets one off packet while the setting is on, which also frees a trigger a crashed run left
// stiff. Only a pad SDL types as PS5 gets it, and only until SDL refuses a packet (triggers_sync).
// SDL's PS5 driver queues the packet for its own HID thread (SDL_HIDAPI_SendRumbleAndUnlock), so the send does not wait
// for the device and runs under `lock` like the other pad calls. The packet enables the right trigger alone (enable
// bytes 0 and 1 of the state), so the fields SDL writes for the lights are not touched. Two things follow from how SDL
// queues them (HIDAPI_DriverPS5_InternalSendJoystickEffect): a packet still waiting with the same enable bytes 0 and 1
// is overwritten by the newer one, so an on followed at once by an off leaves only the off; and the controller
// emulates rumble only from packets that set the rumble enable bits (SDL's own comment in HIDAPI_DriverPS5_UpdateEffects
// says that leaving them off restores audio haptics), which ours do not, so a running rumble may stop until SDL's next
// rumble packet (SDL_RumbleJoystick skips identical values, and SDL_UpdateJoysticks resends every SDL_RUMBLE_RESEND_MS,
// 2 s). Not measured on a controller; every send is therefore followed by rumble_refresh.
// The driver takes effects always over USB; over Bluetooth unless SDL_HINT_JOYSTICK_ENHANCED_REPORTS is "0" (nothing
// here sets it), and a pad that is not the HIDAPI driver's (Steam's virtual pad typed as PS5) refuses them.
enum { TRIGGER_LOG_LINES = 12 };

// Under lock: the setting, read again when a setting changed (cfg_version), as pad_layout_get does.
static int triggers_setting(void) {
    static int on = -1;
    static unsigned seen;
    unsigned ver = cfg_version();
    if (on < 0 || ver != seen) seen = ver, on = cfg_bool("TOTK_ADAPTIVE_TRIGGERS") != 0;
    return on;
}

// Under lock: the open gamepad gets the effect (the setting is on, no host menu, a DualSense, not at exit).
static int triggers_eligible(void) {
    return state == 1 && pad && pad_ds && !g_menu && !trig_closed && triggers_setting();
}

// What triggers_update has to do after this poll, from the state at its start.
enum { TRIG_NONE, TRIG_DROP, TRIG_READ };

// Under lock: TRIG_READ when the bow decides the effect, TRIG_DROP when only a bowstring that is on may need to go off.
static int triggers_snapshot(void) {
    if (triggers_eligible()) return TRIG_READ;
    return trig_sent == 1 ? TRIG_DROP : TRIG_NONE;
}

// Under lock, the gamepad open and connected: send the effect for bow now; 0 when SDL refuses it.
static int triggers_send(int bow) {
    static int lines;
    uint8_t fx[DS5_EFFECTS_SIZE];
    ds5_trigger_effects(bow, fx);
    if (!SDL_SendGamepadEffect(pad, fx, sizeof fx)) {
        rt_log("input: adaptive triggers: SDL did not send the effect (%s); this gamepad's trigger is left alone",
               SDL_GetError());
        return 0;
    }
    if (lines < TRIGGER_LOG_LINES) {
        lines++;
        rt_log("input: adaptive triggers: bow %s", bow ? "on" : "off");
    }
    return 1;
}

// Under lock: the effect for bow, when it differs from the one the pad has (or the pad has none known and the effect
// is wanted at all).
static void triggers_sync(int bow) {
    int eligible = triggers_eligible(), want = bow && eligible;
    if (trig_sent == want || (trig_sent < 0 && !eligible) || !pad || !SDL_GamepadConnected(pad)) return;
    if (!triggers_send(want)) {
        pad_ds = 0, trig_sent = -1;
        return;
    }
    trig_sent = want;
    rumble_refresh();
}

// Under lock: the pad is about to go (replaced, or the game ends): its right trigger back to off if the bowstring is on.
// A pad that is gone already cannot be told; a new connection starts with trig_sent unknown. No rumble_refresh: the
// request that is running goes with the pad or is stopped at exit.
static void triggers_release(void) {
    if (trig_sent == 1 && pad && SDL_GamepadConnected(pad)) triggers_send(0);
    trig_sent = -1;
}

// Once per game poll, with the snapshot poll_merged took. The bow is read outside `lock` (it reads guest memory, 50 ms
// apart), and only while the effect may be on, so a game without a DualSense, or with the setting off, makes no extra
// read and takes no extra lock.
static void triggers_update(int snapshot) {
    if (snapshot == TRIG_NONE) return;
    int bow = snapshot == TRIG_READ && input_direct_player_bow();
    plat_mutex_lock(&lock);
    triggers_sync(bow);
    plat_mutex_unlock(&lock);
}

// Normal shutdown: SDL writes the off packet from its own thread and plat_exit follows at once, so it gets a moment.
// Later polls (the guest's HID thread, cheats_frame) send nothing, and a second call does nothing.
void input_exit(void) {
    plat_mutex_lock(&lock);
    int sent = trig_sent == 1;
    trig_closed = 1;
    triggers_release();
    plat_mutex_unlock(&lock);
    if (sent) SDL_Delay(30);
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

// Under lock: the identity of src (motion_source) for the saved bias. Its name, plus a hash of SDL's serial when the pad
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

// The PAD_KIND_* of an SDL gamepad type. A Steam virtual gamepad has the type of the controller behind it (see
// input_pad_kind_now); the types listed are the ones whose buttons the game's prompts can show.
static int pad_kind_of(SDL_GamepadType type) {
    switch (type) {
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5: return PAD_KIND_PLAYSTATION;
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE: return PAD_KIND_XBOX;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return PAD_KIND_NINTENDO;
    default: return PAD_KIND_OTHER;
    }
}

// Bounds of the look pad_kind_probe takes at boot: it looks again every PAD_WAIT_STEP_MS for up to PAD_WAIT_MS before it
// says no gamepad. A PS5 dongle waits for its pad's first report, Steam's virtual gamepad comes up a moment after the
// game and a Bluetooth pad may still be connecting at boot.
#define PAD_WAIT_MS 400
#define PAD_WAIT_STEP_MS 50

// Under lock: the gamepad start() would open, without opening any: the first one Steam did not hide, else the first it
// hid (scan_pads' order). 0 without one.
static SDL_JoystickID pad_listed(void) {
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n), found = 0;
    for (int pass = 0; pass < 2 && !found; pass++)
        for (int i = 0; ids && i < n && !found; i++)
            if (steam_hidden_id(ids[i]) == pass) found = ids[i];
    SDL_free(ids);
    return found;
}

// The type SDL gives the gamepad `id`, the same one for the look at boot (a pad not opened) and the open pad's. Steam's
// virtual gamepad takes SDL_GetRealGamepadTypeForID, which ignores a mapping's type override, so that a mapping that
// names another type for the virtual pad cannot make the two looks disagree.
static SDL_GamepadType pad_type_for_id(SDL_JoystickID id) {
    return steam_virtual_id(id) ? SDL_GetRealGamepadTypeForID(id) : SDL_GetGamepadTypeForID(id);
}

// Under lock, state 0 (input has not started): the PAD_KIND_* of the gamepad connected now, waiting up to PAD_WAIT_MS
// for one.
//  - Windows: starts SDL's gamepad subsystem, looks, and quits it again on this thread. Input itself starts later on the
//    thread that polls it (start()), as it did before prompts = auto: SDL's HIDAPI creates its device-change window on
//    the thread that starts the subsystem, and only that thread's SDL_UpdateGamepads pumps it, so a pad connected
//    after the start would never be seen if the thread that ran this look never polled again (the boot thread, or the
//    guest thread that opened the first file). Quitting takes the HIDAPI discovery down with it (SDL_hid_exit,
//    SDL_hidapi.c), and the next start builds it on its own thread. The quit does not take SDL_HelperWindow with it:
//    it is created on the init thread and only SDL_Quit destroys it, so the thread that probes has to outlive input;
//    today the boot thread and the guest main thread both do.
//    `lock` stays held while this waits: start() on another thread inside that window would add its reference to the
//    subsystem and leave the discovery on this thread after the quit.
//  - Elsewhere: no quit. Device discovery is udev and inotify there, bound to no thread, and a quit would race the game
//    window thread's SDL_UpdateJoysticks (gfx_window_sdl.c window_main), which reads whether the joystick subsystem is up
//    without SDL's lock. So this is start() as every other first poll does it, then the same wait with scan_pads
//    opening the pad. `lock` stays held for the wait too: no other thread can use input before start() anyway, the
//    wait is bounded and it runs once, so releasing it around the sleeps would add nothing.
// This runs once, at boot (romfs.c romfs_prompts_pick), before the game polls input.
static int pad_kind_probe(char *name, size_t cap) {
    if (input_off()) return PAD_KIND_DISABLED;
#ifdef _WIN32
    sdl_prepare();
    if (!sdl_init_subsystem(SDL_INIT_GAMEPAD)) {
        rt_log("input: SDL gamepad init failed (%s), no gamepad to look at", SDL_GetError());
        return PAD_KIND_NONE;
    }
#else
    start();
    if (state != 1) return PAD_KIND_NONE;   // start() logged why
#endif
    uint64_t t0 = plat_now_ns();
    SDL_JoystickID id;
    int waits = 0;
    for (;; waits++) {
        SDL_UpdateGamepads();
#ifndef _WIN32
        scan_pads();
#endif
        id = pad_listed();
        if (id || (plat_now_ns() - t0) / 1000000u >= PAD_WAIT_MS) break;
        plat_wait_ns((uint64_t)PAD_WAIT_STEP_MS * 1000000u);
    }
    int kind = PAD_KIND_NONE;
    if (id) {
        kind = pad_kind_of(pad_type_for_id(id));
        if (name && cap) copy_name(name, cap, SDL_GetGamepadNameForID(id));
        if (waits)
            rt_log("input: the gamepad was there %llu ms after the first look", (unsigned long long)((plat_now_ns() - t0) / 1000000u));
    } else rt_log("input: prompts = auto: no gamepad within %d ms", PAD_WAIT_MS);
#ifdef _WIN32
    sdl_quit_subsystem(SDL_INIT_GAMEPAD);
#endif
    return kind;
}

// The PAD_KIND_* (input_map.h) of the gamepad connected, and its name in name (cap bytes, empty without a gamepad; name
// may be NULL): what prompts = auto needs before the game reads its prompts (runtime/romfs.c romfs_prompts_pick).
// TOTK_INPUT=none gives PAD_KIND_DISABLED; SDL failing to start or no gamepad PAD_KIND_NONE.
//  - Input not started (state 0, boot): pad_kind_probe looks at SDL's gamepads. On Windows it releases SDL again, so
//    input starts later on the thread that polls it, and the pad is not opened: its type is pad_type_for_id's (the type
//    in its mapping, else Steam's virtual gamepad info, else its GUID; SDL_gamepad.c). TOTK_TEST_PAD's gamepad is
//    attached by start(), so that look does not see it there. Elsewhere it starts input and opens the pad.
//  - Input running: the open pad's type (pad_type_for_id), read once with no scan and no wait (the menu calls this on
//    the present thread, which must not stall for a pad that is not there).
// Under Steam Input the pad is Steam's virtual gamepad, and SDL reports the type of the controller behind it (SDL's
// SDL_gamepad.c takes it from the Steam virtual gamepad info Steam supplies, as it does the name raw_ids' comment
// mentions; without that info it is the type of the pad's own ids). Any thread.
int input_pad_kind_now(char *name, size_t cap) {
    if (name && cap) name[0] = 0;
    plat_mutex_lock(&lock);
    int kind = state < 0 ? PAD_KIND_DISABLED : PAD_KIND_NONE;
    if (!state) kind = pad_kind_probe(name, cap);
    else if (state == 1 && pad && SDL_GamepadConnected(pad)) {
        kind = pad_kind_of(pad_type_for_id(SDL_GetGamepadID(pad)));
        if (name && cap) copy_name(name, cap, SDL_GetGamepadName(pad));
    }
    plat_mutex_unlock(&lock);
    return kind;
}

// Under lock, for each gamepad the sensor code sees (a first one, or one connected after another went away): the
// previous controller's bias and any attempt still collecting from it are dropped, then the bias saved in totk.ini is
// taken when gyro_bias_pad names this controller. It is taken with gyro_calibration off too: the switch only decides
// whether motion_feed subtracts it, so turning the switch on mid-run applies the saved bias.
static void pad_bias_select(SDL_Gamepad *src) {
    char id[128];
    pad_identity(src, id, sizeof id);
    motion_bias_reset(motion_global());
    calib_pad_name[0] = 0;
    const char *saved = cfg_get("TOTK_GYRO_BIAS_PAD");
    if (saved && !strcmp(saved, id)) {
        motion_bias_load(motion_global());
        copy_name(calib_pad_name, sizeof calib_pad_name, SDL_GetGamepadName(src));
        rt_log("input: gyro bias loaded from totk.ini for %s", calib_pad_name);
    }
}

// Under lock: the gamepad the sensors are read from, NULL without one. The open pad when it has a gyro and an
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

// Under lock: (re)enable the sensors when the motion source changed; 1 if it has both and they are on.
static int sensors_ready(SDL_Gamepad *src) {
    SDL_JoystickID id = SDL_GetGamepadID(src);
    if (id == sensor_pad) return sensor_ok;
    sensor_pad = id;
    pad_bias_select(src);
    // Nothing drains the SDL event queue: no event per sample (the data still updates, SDL_SendJoystickSensor)
    SDL_SetEventEnabled(SDL_EVENT_GAMEPAD_SENSOR_UPDATE, false);
    sensor_ok = has_motion(src) &&
                SDL_SetGamepadSensorEnabled(src, SDL_SENSOR_GYRO, true) &&
                SDL_SetGamepadSensorEnabled(src, SDL_SENSOR_ACCEL, true);
    if (sensor_ok) {
        rt_log("input: motion sensors on (gyro %.0f Hz, accelerometer %.0f Hz)",
               (double)SDL_GetGamepadSensorDataRate(src, SDL_SENSOR_GYRO),
               (double)SDL_GetGamepadSensorDataRate(src, SDL_SENSOR_ACCEL));
        motion_restart(motion_global());   // another controller: its own orientation, from its first reading
    } else if (has_motion(src))   // after PR #1024: the SDL error, not "no sensors", when enabling them failed
        rt_log("input: \"%s\" has a gyro and an accelerometer but SDL could not turn them on (%s): the six-axis sensor "
               "reads a controller at rest", SDL_GetGamepadName(src), SDL_GetError());
    else rt_log("input: \"%s\" has no gyro and accelerometer: the six-axis sensor reads a controller at rest",
                SDL_GetGamepadName(src));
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

// 250 Hz: the gamepads update (reports read, rumble expiry) and the newest gyro and accelerometer sample goes into the
// fusion. Without a gamepad with sensors, or with motion off (TOTK_MOTION=0, live), nothing is fed and the six-axis
// sensor reads at rest.
static void motion_main(void *arg) {
    (void)arg;
    for (;;) {
        plat_wait_ns(4000000);
        float a[3], g[3];
        int have = 0;
        plat_mutex_lock(&lock);
        SDL_Gamepad *src = motion_source();
        if (src) {
            SDL_UpdateGamepads();
            have = sensors_ready(src) && SDL_GetGamepadSensorData(src, SDL_SENSOR_ACCEL, a, 3) &&
                   SDL_GetGamepadSensorData(src, SDL_SENSOR_GYRO, g, 3);
        }
        plat_mutex_unlock(&lock);
        if (!have || !input_motion_enabled()) continue;
        double acc[3], gyro[3];
        input_motion_axes(a, g, acc, gyro);
        motion_feed(motion_global(), acc, gyro, kern_now_ns());
    }
}

// Under lock: the sensor thread, once; -1 when SDL is not running.
static void motion_thread_start(void) {
    if (!state) start();
    if (motion_thread) return;
    if (!input_motion_enabled()) rt_log("input: motion off (TOTK_MOTION=0); it can be turned on while the game runs");
    if (state != 1) motion_thread = -1;
    else {
        if (!plat_thread_spawn(motion_main, NULL, "motion", 0)) rt_fatal("input: cannot start the motion thread");
        motion_thread = 1;
    }
}

void input_motion_start(void) {
    plat_mutex_lock(&lock);
    motion_thread_start();
    plat_mutex_unlock(&lock);
}

void input_motion_calibrate(void) {
    plat_mutex_lock(&lock);
    // The menu can run before the game starts the six-axis sensor (the title screen): the thread starts here then.
    if (input_gyro_calibration_enabled() && input_motion_enabled()) motion_thread_start();
    const char *why = NULL;
    SDL_Gamepad *src = motion_thread == 1 ? motion_source() : NULL;
    if (!input_gyro_calibration_enabled()) why = "gyro_calibration is off";
    else if (!input_motion_enabled()) why = "motion is off (TOTK_MOTION=0)";
    else if (motion_thread != 1) why = "no SDL gamepad support";
    else if (!src) why = "no gamepad";
    // sensors_ready here, not at the sensor thread's next look at a new pad: that look selects the pad's bias and
    // would cancel the attempt that starts below.
    else if (!sensors_ready(src)) why = "the gamepad has no gyro and accelerometer";
    if (why) rt_log("input: calibrate gyro ignored: %s", why);
    else {
        char id[128];
        pad_identity(src, id, sizeof id);
        copy_name(calib_pad_name, sizeof calib_pad_name, SDL_GetGamepadName(src));
        motion_calibrate_start(motion_global(), id, kern_now_ns());
        rt_log("input: gyro calibration started on %s", calib_pad_name);
    }
    plat_mutex_unlock(&lock);
}

int input_gyro_calibration_enabled(void) { return motion_calibration_enabled(); }

int input_motion_calib_state(char *pad, size_t cap) {
    plat_mutex_lock(&lock);
    int st = motion_thread == 1 ? motion_calib_poll(motion_global(), kern_now_ns()) : MOTION_CALIB_NONE;
    if (pad && cap) snprintf(pad, cap, "%s", calib_pad_name);
    plat_mutex_unlock(&lock);
    return st;
}
