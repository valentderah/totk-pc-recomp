// The DualSense adaptive trigger state machine of runtime/input.c (triggers_snapshot, triggers_update, triggers_sync,
// triggers_release, input_exit and the rumble worker's rumble_refresh) with SDL_SendGamepadEffect and the rumble calls
// stubbed to record what they get. input.c is compiled into this file; the gamepad is a dummy pointer.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "input.c"

GfxStats gfx_counters;
InputMap input_map;
int freecam_state(void) { return FREECAM_OFF; }

// Entry points the test never reaches; the linker still needs them for input.c's other code.
int input_pad_id(const char *name) { (void)name; abort(); }
int motion_calibration_enabled(void) { abort(); }
void rt_fatal(const char *fmt, ...) { (void)fmt; abort(); }
void ikb_cursor_update(void) { abort(); }
void ikb_menu_closed(void) { abort(); }
int gameplay_tweaks_capture_needed(void) { return 0; }
int gameplay_tweaks_map_zoom(void) { return 0; }
int gameplay_tweaks_strip_wheel(uint64_t b) { (void)b; return 0; }
void gameplay_tweaks_reset(void) {}
void gameplay_tweaks_prepare_keys(uint8_t *d, uint64_t b) { (void)d; (void)b; }
void gameplay_tweaks_apply(uint64_t f, int a, uint64_t *b, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    (void)f; (void)a; (void)b; (void)lx; (void)ly; (void)rx; (void)ry;
}
int quicksave_on(void) { return 0; }
void quicksave_keys(uint8_t *d, int act) { (void)d; (void)act; abort(); }
void quicksave_request(int load) { (void)load; abort(); }
int quicksave_poll(uint64_t *b, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) { (void)b;(void)lx;(void)ly;(void)rx;(void)ry; abort(); }
int quicksave_busy(void) { return 0; }
int input_menu_gate(int *h,int open,uint64_t *b,int32_t s[4]) { (void)h;(void)open;(void)b;(void)s;abort(); }
int input_overlay_gate(int *h,uint64_t *b) { (void)h;(void)b;abort(); }
int menu_is_open(void) { abort(); }
void menu_toggle(void) { abort(); }
void menu_perf_cycle(void) { abort(); }
const char *input_action_name(int action) { (void)action;abort(); }
void input_map_configure(void) { abort(); }
int input_direct_mouse_active(void) { return 0; }
int input_direct_mouse_enabled(void) { return 0; }
void input_direct_mouse_row(int32_t dx,float sensitivity,uint64_t now,InputMouseRow *row,int32_t out[2]) {
    (void)dx;(void)sensitivity;(void)now;(void)row;(void)out; abort();
}
void input_direct_mouse_radial(int32_t dx,int32_t dy,float sensitivity,float cursor[2],int32_t out[2]) {
    (void)dx;(void)dy;(void)sensitivity;(void)cursor;(void)out; abort();
}
int32_t ikb_wheel_take(void) { abort(); }
double input_stick_percent(int32_t x, int32_t y) { (void)x; (void)y; abort(); }
uint64_t kern_now_ns(void) { abort(); }
int menu_cursor_pointer(void) { abort(); }
MotionFusion *motion_global(void) { abort(); }
int motion_calib_poll(MotionFusion *m, uint64_t now) { (void)m; (void)now; abort(); }
void motion_bias_reset(MotionFusion *m) { (void)m; abort(); }
// The SDL gamepad scan and reads (scan_pads, pad_read) are not run here either.
void SDL_free(void *mem) { (void)mem; abort(); }
bool SDL_GamepadHasSensor(SDL_Gamepad *g, SDL_SensorType t) { (void)g; (void)t; abort(); }
bool SDL_GetBooleanProperty(SDL_PropertiesID p, const char *n, bool d) { (void)p; (void)n; (void)d; abort(); }
Sint16 SDL_GetGamepadAxis(SDL_Gamepad *g, SDL_GamepadAxis a) { (void)g; (void)a; abort(); }
bool SDL_GetGamepadButton(SDL_Gamepad *g, SDL_GamepadButton b) { (void)g; (void)b; abort(); }
SDL_GamepadButtonLabel SDL_GetGamepadButtonLabel(SDL_Gamepad *g, SDL_GamepadButton b) { (void)g; (void)b; abort(); }
SDL_GUID SDL_GetGamepadGUIDForID(SDL_JoystickID id) { (void)id; abort(); }
const char *SDL_GetGamepadName(SDL_Gamepad *g) { (void)g; abort(); }
SDL_PropertiesID SDL_GetGamepadProperties(SDL_Gamepad *g) { (void)g; abort(); }
SDL_JoystickID *SDL_GetGamepads(int *count) { (void)count; abort(); }
SDL_GamepadType SDL_GetGamepadType(SDL_Gamepad *g) { (void)g; abort(); }
void SDL_GetJoystickGUIDInfo(SDL_GUID guid, Uint16 *v, Uint16 *p, Uint16 *ver, Uint16 *crc) {
    (void)guid; (void)v; (void)p; (void)ver; (void)crc; abort();
}
void SDL_UpdateGamepads(void) { abort(); }
bool SDL_SetHint(const char *n, const char *v) { (void)n; (void)v; abort(); }
bool sdl_init_subsystem(SDL_InitFlags f) { (void)f; abort(); }
void sdl_quit_subsystem(SDL_InitFlags f) { (void)f; abort(); }
const char *cfg_value(const char *name) { (void)name; abort(); }
int input_pad_background_pick(const char *s, int under_steam) { (void)s; (void)under_steam; abort(); }
const char *cfg_get(const char *key) { (void)key; return NULL; }
double cfg_double(const char *key) { (void)key; return 1; }
uint64_t frame_step_ticks(void) { return 0; }
int64_t frame_step_world_us(void) { return -1; }
int ikb_captured(void) { return 0; }
int ikb_foreground(void) { return 0; }
void ikb_mouse_take(int32_t *x,int32_t *y) { *x=*y=0; }

// ---- stubs the test reads
static int setting = 1, bow_in_hand, bow_reads;
static unsigned setting_version = 1;
static int setting_reads;
static uint64_t now_ns = 1000000000ull;
static char logged[4096];

int cfg_bool(const char *key) {
    if (!strcmp(key, "TOTK_ADAPTIVE_TRIGGERS")) { setting_reads++; return setting; }
    if (!strcmp(key, "TOTK_RUMBLE_TRIGGERS")) return 0;
    abort();
}
unsigned cfg_version(void) { return setting_version; }
int input_direct_player_bow(void) { bow_reads++; return bow_in_hand; }
uint64_t plat_now_ns(void) { return now_ns; }
void rt_log(const char *fmt, ...) {
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    strncat(logged, line, sizeof logged - strlen(logged) - 2);
    strcat(logged, "\n");
}
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
PlatThread *plat_thread_new(PlatThreadFn fn, void *arg, const char *name) { (void)fn; (void)arg; (void)name; return (PlatThread *)1; }
int plat_thread_join_ns(PlatThread *t, uint64_t ns) { (void)t; (void)ns; return 0; }
void plat_cond_signal(PlatCond *c) { (void)c; }
// The worker runs by hand (run_worker): once its queue is empty it stops instead of waiting.
void plat_cond_wait(PlatCond *c, PlatMutex *m) { (void)c; (void)m; rumble_stop = 1; }

#define DUMMY_PAD ((SDL_Gamepad *)8)
static struct { uint8_t fx[DS5_EFFECTS_SIZE]; } sent[64];
static int sent_n, effect_ok = 1, delays;
static struct { uint16_t low, high; uint32_t ms; } rumbled[16];
static int rumbled_n;

bool SDL_SendGamepadEffect(SDL_Gamepad *g, const void *data, int size) {
    if (g != DUMMY_PAD || size != DS5_EFFECTS_SIZE || sent_n >= 64) abort();
    if (!effect_ok) return false;
    memcpy(sent[sent_n++].fx, data, size);
    return true;
}
bool SDL_GamepadConnected(SDL_Gamepad *g) { return g == DUMMY_PAD; }
const char *SDL_GetError(void) { return "stub refusal"; }
void SDL_Delay(Uint32 ms) { (void)ms; delays++; }
SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID id) { (void)id; return DUMMY_PAD; }
SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad *g) { (void)g; return 1; }
bool SDL_RumbleGamepad(SDL_Gamepad *g, Uint16 low, Uint16 high, Uint32 ms) {
    (void)g;
    if (rumbled_n >= 16) abort();
    rumbled[rumbled_n].low = low, rumbled[rumbled_n].high = high, rumbled[rumbled_n].ms = ms, rumbled_n++;
    return true;
}
bool SDL_RumbleGamepadTriggers(SDL_Gamepad *g, Uint16 l, Uint16 r, Uint32 ms) { (void)g; (void)l; (void)r; (void)ms; return false; }
void SDL_CloseGamepad(SDL_Gamepad *g) { (void)g; }

// ---- the checks
static int failures;
static void check(int ok, const char *what) {
    if (!ok) {
        failures++;
        printf("FAIL: %s\n", what);
    }
}

enum { OFF = 0, ON = 1 };
static int packet_kind(int i) {   // the right trigger's effect of packet i: ON, OFF, -1 for another one
    const uint8_t *fx = sent[i].fx;
    if (fx[0] != 0x04) return -1;
    return fx[10] == 0x25 ? ON : fx[10] == 0x05 ? OFF : -1;
}

// A new DualSense: open, nothing sent to it, setting on, no menu.
static void reset(void) {
    state = 1; pad = DUMMY_PAD; pad_ds = 1; pad_rumble = 1;
    plat_xchg32(&rumble_ready, 1);
    trig_sent = -1; trig_closed = 0; g_menu = 0;
    setting = 1; setting_version++;
    bow_in_hand = 0;
    sent_n = 0; effect_ok = 1; delays = 0; logged[0] = 0;
}

// What input_poll does after poll_merged.
static void poll(void) { triggers_update(triggers_snapshot()); }

// The rumble worker takes its queue by hand, as its thread would, and the stop it ends with is lifted again.
static void run_worker(void) {
    rumble_main(NULL);
    rumble_stop = 0;
}

int main(void) {
    // A DualSense that just connected gets one plain-trigger packet, and then nothing while nothing changes.
    reset();
    poll();
    check(sent_n == 1 && packet_kind(0) == OFF && trig_sent == 0, "new pad, no bow: one off packet");
    poll(); poll();
    check(sent_n == 1, "no bow: no further packet");

    // The bow comes up: one on packet; it goes away: one off packet.
    bow_in_hand = 1;
    poll(); poll();
    check(sent_n == 2 && packet_kind(1) == ON && trig_sent == 1, "bow in hand: one on packet");
    check(strstr(logged, "bow on") != NULL, "bow on is logged");
    bow_in_hand = 0;
    poll();
    check(sent_n == 3 && packet_kind(2) == OFF && trig_sent == 0, "bow put away: off packet");

    // The packet carries the right trigger and nothing else.
    {
        int others = 0;
        for (int i = 0; i < DS5_EFFECTS_SIZE; i++) if (i != 0 && i != 10 && sent[1].fx[i] && (i < 11 || i > 13)) others++;
        check(others == 0, "on packet sets only the right trigger's bytes");
    }

    // The host menu opens with the bow in hand: off; it closes: on again.
    reset(); bow_in_hand = 1; poll();
    check(sent_n == 1 && packet_kind(0) == ON, "bow in hand at connect: on packet");
    g_menu = 1; poll(); poll();
    check(sent_n == 2 && packet_kind(1) == OFF && trig_sent == 0, "menu opens: off packet, once");
    g_menu = 2; poll();
    check(sent_n == 2, "menu closed but still held: stays off");
    g_menu = 0; poll();
    check(sent_n == 3 && packet_kind(2) == ON, "menu gone: on again");

    // The setting turns off: off packet; reads of it follow cfg_version.
    setting = 0; setting_version++; poll();
    check(sent_n == 4 && packet_kind(3) == OFF && trig_sent == 0, "setting 0: off packet");
    poll(); poll();
    check(sent_n == 4, "setting 0, bow in hand: nothing sent");
    int reads = setting_reads;
    for (int i = 0; i < 5; i++) poll();
    check(setting_reads == reads, "setting is read again only when cfg_version moves");
    setting = 1; setting_version++; poll();
    check(sent_n == 5 && packet_kind(4) == ON, "setting 1 again: on packet");

    // A pad connecting with the setting off is left alone, a pad that is no DualSense too.
    reset(); setting = 0; setting_version++; bow_in_hand = 1; poll();
    check(sent_n == 0 && trig_sent == -1, "setting 0 at connect: nothing sent");
    reset(); pad_ds = 0; bow_in_hand = 1; bow_reads = 0; poll();
    check(sent_n == 0 && bow_reads == 0, "not a DualSense: nothing sent, bow not read");

    // The pad is replaced: the old one is told off, the new one starts unknown and gets its own packet.
    reset(); bow_in_hand = 1; poll();
    check(trig_sent == 1, "bow on before the replacement");
    sent_n = 0;
    triggers_release();   // scan_pads, before it closes the pad
    check(sent_n == 1 && packet_kind(0) == OFF && trig_sent == -1, "pad replaced: off packet, state unknown");
    bow_in_hand = 0; poll();
    check(sent_n == 2 && packet_kind(1) == OFF && trig_sent == 0, "new pad: one off packet");
    reset(); bow_in_hand = 0; poll(); sent_n = 0;
    triggers_release();
    check(sent_n == 0, "pad replaced with the trigger off: nothing sent");

    // SDL refuses the effect: logged once, the pad is left alone from then on, and no bow line is logged.
    reset(); effect_ok = 0; bow_in_hand = 1; poll(); poll(); poll();
    check(pad_ds == 0 && trig_sent == -1, "refused: pad no longer a trigger pad");
    check(strstr(logged, "did not send") != NULL && !strstr(strstr(logged, "did not send") + 1, "did not send"),
          "refused: logged once");
    check(strstr(logged, "bow on") == NULL, "refused: no bow line");
    effect_ok = 1; poll();
    check(sent_n == 0, "refused: nothing sent afterwards");

    // Rumble running when a trigger packet goes out is sent again by the worker, a bit flipped, with the time it has left.
    reset(); poll(); sent_n = 0;
    now_ns = 5000000000ull;
    check(input_rumble(0x4000, 0x8000, 1000) == 1, "rumble request accepted");
    run_worker();
    check(rumbled_n == 1 && rumbled[0].low == 0x4000 && rumbled[0].high == 0x8000 && rumbled[0].ms == 1000, "rumble written");
    now_ns += 400000000ull;
    bow_in_hand = 1; poll();
    check(rq.pending && rq.low == 0x4001 && rq.high == 0x8000 && rq.ms == 600, "trigger change: rumble re-issued, 600 ms left");
    run_worker();
    check(rumbled_n == 2 && rumbled[1].low == 0x4001 && rumbled[1].ms == 600, "re-issued rumble written");
    now_ns += 100000000ull;
    bow_in_hand = 0; poll();
    check(rq.pending && rq.low == 0x4000 && rq.ms == 500, "second change: the bit flips back, 500 ms left");
    run_worker();
    now_ns += 600000000ull;   // past the end of the request
    bow_in_hand = 1; poll();
    check(!rq.pending, "rumble over: not re-issued");
    // A stop (0, 0) is not re-issued, a newer request waiting is not replaced, and a replaced pad drops the last one.
    input_rumble(0, 0, 0); run_worker();
    bow_in_hand = 0; poll();
    check(!rq.pending, "rumble stopped: not re-issued");
    input_rumble(0x2000, 0x2000, 0); run_worker();
    input_rumble(0x3000, 0x3000, 0);
    bow_in_hand = 1; poll();
    check(rq.pending && rq.low == 0x3000, "newer request waiting: kept");
    run_worker();
    rumble_cancel();
    bow_in_hand = 0; poll();
    check(!rq.pending, "rumble cancelled: not re-issued");

    // Exit: off packet and a wait; later polls with the bow still in hand send nothing; a second exit does nothing.
    reset(); bow_in_hand = 1; poll(); sent_n = 0;
    input_exit();
    check(sent_n == 1 && packet_kind(0) == OFF && delays == 1, "exit: off packet, short wait");
    poll(); poll();
    check(sent_n == 1, "after exit: a poll with the bow in hand sends nothing");
    input_exit();
    check(sent_n == 1 && delays == 1, "second exit: nothing");
    // Exit with nothing on does not wait, and also closes the door.
    reset(); bow_in_hand = 0; poll(); sent_n = 0; delays = 0;
    input_exit(); bow_in_hand = 1; poll();
    check(sent_n == 0 && delays == 0, "exit with the trigger off: no packet, no wait, nothing later");

    if (failures) return 1;
    puts("adaptive triggers state: connect, bow, menu, setting, replacement, refusal, rumble re-issue and exit passed");
    return 0;
}
