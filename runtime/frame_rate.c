// Adapted from MacNativeGames games/totk/runtime/game_patches.c @ ebe621d (MIT, Copyright (c) 2026 MacNativeGames
// contributors): runtime_frame_step_update (2338bb0: no 1/120 s floor) and the speed survey's player chain
// (world_survey.c player_actor).
// Frame rate: the frame limit and the real-time frame step, the host half of the patch sets fps60, realtime and cloth
// (build tables patches-v121.txt, patches-v143.txt).
//
// TotK's adaptive present-interval controller (main+0x8f26c8) turns the main thread's measured work into a number of
// 60 Hz ticks clamped to [minimum, maximum]; shipping data sets the minimum to 2 (30 fps), the set fps60 lowers it to
// 1. The controller still raises the interval when a frame does not fit. Shipping code then steps the game by whole
// vsyncs (VFR step main+0x7ede6c: ratio = interval * 0.5, seconds = interval / 60; global ratio at main+0x8f2394), so
// game speed is right only when frames take exactly their interval. With the set realtime both read the patch page
// instead: +0 ratio = seconds * 30, +4 seconds (1.4.3: +8 interval = seconds * 60, the producer's nominal interval
// before its half-step coefficient), the moving average of the last 5 display intervals, at most 1/15 s
// (slower frames slow the game down, as on the console) and at least 1/240 s, so a higher frame-rate cap only changes
// the pacer (frame_step_cap_ns, TOTK_FPS_LIMIT). The set cloth gives hair and cloth the same clock and needs realtime.
//
// The floor: with a shorter step (ratio below 0.125) 1.4.3 aborts within seconds of some save loads (issue #241, a
// 280 Hz monitor): Havok's hkDefaultMemoryImpl reports "Out of memory" for the buffer the physics pre-solve (profiler
// scope "TtPreSolve") resizes in main+0x1261630. Forced steps on the Depths save: 1/240 s plays, 1/244 s and shorter
// abort; the field, sky island and fight saves play at 1/280 s, the town save aborts after about 800 frames. The
// same short steps also crash a physics worker reading that buffer's contacts: an access violation in main+0x1292560
// or its caller main+0x1286870 (narrowphase contact setup, reached from the grid task main+0x12f1ea0), reading a
// Havok body's shape at body+0x78 as null or garbage (issues #29 and #92, 240 Hz monitors with fps_limit = display).
// Steps drawn from 1/252..1/230 s crash the Depths load there in seconds; 1/240..1/230 s plays. The frame limit
// stops at 240 too (LIMIT_MAX_HZ), so the floor only catches the average dipping under 1/240 s at that limit: a
// present late by less than a period keeps the pacer's phase (nvn_api_obj.c, pace), so the next display interval is
// shorter than the period. No limit makes the game run slower than the clock.
//
// The sample is the display time the pacer gives each present (nvnQueuePresentTexture), so the step follows the
// frames as shown, pacing waits included. With the step on, the pacer ignores the game's interval and holds a frame
// only to the frame limit (nvn_api_obj.c present_period): the controller's 2 or 3 vsyncs would only add latency. The
// vsync event stays at 60 Hz whatever the limit: the game does not wait for it each frame (1.4.3 shows its title at 144
// fps with the event at 60 Hz).
// One 64-bit and one 32-bit store per present; the guest reads the floats on its own threads, and each stays finite
// and in range whichever store it sees.
//
// The world clock (frame_step_world_us) sums the steps from the first present that finds the player actor away from
// the origin, where the title screen keeps it: the end of the first save load. Recorded and scripted input
// (input.c) runs on it, so a replay presses at the same game time at any frame rate and after a first load of any
// length; a later load (fast travel) still shifts what follows by its length.
//
// TOTK_TRACE=perf adds a line per 120 presents: fps, the game seconds stepped against wall seconds, and with
// TOTK_SPEED_PROBE=1 the player's position and ground speed (an independent check: Link runs at the same speed at
// any frame rate when game time follows wall time).
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#define STEP_SAMPLES 5
#define STEP_MAX_S (1.0 / 15.0)    // longest step; a longer frame slows the game down
#define STEP_RESET_S 0.25          // a gap this long (loading, a debugger) restarts the average
#define STEP_FIRST_S (1.0 / 60.0)
#define STEP_MIN_S (1.0 / 240.0)   // shortest step; a shorter one makes the game's physics run out of memory

static _Atomic uint64_t *step_word;   // patch page +0: ratio (low float), seconds (high float)
static double step_now = STEP_FIRST_S;   // the step the patch page holds: what the game steps each frame
static _Atomic uint32_t *step_interval;   // patch page +8: seconds * 60 (patches-v143.txt realtime)
static uint64_t last_ns;
static double samples[STEP_SAMPLES];
static unsigned sample_count, sample_next;

static void step_store(float seconds) {
    step_now = seconds;
    float ratio = seconds * 30.0f, interval = seconds * 60.0f;
    uint32_t lo, hi, iv;
    memcpy(&lo, &ratio, 4);
    memcpy(&hi, &seconds, 4);
    memcpy(&iv, &interval, 4);
    atomic_store_explicit(step_word, (uint64_t)lo | (uint64_t)hi << 32, memory_order_release);
    atomic_store_explicit(step_interval, iv, memory_order_release);
}

static void frame_limit_live(void);

void frame_step_init(void) {
    int fps60 = rt_patch_set("fps60"), realtime = rt_patch_set("realtime"), cloth = rt_patch_set("cloth");
    if (realtime < 0) {
        rt_log("frame rate: no patch table, shipping 30 fps whole-vsync steps");
        return;
    }
    if (!rt_patch_enabled(realtime) && rt_patch_enabled(cloth)) {
        rt_patch_disable(cloth);
        rt_log("frame rate: cloth clock off, it needs the real-time step (TOTK_REALTIME=0)");
    }
    int climb = rt_patch_set("climb");   // reads the page's frame ratio, written only with the real-time step
    if (climb >= 0 && !rt_patch_enabled(realtime) && rt_patch_enabled(climb)) {
        rt_patch_disable(climb);
        rt_log("frame rate: climb speed fix off, it needs the real-time step (TOTK_REALTIME=0)");
    }
    if (rt_patch_enabled(realtime)) {
        step_word = (_Atomic uint64_t *)rt_patch_page();
        step_interval = (_Atomic uint32_t *)((uint8_t *)rt_patch_page() + 8);
        step_store((float)STEP_FIRST_S);
    }
    frame_limit_live();   // TOTK_FPS_LIMIT decides the set fps60 from the start
    rt_log("frame rate: present interval %s, %s", rt_patch_enabled(fps60) ? "1..3 (above 30 fps)" : "2..3 (shipping 30 fps)",
           step_word ? "real-time step (5-frame average of display intervals, at most 1/15 s)" : "whole-vsync steps");
}

int frame_step_realtime(void) { return step_word != NULL; }

// The frame limit (menu, TOTK_FPS_LIMIT, live): any whole rate from 30 to 240, or display (the
// refresh rate of the window's monitor, at most 240). A higher number gives 240, the rate of the shortest step the
// game survives (STEP_MIN_S). Unset, the older TOTK_FPS60=0 still means 30. A limit of 30 switches the set
// fps60 off (the shipping minimum interval 2), every other limit switches it on; the controller reads its minimum
// interval from the patched sites each frame. With the real-time step the pacer holds frames to the limit; above 60
// only the pacer changes, as the step's floor is the limit's ceiling. Without it the game steps whole 60 Hz vsyncs and the pacer
// follows the game's interval, so the limit stops at 60.
#define LIMIT_MIN_HZ 30
#define LIMIT_MAX_HZ 240   // 1 / STEP_MIN_S
static int fps60_set = -2;
static unsigned limit_seen;
static int limit_read;
static int limit_hz = -1;   // 0: display; -1 before the first read (atomic)

static int limit_parse(void) {
    const char *e = cfg_get("TOTK_FPS_LIMIT"), *old = cfg_get("TOTK_FPS60");
    if (!e || !*e) return old && !strcmp(old, "0") ? 30 : 60;
    if (!strcmp(e, "display")) return 0;
    char *end;
    long n = strtol(e, &end, 10);
    if (!*end && n > LIMIT_MAX_HZ) {
        rt_log("frame rate: TOTK_FPS_LIMIT=%s is above %d, where the game's physics runs out of memory; %d", e,
               LIMIT_MAX_HZ, LIMIT_MAX_HZ);
        return LIMIT_MAX_HZ;
    }
    if (!*end && n >= LIMIT_MIN_HZ) return (int)n;
    rt_log("frame rate: TOTK_FPS_LIMIT=%s is not %d..%d or display; 60", e, LIMIT_MIN_HZ, LIMIT_MAX_HZ);
    return 60;
}

static void frame_limit_live(void) {
    unsigned v = cfg_version();
    if (limit_read && v == limit_seen) return;
    limit_read = 1;
    limit_seen = v;
    int hz = limit_parse();
    if (hz == __atomic_load_n(&limit_hz, __ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&limit_hz, hz, __ATOMIC_RELEASE);
    if (fps60_set == -2) fps60_set = rt_patch_set("fps60");
    if (fps60_set >= 0) rt_patch_switch(fps60_set, hz != 30);
    if ((hz > 60 || hz == 0) && !step_word)
        rt_log("frame rate: limits above 60 need the real-time step (TOTK_REALTIME=1); 60 fps");
    else if (hz) rt_log("frame rate: limit %d fps", hz);
    else if (gfx_window_refresh_hz() > 0) rt_log("frame rate: limit at the monitor's refresh rate (%.3f Hz now)", gfx_window_refresh_hz());
    else rt_log("frame rate: limit at the monitor's refresh rate (60 until the window measures it)");
}

// A limit on a monitor whose rate divided by a whole number is within 1% of it (59.94 Hz, 119.88 Hz, 59.5 Hz, etc.)
// paces at that exact rate unless the swapchain presents immediately (tearing presents do not wait for refreshes; on
// Gamescope/Steam Deck IMMEDIATE is unavailable so vk_present_is_immediate() is 0 and locking stays active). At exactly
// 60 against 59.94 the pacer makes one frame more than the monitor shows every 16.7 s, which mailbox drops and FIFO holds
// as a frame of latency until its queue is full. The rate is the one Windows reports for the monitor
// (gfx_window_win.c monitor_rate_hz, QueryDisplayConfig's rational rate). The real-time step follows the display times
// the pacer gives (frame_step_present), so game speed stays right at 59.94 frames a second. Variable refresh and exact
// integer multiples keep the limit. 30 on a monitor 1% below 60 Hz paces near 29.7 Hz, just under LIMIT_MIN_HZ: the
// floors below allow the 1%.
// Behaviour from dkb-pc-recomp 1f213ae (its vsync thread and pacer), tolerance widened to 1% for any cap matching
// SavageWindRecomp 2c5b7c1 on_refresh (MIT), written here for the limit only.
static double monitor_locked_hz(int limit) {
    if (vk_present_is_immediate()) return limit;
    double r = gfx_window_refresh_hz();
    if (limit <= 0 || r < LIMIT_MIN_HZ || limit > r * 1.01) return limit;
    double k = round(r / limit), m = k >= 1 ? r / k : 0;
    if (!(k >= 1 && fabs(m - limit) < limit * 0.01)) return limit;
    static _Atomic uint32_t said_mhz;
    uint32_t mhz = (uint32_t)(m * 1000 + 0.5);
    if (atomic_exchange_explicit(&said_mhz, mhz, memory_order_relaxed) != mhz && m != limit)
        rt_log("frame rate: limit %d fps paced at %.3f Hz, the %.3f Hz monitor's rate / %.0f", limit, m, r, k);
    return m;
}

static double pace_hz_for(int limit) {
    double hz = limit ? monitor_locked_hz(limit) : gfx_window_refresh_hz();
    if (hz < LIMIT_MIN_HZ * 0.99) hz = 60;   // display rate unknown (no window yet)
    if (hz > LIMIT_MAX_HZ) hz = LIMIT_MAX_HZ;
    if (!step_word && hz > 60) hz = 60;
    // Frame generation (vk_backend.c present_pair) shows two pictures for each frame the game draws: the limit counts
    // the pictures shown and the game draws half, 30 at least (Savage Wind's framepace_period_ns, PR #1089). Only
    // while the last frame went out with a generated picture: a menu or a fade, which has none, keeps the whole limit.
    // The real-time step follows the game's presents (frame_step_present), so it is the drawn frames' interval.
    if (gfx_frame_gen_live()) hz = hz / 2 < LIMIT_MIN_HZ * 0.99 ? LIMIT_MIN_HZ : hz / 2;
    return hz;
}

uint64_t frame_step_cap_ns(void) {
    frame_limit_live();
    double hz = pace_hz_for(__atomic_load_n(&limit_hz, __ATOMIC_ACQUIRE));
    return (uint64_t)(1e9 / hz + 0.5);
}

// The frame rate the limit gives, for the performance overlay: the setting, the monitor's rate for "display", 60 at
// most without the real-time step; 0 before the first frame read the setting.
double frame_step_limit_hz(void) {
    int hz = __atomic_load_n(&limit_hz, __ATOMIC_ACQUIRE);
    if (hz < 0) return 0;
    double r = hz ? hz : gfx_window_refresh_hz();
    if (r < LIMIT_MIN_HZ) r = 60;
    return !step_word && r > 60 ? 60 : r > LIMIT_MAX_HZ ? LIMIT_MAX_HZ : r;
}

// The effective frame rate the pacer holds (halved during frame generation, monitor-locked on non-immediate presents),
// for Reflex and Anti-Lag; 0 before the first read. Computed live from atomics so it stays accurate even when
// TOTK_REALTIME=0 or display/present/frame-gen state changes.
double frame_step_pace_hz(void) {
    int hz = __atomic_load_n(&limit_hz, __ATOMIC_ACQUIRE);
    return hz < 0 ? 0.0 : pace_hz_for(hz);
}

// ---- TOTK_TRACE=perf speed lines
static uint64_t win_t0, win_frames, win_hist[4];   // win_hist: frames by present interval 1, 2, 3+ ([0] unused)
static double win_game;
static int probe = -1;
static float last_pos[3];
static uint64_t last_pos_ns;

static int read_guest(uint64_t a, void *out, size_t n) { return a && plat_mem_read(a, out, n); }
static uint64_t read_ptr(uint64_t a) {
    uint64_t p = 0;
    return read_guest(a, &p, 8) ? p : 0;
}
// 1.2.1: [main+0x4728538] (1.1.0: [[main+0x4630a68]], 1.4.3: [main+0x3add238]) +0x1e8 scene, its component 13 lists the
// resident actors; the one named "Player" has its position at +0x2b4 (MacNativeGames world_survey.c, game_version.h
// TOTK_GAME_V121/V143). The 1.1.0 slot was measured from its own dereference chain: 181 scene accesses in that build
// read it, and one of them reproduces this walk (the 14-component check, component 13, the 0x70 stride and the name
// compare) instruction for instruction. Its slot is a GOT entry pointing to the singleton's storage, so it needs
// one more dereference than the direct singleton slots of 1.2.1 and 1.4.3. The 1.1.1 slot ([main+0x4732b78], direct
// like 1.2.1's) was mapped from 1.4.3's: of the 760 places that load 1.4.3's slot, the 35 whose instruction window
// matches exactly one place in 1.1.1 (offsets and branch targets masked) all load this one.
// Reads only (plat_mem_read: 0 instead of a fault), from any host thread: the speed lines, the world clock and control.c.
uint64_t frame_step_player_actor(void) {
    uint64_t module = read_ptr(MOD_MAIN_BASE + (RT_V143 ? 0x3add238 : RT_V111 ? 0x4732b78 : RT_V110 ? 0x4630a68
                                                                                                  : 0x4728538));
    if (RT_V110) module = read_ptr(module);
    uint64_t scene = module ? read_ptr(module + 0x1e8) : 0;
    int32_t count = 0;
    if (!scene || !read_guest(scene + 0x50, &count, 4) || count < 14 || count > 256) return 0;
    uint64_t comps = read_ptr(scene + 0x58), resident = comps ? read_ptr(comps + 13 * 8) : 0;
    if (!resident || !read_guest(resident + 0x20, &count, 4) || count < 1 || count > 64) return 0;
    uint64_t links = read_ptr(resident + 0x28);
    for (int i = 0; links && i < count; i++) {
        uint64_t data = read_ptr(links + (uint64_t)i * 0x70 + 8), actor = data ? read_ptr(data + 0x40) : 0;
        uint64_t name = actor ? read_ptr(actor + 0x218) : 0;
        char text[7];
        if (name && read_guest(name, text, 7) && !memcmp(text, "Player", 7)) return actor;
    }
    return 0;
}

int frame_step_player_pos(float xyz[3]) {
    uint64_t actor = frame_step_player_actor();
    return actor && read_guest(actor + 0x2b4, xyz, 12) && isfinite(xyz[0]) && isfinite(xyz[2]);
}

#ifdef RT_PATCH_PAGE
#define HOST_CUBEMAP_DIV (RT_PATCH_PAGE + 0xf40)
static int cubemap_mode = -1;
static _Atomic uint64_t cm_allowed, cm_skipped;
#endif

static void speed_report(uint64_t now, double step, int interval) {
    if (!win_t0) {
        win_t0 = now;
        return;
    }
    win_frames++;
    win_game += step;
    win_hist[interval < 1 ? 1 : interval > 3 ? 3 : interval]++;
    if (win_frames < 120) return;
    if (probe < 0) {
        const char *e = cfg_get("TOTK_SPEED_PROBE");
        probe = e && !strcmp(e, "1");
    }
    double wall = (double)(now - win_t0) * 1e-9;
    char pos[160] = "";
    float p[3];
    if (probe && frame_step_player_pos(p)) {
        double d = last_pos_ns ? hypot(p[0] - last_pos[0], p[2] - last_pos[2]) : 0,
               s = last_pos_ns ? (double)(now - last_pos_ns) * 1e-9 : 0;
        snprintf(pos, sizeof pos, "; player %.1f %.1f %.1f, %.2f m in %.3f s = %.2f m/s", p[0], p[1], p[2], d, s,
                 s > 0 ? d / s : 0);
        memcpy(last_pos, p, sizeof p);
        last_pos_ns = now;
    }
    if (step_word)
        rt_log("fps: %llu frames in %.3f s (%.1f fps), %.3f s game stepped, speed %.3f; interval 1/2/3+ %llu/%llu/%llu%s",
               (unsigned long long)win_frames, wall, (double)win_frames / wall, win_game, win_game / wall,
               (unsigned long long)win_hist[1], (unsigned long long)win_hist[2], (unsigned long long)win_hist[3], pos);
    else
        rt_log("fps: %llu frames in %.3f s (%.1f fps), whole-vsync steps; interval 1/2/3+ %llu/%llu/%llu%s",
               (unsigned long long)win_frames, wall, (double)win_frames / wall, (unsigned long long)win_hist[1],
               (unsigned long long)win_hist[2], (unsigned long long)win_hist[3], pos);
    win_t0 = now;
    win_frames = 0;
    win_game = 0;
    memset(win_hist, 0, sizeof win_hist);
#ifdef RT_PATCH_PAGE
    if (cubemap_mode > 0) {
        uint64_t al = atomic_exchange_explicit(&cm_allowed, 0, memory_order_relaxed);
        uint64_t sk = atomic_exchange_explicit(&cm_skipped, 0, memory_order_relaxed);
        if (al || sk) rt_log("cubemap_div: %llu allowed, %llu skipped", (unsigned long long)al, (unsigned long long)sk);
    }
#endif
}

static _Atomic int64_t world_us = -1;
static _Atomic uint64_t game_us;   // game time stepped since the first present (frame_step_ticks)
static uint64_t presents;
static _Atomic uint64_t presents_cnt;

#ifdef RT_PATCH_PAGE
static void cubemap_hook(Cpu *c) {
    if (cubemap_mode < 0) cubemap_mode = rt_knob("CUBEMAP_DIV", "0");
    uint8_t en = 0;
    memcpy(&en, (const void *)(uintptr_t)(c->x[8] + 0x530), 1);
    c->x[8] = en;
    static uint64_t last_mgr, last_pf;
    static int64_t next_due_us = -1;
    static int warmup_left = 180;
    if (!en) return;
    int64_t w = atomic_load_explicit(&world_us, memory_order_relaxed);
    uint64_t pf = atomic_load_explicit(&presents_cnt, memory_order_relaxed);
    uint64_t mgr = c->x[0];
    if (w < 0 || mgr != last_mgr || (last_pf && pf > last_pf + 10)) {
        warmup_left = w < 0 ? 180 : 48;
        last_mgr = mgr;
        next_due_us = -1;
    }
    last_pf = pf;
    if (warmup_left > 0) warmup_left--;
    if (!RT_KNOB_ON(cubemap_mode)) {
        next_due_us = -1;
        atomic_fetch_add_explicit(&cm_allowed, 1, memory_order_relaxed);
        return;
    }
    if (warmup_left > 0) {
        if (w >= 0) next_due_us = w + 33333;
        atomic_fetch_add_explicit(&cm_allowed, 1, memory_order_relaxed);
        return;
    }
    if (next_due_us < 0 || w >= next_due_us) {
        next_due_us = next_due_us < 0 ? w + 33333 : next_due_us + 33333;
        if (next_due_us <= w) next_due_us = w + 33333;
        atomic_fetch_add_explicit(&cm_allowed, 1, memory_order_relaxed);
        return;
    }
    uint16_t flags = 0;
    memcpy(&flags, (const void *)(uintptr_t)(mgr + 8), 2);
    flags &= (uint16_t)~4u;
    memcpy((void *)(uintptr_t)(mgr + 8), &flags, 2);
    c->x[8] = 0;
    atomic_fetch_add_explicit(&cm_skipped, 1, memory_order_relaxed);
}

__attribute__((constructor)) static void cubemap_div_register(void) {
    if (rt_game_version == 143) rt_register_host(HOST_CUBEMAP_DIV, cubemap_hook);
}
#endif

int64_t frame_step_world_us(void) { return atomic_load_explicit(&world_us, memory_order_relaxed); }
double frame_step_now_s(void) { return step_word ? step_now : 1.0 / 60; }
uint64_t frame_step_ticks(void) { return atomic_load_explicit(&game_us, memory_order_relaxed) * 60 / 1000000; }

static void world_clock(double dt, double step) {
    presents++;
    atomic_store_explicit(&presents_cnt, presents, memory_order_relaxed);
    int64_t w = atomic_load_explicit(&world_us, memory_order_relaxed);
    if (w < 0) {
        float p[3];
        if (!frame_step_player_pos(p) || fabsf(p[0]) + fabsf(p[2]) < 1.0f) return;   // a few guest reads, until the load ends
        rt_log("frame step: world clock starts at present %llu, %.2f s after the guest started (the player at %.1f %.1f %.1f)",
               (unsigned long long)presents, rt_guest_start_ns ? (kern_now_ns() - rt_guest_start_ns) / 1e9 : 0.0, p[0],
               p[1], p[2]);
        atomic_store_explicit(&world_us, 0, memory_order_relaxed);
        return;
    }
    if (!step_word) step = dt > STEP_MAX_S ? STEP_MAX_S : dt;   // whole-vsync steps: the display time stands in
    atomic_store_explicit(&world_us, w + (int64_t)(step * 1e6 + 0.5), memory_order_relaxed);
}

// TOTK_GRASS_FADE (0 or 1, live; the menu's Grass fade-in): plants of the near grass fade in from up to twice as far as the
// game draws them, and are solid where it first would. A cell at distance v shows the share S = 1 - c + B * K / v of its
// plants, 0 to 1, from the first one on or, in every other pair of cells of a checkerboard, from the last. With K times k
// (patch set grassfade, page +200) it draws E = 1 - c + k * B * K / v, and the plant at the rank q (0 to 1) gets the
// opacity (E - q) / (E - S): none where it is first drawn, all of it once q <= S. That is linear in v, over the last
// (1 - 1 / k) of the way. Towards the edge of the grass grid k falls to 1, so no plant starts outside of it, and the draw
// is cut to the smaller E.
// The word: bits 0..10 the last plant drawn, 11 the cut is at the start, 12..14 the triangles of a plant (GRASS_FADE_TRIS_LO),
// 15..20 the opacity of the plant at the cut (/ 64), 21..28 half the plants from none to solid, 29..31 the dither's phase.
static _Atomic int grass_fading;
static _Atomic uint32_t grass_fade_frame;   // presents, the dither's phase while a temporal upscaler blends the frames

static void grass_fade_live(void) {
    static unsigned seen;
    static int read, set = -2;
    atomic_fetch_add_explicit(&grass_fade_frame, 1, memory_order_relaxed);
    unsigned v = cfg_version();
    if (read && v == seen) return;
    read = 1, seen = v;
    if (set == -2) set = rt_patch_set("grassfade");
    if (set < 0) return;
    int on = cfg_int("TOTK_GRASS_FADE") > 0;
    float k = on ? 2.0f : 1.0f;
    memcpy((uint8_t *)rt_patch_page() + 200, &k, sizeof k);   // before the switch: a site that sees it on reads it
    rt_patch_switch(set, on);
    if (atomic_exchange_explicit(&grass_fading, on, memory_order_relaxed) != on) rt_log("grass: fade-in %s", on ? "on" : "off");
}

enum { GRASS_BLADE, GRASS_STONE, GRASS_FLOWER_LONG, GRASS_FLOWER_PETAL, GRASS_FLOWER_NORMAL, GRASS_TURF };
#define G16(a) (*(const uint16_t *)(uintptr_t)(a))
#define G32(a) (*(const uint32_t *)(uintptr_t)(a))
#define G64(a) (*(const uint64_t *)(uintptr_t)(a))
#define GF(a) (*(const float *)(uintptr_t)(a))
// What a family's draw function knows of the draw it records. The families thin their cells by one rule, but each keeps the
// terms of it elsewhere: the readers below collect them.
typedef struct {
    uint64_t grid;      // the cell grid, and the cell in it: column and row (<< 8)
    uint32_t cell;
    float share, c, bk; // the share drawn as the game computed it (< 0: not at hand), and S = 1 - c + bk / v
    uint32_t tris;      // triangles of a plant
} GrassDraw;

static uint32_t grass_queue_cell(uint64_t q, uint64_t i) { return G16(q + (uint64_t)((int64_t)(int32_t)i * 4) + 12); }
static float grass_reg(const Cpu *c, int r) {
    float f;
    memcpy(&f, &c->v[r], 4);
    return f;
}
static float grass_scale(uint64_t model) { return GF(G64(model + 0x10) + 0x1a0); }

// The family a draw call belongs to and its terms, by the call's return address: -1 for draws without a fade.
static int grass_draw_family(uint64_t lr) {
    switch (lr) {
    case 0xe74bcc: return GRASS_BLADE;
    case 0x5f77c4: return GRASS_TURF;
    case 0xe6da3c: return GRASS_FLOWER_LONG;
    case 0xe7225c: return GRASS_FLOWER_PETAL;
    case 0xe6fc6c: return GRASS_FLOWER_NORMAL;
    case 0xe6b420: case 0xe6ba98: return GRASS_STONE;
    }
    return -1;
}
static GrassDraw grass_read(const Cpu *c, int family, const uint16_t *ix, uint32_t count) {
    uint64_t sp = c->sp;
    switch (family) {
    case GRASS_BLADE:   // GrassBlade0 is a triangle, GrassBlade1 two on 4 vertices
        return (GrassDraw){G64(G64(sp + 0xc8)), grass_queue_cell(G64(sp + 0xc8), G64(sp + 0xd0)), grass_reg(c, 9), grass_reg(c, 14),
                           grass_reg(c, 15) * grass_scale(G64(sp + 0x98)), count >= 6 && ix[3] <= ix[2] ? 2 : 1};
    case GRASS_TURF:
        if (G32(G64(sp + 0xa8) + 0x98) & 1) break;   // a set density, whatever the distance (likewise below)
        return (GrassDraw){G64(G64(sp + 0xe0)), (uint32_t)c->x[20] & 0xffff, grass_reg(c, 13), 1.58823526f,
                           grass_reg(c, 9) * grass_scale(G64(sp + 0xa8)), 1};
    case GRASS_FLOWER_LONG:
        if (G32(G64(sp + 0xe0) + 0x98) & 1) break;
        return (GrassDraw){G64(G64(sp + 0x120)), (uint32_t)c->x[21] & 0xffff, grass_reg(c, 12), 1.58823526f,
                           grass_reg(c, 9) * grass_scale(G64(sp + 0xe0)), G32(sp + 0x94) / 3};
    case GRASS_FLOWER_PETAL:
        if (G32(G64(sp + 0x118) + 0x98) & 1) break;
        return (GrassDraw){G64(G64(sp + 0x110)), G32(sp + 0xac) & 0xffff, grass_reg(c, 12), 1.58823526f,
                           grass_reg(c, 9) * grass_scale(G64(sp + 0x118)), G32(sp + 0xc4) / 3};
    case GRASS_FLOWER_NORMAL:
        if (G32(G64(sp + 0x118) + 0x98) & 1) break;
        return (GrassDraw){G64(G64(sp + 0x110)), G32(sp + 0xd8) & 0xffff, grass_reg(c, 12), 1.58823526f,
                           grass_reg(c, 9) * grass_scale(G64(sp + 0x118)), G32(sp + 0xc0) / 3};
    case GRASS_STONE:
        if (G32(G64(sp + 0x110) + 0x98) & 1) break;
        return (GrassDraw){G64(G64(sp + 0x108)), grass_queue_cell(G64(sp + 0x108), G64(sp + 0x100)), -1.0f, 1.16666675f,
                           grass_reg(c, 9) * grass_scale(G64(sp + 0x110)), 20};
    }
    return (GrassDraw){0};
}

// The side a cell is thinned from, as main+0xe744e8..0xe747f0 and main+0x5f6da8..0x5f7124 pick it: bit 1 of the cell's column
// and row in the field (grid +0x24 cells wide, wrapped at +0x28 and +0x2a, from +0x30 and +0x32). A full cell does not
// show its side in the draw.
static uint32_t grass_side(const GrassDraw *g) {
    uint32_t wrap = G32(g->grid + 0x24), col = g->cell & 0xff, row = g->cell >> 8;
    col += ((int32_t)col < (int16_t)G16(g->grid + 0x28) ? wrap : 0) - G16(g->grid + 0x30);
    row += ((int32_t)row < (int16_t)G16(g->grid + 0x2a) ? wrap : 0) - G16(g->grid + 0x32);
    return ((col ^ row) >> 1) & 1;
}

uint32_t grass_fade_word(const Cpu *c, int *pcount, uint64_t *pix) {
    if (!atomic_load_explicit(&grass_fading, memory_order_relaxed)) return 0;
    int family = grass_draw_family(c->x[30] - MOD_MAIN_BASE);
    if (family < 0 || *pcount < 3 || (int)c->x[2] != NVN_INDEX_TYPE_UNSIGNED_SHORT) return 0;
    uint32_t count = (uint32_t)*pcount;
    GrassDraw g = grass_read(c, family, (const uint16_t *)(uintptr_t)*pix, count);
    if (!g.grid) return 0;
    float k = GF(rt_patch_page() + 200);
    float v = GF(G64(g.grid + 0x10) + 0x14ull * ((g.cell >> 8) * G32(g.grid + 8) + (g.cell & 0xff)) + 8);
    if (!(k > 1.0f) || !(v >= 0.01f)) return 0;   // the cell the camera is in is full
    // With a full density radius (patch set grassfloor, which leaves the stones alone) the fall-off starts that much further
    // out, and no cell shows more blades than the max grass density
    float dist = v, cap = 1.0f, floor_m = GF(rt_patch_page() + 204);
    if (floor_m > 0.0f && family != GRASS_STONE) v = fmaxf(v - floor_m, 0.125f), cap = family == GRASS_BLADE ? GF(rt_patch_page() + 208) : 1.0f;
    float x = g.bk / v, drawn = fminf(1.0f - g.c + k * x, cap);
    uint32_t code = 0, per = 3 * g.tris;
    static const uint32_t tab[2] = {GRASS_FADE_TRIS_LO, GRASS_FADE_TRIS_HI};
    while (code < 8 && (tab[code >> 2] >> 8 * (code & 3) & 0xff) != g.tris) code++;
    if (code == 8 || !(drawn > 0.0f) || (g.share >= 0.0f && !(fabsf(drawn - g.share) < 0.002f)) || count / per > 2048) {
        static _Atomic int said;   // also the draws of the frame the setting changes in
        if (!atomic_load_explicit(&said, memory_order_relaxed) && !atomic_exchange(&said, 1))
            rt_log("grass: fade: unexpected draw of family %d left solid: count %u, %u triangles a plant, share %.4f, own %.4f, distance %.2f",
                   family, count, g.tris, (double)g.share, (double)drawn, (double)dist);
        return 0;
    }
    float s = 1.0f - g.c + x;
    if (s >= cap) return 0;   // all plants it may show are solid
    // All plants of the cell (`all`) from those of the draw: the game rounds to whole ones, which moves no plant's rank by
    // more than one. The rounding may also leave part of a plant at the cut, which goes
    uint32_t plants = count / per, start = grass_side(&g);
    if (!plants) return *pcount = 0;
    uint32_t cells = G32(rt_patch_page() + 256);   // the grid's cells a side (grass_grid_init), 1.97 m each
    float all = (float)plants / drawn, reach = 0.93f * (float)(cells ? cells : 32);   // the camera is in the middle
    float edge = fminf(fmaxf((reach - dist) / (0.25f * reach), 0.0f), 1.0f);
    float wide = (k - 1.0f) * edge * x * all;
    wide = wide < 2.0f ? 2.0f : wide > 510.0f ? 510.0f : 2.0f * floorf(0.5f * wide + 0.5f);
    float end = s * all + wide, keep = floorf(fminf(end, cap * all) + 0.5f);
    if (keep < 1.0f) return *pcount = 0;
    uint32_t left = (uint32_t)keep < plants ? (uint32_t)keep : plants;
    float h = (end - (float)left + 0.5f) / wide * 64.0f;
    uint32_t hi = h <= 0.0f ? 0 : h >= 63.0f ? 63 : (uint32_t)(h + 0.5f);
    *pcount = (int)(left * per);
    if (start) *pix += 2 * (uint64_t)(count - left * per);
    uint32_t phase = vk_upscaler_running() != UPSCALER_OFF ? atomic_load_explicit(&grass_fade_frame, memory_order_relaxed) & 7 : 0;
    return (left - 1) | start << 11 | code << 12 | hi << 15 | (uint32_t)wide / 2 << 21 | phase << 29;
}
#undef G16
#undef G32
#undef G64
#undef GF

// TOTK_GRASS_FLOOR (metres, 0 to 120, live; the menu's Full density radius): cells closer than this keep their full
// density, the grass draws' fall-off starting that much further out (patch set grassfloor, page +204).
// TOTK_GRASS_MAX_DENSITY (percent, 0 to 100, live): the most of each cell's tufts the grass blades' draw gives (page +208,
// the same set), so the blades within the radius, and the start of their fall-off beyond it, are no denser than that. The
// other families keep their full density. It only acts with a radius: at 0 the set stays off and the grass is the game's.
static void grass_floor_live(void) {
    static unsigned seen;
    static int read, set = -2;
    unsigned v = cfg_version();
    if (read && v == seen) return;
    read = 1, seen = v;
    if (set == -2) set = rt_patch_set("grassfloor");
    if (set < 0) return;
    float fl = (float)cfg_double("TOTK_GRASS_FLOOR");
    if (!(fl >= 0.0f)) fl = 0.0f;
    if (fl > 120.0f) fl = 120.0f;   // the big grid ends at about 119 m: no cell lies further out
    float cap = (float)cfg_double("TOTK_GRASS_MAX_DENSITY") / 100.0f;
    if (!(cap >= 0.0f) || cap > 1.0f) cap = 1.0f;
    memcpy((uint8_t *)rt_patch_page() + 204, &fl, sizeof fl);
    memcpy((uint8_t *)rt_patch_page() + 208, &cap, sizeof cap);
    rt_patch_switch(set, fl > 0.0f);
    rt_log("grass: floor %g m, max density %g %%", (double)fl, (double)cap * 100);
}

// How far (metres) the grid update prepares the cells of a layer; its cells are 1, 2 or 4 units of GRASS_UNIT (patch set
// grassgrid, page +304, +320 and +336). 4 cells of room: the camera is up to 2 off the middle of the walk.
#define GRASS_UNIT 1.97f
static void grass_layer_reach(int layer, int n, float metres) {
    uint8_t *page = rt_patch_page();
    float r = metres / GRASS_UNIT, r2 = r * r, cells = r / (float)(1 << layer) + 4;
    int half = cells < (float)(n / 2) ? (int)cells : n / 2, first = n / 2 - half, end = n / 2 + half;
    memcpy(page + 304 + 4 * layer, &r2, sizeof r2);
    memcpy(page + 320 + 4 * layer, &first, sizeof first);
    memcpy(page + 336 + 4 * layer, &end, sizeof end);
}

// With the big grid, each layer is prepared only as far as it can show grass at the current settings, instead of to the
// edge of the grid. The distances are those at a 16:9 view, where the LOD factor is 0.466: they grow as it falls (a zoom, a
// higher grass range; the game's draws hold it at 0.2454). Layer 0: the blades, flowers and turf end 35 m past the full
// density radius, the stones at 43 m and the leaves before 60 m. Layer 1 keeps the 63 m of the game's own grid; layer 2 has
// the ground cover, which ends before 170 m.
static void grass_grid_live(void) {
    static int big = -1;
    if (big < 0) big = rt_patch_page() && RT_V143 && *(uint32_t *)((uint8_t *)rt_patch_page() + 256) == 128;
    if (!big) return;
    float f, fl, k;
    memcpy(&f, (uint8_t *)rt_patch_page() + 388, sizeof f);
    memcpy(&fl, (uint8_t *)rt_patch_page() + 204, sizeof fl);
    memcpy(&k, (uint8_t *)rt_patch_page() + 200, sizeof k);
    float far = 0.4663f / fmaxf(f, 0.2454f), fade = k > 1.0f ? k : 1.0f;   // the fade draws a plant from k times as far
    grass_layer_reach(0, 128, fmaxf(fl + 35 * far * fade, fmaxf(45 * far * fade, 60 * far)));
    grass_layer_reach(1, 128, fl + 63 * far);
    grass_layer_reach(2, 128, fl + 170 * far);
}

// TOTK_GRASS_GRID (cells per side, 32 or 128, restart; the menu's Big grass grid): the size of the near grass grids,
// which game::grass init builds once (patch set grassgrid; its comment in recomp/patches-v143.txt lists the page words
// filled here).
void grass_grid_init(void) {
    int set = rt_patch_set("grassgrid");
    if (set < 0 || !rt_patch_page()) return;
    const char *e = cfg_get("TOTK_GRASS_GRID");
    uint64_t n = e && *e ? (uint64_t)cfg_double("TOTK_GRASS_GRID") : 32;
    n = n > 32 ? 128 : 32;   // the game's grid or the big one; 144 and more build the grids but draw no near grass
    uint64_t w[6] = {n << 32 | n, n * n * 20, n * n * 64, n * n * 112, n * n, n};
    memcpy((uint8_t *)rt_patch_page() + 256, w, sizeof w);
    // the moved cell queues (patch set grassgrid): the three blocks of each of the three layers, N*N entries each
    if (n != 32) {
        uint64_t *tab = (uint64_t *)((uint8_t *)rt_patch_page() + 400);
        for (int layer = 0; layer < 3; layer++)
            for (int q = 0; q < 3; q++) {
                void *b = calloc(1, 0x10 + 4 * n * n);
                if (!b) rt_fatal("grass: cannot allocate the cell queues");
                tab[layer * 4 + q] = (uint64_t)(uintptr_t)b;
            }
    }
    for (int l = 0; l < 3; l++) grass_layer_reach(l, (int)n, 1e6f);   // the whole grid until the first present
    rt_patch_switch(set, n != 32);
    rt_log("grass: grid %llu x %llu cells", (unsigned long long)n, (unsigned long long)n);
}

void frame_step_present(uint64_t display_ns, int interval) {
    grass_floor_live();
    grass_fade_live();
    grass_grid_live();
    frame_limit_live();
    // Account for the step the presented frame ran with, before publishing the next one. A reset keeps
    // the previous step on the patch page, so timed and untimed input must both count it.
    double game = step_word ? step_now : (interval > 0 ? interval : 1) / 60.0;
    double dt = last_ns ? (double)(display_ns - last_ns) * 1e-9 : 0;
    if (step_word && last_ns) {
        if (dt > STEP_RESET_S || dt < 0.001) {
            sample_count = sample_next = 0;
        } else {
            if (dt > STEP_MAX_S) dt = STEP_MAX_S;
            samples[sample_next++ % STEP_SAMPLES] = dt;
            if (sample_count < STEP_SAMPLES) sample_count++;
            double sum = 0;
            for (unsigned i = 0; i < sample_count; i++) sum += samples[i];
            double step = sum / sample_count;
            if (step < STEP_MIN_S) step = STEP_MIN_S;
            step_store((float)step);
        }
    }
    last_ns = display_ns;
    atomic_store_explicit(&game_us, atomic_load_explicit(&game_us, memory_order_relaxed) + (uint64_t)(game * 1e6 + 0.5),
                          memory_order_relaxed);
    world_clock(dt, game);
    if (rt_trace & RT_TRACE_PERF) speed_report(display_ns, game, interval);
}
