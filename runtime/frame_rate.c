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
// the pacer (frame_step_cap_ns, TOTK_FPS_LIMIT). Hair and cloth follow the game step in either mode.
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
#include "cloth_step.h"
#if __has_include("patches.h")
#include "patches.h"
#endif
#include "platform/platform.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#define STEP_SAMPLES 5
#define STEP_MAX_S (1.0 / 15.0)    // longest step; a longer frame slows the game down
#define STEP_RESET_S 0.25          // a gap this long (loading, a debugger) restarts the average
#define STEP_FIRST_S (1.0 / 60.0)
#define STEP_MIN_S (1.0 / 240.0)   // shortest step; a shorter one makes the game's physics run out of memory

static int realtime_step;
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

#ifdef RT_PATCH_PAGE
static int garment_mesh(uint64_t context) {
    uint64_t instance = LD64(context + 0x10);
    if (!instance) return 0;
    uint64_t data = LD64(instance + 0x18);
    if (!data) return 0;
    uint64_t name = LD64(data + 0x18) & ~UINT64_C(1);   // hkStringPtr ownership bit
    if (!name || !mem_guest_readable(name, 32)) return 0;
    const char *s = (const char *)(uintptr_t)name;
    return cloth_panel(s);
}

void f_7003adfb50(Cpu *c) {
    unsigned type = LD32(c->x[25] + 0x24);
    if (!cloth_step_link(type)) return;
    if (!step_word || LD8(c->x[23] + 0x2b) || LD32(c->x[19] + 0x178) != 1) return;
    uint32_t bits = (uint32_t)atomic_load_explicit(step_word, memory_order_acquire);
    float ratio, dt, strength;
    memcpy(&ratio, &bits, sizeof ratio);
    memcpy(&dt, (const void *)(uintptr_t)(c->x[19] + 0x190), sizeof dt);
    ratio = cloth_step_ratio(ratio, dt);
    if (!ratio || ratio >= 1.f || !garment_mesh(c->x[21])) return;
    memcpy(&strength, &c->v[0], sizeof strength);
    strength *= ratio * ratio;
    memcpy(&c->v[0], &strength, sizeof strength);
}
#endif

static void frame_limit_live(void);

void frame_step_init(void) {
    int fps60 = rt_patch_set("fps60"), realtime = rt_patch_set("realtime"), cloth = rt_patch_set("cloth");
    if (realtime < 0) {
        rt_log("frame rate: no patch table, shipping 30 fps whole-vsync steps");
        return;
    }
#ifdef RT_PATCH_PAGE
    if (rt_game_version == 143 && cloth >= 0)
        rt_register_host(RT_PATCH_PAGE + 0xb50, f_7003adfb50);
#endif
    if (cloth >= 0) rt_patch_switch(cloth, 1);
    realtime_step = rt_patch_enabled(realtime);
    int climb = rt_patch_set("climb");   // reads the page's frame ratio, written only with the real-time step
    if (climb >= 0 && !rt_patch_enabled(realtime) && rt_patch_enabled(climb)) {
        rt_patch_disable(climb);
        rt_log("frame rate: climb speed fix off, it needs the real-time step (TOTK_REALTIME=0)");
    }
    if (realtime_step || cloth >= 0) {
        step_word = (_Atomic uint64_t *)rt_patch_page();
        step_interval = (_Atomic uint32_t *)((uint8_t *)rt_patch_page() + 8);
        step_store(realtime_step ? (float)STEP_FIRST_S : 1.f / 30.f);
    }
    frame_limit_live();   // TOTK_FPS_LIMIT decides the set fps60 from the start
    rt_log("frame rate: present interval %s, %s", rt_patch_enabled(fps60) ? "1..3 (above 30 fps)" : "2..3 (shipping 30 fps)",
           realtime_step ? "real-time step (5-frame average of display intervals, at most 1/15 s)" : "whole-vsync steps");
}

int frame_step_realtime(void) { return realtime_step; }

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
static int limit_hz = -1;   // 0: display; -1 before the first read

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
    if (hz == limit_hz) return;
    limit_hz = hz;
    if (fps60_set == -2) fps60_set = rt_patch_set("fps60");
    if (fps60_set >= 0) rt_patch_switch(fps60_set, hz != 30);
    if ((hz > 60 || hz == 0) && !realtime_step)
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

uint64_t frame_step_cap_ns(void) {
    frame_limit_live();
    double hz = limit_hz ? monitor_locked_hz(limit_hz) : gfx_window_refresh_hz();
    if (hz < LIMIT_MIN_HZ * 0.99) hz = 60;   // display rate unknown (no window yet)
    if (hz > LIMIT_MAX_HZ) hz = LIMIT_MAX_HZ;
    // Frame generation (vk_backend.c present_pair) shows two pictures for each frame the game draws: the limit counts
    // the pictures shown and the game draws half, 30 at least (Savage Wind's framepace_period_ns, PR #1089). Only
    // while the last frame went out with a generated picture: a menu or a fade, which has none, keeps the whole limit.
    // The real-time step follows the game's presents (frame_step_present), so it is the drawn frames' interval.
    if (gfx_frame_gen_live()) hz = hz / 2 < LIMIT_MIN_HZ * 0.99 ? LIMIT_MIN_HZ : hz / 2;
    return (uint64_t)(1e9 / hz + 0.5);
}

// The frame rate the limit gives, for the performance overlay: the setting, the monitor's rate for "display", 60 at
// most without the real-time step; 0 before the first frame read the setting.
double frame_step_limit_hz(void) {
    int hz = limit_hz;
    if (hz < 0) return 0;
    double r = hz ? hz : gfx_window_refresh_hz();
    if (r < LIMIT_MIN_HZ) r = 60;
    return !realtime_step && r > 60 ? 60 : r > LIMIT_MAX_HZ ? LIMIT_MAX_HZ : r;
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
// one more dereference than the direct singleton slots of 1.2.1 and 1.4.3.
static int player_pos(float xyz[3]) {
    uint64_t module = read_ptr(MOD_MAIN_BASE + (RT_V143 ? 0x3add238 : RT_V110 ? 0x4630a68 : 0x4728538));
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
        if (name && read_guest(name, text, 7) && !memcmp(text, "Player", 7))
            return read_guest(actor + 0x2b4, xyz, 12) && isfinite(xyz[0]) && isfinite(xyz[2]);
    }
    return 0;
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
    if (probe && player_pos(p)) {
        double d = last_pos_ns ? hypot(p[0] - last_pos[0], p[2] - last_pos[2]) : 0,
               s = last_pos_ns ? (double)(now - last_pos_ns) * 1e-9 : 0;
        snprintf(pos, sizeof pos, "; player %.1f %.1f %.1f, %.2f m in %.3f s = %.2f m/s", p[0], p[1], p[2], d, s,
                 s > 0 ? d / s : 0);
        memcpy(last_pos, p, sizeof p);
        last_pos_ns = now;
    }
    if (realtime_step)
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
double frame_step_now_s(void) { return realtime_step ? step_now : 1.0 / 60; }
uint64_t frame_step_ticks(void) { return atomic_load_explicit(&game_us, memory_order_relaxed) * 60 / 1000000; }

static void world_clock(double dt, double step) {
    presents++;
    atomic_store_explicit(&presents_cnt, presents, memory_order_relaxed);
    int64_t w = atomic_load_explicit(&world_us, memory_order_relaxed);
    if (w < 0) {
        float p[3];
        if (!player_pos(p) || fabsf(p[0]) + fabsf(p[2]) < 1.0f) return;   // a few guest reads, until the load ends
        rt_log("frame step: world clock starts at present %llu, %.2f s after the guest started (the player at %.1f %.1f %.1f)",
               (unsigned long long)presents, rt_guest_start_ns ? (kern_now_ns() - rt_guest_start_ns) / 1e9 : 0.0, p[0],
               p[1], p[2]);
        atomic_store_explicit(&world_us, 0, memory_order_relaxed);
        return;
    }
    if (!realtime_step) step = dt > STEP_MAX_S ? STEP_MAX_S : dt;   // whole-vsync steps: the display time stands in
    atomic_store_explicit(&world_us, w + (int64_t)(step * 1e6 + 0.5), memory_order_relaxed);
}

void frame_step_present(uint64_t display_ns, int interval) {
    frame_limit_live();
    // Account for the step the presented frame ran with, before publishing the next one. A reset keeps
    // the previous step on the patch page, so timed and untimed input must both count it.
    double game = realtime_step ? step_now : (interval > 0 ? interval : 1) / 60.0;
    double dt = last_ns ? (double)(display_ns - last_ns) * 1e-9 : 0;
    if (realtime_step && last_ns) {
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
    if (!realtime_step && step_word) step_store((float)game);
    atomic_store_explicit(&game_us, atomic_load_explicit(&game_us, memory_order_relaxed) + (uint64_t)(game * 1e6 + 0.5),
                          memory_order_relaxed);
    world_clock(dt, game);
    if (rt_trace & RT_TRACE_PERF) speed_report(display_ns, game, interval);
}
