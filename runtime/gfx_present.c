// Vulkan surface and swapchain, present blit, 60 Hz vsync thread, focus: the window-system-free half of the window
// (the other half: gfx_window_win.c with Win32, gfx_window_sdl.c with SDL, through gfx_wsys.h).
// Swapchain set-up ported from LAS Recomp, runtime/nvn/vulkan/device.c:254-330 (https://github.com/peiikai/LASRecomp @
// da35b83a9611d046a9a681aae668d7085954d37f, MIT, Copyright (c) 2026 Peiikai). Focus and vsync behaviour from
// MacNativeGames, games/totk/runtime/frontend.m:88-97, 175-176, 350-352 (https://github.com/ly05010419/MacNativeGames @
// b75be8cfa704df3701e86130c8ced268e79d6b11, MIT, Copyright (c) 2026 MacNativeGames contributors).
//
// Threads: the window thread (the back end's) owns the window and never runs guest code. The vsync thread signals the
// bound system events. Presents come from any host thread (the back end's present worker) and take g_pl; every queue
// submission takes the recursive queue lock (vk_queue_lock). The swapchain is rebuilt lazily: a resize only marks it
// dirty (gfx_window_mark_dirty), the next present (or gfx_window_resize) rebuilds it.
//
// The in-game menu (ui/menu.h) draws over the game image in the present's command buffer, after the blit. The window's
// size and fullscreen state are the settings TOTK_WINDOW_SIZE and TOTK_FULLSCREEN, which the back end applies at start
// and whenever a cfg_set changes them (window_settings_live -> gfx_window_apply_settings).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "flight.h"
#include "fs.h"
#include "travel_prefetch.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "host.h"
#include "input.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "ui/menu.h"
#include "vk.h"
#include "vk_fg.h"

#define FRAMES 4   // two frame-generation pairs in flight when async flip pacing overlaps blit N with pair N-1
#define MAX_IMAGES 16
#define MAX_FLIPS 8
#define VSYNC_NS 1000000000ull
#define VSYNC_HZ 60

// ---- queue lock
// The recorder queues the parts it records and submits them later (vk_rec.c rec_submit): the first lock of a thread
// waits until the parts queued before it are submitted, so whatever it puts on the queue comes after them, as when
// the submitting thread submitted them itself. Not inside a held lock: the recorder takes this lock to submit.
// A contended lock is timed for the `waits:` line (VKW_QL); ql_fini marks a pool teardown holding it (VKW_QL_FINI).
static PlatRMutex g_ql;
static _Thread_local int ql_depth;
static volatile int32_t ql_fini;
void vk_queue_lock(void) {
    if (!ql_depth) rec_queue_wait();
    if (!plat_rmutex_trylock(&g_ql)) {
        uint64_t t0 = plat_now_ns();
        int fini = __atomic_load_n(&ql_fini, __ATOMIC_RELAXED);
        plat_rmutex_lock(&g_ql);
        uint64_t ns = plat_now_ns() - t0;
        vk_wait_note(VKW_QL, ns);
        if (fini) vk_wait_note(VKW_QL_FINI, ns);
    }
    ql_depth++;
}
void vk_queue_fini_hold(int on) { __atomic_store_n(&ql_fini, on, __ATOMIC_RELAXED); }
void vk_queue_unlock(void) {
    ql_depth--;
    plat_rmutex_unlock(&g_ql);
}

// ---- window state shared with the back end
static VkSurfaceKHR g_surface;
static volatile int32_t g_dirty;               // the window was resized; swapchain stale
static volatile int32_t g_restart;             // gfx_window_request_restart: closing the window starts the game again
static volatile int32_t g_focused = 1;
static volatile int32_t g_focus_msgs;
static PlatRMutex g_start_lock;       // gfx_window_start / vsync start
static int g_started;

// Slow-display acquire guard (adapted from mkw-recomp 417543e, MIT): a display that holds swapchain images past
// ACQ_WAIT puts acquire into non-blocking mode so frames are skipped cleanly instead of stalling replay and game.
#define ACQ_WAIT 100000000ull
#define ACQ_EVERY 1000000000ull
#define ACQ_REMAKE 3000000000ull
static struct {
    int late, errors, remade;
    unsigned skipped;
    uint64_t last, since, began;
} g_acq;

static uint64_t acq_wait(int every) { return every ? ACQ_EVERY : g_acq.late ? 0 : ACQ_WAIT; }

static int acq_done(VkResult r, uint64_t t0, uint64_t t1) {
    static unsigned said;
    if (!g_acq.late && t1 - t0 >= ACQ_WAIT) {
        g_acq.late = 1, g_acq.skipped = 0, g_acq.began = t0;
        if (said < 8)
            rt_log("gfx: the display kept the window's images %.0f ms: skipping frames until it gives them back",
                   (t1 - t0) / 1e6);
    }
    if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) {
        if (g_acq.late && t1 - t0 < ACQ_WAIT && t1 - g_acq.last < ACQ_WAIT) {
            g_acq.late = 0;
            if (said++ < 8)
                rt_log("gfx: the display gives images back again after %.1f s (%u frames skipped)",
                       (t1 - g_acq.began) / 1e9, g_acq.skipped);
        }
        g_acq.last = t1, g_acq.since = 0, g_acq.errors = g_acq.remade = 0;
        return 0;
    }
    g_acq.skipped++;
    if (!g_acq.since) g_acq.since = t0;
    int timeout = r == VK_TIMEOUT || r == VK_NOT_READY;
    if (g_acq.remade || (timeout ? t1 - g_acq.since < ACQ_REMAKE : ++g_acq.errors < 3)) return 0;
    g_acq.remade = 1;
    rt_log("gfx: no swapchain image for %.1f s (%d): rebuilding the swapchain", (t1 - g_acq.since) / 1e9, (int)r);
    return 1;
}

void gfx_window_mark_dirty(void) { plat_xchg32(&g_dirty, 1); }

// The window gained or lost the focus: the game hears it as nn::oe's focus state and a notification message. The line
// carries the local wall time, the only one in the log: when a GPU hang takes the whole system down, the log ends
// without an error, and this time set against the driver's entry in the Windows event log (nvlddmkm 153, Display 4101)
// tells whether an alt-tab or an overlay came before the hang or followed it.
void gfx_window_focus_changed(int in) {
    plat_xchg32(&g_focused, in);
    oe_set_focus(in);                          // pinned to 1 by TOTK_ASSUME_FOCUS inside
    oe_push_message(OE_MSG_FOCUS_STATE_CHANGED);
    plat_inc32(&g_focus_msgs);
    struct tm t;
    plat_local_time(&t);
    rt_log("gfx: window %s the focus at %04d-%02d-%02d %02d:%02d:%02d local time", in ? "gained" : "lost",
           t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
}

// The window was closed: the process ends with it, as in MNG, once a save Commit still running in the background is
// done. After gfx_window_request_restart the executable then starts again with the same command line and environment
// (plat_restart), and the new process waits until this one is gone (main.c) before it moves the log and opens the
// RomFS and the saves.
void gfx_window_closed(void) {
    int restart = plat_cas32(&g_restart, 0, 0) != 0;
    rt_log("gfx: window closed; %s", restart ? "restarting" : "exiting");
    fs_failed_summary();
    fs_save_flush();
    cfg_save();   // a menu edit may still be inside its 400 ms write debounce
    vk_pipeline_save();
    playtime_save();
    input_record_save();
    prof_write();   // plat_exit runs no atexit handlers
    if (restart) {
        plat_setenv("TOTK_REEXEC", NULL);   // the new process counts its own address-space retries (memory.c)
        if (!plat_restart()) rt_log("gfx: the restart could not start the game again");
    }
    plat_exit(0);
}

void gfx_window_request_restart(void) {
    plat_xchg32(&g_restart, 1);
    gfx_window_request_close();
}

static volatile int32_t g_user_close;

void gfx_window_mark_user_close(void) { plat_xchg32(&g_user_close, 1); }

int gfx_window_user_close(void) { return plat_cas32(&g_user_close, 0, 0) != 0; }

int gfx_window_restart_pending(void) { return plat_cas32(&g_restart, 0, 0) != 0; }

// TOTK_FULLSCREEN=1: borderless window over the monitor. TOTK_WINDOW_SIZE=<w>x<h>: client area of the window (the
// swapchain follows the window; the game image is scaled to it).
int gfx_cfg_fullscreen(void) { return cfg_bool("TOTK_FULLSCREEN"); }

void gfx_cfg_window_size(int *w, int *h) {
    unsigned size[2];
    cfg_display_size("TOTK_WINDOW_SIZE", size);
    *w = (int)size[0];
    *h = (int)size[1];
}

// The refresh rate of the window's monitor (TOTK_FPS_LIMIT=display), measured by the back end's window thread when the
// window opens, lands on another monitor or the display mode changes; readers take the stored value.
static volatile int32_t g_rate_mhz;   // millihertz, 0 unknown

void gfx_window_set_refresh(double hz) {
    int32_t mhz = (int32_t)(hz * 1000 + 0.5);
    if (plat_xchg32(&g_rate_mhz, mhz) != mhz) rt_log("gfx: monitor refresh rate %.3f Hz", hz);
}

static volatile int32_t g_mon_w, g_mon_h;

void gfx_window_set_monitor(int w, int h) {
    if (w <= 0 || h <= 0) return;
    plat_xchg32(&g_mon_w, w);
    plat_xchg32(&g_mon_h, h);
}

int gfx_window_monitor_cached(int *w, int *h) {
    int ww = (int)plat_cas32(&g_mon_w, 0, 0), hh = (int)plat_cas32(&g_mon_h, 0, 0);
    if (ww <= 0 || hh <= 0) return 0;
    *w = ww;
    *h = hh;
    return 1;
}

double gfx_window_refresh_hz(void) { return __atomic_load_n(&g_rate_mhz, __ATOMIC_ACQUIRE) / 1000.0; }

// ---- swapchain and present state (g_pl)
// Lock order: g_pl -> g_ql -> g_sc_life. g_sc_life protects g_sc lifetime for vk_reflex_marker() without holding g_pl.
static PlatRMutex g_pl;
static PlatMutex g_sc_life = PLAT_MUTEX_INIT;
static int g_fence_waiters, g_releasing;   // protected by g_pl
static VkSwapchainKHR g_sc;

static int lock_split_on(void) {
    static int lock_split = -1;
    int v = __atomic_load_n(&lock_split, __ATOMIC_ACQUIRE);
    if (v < 0) {
        v = rt_knob("PRESENT_LOCK_SPLIT", "1");
        __atomic_store_n(&lock_split, v, __ATOMIC_RELEASE);
    }
    return RT_KNOB_ON(v);
}
static VkFormat g_sc_fmt;
static int g_sc_hdr;                        // HDR10 (TOTK_HDR, vk_hdr.c): PQ code values in Rec. 2020
static VkExtent2D g_sc_ext;
static int g_scaler;                        // the last present: 0 the game image 1:1, 1 scaled by the blit, 2 by FSR
static uint32_t g_sc_n;
static uint32_t g_sc_min;                   // caps.minImageCount of the current swapchain
static VkImage g_sc_img[MAX_IMAGES];
static VkImageView g_sc_view[MAX_IMAGES];   // colour attachment views for the menu overlay
static VkSemaphore g_render_done[MAX_IMAGES];
static VkCommandPool g_pool;
static VkCommandBuffer g_cb[FRAMES];
static VkFence g_fence[FRAMES];
static VkSemaphore g_acquire[FRAMES];
// Per fence slot, what its last submission read, for vk_present_reads and vk_present_fault_log without g_pl: the
// source image, the frame, the timeline value after it (the next submission's signal follows the blit in queue order),
// and 1 until the slot's fence wait has seen it done.
static struct { uint64_t img, frame, tl_after; int busy; } g_src[FRAMES];
static unsigned g_frame;
static int g_capture;
static VkBuffer g_cap_buf;
static VmaAllocation g_cap_alloc;
static uint8_t *g_cap_ptr;
static VkDeviceSize g_cap_size;
static int g_cap_w, g_cap_h, g_cap_valid;
// Ring buffer of blitted swapchain images awaiting flip_one() / vk_present_flip_tag(), oldest at g_flip_head.
static int g_flip_head, g_flip_n;
static uint32_t g_flip_idx[MAX_FLIPS];
static uint64_t g_flip_tag[MAX_FLIPS];
static int g_flip_gen[MAX_FLIPS];  // that blit shows a generated picture: its present carries no present ID
// Signalled by flip_one() so present_image() can yield g_pl on VK_NOT_READY without busy-spinning.
static PlatMutex g_flip_wait_l = PLAT_MUTEX_INIT;
static PlatCond g_flip_wait_cv = PLAT_COND_INIT;
static uint64_t g_flip_done_seq;
static volatile int64_t g_shown;   // presents queued since the start (gfx_presents_shown)
static int g_overlay_on;           // the pair's generated picture laid the menu out: the game's frame draws it again
static int g_fg_images = -1;       // the swapchain was built with frame generation's extra image (build_swapchain)

// ---- TOTK_FLIGHT thumbnails (flight.c; g_pl): each present also blits the swapchain image down into slot frame % g_th_n
// of a host-visible ring. A slot's tag names the frame it holds complete; recording a new frame clears the tag first,
// and the tag is set once the fence of that present has signalled.
#define TH_BYTES ((VkDeviceSize)FLIGHT_THUMB_W * FLIGHT_THUMB_H * 4)
static int g_th_n, g_th_failed;
static uint64_t g_th_frame;                // frame of the next vk_present_image call (vk_thumbs_frame)
static uint64_t *g_th_tag;                 // per ring slot
static uint64_t g_th_pending[FRAMES];      // per fence slot: the frame whose thumbnail its submission writes
static VkImage g_th_img;
static VmaAllocation g_th_img_alloc;
static VkFormat g_th_fmt;
static VkBuffer g_th_buf;
static VmaAllocation g_th_alloc;
static uint8_t *g_th_ptr;

// ---- vsync
static PlatMutex g_vs_lock = PLAT_MUTEX_INIT;
static uint64_t g_vs_ev[16];
static int g_vs_nev;
static volatile int32_t *g_vs_ctr[4];
static int g_vs_nctr;
static volatile int64_t g_ticks;
static volatile int64_t g_vs_start_ns;
static int g_vs_started;

static void vsync_main(void *arg) {
    (void)arg;
    plat_thread_priority(PLAT_PRIO_HIGHEST);
    uint64_t n = 0;
    for (;;) {
        uint64_t start = (uint64_t)g_vs_start_ns;
        uint64_t due = start + (n + 1) * VSYNC_NS / VSYNC_HZ;
        uint64_t now = kern_now_ns();
        if (now > due + 100000000ull) {                  // the process stalled: restart the schedule, no catch-up burst
            g_vs_start_ns = (int64_t)(now - (n + 1) * VSYNC_NS / VSYNC_HZ);
        } else if (due > now) {
            plat_wait_ns(due - now);
        }
        n++;
        plat_xchg64(&g_ticks, (int64_t)n);
        uint64_t ev[16];
        volatile int32_t *ctr[4];
        int ne, nc;
        plat_mutex_lock_shared(&g_vs_lock);
        ne = g_vs_nev;
        nc = g_vs_nctr;
        memcpy(ev, g_vs_ev, sizeof ev);
        memcpy(ctr, g_vs_ctr, sizeof ctr);
        plat_mutex_unlock_shared(&g_vs_lock);
        for (int i = 0; i < nc; i++) plat_inc32(ctr[i]);
        for (int i = 0; i < ne; i++) kern_signal_system_event(ev[i]);
    }
    return;
}

static void vsync_ensure(void) {
    plat_rmutex_lock(&g_start_lock);
    if (!g_vs_started) {
        g_vs_started = 1;
        g_vs_start_ns = (int64_t)kern_now_ns();
        if (!plat_thread_spawn(vsync_main, NULL, "vsync", 0)) rt_fatal("gfx: cannot start the vsync thread");
    }
    plat_rmutex_unlock(&g_start_lock);
}

void gfx_vsync_bind(uint64_t system_event) {
    plat_mutex_lock(&g_vs_lock);
    int have = 0;
    for (int i = 0; i < g_vs_nev; i++) have |= g_vs_ev[i] == system_event;
    if (!have) {
        if (g_vs_nev == 16) rt_fatal("gfx: more than 16 vsync events");
        g_vs_ev[g_vs_nev++] = system_event;
    }
    plat_mutex_unlock(&g_vs_lock);
    vsync_ensure();
}

void gfx_vsync_bind_counter(volatile int32_t *counter) {
    plat_mutex_lock(&g_vs_lock);
    if (g_vs_nctr == 4) rt_fatal("gfx: more than 4 vsync counters");
    g_vs_ctr[g_vs_nctr++] = counter;
    plat_mutex_unlock(&g_vs_lock);
    vsync_ensure();
}

uint64_t gfx_vsync_ticks(void) { return (uint64_t)plat_cas64(&g_ticks, 0, 0); }
uint64_t gfx_vsync_time_ns(uint64_t tick) { return (uint64_t)g_vs_start_ns + tick * VSYNC_NS / VSYNC_HZ; }

// ---- focus
int gfx_window_focused(void) { return g_focused; }
unsigned gfx_window_focus_messages(void) { return (unsigned)g_focus_msgs; }

// Present path (g_pl held): a settings change (cfg_version) reaches the window thread, which applies a changed size or
// fullscreen; a changed TOTK_VK_PRESENT rebuilds the swapchain at this present.
static void reflex_apply_locked(void);

static void window_settings_live(void) {
    static unsigned seen;
    static int started;
    static char present[16];   // the TOTK_VK_PRESENT the swapchain was made with
    unsigned v = cfg_version();
    // Every present: Reflex follows the frame limit, and with fps_limit = display the window measures the monitor's
    // rate after the swapchain is made, with no settings change to announce it. Unchanged, it returns at once.
    if (started) reflex_apply_locked();
    if (started && v == seen) return;
    seen = v;
    res_fov_live();
    res_dynres_live();
    const char *e = cfg_value("TOTK_VK_PRESENT");
    if (!started || strncmp(e, present, sizeof present - 1)) {
        snprintf(present, sizeof present, "%s", e);
        if (started) plat_xchg32(&g_dirty, 1);
    }
    // frame_gen switched in the menu: the swapchain is built again with its image count
    if (started && g_fg_images >= 0 && (vk_fg_engine() != VK_FG_OFF) != g_fg_images) plat_xchg32(&g_dirty, 1);
    if (started) gfx_window_apply_settings();
    reflex_apply_locked();
    started = 1;
}

// ---- NVIDIA Reflex Low Latency (VK_NV_low_latency2)
static PFN_vkSetLatencySleepModeNV g_reflex_set_mode;
static PFN_vkLatencySleepNV g_reflex_sleep;
static PFN_vkSetLatencyMarkerNV g_reflex_marker;
static VkSemaphore g_reflex_sem;
static uint64_t g_reflex_val;
// Present IDs (VK_KHR_present_id, VK_NV_low_latency2): each frame gets its ID once, when the game acquires its window
// texture (SIMULATION_START, vk_reflex_frame_begin), and the frame carries it to its input sample, its submissions
// (vk_reflex_submit_id: the game thread's current frame, or the frame a replay or present thread set for the work it
// does) and its present (PresentJob.pid, vk_reflex_present_frame, flip_locked), so the driver can match every marker
// of a frame to the present of that frame.
static uint64_t g_reflex_frame_next;            // the last ID handed out
static uint64_t g_reflex_frame;                 // the frame the game simulates now
static _Thread_local uint64_t t_reflex_submit;  // the frame whose work this thread submits; 0: g_reflex_frame
static uint64_t g_blit_pid, g_flip_pid[MAX_FLIPS]; // the frame of the blit being made and of each present waiting (g_pl)
static uint64_t g_last_pid;                     // the last present ID presented (g_pl): present IDs only go up
static int g_reflex_mode = -1;   // 0=off, 1=on, 2=boost
static uint32_t g_reflex_min_us = 1;

static int reflex_mode_from_cfg(void) {
    const char *v = cfg_value("TOTK_REFLEX");
    if (!v || !strcmp(v, "off") || !strcmp(v, "0")) return 0;
    if (!strcmp(v, "boost") || !strcmp(v, "2")) return 2;
    return 1;
}

static void reflex_apply_locked(void) {
    VkCtx *c = vk_ctx();
    if (!c || !c->has_nv_reflex || !g_sc) return;
    if (!g_reflex_set_mode) {
        g_reflex_set_mode = (PFN_vkSetLatencySleepModeNV)vkGetDeviceProcAddr(c->device, "vkSetLatencySleepModeNV");
        PFN_vkLatencySleepNV sleep_fn = (PFN_vkLatencySleepNV)vkGetDeviceProcAddr(c->device, "vkLatencySleepNV");
        PFN_vkSetLatencyMarkerNV marker_fn = (PFN_vkSetLatencyMarkerNV)vkGetDeviceProcAddr(c->device, "vkSetLatencyMarkerNV");
        __atomic_store_n(&g_reflex_sleep, sleep_fn, __ATOMIC_RELEASE);
        __atomic_store_n(&g_reflex_marker, marker_fn, __ATOMIC_RELEASE);
    }
    if (!g_reflex_set_mode) return;
    if (!__atomic_load_n(&g_reflex_sem, __ATOMIC_ACQUIRE)) {
        VkSemaphoreTypeCreateInfo ti = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
            .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
            .initialValue = 0
        };
        VkSemaphoreCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &ti};
        VkSemaphore sem = VK_NULL_HANDLE;
        if (vkCreateSemaphore(c->device, &si, NULL, &sem) != VK_SUCCESS) return;
        __atomic_store_n(&g_reflex_sem, sem, __ATOMIC_RELEASE);
    }
    int mode = reflex_mode_from_cfg();
    uint32_t min_us = 0;
    // The driver's sleep holds frames to the same rate as the pacer (frame_rate.c frame_step_pace_hz): the setting,
    // the monitor's rate for fps_limit = display, halved while frame generation runs, 60 without the real-time step.
    // cfg_int would read "display" as the setting's default, 60, and Reflex would hold a 144 Hz monitor to 60 fps.
    double hz = frame_step_pace_hz();
    if (hz > 0) min_us = (uint32_t)(1e6 / hz);
    if (mode == __atomic_load_n(&g_reflex_mode, __ATOMIC_ACQUIRE) && min_us == g_reflex_min_us) return;
    g_reflex_min_us = min_us;
    VkLatencySleepModeInfoNV mi = {
        .sType = VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV,
        .lowLatencyMode = mode > 0 ? VK_TRUE : VK_FALSE,
        .lowLatencyBoost = mode == 2 ? VK_TRUE : VK_FALSE,
        .minimumIntervalUs = min_us
    };
    VkResult r = g_reflex_set_mode(c->device, g_sc, &mi);
    __atomic_store_n(&g_reflex_mode, mode, __ATOMIC_RELEASE);
    rt_log("REFLEX: NVIDIA Reflex Low Latency -> %s (minInterval=%u us, VK_NV_low_latency2=%s)",
           mode == 2 ? "ON + BOOST" : mode == 1 ? "ON" : "OFF", min_us, r == VK_SUCCESS ? "OK" : "ERR");
}

int vk_has_reflex(void) {
    VkCtx *c = vk_ctx();
    return c && c->has_nv_reflex;
}

// TOTK_TRACE=perf, every LAT_EVERY presents: the time from a frame's start (its window texture acquired) to its
// present call on the host, with Reflex off or on, and with Reflex on the driver's own reports of the same frames
// (vkGetLatencyTimingsNV): how many came back with every marker matched to their present, and their simulation start
// to GPU render end. The frame's start is kept by its ID, so it also shows that a present carries its frame's ID.
#define LAT_RING 64
#define LAT_EVERY 600
static struct { uint64_t id, start_ns; } g_lat_start[LAT_RING];
static struct { uint64_t n, ns, presents; } g_lat;
static PFN_vkGetLatencyTimingsNV g_reflex_timings;

uint64_t vk_reflex_frame_begin(void) {
    uint64_t id = __atomic_add_fetch(&g_reflex_frame_next, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&g_reflex_frame, id, __ATOMIC_RELAXED);
    if (rt_trace & RT_TRACE_PERF) g_lat_start[id % LAT_RING].start_ns = kern_now_ns(), g_lat_start[id % LAT_RING].id = id;
    return id;
}

// g_pl held, after the present of frame pid
static void latency_note(VkCtx *c, uint64_t pid) {
    if (!(rt_trace & RT_TRACE_PERF) || !pid) return;
    if (g_lat_start[pid % LAT_RING].id == pid) g_lat.n++, g_lat.ns += kern_now_ns() - g_lat_start[pid % LAT_RING].start_ns;
    if (++g_lat.presents % LAT_EVERY) return;
    char drv[200] = "";
    int rmode = __atomic_load_n(&g_reflex_mode, __ATOMIC_ACQUIRE);
    VkSwapchainKHR sc = __atomic_load_n(&g_sc, __ATOMIC_ACQUIRE);
    if (rmode >= 0 && sc) {
        if (!g_reflex_timings) g_reflex_timings = (PFN_vkGetLatencyTimingsNV)vkGetDeviceProcAddr(c->device, "vkGetLatencyTimingsNV");
        static VkLatencyTimingsFrameReportNV rep[64];
        VkGetLatencyMarkerInfoNV gi = {.sType = VK_STRUCTURE_TYPE_GET_LATENCY_MARKER_INFO_NV};
        if (g_reflex_timings) {
            g_reflex_timings(c->device, sc, &gi);   // the count first
            if (gi.timingCount > 64) gi.timingCount = 64;
            for (uint32_t i = 0; i < gi.timingCount; i++)
                rep[i] = (VkLatencyTimingsFrameReportNV){.sType = VK_STRUCTURE_TYPE_LATENCY_TIMINGS_FRAME_REPORT_NV};
            gi.pTimings = rep;
            if (gi.timingCount) g_reflex_timings(c->device, sc, &gi);
            uint32_t full = 0;
            double sum = 0;
            for (uint32_t i = 0; i < gi.timingCount; i++) {
                const VkLatencyTimingsFrameReportNV *r = &rep[i];
                if (r->simStartTimeUs && r->simEndTimeUs && r->renderSubmitStartTimeUs && r->presentStartTimeUs &&
                    r->gpuRenderEndTimeUs > r->simStartTimeUs)
                    full++, sum += (double)(r->gpuRenderEndTimeUs - r->simStartTimeUs);
            }
            snprintf(drv, sizeof drv, "; driver reports: %u of %u frames with every marker, simulation start to GPU render "
                     "end %.2f ms", full, gi.timingCount, full ? sum / full / 1000.0 : 0.0);
        }
    }
    rt_log("reflex: frame start to present %.2f ms over %llu frames (reflex %s%s)%s", g_lat.n ? g_lat.ns / 1e6 / g_lat.n : 0.0,
           (unsigned long long)g_lat.n, rmode == 2 ? "boost" : rmode == 1 ? "on" : "off",
           c->has_amd_antilag ? ", anti-lag on" : "", drv);
    g_lat.n = g_lat.ns = 0;
}

uint64_t vk_reflex_frame(void) { return __atomic_load_n(&g_reflex_frame, __ATOMIC_RELAXED); }

void vk_reflex_submit_frame(uint64_t id) { t_reflex_submit = id; }

uint64_t vk_reflex_submit_id(void) { return t_reflex_submit ? t_reflex_submit : vk_reflex_frame(); }

// The present thread, before the blit of frame id: the present of that blit carries id.
void vk_reflex_present_frame(uint64_t id) {
    // g_blit_pid feeds flip_locked's VkPresentIdKHR (Reflex) and latency_note (TOTK_TRACE=perf); with neither, the
    // present skips the lock
    VkCtx *c = vk_ctx();
    if (!vk_has_reflex() && !(c && c->has_amd_antilag) && !(rt_trace & RT_TRACE_PERF)) return;
    plat_rmutex_lock(&g_pl);
    g_blit_pid = id;
    plat_rmutex_unlock(&g_pl);
}

void vk_reflex_marker(int marker, uint64_t pid) {
    VkCtx *c = vk_ctx();
    if (!c || !c->has_nv_reflex || !pid) return;
    // NVIDIA's Streamline Reflex guide requires vkSetLatencyMarkerNV and vkLatencySleepNV even when lowLatencyMode
    // is VK_FALSE (Off); skipping them stalls vkQueuePresentKHR ~7 ms every 4th frame on RTX GPUs. Mode -1 skips
    // unconfigured or torn-down swapchains.
    if (__atomic_load_n(&g_reflex_mode, __ATOMIC_ACQUIRE) < 0) return;
    if (!__atomic_load_n(&g_reflex_marker, __ATOMIC_ACQUIRE) || !__atomic_load_n(&g_sc, __ATOMIC_ACQUIRE)) return;
    int split = lock_split_on();
    if (split) plat_mutex_lock_shared(&g_sc_life);
    else plat_rmutex_lock(&g_pl);
    VkSwapchainKHR sc = __atomic_load_n(&g_sc, __ATOMIC_ACQUIRE);
    int mode = __atomic_load_n(&g_reflex_mode, __ATOMIC_ACQUIRE);
    PFN_vkSetLatencyMarkerNV fn = __atomic_load_n(&g_reflex_marker, __ATOMIC_ACQUIRE);
    if (sc && fn && mode >= 0) {
        VkSetLatencyMarkerInfoNV mi = {
            .sType = VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV,
            .presentID = pid,
            .marker = (VkLatencyMarkerNV)marker
        };
        fn(c->device, sc, &mi);
    }
    if (split) plat_mutex_unlock_shared(&g_sc_life);
    else plat_rmutex_unlock(&g_pl);
}

void vk_reflex_sleep(void) {
    VkCtx *c = vk_ctx();
    if (!c || !c->has_nv_reflex) return;
    if (__atomic_load_n(&g_reflex_mode, __ATOMIC_ACQUIRE) < 0) return;
    if (!__atomic_load_n(&g_reflex_sleep, __ATOMIC_ACQUIRE) || !__atomic_load_n(&g_reflex_sem, __ATOMIC_ACQUIRE) ||
        !__atomic_load_n(&g_sc, __ATOMIC_ACQUIRE))
        return;
    uint64_t val = __atomic_add_fetch(&g_reflex_val, 1, __ATOMIC_RELAXED);
    // vkLatencySleepNV uses the swapchain, which Vulkan wants externally synchronised with the acquire and the present
    // (they run under g_pl on the present thread). The wait for the semaphore stays outside the lock.
    VkResult r = VK_ERROR_INITIALIZATION_FAILED;
    VkSemaphore sem = VK_NULL_HANDLE;
    plat_rmutex_lock(&g_pl);
    sem = __atomic_load_n(&g_reflex_sem, __ATOMIC_ACQUIRE);
    VkSwapchainKHR sc = __atomic_load_n(&g_sc, __ATOMIC_ACQUIRE);
    PFN_vkLatencySleepNV sleep_fn = __atomic_load_n(&g_reflex_sleep, __ATOMIC_ACQUIRE);
    if (sc && sem && sleep_fn && g_started && !g_releasing && __atomic_load_n(&g_reflex_mode, __ATOMIC_ACQUIRE) >= 0) {
        VkLatencySleepInfoNV si = {
            .sType = VK_STRUCTURE_TYPE_LATENCY_SLEEP_INFO_NV,
            .signalSemaphore = sem,
            .value = val
        };
        r = sleep_fn(c->device, sc, &si);
    }
    plat_rmutex_unlock(&g_pl);
    if (r == VK_SUCCESS) {
        VkSemaphoreWaitInfo wi = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
            .semaphoreCount = 1,
            .pSemaphores = &sem,
            .pValues = &val
        };
        vkWaitSemaphores(c->device, &wi, 100000000ULL);
    }
}

// ---- AMD Anti-Lag 2 (VK_AMD_anti_lag)
static PFN_vkAntiLagUpdateAMD g_antilag_update;

// The INPUT call runs on the game thread (nvnWindowAcquireTexture), the PRESENT call on the present thread (flip_one,
// g_pl held): both carry the frame's ID, as the spec asks of a frame's two calls. The first call of either thread loads
// the entry point; the atomics keep that load race-free.
static void antilag_update(VkAntiLagStageAMD stage, uint64_t frame) {
    VkCtx *c = vk_ctx();
    if (!c || !c->has_amd_antilag || !frame) return;
    PFN_vkAntiLagUpdateAMD fn = __atomic_load_n(&g_antilag_update, __ATOMIC_ACQUIRE);
    if (!fn) {
        fn = (PFN_vkAntiLagUpdateAMD)vkGetDeviceProcAddr(c->device, "vkAntiLagUpdateAMD");
        if (!fn) return;
        __atomic_store_n(&g_antilag_update, fn, __ATOMIC_RELEASE);
    }
    // the driver holds frames to the pacer's effective frame rate, as Reflex's minimum interval does (0: no limit known)
    double hz = frame_step_pace_hz();
    VkAntiLagPresentationInfoAMD pi = {
        .sType = VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD, .stage = stage, .frameIndex = frame};
    VkAntiLagDataAMD d = {.sType = VK_STRUCTURE_TYPE_ANTI_LAG_DATA_AMD, .mode = VK_ANTI_LAG_MODE_ON_AMD,
                          .maxFPS = hz > 0 ? (uint32_t)(hz + 0.5) : 0, .pPresentationInfo = &pi};
    fn(c->device, &d);
}

void vk_antilag_input(uint64_t frame) { antilag_update(VK_ANTI_LAG_STAGE_INPUT_AMD, frame); }
void vk_antilag_present(uint64_t frame) { antilag_update(VK_ANTI_LAG_STAGE_PRESENT_AMD, frame); }

// ---- swapchain
static const char *g_present_got = "";   // the TOTK_VK_PRESENT value of the mode the swapchain got; "" before one
static int g_present_imm;                // 1 when g_present_got is "immediate" (avoids strcmp on every frame)

static VkPresentModeKHR pick_present_mode(VkPhysicalDevice pd) {
    const char *e = cfg_value("TOTK_VK_PRESENT");
    VkPresentModeKHR want = !strcmp(e, "mailbox") ? VK_PRESENT_MODE_MAILBOX_KHR
                          : !strcmp(e, "immediate") ? VK_PRESENT_MODE_IMMEDIATE_KHR : VK_PRESENT_MODE_FIFO_KHR;
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(pd, g_surface, &n, NULL);
    VkPresentModeKHR m[16];
    if (n > 16) n = 16;
    vkGetPhysicalDeviceSurfacePresentModesKHR(pd, g_surface, &n, m);
    VkPresentModeKHR got = VK_PRESENT_MODE_FIFO_KHR;
    for (uint32_t i = 0; i < n; i++) if (m[i] == want) got = want;
    return got;
}

// Publish only a mode whose swapchain was created: a failed replacement leaves no usable swapchain.
static void present_mode_created(VkPresentModeKHR got) {
    const char *e = cfg_value("TOTK_VK_PRESENT");
    const char *name = got == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : got == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate" : "fifo";
    __atomic_store_n(&g_present_got, name, __ATOMIC_RELEASE);
    __atomic_store_n(&g_present_imm, got == VK_PRESENT_MODE_IMMEDIATE_KHR, __ATOMIC_RELEASE);
    static int logged = -1;   // the mode last logged: a change from the menu shows in the log
    if ((int)got != logged) {
        logged = (int)got;
        rt_log("gfx: present mode %s (TOTK_VK_PRESENT=%s)", name, e);
    }
}

const char *gfx_window_present_mode(void) { return __atomic_load_n(&g_present_got, __ATOMIC_ACQUIRE); }
int vk_present_is_immediate(void) { return __atomic_load_n(&g_present_imm, __ATOMIC_ACQUIRE); }

// Queues the present of the oldest blit vk_present_blit left waiting (g_pl held).
static void flip_one(void) {
    if (!g_flip_n) return;
    int h = g_flip_head;
    uint32_t idx = g_flip_idx[h];
    uint64_t frame_pid = g_flip_pid[h];
    int generated = g_flip_gen[h];
    g_flip_head = (h + 1) % MAX_FLIPS;
    g_flip_n--;
    if (!g_sc) return;
    VkCtx *c = vk_ctx();
    uint64_t pid = 0;
    VkPresentIdKHR pid_info = {0};
    // A generated picture goes out between two frames whose IDs follow each other: no ID is left for it, and the
    // game's frame after it keeps the one its markers were set with (the rule of PR #1089)
    int with_id = c && c->has_nv_reflex && !generated;
    if (with_id) {
        // The frame's own ID; a present without one (a probe, a skipped frame's neighbour) takes the next free value,
        // as present IDs must grow on a swapchain
        pid = frame_pid > g_last_pid ? frame_pid : g_last_pid + 1;
        g_last_pid = pid;
        if (pid > frame_pid) {
            uint64_t next = __atomic_load_n(&g_reflex_frame_next, __ATOMIC_RELAXED);
            while (next < pid && !__atomic_compare_exchange_n(&g_reflex_frame_next, &next, pid, 0,
                                                              __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
        }
        pid_info.sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR;
        pid_info.swapchainCount = 1;
        pid_info.pPresentIds = &pid;
        vk_reflex_marker(4, pid);   // VK_LATENCY_MARKER_PRESENT_START_NV
    }
    if (!generated) vk_antilag_present(frame_pid);
    VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                           .pNext = with_id ? &pid_info : NULL,
                           .waitSemaphoreCount = 1,
                           .pWaitSemaphores = &g_render_done[idx], .swapchainCount = 1, .pSwapchains = &g_sc,
                           .pImageIndices = &idx};
    vk_queue_lock();
    VkResult r = vkQueuePresentKHR(c->gfx_queue, &pi);
    vk_queue_unlock();
    if (with_id) vk_reflex_marker(5, pid);   // VK_LATENCY_MARKER_PRESENT_END_NV
    if (c && !generated) latency_note(c, pid ? pid : frame_pid);
    vk_device_fault_report(r);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) plat_xchg32(&g_dirty, 1);
    __atomic_add_fetch(&g_shown, 1, __ATOMIC_RELAXED);
    plat_mutex_lock(&g_flip_wait_l);
    g_flip_done_seq++;
    plat_cond_broadcast(&g_flip_wait_cv);
    plat_mutex_unlock(&g_flip_wait_l);
}

uint64_t gfx_presents_shown(void) { return (uint64_t)__atomic_load_n(&g_shown, __ATOMIC_RELAXED); }

// Every blit left waiting goes out, in order (g_pl held): before a swapchain rebuild and before the next blit (but the
// pair's second); the device release drops them.
static void flip_locked(void) {
    while (g_flip_n) flip_one();
}

static void free_capture(void) {
    VkCtx *c = vk_ctx();
    if (g_cap_buf && c) vmaDestroyBuffer(c->vma, g_cap_buf, g_cap_alloc);
    g_cap_buf = VK_NULL_HANDLE;
    g_cap_ptr = NULL;
    g_cap_size = 0;
    g_cap_valid = 0;
}

// A single pre-overlay picture, owned by the swapchain and used only on the graphics queue.
static struct {
    VkImage image;
    VmaAllocation memory;
    VkImageView view;
    VkSampler sampler;
    uint64_t captured, start, reveal;
    int tried;
} travel;
static int travel_loading;

void gfx_travel_loading(int loading) {
    __atomic_store_n(&travel_loading, loading, __ATOMIC_RELAXED);
}

static void travel_release(VkCtx *c) {
    menu_travel_release();
    if (travel.sampler) vkDestroySampler(c->device, travel.sampler, NULL);
    if (travel.view) vkDestroyImageView(c->device, travel.view, NULL);
    if (travel.image) vmaDestroyImage(c->vma, travel.image, travel.memory);
    memset(&travel, 0, sizeof travel);
}

static int travel_allocate(VkCtx *c) {
    if (travel.tried) return travel.sampler != VK_NULL_HANDLE;
    travel.tried = 1;
    VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = g_sc_fmt, .extent = {g_sc_ext.width, g_sc_ext.height, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ci, &ai, &travel.image, &travel.memory, NULL) != VK_SUCCESS) {
        travel.image = VK_NULL_HANDLE;
        return 0;
    }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = travel.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = g_sc_fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &travel.view) != VK_SUCCESS) {
        travel.view = VK_NULL_HANDLE;
        return 0;
    }
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    if (vkCreateSampler(c->device, &si, NULL, &travel.sampler) != VK_SUCCESS) travel.sampler = VK_NULL_HANDLE;
    return travel.sampler != VK_NULL_HANDLE;
}

// Only take a picture during a departure. Once loading starts, keep it until the destination
// has replaced the loading layout, even when the prefetch window expires during a long load.
static int travel_frame(VkCtx *c, MenuTarget *target) {
    if (!romfs_travel_enabled() || (g_sc_fmt != VK_FORMAT_B8G8R8A8_UNORM && g_sc_fmt != VK_FORMAT_R8G8B8A8_UNORM)) return 0;
    int loading = __atomic_load_n(&travel_loading, __ATOMIC_RELAXED);
    int capture = 0;
    uint64_t now = plat_now_ms();
    if (!travel.start) {
        if (!travel_prefetch_active()) return 0;
        if (!loading) {
            if (now - travel.captured < 60 || !travel_allocate(c)) return 0;
            travel.captured = now;
            capture = 1;
        } else {
            if (!travel.captured || now - travel.captured > 500) return 0;
            travel.start = now;
        }
    }
    if (loading) travel.reveal = 0;
    else if (!travel.reveal && travel.start) travel.reveal = now;
    if (travel.reveal && now >= travel.reveal + 40) {
        travel.captured = travel.start = travel.reveal = 0;
        return 0;
    }
    target->travel_view = travel.view;
    target->travel_sampler = travel.sampler;
    target->travel_time = travel.start ? (now - travel.start) * 0.001f : 0;
    target->travel_opacity = travel.reveal && now > travel.reveal ? (travel.reveal + 40 - now) / 40.f : 1.f;
    return capture;
}

// The queue is idle and g_pl and g_sc_life (exclusive) are held. A replacement create retires its oldSwapchain even on
// failure (VkSwapchainCreateInfoKHR, oldSwapchain), so neither its images nor its handle can be acquired/reused afterwards.
static void destroy_swapchain_locked(VkCtx *c) {
    travel_release(c);
    for (uint32_t i = 0; i < g_sc_n; i++) {
        vkDestroySemaphore(c->device, g_render_done[i], NULL);
        if (g_sc_view[i]) vkDestroyImageView(c->device, g_sc_view[i], NULL);
        g_sc_view[i] = VK_NULL_HANDLE;
        g_render_done[i] = VK_NULL_HANDLE;
        g_sc_img[i] = VK_NULL_HANDLE;
    }
    g_sc_n = 0;
    g_sc_min = 0;
    __atomic_store_n(&g_reflex_mode, -1, __ATOMIC_RELEASE);
    VkSwapchainKHR sc = g_sc;
    __atomic_store_n(&g_sc, VK_NULL_HANDLE, __ATOMIC_RELEASE);
    if (sc) vkDestroySwapchainKHR(c->device, sc, NULL);
    __atomic_store_n(&g_present_got, "", __ATOMIC_RELEASE);
    __atomic_store_n(&g_present_imm, 0, __ATOMIC_RELEASE);
}

// The driver can return more images than requested. Every acquired index needs an image and a signal
// semaphore. Keep g_sc_n at the initialized prefix so the usual teardown also handles a partial failure.
static int setup_swapchain_images(VkCtx *c, VkFormat format) {
    uint32_t count = MAX_IMAGES;
    VkResult r = vkGetSwapchainImagesKHR(c->device, g_sc, &count, g_sc_img);
    if (r != VK_SUCCESS || !count || count > MAX_IMAGES) {
        rt_log("gfx: cannot enumerate all swapchain images (%d, capacity %u)", (int)r, (unsigned)MAX_IMAGES);
        return 0;
    }
    VkSemaphoreCreateInfo semi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (uint32_t i = 0; i < count; i++) {
        VkSemaphore done;
        r = vkCreateSemaphore(c->device, &semi, NULL, &done);
        if (r != VK_SUCCESS) {
            rt_log("gfx: swapchain semaphore %u of %u failed (%d)", i + 1, count, (int)r);
            return 0;
        }
        g_render_done[i] = done;
        g_sc_n = i + 1;
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = g_sc_img[i],
                                    .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(c->device, &vi, NULL, &g_sc_view[i]) != VK_SUCCESS) g_sc_view[i] = VK_NULL_HANDLE;
    }
    return 1;
}

static int build_swapchain(void) {
    flip_locked();   // the acquired image goes out before its swapchain is replaced
    VkCtx *c = vk_ctx();
    VkSurfaceCapabilitiesKHR caps;
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(c->phys, g_surface, &caps) != VK_SUCCESS) return 0;
    int cw = 0, ch = 0;
    wsys_client_size(&cw, &ch);
    VkExtent2D ext = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent
                                                            : (VkExtent2D){(uint32_t)cw, (uint32_t)ch};
    if (!ext.width || !ext.height) return 0;
    // Read the full surface format list rather than capping at 64: NVIDIA lists each format per colour space and
    // HDR10 pairs appear late (from mkw-recomp, runtime/gfx/nvn/host/gfx_present.c, create_swapchain).
    uint32_t nf = 0;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(c->phys, g_surface, &nf, NULL) != VK_SUCCESS || !nf) return 0;
    VkSurfaceFormatKHR *fmts = malloc((size_t)nf * sizeof *fmts);
    if (!fmts) {
        rt_log("gfx: out of memory for %u surface formats", nf);
        return 0;
    }
    VkResult fr = vkGetPhysicalDeviceSurfaceFormatsKHR(c->phys, g_surface, &nf, fmts);
    if ((fr != VK_SUCCESS && fr != VK_INCOMPLETE) || !nf) {
        free(fmts);
        return 0;
    }
    // UNORM: the blit writes the bytes the game wrote (no sRGB encode). TOTK_HDR: HDR10 when the surface offers it.
    VkSurfaceFormatKHR sf = fmts[0];
    int hdr = vk_hdr_surface_format(fmts, nf, &sf), found = hdr;
    for (uint32_t i = 0; i < nf && !found; i++)
        if (fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM && fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { sf = fmts[i]; found = 1; }
    for (uint32_t i = 0; i < nf && !found; i++)
        if (fmts[i].format == VK_FORMAT_R8G8B8A8_UNORM && fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { sf = fmts[i]; found = 1; }
    free(fmts);
    // Frame generation's pair holds two images acquired at once; with async flip pacing (TOTK_FG_ASYNC_FLIP=1),
    // frame N's unflipped tag1 (1) overlaps frame N+1's pair (2) plus presented image(s) queued in FIFO and the
    // on-screen image, so request minImageCount + 4 images (6 on a standard minImageCount=2 DXGI swapchain) for
    // FIFO headroom without stalling vkAcquireNextImageKHR.
    int fg_images = vk_fg_engine() != VK_FG_OFF;
    uint32_t extra = fg_images ? (rt_knob("FG_ASYNC_FLIP", "0") ? 4u : 2u) : 1u;
    uint32_t count = caps.minImageCount + extra;
    if (caps.maxImageCount && count > caps.maxImageCount) count = caps.maxImageCount;
    if (count > 8) count = 8;

    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    plat_mutex_lock(&g_sc_life);
    VkSwapchainKHR old = g_sc;
    VkSwapchainLatencyCreateInfoNV sci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV,
        .latencyModeEnable = VK_TRUE
    };
    VkSwapchainCreateInfoKHR ci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .pNext = (c->has_nv_reflex) ? &sci : NULL,
        .surface = g_surface, .minImageCount = count,
        .imageFormat = sf.format, .imageColorSpace = sf.colorSpace, .imageExtent = ext, .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,   // every surface supports it (the menu overlay draws into it)
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE, .preTransform = caps.currentTransform,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, .presentMode = pick_present_mode(c->phys), .clipped = VK_TRUE,
        .oldSwapchain = old};
    VkSwapchainKHR replacement = VK_NULL_HANDLE;
    VkResult r = vkCreateSwapchainKHR(c->device, &ci, NULL, &replacement);
    if (r != VK_SUCCESS) {
        rt_log("gfx: vkCreateSwapchainKHR failed (%d)", (int)r);
        // old was retired by this call. Drop it and retry with oldSwapchain = NULL at the next present, rather
        // than acquiring its released images or passing the retired handle into another create.
        destroy_swapchain_locked(c);
        plat_mutex_unlock(&g_sc_life);
        vk_queue_unlock();
        return 0;
    }
    destroy_swapchain_locked(c);
    __atomic_store_n(&g_sc, replacement, __ATOMIC_RELEASE);
    if (!setup_swapchain_images(c, sf.format)) {
        destroy_swapchain_locked(c);
        plat_mutex_unlock(&g_sc_life);
        vk_queue_unlock();
        return 0;
    }
    plat_mutex_unlock(&g_sc_life);
    g_fg_images = fg_images;
    g_sc_min = caps.minImageCount;
    present_mode_created(ci.presentMode);
    g_sc_fmt = sf.format;
    g_sc_hdr = hdr;
    vk_hdr_set_active(hdr);
    if (hdr) vk_hdr_metadata(g_sc, 1);
    g_sc_ext = ext;
    free_capture();
    vk_queue_unlock();
    if (fg_images) {
        static uint32_t said;
        if (said != g_sc_n)
            said = g_sc_n, rt_log("gfx: swapchain of %u images (minimum %u; %s)", g_sc_n, caps.minImageCount,
                                  extra == 4u ? "three more for frame generation's async flip"
                                              : "one more for frame generation's pair");
    }
    // The Reflex sleep mode belongs to the swapchain: a new one (resize, fullscreen, out of date) starts with low
    // latency off, so the mode is set on it again even though the setting did not change.
    __atomic_store_n(&g_reflex_mode, -1, __ATOMIC_RELEASE);
    reflex_apply_locked();
    return 1;
}

// Returns 1 with a usable swapchain, 0 when the window has no area (minimised). Called with g_pl held. The stale mark
// goes before the surface is read: a resize during the build keeps it. The switch to fullscreen at start lands there
// on the window thread, and the driver does not report the swapchain as out of date.
static int create_swapchain(void) {
    plat_xchg32(&g_dirty, 0);
    if (build_swapchain()) return 1;
    plat_xchg32(&g_dirty, 1);
    return 0;
}

static void sync_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 s0,
                         VkAccessFlags2 a0, VkPipelineStageFlags2 s1, VkAccessFlags2 a1) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = s0, .srcAccessMask = a0,
                               .dstStageMask = s1, .dstAccessMask = a1, .oldLayout = from, .newLayout = to,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

static int ensure_capture_buffer(void) {
    VkCtx *c = vk_ctx();
    VkDeviceSize need = (VkDeviceSize)g_sc_ext.width * g_sc_ext.height * 4;
    if (g_cap_buf && g_cap_size == need) return 1;
    free_capture();
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = need, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    if (vmaCreateBuffer(c->vma, &bi, &ai, &g_cap_buf, &g_cap_alloc, &info) != VK_SUCCESS) { g_cap_buf = VK_NULL_HANDLE; return 0; }
    g_cap_ptr = info.pMappedData;
    g_cap_size = need;
    return g_cap_ptr != NULL;
}

void vk_thumbs_enable(int n) {
    plat_rmutex_lock(&g_pl);
    if (!g_th_n && n > 0 && (g_th_tag = calloc((size_t)n, sizeof *g_th_tag))) g_th_n = n;
    plat_rmutex_unlock(&g_pl);
}

void vk_thumbs_frame(uint64_t frame) {
    plat_rmutex_lock(&g_pl);
    g_th_frame = frame;
    plat_rmutex_unlock(&g_pl);
}

static void free_thumbs(void) {
    VkCtx *c = vk_ctx();
    if (g_th_img && c) vmaDestroyImage(c->vma, g_th_img, g_th_img_alloc);
    if (g_th_buf && c) vmaDestroyBuffer(c->vma, g_th_buf, g_th_alloc);
    g_th_img = VK_NULL_HANDLE, g_th_buf = VK_NULL_HANDLE, g_th_ptr = NULL;
    if (g_th_tag) memset(g_th_tag, 0, sizeof *g_th_tag * (size_t)g_th_n);
    memset(g_th_pending, 0, sizeof g_th_pending);
}

// The ring and the blit target in the swapchain's format; allocated on the first present, the image again when the
// swapchain format changes. A failure turns the thumbnails off for the session.
static int ensure_thumbs(void) {
    if (!g_th_n || g_th_failed || !g_th_frame) return 0;
    VkCtx *c = vk_ctx();
    if (!g_th_buf) {
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = TH_BYTES * (VkDeviceSize)g_th_n,
                                 .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                      .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
        VmaAllocationInfo info;
        if (vmaCreateBuffer(c->vma, &bi, &ai, &g_th_buf, &g_th_alloc, &info) != VK_SUCCESS || !info.pMappedData) {
            if (g_th_buf) vmaDestroyBuffer(c->vma, g_th_buf, g_th_alloc);
            g_th_buf = VK_NULL_HANDLE;
            g_th_failed = 1;
            rt_log("gfx: flight thumbnails off: no host-visible ring of %llu MB", (unsigned long long)(bi.size >> 20));
            return 0;
        }
        g_th_ptr = info.pMappedData;
    }
    // an HDR10 swapchain blits into RGBA8: its PQ codes, flat-looking but readable as bytes
    VkFormat tf = g_sc_hdr ? VK_FORMAT_R8G8B8A8_UNORM : g_sc_fmt;
    if (g_th_img && g_th_fmt != tf) {
        vmaDestroyImage(c->vma, g_th_img, g_th_img_alloc);   // the previous present's fence was waited for: idle
        g_th_img = VK_NULL_HANDLE;
    }
    if (!g_th_img) {
        VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = tf,
                                .extent = {FLIGHT_THUMB_W, FLIGHT_THUMB_H, 1}, .mipLevels = 1, .arrayLayers = 1,
                                .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateImage(c->vma, &ci, &ai, &g_th_img, &g_th_img_alloc, NULL) != VK_SUCCESS) {
            g_th_img = VK_NULL_HANDLE;
            g_th_failed = 1;
            rt_log("gfx: flight thumbnails off: no %ux%u image", FLIGHT_THUMB_W, FLIGHT_THUMB_H);
            return 0;
        }
        g_th_fmt = tf;
    }
    return 1;
}

// dst (TRANSFER_SRC, the swapchain image just written) -> thumbnail image -> ring slot of g_th_frame.
static void record_thumb(VkCommandBuffer cb, VkImage dst, unsigned fence_slot) {
    uint64_t f = g_th_frame;
    unsigned ring = (unsigned)(f % (uint64_t)g_th_n);
    g_th_tag[ring] = 0;   // under g_pl: vk_thumbs_read no longer hands this slot out
    sync_barrier(cb, g_th_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                 0, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageBlit region = {
        .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{0, 0, 0}, {(int)g_sc_ext.width, (int)g_sc_ext.height, 1}},
        .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{0, 0, 0}, {FLIGHT_THUMB_W, FLIGHT_THUMB_H, 1}}};
    vkCmdBlitImage(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_th_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region,
                   VK_FILTER_LINEAR);
    sync_barrier(cb, g_th_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                 VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                 VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy bc = {.bufferOffset = TH_BYTES * ring, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                            .imageExtent = {FLIGHT_THUMB_W, FLIGHT_THUMB_H, 1}};
    vkCmdCopyImageToBuffer(cb, g_th_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_th_buf, 1, &bc);
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                           .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
                           .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &d);
    g_th_pending[fence_slot] = f;
    g_th_frame = 0;
}

int vk_thumbs_read(uint64_t frame, uint8_t *rgba) {
    int ok = 0;
    plat_rmutex_lock(&g_pl);
    if (g_th_n && g_th_ptr && frame) {
        unsigned ring = (unsigned)(frame % (uint64_t)g_th_n);
        if (g_th_tag[ring] == frame) {
            VkCtx *c = vk_ctx();
            vmaInvalidateAllocation(c->vma, g_th_alloc, TH_BYTES * ring, TH_BYTES);
            memcpy(rgba, g_th_ptr + TH_BYTES * ring, TH_BYTES);
            ok = g_th_fmt == VK_FORMAT_B8G8R8A8_UNORM || g_th_fmt == VK_FORMAT_B8G8R8A8_SRGB ? 2 : 1;
        }
    }
    plat_rmutex_unlock(&g_pl);
    if (ok == 2)
        for (size_t i = 0; i < TH_BYTES; i += 4) {
            uint8_t t = rgba[i];
            rgba[i] = rgba[i + 2], rgba[i + 2] = t;
        }
    return ok != 0;
}

void vk_present_capture(int on) {
    plat_rmutex_lock(&g_pl);
    g_capture = on;
    if (!on) g_cap_valid = 0;
    plat_rmutex_unlock(&g_pl);
}

int vk_present_captured(const uint8_t **px, int *w, int *h, VkFormat *fmt) {
    plat_rmutex_lock(&g_pl);
    int ok = g_cap_valid;
    if (ok) { *px = g_cap_ptr; *w = g_cap_w; *h = g_cap_h; *fmt = g_sc_fmt; }
    plat_rmutex_unlock(&g_pl);
    return ok;
}

// The captured swapchain image as a PNG (the menu's test hook), RGBA with opaque alpha.
static void save_capture(const char *path) {
    size_t n = (size_t)g_cap_w * (size_t)g_cap_h * 4;
    uint8_t *px = malloc(n);
    if (!px) return;
    int bgra = g_sc_fmt == VK_FORMAT_B8G8R8A8_UNORM || g_sc_fmt == VK_FORMAT_B8G8R8A8_SRGB;
    if (g_sc_hdr) vk_hdr_to_srgb8(g_cap_ptr, px, n / 4, g_sc_fmt == VK_FORMAT_A2R10G10B10_UNORM_PACK32);
    else for (size_t i = 0; i < n; i += 4) {
        px[i] = g_cap_ptr[i + (bgra ? 2 : 0)];
        px[i + 1] = g_cap_ptr[i + 1];
        px[i + 2] = g_cap_ptr[i + (bgra ? 0 : 2)];
        px[i + 3] = 255;
    }
    rt_write_png(path, px, (uint32_t)g_cap_w, (uint32_t)g_cap_h);
    free(px);
    rt_log("gfx: menu test shot %s (%dx%d)", path, g_cap_w, g_cap_h);
}

// The rectangle {x, y, w, h} of a dw x dh swapchain image the cw x ch picture goes into: the whole image with
// TOTK_ASPECT=stretch, else (fit, the default) the largest one of the picture's own aspect ratio, centred (a 16:9 picture
// on the Steam Deck's 1280x800 screen gets bars of 40 rows above and below; a 16:9 picture in a 21:9 window, bars at the
// sides).
// Where the last present put the picture, as fractions of the swapchain (x, y, w, h): menu_cursor.c's pointer
static PlatMutex g_pic_lock = PLAT_MUTEX_INIT;
static float g_pic[4];
static volatile int32_t g_pic_ok;
int gfx_picture_rect(float out[4]) {
    if (!__atomic_load_n(&g_pic_ok, __ATOMIC_ACQUIRE)) return 0;
    plat_mutex_lock_shared(&g_pic_lock);
    memcpy(out, g_pic, sizeof g_pic);
    plat_mutex_unlock_shared(&g_pic_lock);
    return 1;
}

void gfx_fit_rect(int cw, int ch, int dw, int dh, int out[4]) {
    out[0] = out[1] = 0, out[2] = dw, out[3] = dh;
    if (cw <= 0 || ch <= 0 || !strcmp(cfg_value("TOTK_ASPECT"), "stretch")) return;
    if ((int64_t)dw * ch > (int64_t)dh * cw) out[2] = (int)(((int64_t)dh * cw + ch / 2) / ch);   // window wider: pillarbox
    else out[3] = (int)(((int64_t)dw * ch + cw / 2) / cw);                                        // taller: letterbox
    // A side of the window's parity keeps the two bars equal; a picture one pixel short of the window fills it
    out[2] += (dw - out[2]) & 1, out[3] += (dh - out[3]) & 1;
    out[0] = (dw - out[2]) / 2, out[1] = (dh - out[3]) / 2;
}

// Quick load (quicksave.c) holds the window on its last picture while it drives the game's load menu underneath:
// no new frame is presented until gfx_present_hold(0), as while the window is minimized.
static volatile int32_t g_hold;
void gfx_present_hold(int on) { plat_xchg32(&g_hold, on != 0); }

// pair: 0 a present of its own; 1 frame generation's generated picture, the first of a pair; 2 the game's frame after
// it, which leaves the first blit's present waiting in front of its own and draws the menu as that blit laid it out.
// Returns 1 when the blit was submitted.
static int present_image(VkImage src, VkImageLayout layout, VkFormat fmt, int w, int h, const int crop[4], int defer,
                         int pair, uint64_t tag) {
    int general = layout == VK_IMAGE_LAYOUT_GENERAL, done = 0;
    gfx_window_start();
    VkCtx *c = vk_ctx();
    plat_rmutex_lock(&g_pl);
    while (g_fence_waiters > 0 && g_started && !g_releasing) {
        plat_rmutex_unlock(&g_pl);
        plat_yield();
        plat_rmutex_lock(&g_pl);
    }
    if (!g_started || g_releasing || plat_cas32(&g_hold, 0, 0)) goto out;
    if (!defer && pair != 2) flip_locked();
    if (!g_sc || plat_cas32(&g_dirty, 0, 0)) {
        if (!wsys_minimized() && !create_swapchain() && !g_sc) goto out;
    }
    if (wsys_minimized() || !g_sc) goto out;

    unsigned slot = g_frame % FRAMES;
    VkResult fr;
    if (lock_split_on()) {
        VkFence fence = g_fence[slot];
        fr = vkGetFenceStatus(c->device, fence);
        if (fr == VK_NOT_READY) {
            unsigned frame_gen = g_frame;
            g_fence_waiters++;
            plat_rmutex_unlock(&g_pl);
            fr = vkWaitForFences(c->device, 1, &fence, VK_TRUE, 5000000000ull);
            plat_rmutex_lock(&g_pl);
            g_fence_waiters--;
            if (!g_started || g_releasing) goto out;
            if (fr == VK_TIMEOUT) {
                rt_log("gfx: present fence wait timed out");
                goto out;
            }
            if (fr != VK_SUCCESS) {
                vk_device_fault_report(fr);
                rt_fatal("gfx: present fence wait failed (%d; device lost?)", (int)fr);
            }
            if (!g_sc || g_frame != frame_gen || g_fence[slot] != fence) goto out;
            if (plat_cas32(&g_hold, 0, 0) || wsys_minimized()) goto out;
            if (plat_cas32(&g_dirty, 0, 0)) {
                if (!create_swapchain() && !g_sc) goto out;
                if (wsys_minimized() || !g_sc) goto out;
            }
        }
    } else {
        fr = vkWaitForFences(c->device, 1, &g_fence[slot], VK_TRUE, 5000000000ull);
    }
    if (fr == VK_TIMEOUT) {
        rt_log("gfx: present fence wait timed out");
        goto out;
    }
    if (fr != VK_SUCCESS) {
        vk_device_fault_report(fr);
        rt_fatal("gfx: present fence wait failed (%d; device lost?)", (int)fr);
    }
    __atomic_store_n(&g_src[slot].busy, 0, __ATOMIC_RELEASE);
    uint32_t idx = 0;
    VkResult r = VK_NOT_READY;
    uint64_t acq_t0 = 0;
    int rebuilt = 0;
    for (;;) {
        if (g_releasing || plat_cas32(&g_hold, 0, 0) || wsys_minimized() || !g_sc) goto out;
        // When deferred flips are waiting for flip_main (TOTK_FG_ASYNC_FLIP), do not hold g_pl across a blocking
        // acquire: try non-blocking first and yield g_pl so flip_main can call vkQueuePresentKHR and return an image.
        int async_flip = defer && g_flip_n > 0;
        uint64_t timeout = async_flip ? 0ull : acq_wait(g_capture);
        uint64_t seq = 0;
        if (async_flip) {
            plat_mutex_lock(&g_flip_wait_l);
            seq = g_flip_done_seq;
            plat_mutex_unlock(&g_flip_wait_l);
        }
        uint64_t a0 = plat_now_ns();
        r = vkAcquireNextImageKHR(c->device, g_sc, timeout, g_acquire[slot], VK_NULL_HANDLE, &idx);
        if (r == VK_ERROR_OUT_OF_DATE_KHR && !rebuilt) {
            rebuilt = 1;
            plat_xchg32(&g_dirty, 1);
            if (!create_swapchain()) goto out;
            continue;
        }
        if (async_flip && (r == VK_NOT_READY || r == VK_TIMEOUT)) {
            if (!acq_t0) acq_t0 = plat_now_ns();
            if (plat_now_ns() - acq_t0 >= 1000000000ull) break;
            plat_rmutex_unlock(&g_pl);
            plat_mutex_lock(&g_flip_wait_l);
            if (g_flip_done_seq == seq) plat_cond_wait_ns(&g_flip_wait_cv, &g_flip_wait_l, 1000000ull);
            plat_mutex_unlock(&g_flip_wait_l);
            plat_rmutex_lock(&g_pl);
            if (!g_started || g_releasing || plat_cas32(&g_hold, 0, 0) || wsys_minimized()) goto out;
            if (!g_sc || plat_cas32(&g_dirty, 0, 0)) {
                if (!create_swapchain() && !g_sc) goto out;
            }
            continue;
        }
        if (!async_flip && acq_done(r, a0, plat_now_ns())) {
            plat_xchg32(&g_dirty, 1);
            create_swapchain();
        }
        break;
    }
    vk_device_fault_report(r);
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) goto out;     // lost, not ready: skip the frame
    if (r == VK_SUBOPTIMAL_KHR) plat_xchg32(&g_dirty, 1);
    vkResetFences(c->device, 1, &g_fence[slot]);
    if (g_sc_hdr) vk_hdr_metadata(g_sc, 0);   // a changed peak or white goes to the display
    if (g_th_pending[slot]) {   // that fence has signalled: the thumbnail its submission wrote is complete
        g_th_tag[g_th_pending[slot] % (uint64_t)g_th_n] = g_th_pending[slot];
        g_th_pending[slot] = 0;
    }

    int cx = 0, cy = 0, cw = w, ch = h;
    if (crop && crop[2] > 0 && crop[3] > 0) { cx = crop[0]; cy = crop[1]; cw = crop[2]; ch = crop[3]; }
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    if (cx + cw > w) cw = w - cx;
    if (cy + ch > h) ch = h - cy;
    window_settings_live();
    // The menu overlay: laid out before recording (its first frame starts the ImGui back end and uploads the font)
    const char *menu_shot = NULL;
    MenuTarget mt = {c->instance, c->phys, c->device, c->gfx_family, c->gfx_queue,
                     g_sc_hdr ? VK_FORMAT_R8G8B8A8_UNORM : g_sc_fmt, g_sc_ext.width,
                     g_sc_ext.height, cw, ch, g_scaler};
    int capture_travel = pair != 2 && g_sc_view[idx] && travel_frame(c, &mt);
    int overlay;
    if (pair == 2) {
        overlay = g_sc_view[idx] && g_overlay_on;
    } else {
        overlay = g_sc_view[idx] &&
                  menu_overlay_frame(__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), &mt, &menu_shot);
        g_overlay_on = overlay;
    }
    int cap = (g_capture || menu_shot) && ensure_capture_buffer();
    int thumb = pair != 1 && g_th_n && ensure_thumbs();   // the flight recorder keeps the game's frames

    VkCommandBuffer cb = g_cb[slot];
    vkResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                   .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vkBeginCommandBuffer(cb, &bi);
    uint64_t crumb = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    vk_crumb(cb, VK_CRUMB_PRESENT, crumb);
    VkImage dst = g_sc_img[idx];
    sync_barrier(cb, dst, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0,
                 VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const int rect[4] = {cx, cy, cw, ch};
    int to[4];   // where the picture goes in the swapchain image: {x, y, w, h}
    gfx_fit_rect(cw, ch, (int)g_sc_ext.width, (int)g_sc_ext.height, to);
    if (g_sc_ext.width && g_sc_ext.height) {
        plat_mutex_lock(&g_pic_lock);
        for (int i = 0; i < 4; i++) g_pic[i] = (float)to[i] / (float)(i & 1 ? g_sc_ext.height : g_sc_ext.width);
        plat_mutex_unlock(&g_pic_lock);
        __atomic_store_n(&g_pic_ok, 1, __ATOMIC_RELEASE);
    }
    if (to[2] != (int)g_sc_ext.width || to[3] != (int)g_sc_ext.height) {   // black bars beside or above and below it
        VkClearColorValue black = {.float32 = {0, 0, 0, 1}};
        VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
        sync_barrier(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                     VK_ACCESS_2_TRANSFER_WRITE_BIT);
    }
    // Colour adjustment (TOTK_COLOR_*, vk_color.c), or on an HDR10 swapchain the PQ encode (vk_hdr.c; the adjustment is
    // for SDR): a copy of the crop takes the game image's place below
    VkImage graded = !general ? VK_NULL_HANDLE : g_sc_hdr ? vk_hdr_encode(cb, slot, src, fmt, rect)
                                                         : vk_color_record(cb, slot, src, fmt, rect);
    const int grect[4] = {0, 0, cw, ch};
    VkImage psrc = graded ? graded : src;
    VkFormat pfmt = graded ? VK_FORMAT_R16G16B16A16_SFLOAT : fmt;
    const int *prect = graded ? grect : rect;
    // FSR (TOTK_UPSCALER) when the picture's rectangle is larger than the crop; else the bilinear blit
    int fsr = general && vk_fsr_record(cb, slot, psrc, pfmt, graded ? cw : w, graded ? ch : h, prect, dst, to);
    g_scaler = fsr ? 2 : cw != to[2] || ch != to[3];
    if (!fsr) {
        if (general)   // a GENERAL source (vk_texture.c images): earlier submissions' writes become visible to the blit here
            sync_barrier(cb, psrc, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkImageBlit region = {
            .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .srcOffsets = {{prect[0], prect[1], 0}, {prect[0] + cw, prect[1] + ch, 1}},
            .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{to[0], to[1], 0}, {to[0] + to[2], to[1] + to[3], 1}}};
        vkCmdBlitImage(cb, psrc, general ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_LINEAR);
        if (general)   // later submissions that write the source wait for the blit's read
            sync_barrier(cb, psrc, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0,
                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    }
    // last: the image's layout, and the stage and access of its last write, as each step leaves it
    VkImageLayout last = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    VkPipelineStageFlags2 last_stage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    VkAccessFlags2 last_write = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    if (capture_travel) {
        sync_barrier(cb, dst, last, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, last_stage, last_write,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        sync_barrier(cb, travel.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkImageCopy copy = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                            .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                            .extent = {g_sc_ext.width, g_sc_ext.height, 1}};
        vkCmdCopyImage(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, travel.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        sync_barrier(cb, travel.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
        last = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        last_write = VK_ACCESS_2_TRANSFER_READ_BIT;
    }
    // HDR10: the menu goes into vk_hdr.c's RGBA8 image, which is then blended onto the swapchain image at the HUD's white
    VkImageView menu_view = overlay && g_sc_hdr ? vk_hdr_ui_target(cb, g_sc_ext.width, g_sc_ext.height) : VK_NULL_HANDLE;
    if (overlay && g_sc_hdr && !menu_view) overlay = 0;
    if (overlay) {
        sync_barrier(cb, dst, last, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, last_stage, last_write,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                        .imageView = menu_view ? menu_view : g_sc_view[idx],
                                        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                        .loadOp = menu_view ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
                                        .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
        VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, g_sc_ext}, .layerCount = 1,
                              .colorAttachmentCount = 1, .pColorAttachments = &ca};
        vkCmdBeginRendering(cb, &ri);
        menu_overlay_draw(cb);
        vkCmdEndRendering(cb);
        if (menu_view) vk_hdr_ui_compose(cb, g_sc_view[idx], g_sc_fmt, g_sc_ext.width, g_sc_ext.height);
        last = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        last_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        last_write = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    }
    if (cap) {
        sync_barrier(cb, dst, last, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, last_stage, last_write,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy bc = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                .imageExtent = {g_sc_ext.width, g_sc_ext.height, 1}};
        vkCmdCopyImageToBuffer(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_cap_buf, 1, &bc);
        last = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        last_stage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        last_write = 0;
    }
    if (thumb) {
        if (last != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
            sync_barrier(cb, dst, last, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, last_stage, last_write,
                         VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        last = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        last_stage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        last_write = 0;
        record_thumb(cb, dst, slot);
    }
    sync_barrier(cb, dst, last, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, last_stage, last_write, VK_PIPELINE_STAGE_2_NONE, 0);
    vk_crumb(cb, VK_CRUMB_PRESENT_END, crumb);
    vkEndCommandBuffer(cb);

    VkSemaphoreSubmitInfo wait = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = g_acquire[slot],
                                  .stageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT};
    VkSemaphoreSubmitInfo sig = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = g_render_done[idx],
                                 .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkCommandBufferSubmitInfo cbi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cb};
    VkSubmitInfo2 si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .waitSemaphoreInfoCount = 1, .pWaitSemaphoreInfos = &wait,
                        .commandBufferInfoCount = 1, .pCommandBufferInfos = &cbi, .signalSemaphoreInfoCount = 1,
                        .pSignalSemaphoreInfos = &sig};
    vk_queue_lock();
    r = vkQueueSubmit2(c->gfx_queue, 1, &si, g_fence[slot]);
    if (r == VK_SUCCESS) {
        vk_queue_unlock();
        __atomic_store_n(&g_src[slot].img, (uint64_t)(uintptr_t)src, __ATOMIC_RELAXED);
        __atomic_store_n(&g_src[slot].frame, (uint64_t)g_frame, __ATOMIC_RELAXED);
        __atomic_store_n(&g_src[slot].tl_after, vk_sync_issued() + 1, __ATOMIC_RELAXED);
        __atomic_store_n(&g_src[slot].busy, 1, __ATOMIC_RELEASE);
        if (g_flip_n == MAX_FLIPS) flip_one();
        int tail = (g_flip_head + g_flip_n) % MAX_FLIPS;
        g_flip_pid[tail] = g_blit_pid;   // the frame this blit shows (vk_reflex_present_frame)
        g_flip_gen[tail] = pair == 1;
        g_flip_tag[tail] = tag;
        g_flip_idx[tail] = idx;
        g_flip_n++;
        done = 1;
        if (!defer) flip_locked();
    } else {
        // vkResetFences ran before the submit; drain g_acquire[slot] and signal g_fence[slot] with an empty submit
        // so the next use of slot does not hang on an unsignalled fence or reuse a wait-pending semaphore.
        VkSubmitInfo2 recover = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                                 .waitSemaphoreInfoCount = 1,
                                 .pWaitSemaphoreInfos = &wait};
        VkResult rr = vkQueueSubmit2(c->gfx_queue, 1, &recover, g_fence[slot]);
        vk_queue_unlock();
        g_th_pending[slot] = 0;
        plat_xchg32(&g_dirty, 1);
        vk_device_fault_report(r);
        if (rr != VK_SUCCESS) vk_device_fault_report(rr);
        rt_log("gfx: present submit failed (%d; recovery submit %d)", (int)r, (int)rr);
    }
    g_frame++;
    if (done && cap) {
        vkWaitForFences(c->device, 1, &g_fence[slot], VK_TRUE, 5000000000ull);
        vmaInvalidateAllocation(c->vma, g_cap_alloc, 0, VK_WHOLE_SIZE);
        g_cap_w = (int)g_sc_ext.width;
        g_cap_h = (int)g_sc_ext.height;
        g_cap_valid = 1;
        if (menu_shot) save_capture(menu_shot);
    }
out:
    plat_rmutex_unlock(&g_pl);
    return done;
}

int vk_present_reads(VkImage img, uint64_t *frame) {
    uint64_t done = vk_sync_fence_done();
    for (int i = 0; i < FRAMES; i++)
        if (__atomic_load_n(&g_src[i].busy, __ATOMIC_ACQUIRE) && __atomic_load_n(&g_src[i].img, __ATOMIC_RELAXED) ==
            (uint64_t)(uintptr_t)img && done < __atomic_load_n(&g_src[i].tl_after, __ATOMIC_RELAXED)) {
            *frame = __atomic_load_n(&g_src[i].frame, __ATOMIC_RELAXED);
            return 1;
        }
    return 0;
}

void vk_present_fault_log(void) {
    VkCtx *c = vk_ctx();
    for (int i = 0; i < FRAMES; i++) {
        if (!__atomic_load_n(&g_src[i].img, __ATOMIC_RELAXED)) continue;
        VkResult r = c && g_fence[i] ? vkGetFenceStatus(c->device, g_fence[i]) : VK_SUCCESS;
        rt_log("gfx: present slot %d at the fault: frame %llu, source image %#llx, followed by value %llu, fence %s", i,
               (unsigned long long)g_src[i].frame, (unsigned long long)g_src[i].img,
               (unsigned long long)g_src[i].tl_after,
               r == VK_SUCCESS ? "signalled" : r == VK_NOT_READY ? "not signalled" : "lost");
    }
}

void vk_present_image(VkImage src, VkImageLayout layout, VkFormat fmt, int w, int h, const int crop[4]) {
    present_image(src, layout, fmt, w, h, crop, 0, 0, 0);
}

void vk_present_blit_tag(VkImage src, VkImageLayout layout, VkFormat fmt, int w, int h, const int crop[4], uint64_t tag) {
    present_image(src, layout, fmt, w, h, crop, 1, 0, tag);
}

void vk_present_blit(VkImage src, VkImageLayout layout, VkFormat fmt, int w, int h, const int crop[4]) {
    present_image(src, layout, fmt, w, h, crop, 1, 0, 0);
}

int vk_present_blit_pair_tag(VkImage gen, VkFormat gen_fmt, VkImage src, VkFormat fmt, int w, int h, const int crop[4],
                             uint64_t tag0, uint64_t tag1) {
    // without the first blit (no swapchain, minimised, held) the game's frame goes alone, as any present
    if (!present_image(gen, VK_IMAGE_LAYOUT_GENERAL, gen_fmt, w, h, crop, 1, 1, tag0)) {
        present_image(src, VK_IMAGE_LAYOUT_GENERAL, fmt, w, h, crop, 1, 0, tag0);
        return 0;
    }
    present_image(src, VK_IMAGE_LAYOUT_GENERAL, fmt, w, h, crop, 1, 2, tag1);
    return 1;
}

int vk_present_blit_pair(VkImage gen, VkFormat gen_fmt, VkImage src, VkFormat fmt, int w, int h, const int crop[4]) {
    return vk_present_blit_pair_tag(gen, gen_fmt, src, fmt, w, h, crop, 0, 0);
}

void vk_present_flip(void) {
    plat_rmutex_lock(&g_pl);
    if (g_started && !g_releasing) flip_one();
    plat_rmutex_unlock(&g_pl);
}

// Pop and present only when the oldest pending flip carries this job's tag (if build_swapchain already flushed it
// during a resize, do nothing rather than popping a newer frame's swapchain image).
void vk_present_flip_tag(uint64_t tag) {
    plat_rmutex_lock(&g_pl);
    if (g_started && !g_releasing && g_flip_n && (!tag || g_flip_tag[g_flip_head] == tag)) flip_one();
    plat_rmutex_unlock(&g_pl);
}

// Vulkan guarantees (imageCount - minImageCount + 1) simultaneously acquirable swapchain images without blocking.
// Async flip pacing overlaps frame N's unflipped tag1 (1) and frame N+1's pair (2) = 3 unflipped images; FIFO also
// holds already-presented images until VBlank, so require 5 acquirable images in FIFO (e.g. 6 images when
// minImageCount == 2) and 4 in mailbox/immediate.
int vk_present_can_async_flip(void) {
    plat_rmutex_lock(&g_pl);
    uint32_t acquirable = g_sc && g_sc_n >= g_sc_min ? g_sc_n - g_sc_min + 1 : 0;
    const char *mode = gfx_window_present_mode();
    uint32_t need = (!strcmp(mode, "mailbox") || !strcmp(mode, "immediate")) ? 4u : 5u;
    plat_rmutex_unlock(&g_pl);
    return acquirable >= need;
}

void gfx_window_resize(int cw, int chh) {
    gfx_window_start();
    wsys_resize(cw, chh);
    plat_rmutex_lock(&g_pl);
    if (g_started && !g_releasing) create_swapchain();
    plat_rmutex_unlock(&g_pl);
}

// Called by vk_shutdown before the device goes away; the window and its thread stay.
void gfx_window_release_vk(void) {
    VkCtx *c = vk_ctx();
    plat_rmutex_lock(&g_pl);
    if (c && g_started) {
        g_releasing = 1;
        g_flip_head = 0;
        g_flip_n = 0;   // pending flips are dropped; the swapchain goes away unpresented
        __atomic_store_n(&g_reflex_mode, -1, __ATOMIC_RELEASE);
        vk_queue_lock();
        vkDeviceWaitIdle(c->device);
        vk_queue_unlock();
        while (g_fence_waiters > 0) {
            plat_rmutex_unlock(&g_pl);
            plat_yield();
            plat_rmutex_lock(&g_pl);
        }
        travel_release(c);
        menu_vk_release();
        vk_fsr_release();
        vk_color_release();
        vk_hdr_release();
        vk_contact_release();
        vk_reshade_release();
        VkSemaphore rsem = __atomic_load_n(&g_reflex_sem, __ATOMIC_ACQUIRE);
        if (rsem) {
            __atomic_store_n(&g_reflex_sem, VK_NULL_HANDLE, __ATOMIC_RELEASE);
            vkDestroySemaphore(c->device, rsem, NULL);
        }
        free_capture();
        free_thumbs();
        for (int i = 0; i < FRAMES; i++) {
            // A fault during the next window start must not query this device's fence.
            __atomic_store_n(&g_src[i].img, 0, __ATOMIC_RELAXED);
            vkDestroySemaphore(c->device, g_acquire[i], NULL);
            vkDestroyFence(c->device, g_fence[i], NULL);
            g_acquire[i] = VK_NULL_HANDLE;
            g_fence[i] = VK_NULL_HANDLE;
            g_src[i].busy = 0;
        }
        for (uint32_t i = 0; i < g_sc_n; i++) {
            vkDestroySemaphore(c->device, g_render_done[i], NULL);
            if (g_sc_view[i]) vkDestroyImageView(c->device, g_sc_view[i], NULL);
            g_sc_view[i] = VK_NULL_HANDLE;
        }
        if (g_pool) vkDestroyCommandPool(c->device, g_pool, NULL);
        plat_mutex_lock(&g_sc_life);
        VkSwapchainKHR sc = g_sc;
        __atomic_store_n(&g_sc, VK_NULL_HANDLE, __ATOMIC_RELEASE);
        if (sc) vkDestroySwapchainKHR(c->device, sc, NULL);
        __atomic_store_n(&g_present_got, "", __ATOMIC_RELEASE);
        __atomic_store_n(&g_present_imm, 0, __ATOMIC_RELEASE);
        plat_mutex_unlock(&g_sc_life);
        if (g_surface) vkDestroySurfaceKHR(c->instance, g_surface, NULL);
        g_surface = VK_NULL_HANDLE; g_pool = VK_NULL_HANDLE; g_sc_n = 0; g_sc_min = 0;
        g_started = 0;     // the window and its thread stay; the next gfx_window_start makes a new surface
        g_releasing = 0;
    }
    plat_rmutex_unlock(&g_pl);
}

void gfx_window_start(void) {
    plat_rmutex_lock(&g_start_lock);
    if (!g_started) {
        if (!vk_init()) rt_fatal("gfx: no usable Vulkan device (see the vk: lines above)");
        VkCtx *c = vk_ctx();
        static int opened;
        if (!opened && !(opened = wsys_open())) rt_fatal("gfx: window creation failed");
        g_surface = wsys_surface(c->instance);
        if (!g_surface) rt_fatal("gfx: no Vulkan surface for the window");

        // Every present needs all of these handles. On memory pressure give back the spare blocks and retry once.
#define PRESENT_CREATE(fn, ...) do {                                                                                   \
    VkResult r = fn(__VA_ARGS__);                                                                                     \
    if (r == VK_ERROR_OUT_OF_HOST_MEMORY || r == VK_ERROR_OUT_OF_DEVICE_MEMORY) {                                       \
        vk_headroom_release();                                                                                        \
        r = fn(__VA_ARGS__);                                                                                          \
    }                                                                                                                 \
    if (r != VK_SUCCESS) {                                                                                            \
        vk_device_fault_report(r);                                                                                    \
        rt_fatal("gfx: present " #fn " failed (%d)", (int)r);                                                         \
    }                                                                                                                 \
} while (0)
        VkCommandPoolCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                       .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = c->gfx_family};
        PRESENT_CREATE(vkCreateCommandPool, c->device, &pci, NULL, &g_pool);
        VkCommandBufferAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_pool,
                                          .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = FRAMES};
        PRESENT_CREATE(vkAllocateCommandBuffers, c->device, &ai, g_cb);
        VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
        VkSemaphoreCreateInfo semi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        for (int i = 0; i < FRAMES; i++) {
            PRESENT_CREATE(vkCreateFence, c->device, &fi, NULL, &g_fence[i]);
            PRESENT_CREATE(vkCreateSemaphore, c->device, &semi, NULL, &g_acquire[i]);
        }
#undef PRESENT_CREATE
        g_frame = 0;
        g_started = 1;
        plat_rmutex_lock(&g_pl);
        create_swapchain();
        plat_rmutex_unlock(&g_pl);
        int cw = 0, ch = 0;
        wsys_client_size(&cw, &ch);
        rt_log("gfx: window %dx%d at DPI %u, swapchain %ux%u format %d", cw, ch, gfx_window_dpi(), g_sc_ext.width,
               g_sc_ext.height, (int)g_sc_fmt);
    }
    plat_rmutex_unlock(&g_start_lock);
    vsync_ensure();
}
