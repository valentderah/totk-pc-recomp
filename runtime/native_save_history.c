// Native load-screen integration for manual save history (TotK 1.4.3, TOTK_NATIVE_SAVE_HISTORY).
//
// TotK's UISystemLoadListScreen (SystemLoadList_00, used by both Pause -> System -> Load and Title -> Continue)
// already implements a virtualized scrolling list (N_SlideList_00) with a native scrollbar (Pa_ScrollBar_00)
// backed by CaptionMgr records. Instead of mutating the real CaptionMgr singleton (which Game Over and
// ~CaptionMgr assume holds at most 6 slots), we supply a read-only proxy CaptionMgr in guest memory at the
// load-UI patch sites only. The proxy merges the live CaptionRecord pointers with synthetic CaptionRecord
// structs for deduplicated archived manual saves from <profile>/manual-history/, sorted newest-first.
//
// Thumbnails are decoded on demand from each archived caption.sav's embedded 256x144 JPEG into a bounded
// 16-slot LRU NVN texture cache (nvn_save_preview_upload). Selecting an archived row pins its identity and
// verifies its digest; confirming Load arms fs_save_read_from() and a two-phase game-thread watcher
// (native_history_poll) disarms the redirect once LoadingFade_00 closes and PlayerStatus_00 returns.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "fs.h"
#include "host.h"
#include "input.h"
#include "layout.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "ui_text.h"
#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_STDIO
#include "third_party/stb_image.h"
#pragma GCC diagnostic pop

void menu_toast(UiTextId id, uint32_t ms);   // ui/menu.h

#define G_CAPTION_GET_RECORD (MOD_MAIN_BASE + 0xb49240ull)
#define G_SLIDELIST_BIND_SB  (MOD_MAIN_BASE + 0xaa828cull)
#define G_SET_TEXT_PANE_MSG  (MOD_MAIN_BASE + 0xba1730ull)
#define G_CAPTION_MGR_SLOT   (MOD_MAIN_BASE + 0x3a816d8ull)
#define G_TEXINFO_VTABLE     (MOD_MAIN_BASE + 0x371a478ull)

#define HOST_POST_SETUP      (RT_PATCH_PAGE + 0xe60)
#define HOST_ON_OPEN         (RT_PATCH_PAGE + 0xe70)
#define HOST_BIND_ROW        (RT_PATCH_PAGE + 0xe80)
#define HOST_POPULATE        (RT_PATCH_PAGE + 0xe90)
#define HOST_CONFIRM_DISPLAY (RT_PATCH_PAGE + 0xea0)
#define HOST_DECIDE_ROW      (RT_PATCH_PAGE + 0xeb0)
#define HOST_CONFIRM_DECIDE  (RT_PATCH_PAGE + 0xec0)
#define HOST_LIST_DAY        (RT_PATCH_PAGE + 0xed0)
#define HOST_CONFIRM_DAY     (RT_PATCH_PAGE + 0xee0)

enum {
    CAP_REC_SIZE = 0x250,
    CAP_MGR_SIZE = 0x60,
    MAX_LIVE = 6,
    LRU_SLOTS = 16,
    READ_IDLE = 0,
    READ_ARMED = 1,
    READ_LOADING = 2,
    ARM_TIMEOUT_MS = 15000,
    LOAD_TIMEOUT_MS = 120000,
    BACK_MS = 500,
    ABORT_GRACE_MS = 1500,
};

typedef struct {
    int64_t sort_key;   // YYYYMMDDHHMMSS
    int64_t play_seconds;   // -1 if unavailable
    int is_archived;
    int live_slot;      // original slot_id (live) or anchor_slot_id (archived)
    uint64_t rec_addr;  // live CaptionRecord* or synthetic guest CaptionRecord*
    char name[44];      // archived folder name (empty for live)
} HistEntry;

typedef struct {
    char name[44];
    uint32_t pool_id;
    int entry_idx;      // index in g_entries, -1 if unused
    uint64_t last_used;
} LruSlot;

static PlatMutex g_lock = PLAT_MUTEX_INIT;

static int g_proxy_active;
static int g_proxy_count;
static int g_last_hist_gen = -1;
static int g_last_live_count = -1;
static uint64_t g_last_real_mgr;

static uint8_t *g_proxy_mgr;
static uint64_t *g_proxy_ptrs;
static uint8_t *g_synth_recs;
static int g_ptrs_cap;
static int g_synth_cap;

static HistEntry *g_entries;
static int g_entries_cap;

static LruSlot g_lru[LRU_SLOTS];
static uint64_t g_lru_clock;

static int g_pinned_valid;
static int g_pinned_idx;
static int g_pinned_archived;
static char g_pinned_name[44];

static int64_t g_live_play_sec[MAX_LIVE] = {-1, -1, -1, -1, -1, -1};
static _Thread_local int64_t tls_row_play_sec = -1;

// Rotating 4-slot guest scratch ring for formatted T_Day_00 UTF-16 message handles.
enum { DAY_RING = 4, DAY_BUF_UNITS = 512 };
static uint16_t *g_day_bufs[DAY_RING];
static uint8_t *g_day_handles[DAY_RING];
static unsigned g_day_ring_next;

static int g_read_state;
static uint64_t g_read_started;
static uint64_t g_back_since;

static int readable(uint64_t p, uint64_t n) {
    return p >= 0x10000 && p < (1ull << 47) && mem_guest_readable(p, n);
}

static int enabled_now(void) {
    return cfg_bool("TOTK_NATIVE_SAVE_HISTORY") && !quicksave_busy();
}

static int64_t make_sort_key(int32_t y, int32_t mo, int32_t d, int32_t h, int32_t mi, int32_t s) {
    return (int64_t)y * 10000000000ll + (int64_t)mo * 100000000ll + (int64_t)d * 1000000ll +
           (int64_t)h * 10000ll + (int64_t)mi * 100ll + (int64_t)s;
}

static int cmp_entry(const void *pa, const void *pb) {
    const HistEntry *a = pa, *b = pb;
    if (a->sort_key != b->sort_key) return a->sort_key > b->sort_key ? -1 : 1;
    if (a->is_archived != b->is_archived) return a->is_archived ? 1 : -1;   // live wins ties
    if (a->is_archived && b->is_archived) return strcmp(b->name, a->name);
    return a->live_slot - b->live_slot;
}

static void reset_lru_bindings(void) {
    for (int i = 0; i < LRU_SLOTS; i++) g_lru[i].entry_idx = -1;
}

static void lru_detach_rec(int slot) {
    int old_idx = g_lru[slot].entry_idx;
    if (old_idx >= 0 && old_idx < g_proxy_count && g_entries && g_entries[old_idx].is_archived) {
        uint64_t old_rec = g_entries[old_idx].rec_addr;
        if (readable(old_rec + 0xf8, 8)) ST64(old_rec + 0xf8, ~0ull);
    }
    g_lru[slot].entry_idx = -1;
    g_lru[slot].name[0] = 0;
}

// Called with g_lock held.
static void ensure_preview_locked(int idx) {
    if (!g_proxy_active || idx < 0 || idx >= g_proxy_count || !g_entries) return;
    HistEntry *e = &g_entries[idx];
    if (!e->is_archived || !e->rec_addr) return;

    // Cache hit?
    for (int i = 0; i < LRU_SLOTS; i++) {
        if (g_lru[i].pool_id && g_lru[i].name[0] && !strcmp(g_lru[i].name, e->name)) {
            g_lru[i].entry_idx = idx;
            g_lru[i].last_used = ++g_lru_clock;
            ST64(e->rec_addr + 0xf8, (uint64_t)g_lru[i].pool_id);
            ST8(e->rec_addr + 0x240, 0x03);
            return;
        }
    }

    // Pick LRU victim
    int victim = 0;
    for (int i = 1; i < LRU_SLOTS; i++) {
        if (g_lru[i].last_used < g_lru[victim].last_used) victim = i;
    }
    lru_detach_rec(victim);

    SaveCaption cap;
    uint8_t *jpeg = NULL;
    size_t jpeg_len = 0;
    uint32_t pool_id = 0;
    if (fs_history_caption(e->name, &cap, &jpeg, &jpeg_len) && jpeg && jpeg_len > 0) {
        int w = 0, h = 0, comp = 0;
        stbi_uc *pixels = stbi_load_from_memory(jpeg, (int)jpeg_len, &w, &h, &comp, 4);
        free(jpeg);
        jpeg = NULL;
        if (pixels && w == 256 && h == 144) {
            pool_id = nvn_save_preview_upload((unsigned)victim, pixels);
        }
        if (pixels) stbi_image_free(pixels);
    }
    free(jpeg);

    g_lru[victim].last_used = ++g_lru_clock;
    if (pool_id) {
        snprintf(g_lru[victim].name, sizeof g_lru[victim].name, "%s", e->name);
        g_lru[victim].pool_id = pool_id;
        g_lru[victim].entry_idx = idx;
        ST64(e->rec_addr + 0xf8, (uint64_t)pool_id);
        ST8(e->rec_addr + 0x240, 0x03);
    } else {
        g_lru[victim].name[0] = 0;
        g_lru[victim].entry_idx = -1;
        ST64(e->rec_addr + 0xf8, ~0ull);
        ST8(e->rec_addr + 0x240, 0x01);
    }
}

// Called with g_lock held.
static void refresh_catalogue_locked(uint64_t real_mgr) {
    g_proxy_active = 0;
    g_proxy_count = 0;
    g_last_real_mgr = real_mgr;
    g_last_hist_gen = fs_history_generation();
    g_last_live_count = -1;
    reset_lru_bindings();

    if (!readable(real_mgr, CAP_MGR_SIZE) || LD8(real_mgr + 0x4c) != 4) return;
    int live_n = (int)LD32(real_mgr + 0x08);
    if (live_n < 0 || live_n > MAX_LIVE) return;
    g_last_live_count = live_n;
    uint64_t live_ptrs = LD64(real_mgr + 0x10);
    if (live_n > 0 && !readable(live_ptrs, (uint64_t)live_n * 8)) return;

    int anchor_slot = 0;
    int have_anchor = 0;
    uint64_t tmpl_vtable = G_TEXINFO_VTABLE;
    uint32_t tmpl_size = 0;
    int have_tmpl = 0;

    char live_manual_hex[MAX_LIVE][33];
    int n_live_manual = 0;

    for (int i = 0; i < MAX_LIVE; i++) g_live_play_sec[i] = -1;

    HistEntry live_entries[MAX_LIVE];
    int n_live_valid = 0;
    for (int i = 0; i < live_n; i++) {
        uint64_t rec = LD64(live_ptrs + (uint64_t)i * 8);
        if (!readable(rec, CAP_REC_SIZE)) continue;
        if (LD8(rec) != 5 || !(LD8(rec + 0x240) & 1)) continue;
        int32_t slot_id = (int32_t)LD32(rec + 0x04);
        int64_t play_sec = (slot_id >= 0 && slot_id < MAX_LIVE) ? fs_save_slot_play_seconds(slot_id) : -1;
        if (slot_id >= 0 && slot_id < MAX_LIVE) g_live_play_sec[slot_id] = play_sec;
        if (!have_anchor && slot_id >= 0 && slot_id < MAX_LIVE) {
            anchor_slot = slot_id;
            have_anchor = 1;
        }
        if (!have_tmpl && (LD8(rec + 0x240) & 2)) {
            tmpl_vtable = LD64(rec + 0xf0);
            tmpl_size = LD32(rec + 0x100);
            have_tmpl = 1;
            static int logged_tmpl;
            if (!logged_tmpl) {
                logged_tmpl = 1;
                rt_log("native_history: live TextureInfo template vt=%#llx size=%#x",
                       (unsigned long long)tmpl_vtable, tmpl_size);
            }
        }
        if (LD8(rec + 0x1e8) == 0 && slot_id >= 0 && slot_id < MAX_LIVE && n_live_manual < MAX_LIVE) {
            if (fs_save_slot_digest(slot_id, live_manual_hex[n_live_manual]))
                n_live_manual++;
        }
        HistEntry e = {0};
        e.sort_key = make_sort_key((int32_t)LD32(rec + 0x1d0), (int32_t)LD32(rec + 0x1d4),
                                   (int32_t)LD32(rec + 0x1d8), (int32_t)LD32(rec + 0x1dc),
                                   (int32_t)LD32(rec + 0x1e0), (int32_t)LD32(rec + 0x1e4));
        e.play_seconds = play_sec;
        e.is_archived = 0;
        e.live_slot = slot_id;
        e.rec_addr = rec;
        live_entries[n_live_valid++] = e;
    }

    SavePoint *points = NULL;
    int hist_n = fs_history_list(&points);
    if (hist_n <= 0 || !points) {
        free(points);
        return;
    }

    SaveCaption *arch_caps = calloc((size_t)hist_n, sizeof *arch_caps);
    int *arch_keep = calloc((size_t)hist_n, sizeof *arch_keep);
    if (!arch_caps || !arch_keep) {
        free(arch_caps);
        free(arch_keep);
        free(points);
        return;
    }

    int n_arch = 0, n_dedup = 0;
    for (int i = 0; i < hist_n; i++) {
        const char *hex = points[i].name + 11;
        int dup = 0;
        for (int j = 0; j < n_live_manual; j++) {
            if (!strcmp(hex, live_manual_hex[j])) { dup = 1; break; }
        }
        if (dup) { n_dedup++; continue; }
        if (!fs_history_caption(points[i].name, &arch_caps[i], NULL, NULL) || !arch_caps[i].valid) continue;
        arch_keep[i] = 1;
        n_arch++;
    }

    if (n_arch == 0) {
        free(arch_caps);
        free(arch_keep);
        free(points);
        rt_log("native_history: no distinct archived manual saves (%d live, %d deduped)", n_live_valid, n_dedup);
        return;
    }

    int total = n_live_valid + n_arch;
    if (!g_proxy_mgr) g_proxy_mgr = mem_kernel_alloc(CAP_MGR_SIZE, 16);
    if (total > g_ptrs_cap) {
        int cap = total < 32 ? 32 : total * 2;
        uint64_t *p = mem_kernel_alloc((size_t)cap * 8u, 16);
        if (!p) goto oom;
        g_proxy_ptrs = p;
        g_ptrs_cap = cap;
    }
    if (n_arch > g_synth_cap) {
        int cap = n_arch < 32 ? 32 : n_arch * 2;
        uint8_t *p = mem_kernel_alloc((size_t)cap * CAP_REC_SIZE, 16);
        if (!p) goto oom;
        g_synth_recs = p;
        g_synth_cap = cap;
    }
    if (total > g_entries_cap) {
        int cap = total < 32 ? 32 : total * 2;
        HistEntry *p = realloc(g_entries, (size_t)cap * sizeof *p);
        if (!p) goto oom;
        g_entries = p;
        g_entries_cap = cap;
    }
    if (!g_proxy_mgr || !g_proxy_ptrs || !g_synth_recs || !g_entries) goto oom;

    int out_n = 0;
    for (int i = 0; i < n_live_valid; i++) g_entries[out_n++] = live_entries[i];

    int synth_i = 0;
    for (int i = 0; i < hist_n; i++) {
        if (!arch_keep[i]) continue;
        const SaveCaption *sc = &arch_caps[i];
        uint8_t *rec = g_synth_recs + (size_t)synth_i * CAP_REC_SIZE;
        uint64_t rec_addr = (uint64_t)(uintptr_t)rec;
        memset(rec, 0, CAP_REC_SIZE);
        ST8(rec_addr + 0x00, 5);
        ST32(rec_addr + 0x04, (uint32_t)anchor_slot);
        ST64(rec_addr + 0xf0, tmpl_vtable);
        ST64(rec_addr + 0xf8, ~0ull);
        ST32(rec_addr + 0x100, tmpl_size);
        ST32(rec_addr + 0x1d0, (uint32_t)sc->year);
        ST32(rec_addr + 0x1d4, (uint32_t)sc->month);
        ST32(rec_addr + 0x1d8, (uint32_t)sc->day);
        ST32(rec_addr + 0x1dc, (uint32_t)sc->hour);
        ST32(rec_addr + 0x1e0, (uint32_t)sc->minute);
        ST32(rec_addr + 0x1e4, (uint32_t)sc->second);
        ST8(rec_addr + 0x1e8, 0);
        ST8(rec_addr + 0x1e9, sc->is_cleared);
        ST64(rec_addr + 0x1f0, rec_addr + 0x200);
        ST32(rec_addr + 0x1f8, 64);
        memcpy(rec + 0x200, sc->location, 64);
        rec[0x23f] = 0;
        ST8(rec_addr + 0x240, 0x03);

        HistEntry e = {0};
        e.sort_key = make_sort_key(sc->year, sc->month, sc->day, sc->hour, sc->minute, sc->second);
        e.play_seconds = points[i].play_seconds;
        e.is_archived = 1;
        e.live_slot = anchor_slot;
        e.rec_addr = rec_addr;
        snprintf(e.name, sizeof e.name, "%s", points[i].name);
        g_entries[out_n++] = e;
        synth_i++;
    }

    qsort(g_entries, (size_t)out_n, sizeof *g_entries, cmp_entry);
    for (int i = 0; i < out_n; i++) g_proxy_ptrs[i] = g_entries[i].rec_addr;

    memcpy(g_proxy_mgr, (const void *)(uintptr_t)real_mgr, CAP_MGR_SIZE);
    uint64_t pmgr = (uint64_t)(uintptr_t)g_proxy_mgr;
    ST32(pmgr + 0x08, (uint32_t)out_n);
    ST32(pmgr + 0x0c, (uint32_t)out_n);
    ST64(pmgr + 0x10, (uint64_t)(uintptr_t)g_proxy_ptrs);
    ST8(pmgr + 0x4c, 4);

    g_proxy_count = out_n;
    g_proxy_active = 1;
    rt_log("native_history: built load list (%d live, %d archived, %d deduped, total %d, anchor slot_%02d)",
           n_live_valid, n_arch, n_dedup, out_n, anchor_slot);

oom:
    free(arch_caps);
    free(arch_keep);
    free(points);
}

static void reads_disarm(const char *why) {
    fs_save_read_from(NULL);
    rt_log("native_history: slot reads go to the save again (%s, %d files read from archive)", why,
           fs_save_read_from_hits());
    __atomic_store_n(&g_read_state, READ_IDLE, __ATOMIC_RELEASE);
    g_back_since = 0;
}

int native_history_reading(void) {
    return __atomic_load_n(&g_read_state, __ATOMIC_ACQUIRE) != READ_IDLE;
}

void native_history_sync_setting(void) {
    int set = rt_patch_set("native_history");
    if (set >= 0) rt_patch_switch(set, cfg_bool("TOTK_NATIVE_SAVE_HISTORY"));
}

// Called once per game pad read from ov_input.c (single atomic read when idle).
void native_history_poll(void) {
    int st = __atomic_load_n(&g_read_state, __ATOMIC_ACQUIRE);
    if (st == READ_IDLE) return;
    uint64_t now = plat_now_ms();
    uint64_t started = __atomic_load_n(&g_read_started, __ATOMIC_RELAXED);
    char scr[48];
    uint64_t node = 0;
    int focus = menu_ui_focus(scr, sizeof scr, &node);

    if (st == READ_ARMED) {
        if (menu_ui_open("LoadingFade_00") || fs_save_read_from_hits() > 0) {
            __atomic_store_n(&g_read_state, READ_LOADING, __ATOMIC_RELEASE);
            return;
        }
        if (now - started > ARM_TIMEOUT_MS) {
            reads_disarm("load did not start in time");
            return;
        }
        if (now - started > ABORT_GRACE_MS && focus && strcmp(scr, "SystemSaveLoad_00") != 0) {
            reads_disarm("confirmation closed without loading");
            return;
        }
        return;
    }

    // READ_LOADING
    if (focus && strcmp(scr, "SystemSaveLoad_00") != 0) {
        reads_disarm("a menu opened");
        return;
    }
    if (now - started > LOAD_TIMEOUT_MS) {
        reads_disarm("load did not finish in time");
        return;
    }
    int back = fs_save_read_from_hits() > 0 && !menu_ui_open("LoadingFade_00") && menu_ui_open("PlayerStatus_00");
    if (!back) g_back_since = 0;
    else if (!g_back_since) g_back_since = now;
    else if (now - g_back_since >= BACK_MS) reads_disarm("the load is over");
}

// ---- Patch hooks on RT_PATCH_PAGE + 0xe60..+0xec0

// 0xd4f7f4: ldr w8, [x8, #0xc] (UISystemLoadListScreen::postSetup)
static void hook_post_setup(Cpu *c) {
    uint64_t real_mgr = c->x[8];
    uint32_t orig_cap = readable(real_mgr + 0x0c, 4) ? LD32(real_mgr + 0x0c) : 0;
    if (!enabled_now()) {
        plat_mutex_lock(&g_lock);
        g_proxy_active = 0;
        g_proxy_count = 0;
        g_pinned_valid = 0;
        plat_mutex_unlock(&g_lock);
        c->x[8] = orig_cap;
        return;
    }
    plat_mutex_lock(&g_lock);
    refresh_catalogue_locked(real_mgr);
    c->x[8] = g_proxy_active ? (uint32_t)g_proxy_count : orig_cap;
    plat_mutex_unlock(&g_lock);
}

// 0xd3e34c: ldr x21, [x0, #0x1a0] (UISystemLoadListScreen::onOpen)
static void hook_on_open(Cpu *c) {
    uint64_t screen = c->x[0];
    uint64_t slidelist = readable(screen + 0x1a0, 8) ? LD64(screen + 0x1a0) : 0;
    c->x[21] = slidelist;

    if (!enabled_now()) {
        plat_mutex_lock(&g_lock);
        g_proxy_active = 0;
        g_pinned_valid = 0;
        plat_mutex_unlock(&g_lock);
        return;
    }

    int need_sb = 0;
    int new_count = 0;
    uint64_t real_mgr = readable(G_CAPTION_MGR_SLOT, 8) ? LD64(G_CAPTION_MGR_SLOT) : 0;
    plat_mutex_lock(&g_lock);
    g_pinned_valid = 0;
    int live_n = (real_mgr && readable(real_mgr + 0x08, 4)) ? (int)LD32(real_mgr + 0x08) : -1;
    if (real_mgr && (real_mgr != g_last_real_mgr || fs_history_generation() != g_last_hist_gen ||
                     live_n != g_last_live_count)) {
        refresh_catalogue_locked(real_mgr);
    }
    if (g_proxy_active && slidelist && readable(slidelist, 0x90)) {
        new_count = g_proxy_count;
        if ((int)LD32(slidelist + 0x88) != new_count) {
            ST32(slidelist + 0x88, (uint32_t)new_count);
            ST32(slidelist + 0x40, (uint32_t)(new_count > 0 ? new_count - 1 : 0));
            uint32_t nslots = LD32(slidelist + 0x58);
            uint64_t slots = LD64(slidelist + 0x60);
            if (nslots > 0 && nslots <= 64 && readable(slots, (uint64_t)nslots * 8)) {
                for (uint32_t i = 0; i < nslots; i++) {
                    uint64_t slot = LD64(slots + (uint64_t)i * 8);
                    if (readable(slot + 0x38, 4)) ST32(slot + 0x38, 0x7fffffffu);
                }
            }
            need_sb = 1;
        }
    }
    plat_mutex_unlock(&g_lock);

    if (need_sb && readable(screen + 0x1a8, 8)) {
        uint64_t sb = LD64(screen + 0x1a8);
        if (sb) {
            // The hook replaces one load inside onOpen, which goes on with the screen in x0; rt_call leaves its
            // arguments and the callee's leftovers in the registers.
            Cpu keep = *c;
            rt_call(c, G_SLIDELIST_BIND_SB, 2, sb, slidelist);
            memcpy(c->x, keep.x, sizeof c->x);
            memcpy(c->v, keep.v, sizeof c->v);
            c->nzcv = keep.nzcv, c->fpsr = keep.fpsr;
        }
    }
}

// 0xcdaa5c: ldr x9, [x8] (PaDataFileBtn::bindRow)
static void hook_bind_row(Cpu *c) {
    if (enabled_now()) {
        int active = 0;
        plat_mutex_lock(&g_lock);
        if (g_proxy_active && g_proxy_mgr) {
            ensure_preview_locked((int32_t)c->x[1]);
            c->x[9] = (uint64_t)(uintptr_t)g_proxy_mgr;
            active = 1;
        }
        plat_mutex_unlock(&g_lock);
        if (active) return;
    }
    c->x[9] = LD64(c->x[8]);
}

// 0xcdabe8: ldr x9, [x8] (PaDataFileBtn::populate)
static void hook_populate(Cpu *c) {
    tls_row_play_sec = -1;
    if (enabled_now()) {
        int idx = (int32_t)c->x[1];
        int active = 0;
        plat_mutex_lock(&g_lock);
        if (g_proxy_active && g_proxy_mgr) {
            ensure_preview_locked(idx);
            if (g_entries && idx >= 0 && idx < g_proxy_count)
                tls_row_play_sec = g_entries[idx].play_seconds;
            c->x[9] = (uint64_t)(uintptr_t)g_proxy_mgr;
            active = 1;
        }
        plat_mutex_unlock(&g_lock);
        if (active) return;

        uint64_t real_mgr = LD64(c->x[8]);
        if (readable(real_mgr, CAP_MGR_SIZE)) {
            int n = (int)LD32(real_mgr + 0x08);
            uint64_t ptrs = LD64(real_mgr + 0x10);
            if (idx >= 0 && idx < n && readable(ptrs + (uint64_t)idx * 8, 8)) {
                uint64_t rec = LD64(ptrs + (uint64_t)idx * 8);
                if (readable(rec, 8)) {
                    int32_t slot_id = (int32_t)LD32(rec + 0x04);
                    if (slot_id >= 0 && slot_id < MAX_LIVE)
                        tls_row_play_sec = g_live_play_sec[slot_id];
                }
            }
        }
        c->x[9] = real_mgr;
        return;
    }
    c->x[9] = LD64(c->x[8]);
}

// 0xb491a8: bl CaptionMgr::getRecord (PaDataFileBtn::onDecide)
static void hook_decide_row(Cpu *c) {
    if (!enabled_now()) {
        c->x[0] = rt_call(c, G_CAPTION_GET_RECORD, 3, c->x[0], c->x[1], c->x[2]);
        return;
    }
    int idx = (int32_t)c->x[2];
    uint64_t out_ptr = c->x[1];
    int active = 0, ok = 0, is_arch = 0;
    uint64_t rec_addr = 0;
    char name[44] = {0};

    plat_mutex_lock(&g_lock);
    if (g_proxy_active && g_entries) {
        active = 1;
        if (idx >= 0 && idx < g_proxy_count) {
            is_arch = g_entries[idx].is_archived;
            rec_addr = g_entries[idx].rec_addr;
            if (is_arch) snprintf(name, sizeof name, "%s", g_entries[idx].name);
            ok = 1;
        }
    }
    plat_mutex_unlock(&g_lock);

    if (!active) {
        c->x[0] = rt_call(c, G_CAPTION_GET_RECORD, 3, c->x[0], c->x[1], c->x[2]);
        return;
    }
    if (!ok) {
        plat_mutex_lock(&g_lock);
        g_pinned_valid = 0;
        plat_mutex_unlock(&g_lock);
        if (out_ptr) ST64(out_ptr, 0);
        c->x[0] = 0;
        return;
    }
    if (is_arch) {
        char dir[1200];
        if (!fs_history_path(name, dir, sizeof dir)) {
            rt_log("native_history: rejected corrupt or missing checkpoint %s", name);
            menu_toast(UI_HISTORY_ERROR, 3500);
            plat_mutex_lock(&g_lock);
            g_pinned_valid = 0;
            plat_mutex_unlock(&g_lock);
            if (out_ptr) ST64(out_ptr, 0);
            c->x[0] = 0;
            return;
        }
    }
    plat_mutex_lock(&g_lock);
    g_pinned_valid = 1;
    g_pinned_idx = idx;
    g_pinned_archived = is_arch;
    snprintf(g_pinned_name, sizeof g_pinned_name, "%s", is_arch ? name : "");
    ensure_preview_locked(idx);
    plat_mutex_unlock(&g_lock);

    if (out_ptr) ST64(out_ptr, rec_addr);
    c->x[0] = 1;
}

// 0xba3ab4: bl CaptionMgr::getRecord (UISystemSaveLoadScreen::setupDisplay, Load branch only)
static void hook_confirm_display(Cpu *c) {
    tls_row_play_sec = -1;
    if (!enabled_now()) {
        c->x[0] = rt_call(c, G_CAPTION_GET_RECORD, 3, c->x[0], c->x[1], c->x[2]);
        return;
    }
    int idx = (int32_t)c->x[2];
    uint64_t out_ptr = c->x[1];
    int active = 0, ok = 0;
    uint64_t rec_addr = 0;
    int64_t play_sec = -1;

    plat_mutex_lock(&g_lock);
    if (g_proxy_active && g_entries) {
        active = 1;
        if (g_pinned_valid && g_pinned_idx >= 0 && g_pinned_idx < g_proxy_count && g_pinned_idx == idx) {
            ensure_preview_locked(g_pinned_idx);
            rec_addr = g_entries[g_pinned_idx].rec_addr;
            play_sec = g_entries[g_pinned_idx].play_seconds;
            ok = 1;
        } else if (idx >= 0 && idx < g_proxy_count) {
            ensure_preview_locked(idx);
            rec_addr = g_entries[idx].rec_addr;
            play_sec = g_entries[idx].play_seconds;
            ok = 1;
        }
    }
    plat_mutex_unlock(&g_lock);

    if (!active) {
        c->x[0] = rt_call(c, G_CAPTION_GET_RECORD, 3, c->x[0], c->x[1], c->x[2]);
        if ((c->x[0] & 1) && out_ptr && readable(out_ptr, 8)) {
            uint64_t rec = LD64(out_ptr);
            if (readable(rec, 8)) {
                int32_t slot_id = (int32_t)LD32(rec + 0x04);
                if (slot_id >= 0 && slot_id < MAX_LIVE)
                    tls_row_play_sec = g_live_play_sec[slot_id];
            }
        }
        return;
    }
    tls_row_play_sec = ok ? play_sec : -1;
    if (out_ptr) ST64(out_ptr, ok ? rec_addr : 0);
    c->x[0] = ok ? 1 : 0;
}

// 0xee2a58: strb wzr, [x0, #0x2f0] (UISystemSaveLoadScreen::onDecide)
static void hook_confirm_decide(Cpu *c) {
    uint64_t screen = c->x[0];
    uint64_t btn = c->x[1];
    ST8(screen + 0x2f0, 0);

    if (!enabled_now() || !readable(screen + 0x19c, 4) || !readable(screen + 0x1a8, 8)) return;
    if (LD32(screen + 0x19c) != 1) return;   // Save mode: leave untouched
    uint64_t confirm_btn = LD64(screen + 0x1a8);

    int active = 0, pinned = 0, archived = 0;
    char name[44] = {0};
    plat_mutex_lock(&g_lock);
    active = g_proxy_active;
    pinned = g_pinned_valid;
    archived = g_pinned_archived;
    if (archived) snprintf(name, sizeof name, "%s", g_pinned_name);
    g_pinned_valid = 0;
    plat_mutex_unlock(&g_lock);

    if (!active) return;

    if (btn != confirm_btn) {
        if (native_history_reading()) reads_disarm("load cancelled");
        else fs_save_read_from(NULL);
        return;
    }

    if (pinned && archived) {
        char dir[1200];
        if (fs_history_path(name, dir, sizeof dir)) {
            fs_save_read_from(dir);
            __atomic_store_n(&g_read_started, plat_now_ms(), __ATOMIC_RELAXED);
            g_back_since = 0;
            __atomic_store_n(&g_read_state, READ_ARMED, __ATOMIC_RELEASE);
            rt_log("native_history: loading archived checkpoint %s", name);
        } else {
            // Fail closed: point redirect at a nonexistent path so the live anchor slot cannot load silently.
            char refused[1200];
            snprintf(refused, sizeof refused, "%s/manual-history/.invalid-checkpoint-refused", rt_config()->profile);
            fs_save_read_from(refused);
            __atomic_store_n(&g_read_started, plat_now_ms(), __ATOMIC_RELAXED);
            g_back_since = 0;
            __atomic_store_n(&g_read_state, READ_ARMED, __ATOMIC_RELEASE);
            rt_log("native_history: refused corrupt checkpoint %s at confirm (fail closed)", name);
            menu_toast(UI_HISTORY_ERROR, 3500);
        }
    } else {
        fs_save_read_from(NULL);
        __atomic_store_n(&g_read_state, READ_IDLE, __ATOMIC_RELEASE);
        g_back_since = 0;
    }
}

// 0xcdadc8 / 0xba3ccc: bl SetTextPaneMessage (T_Day_00)
// Appends localized total playtime ("   %llu h %02u min") when available.
static void hook_day_text(Cpu *c) {
    int64_t ps = tls_row_play_sec;
    tls_row_play_sec = -1;
    uint64_t msg = c->x[2];
    if (!enabled_now() || ps < 0 || !readable(msg, 24)) {
        c->x[0] = rt_call(c, G_SET_TEXT_PANE_MSG, 5, c->x[0], c->x[1], c->x[2], c->x[3], c->x[4]);
        return;
    }
    uint64_t orig_ptr = LD64(msg);
    uint32_t orig_len = LD32(msg + 8);
    uint64_t orig_id = LD64(msg + 16);
    if (!orig_ptr || orig_len == 0 || orig_len >= 384 || !readable(orig_ptr, (uint64_t)orig_len * 2)) {
        c->x[0] = rt_call(c, G_SET_TEXT_PANE_MSG, 5, c->x[0], c->x[1], c->x[2], c->x[3], c->x[4]);
        return;
    }

    char play_body[64], suffix[72];
    snprintf(play_body, sizeof play_body, ui_text(UI_MENU_PLAY_TIME_HM),
             (unsigned long long)(ps / 3600), (unsigned)(ps % 3600 / 60));
    snprintf(suffix, sizeof suffix, "   %s", play_body);

    uint16_t *dst = NULL;
    uint8_t *handle = NULL;
    plat_mutex_lock(&g_lock);
    unsigned slot = g_day_ring_next++ % DAY_RING;
    if (!g_day_bufs[slot]) g_day_bufs[slot] = mem_kernel_alloc(DAY_BUF_UNITS * 2u, 16);
    if (!g_day_handles[slot]) g_day_handles[slot] = mem_kernel_alloc(24, 16);
    dst = g_day_bufs[slot];
    handle = g_day_handles[slot];
    plat_mutex_unlock(&g_lock);

    if (!dst || !handle) {
        c->x[0] = rt_call(c, G_SET_TEXT_PANE_MSG, 5, c->x[0], c->x[1], c->x[2], c->x[3], c->x[4]);
        return;
    }

    const uint16_t *orig = (const uint16_t *)(uintptr_t)orig_ptr;
    int has_nul = orig[orig_len - 1] == 0;
    uint32_t body_len = has_nul ? orig_len - 1 : orig_len;
    memcpy(dst, orig, (size_t)body_len * 2u);

    uint32_t k = body_len;
    for (const uint8_t *p = (const uint8_t *)suffix; *p && k + 3 < DAY_BUF_UNITS;) {
        uint32_t cp = *p++;
        if (cp >= 0xc0) {
            int more = cp >= 0xf0 ? 3 : cp >= 0xe0 ? 2 : 1;
            cp &= 0x3f >> more;
            for (; more && (*p & 0xc0) == 0x80; more--) cp = (cp << 6) | (*p++ & 0x3f);
        }
        if (cp >= 0x10000) {
            cp -= 0x10000;
            dst[k++] = (uint16_t)(0xd800 + (cp >> 10));
            dst[k++] = (uint16_t)(0xdc00 + (cp & 0x3ff));
        } else {
            dst[k++] = (uint16_t)cp;
        }
    }
    dst[k] = 0;
    uint32_t new_len = has_nul ? k + 1 : k;
    uint64_t haddr = (uint64_t)(uintptr_t)handle;
    ST64(haddr + 0, (uint64_t)(uintptr_t)dst);
    ST32(haddr + 8, new_len);
    ST32(haddr + 12, 0);
    ST64(haddr + 16, orig_id);

    c->x[0] = rt_call(c, G_SET_TEXT_PANE_MSG, 5, c->x[0], c->x[1], haddr, c->x[3], c->x[4]);
}

__attribute__((constructor)) static void native_history_register(void) {
    rt_register_host(HOST_POST_SETUP, hook_post_setup);
    rt_register_host(HOST_ON_OPEN, hook_on_open);
    rt_register_host(HOST_BIND_ROW, hook_bind_row);
    rt_register_host(HOST_POPULATE, hook_populate);
    rt_register_host(HOST_CONFIRM_DISPLAY, hook_confirm_display);
    rt_register_host(HOST_DECIDE_ROW, hook_decide_row);
    rt_register_host(HOST_CONFIRM_DECIDE, hook_confirm_decide);
    rt_register_host(HOST_LIST_DAY, hook_day_text);
    rt_register_host(HOST_CONFIRM_DAY, hook_day_text);
}

#else
void native_history_poll(void) {}
int native_history_reading(void) { return 0; }
void native_history_sync_setting(void) {}
#endif
