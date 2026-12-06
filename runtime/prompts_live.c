// Live button prompts for 1.4.3 (prompts_live.h). The glyph half: three nn::fontll requests are observed and the button
// font's code points (U+E040..E068) are sent to the current variant's copy in the font (U+F000 + 0x40 * variant + ...,
// tools/button_icons.py add_live_glyphs), the game's text layout and its glyph worker both ask through them. The
// requests are nn::fontll::ScalableFontEngine::AcquireGlyphmap (code point in x1), GetAdvance (x5) and CheckGlyphExist
// (x1); main calls them through PLT stubs, which HOST_OBSERVER hooks by name. The texture half: the guide's images are
// found when the Vulkan layer uploads them (prompts_live_texture_seen) and rewritten in guest memory at each switch.
// After a switch the game's font manager is told to drop its glyph cache (byte +0x3e of the manager, taken by the main
// thread's ScreenMgr update), so the prompts already on screen are asked for again.
//
// Which variant shows: prompts = auto follows the input in use (input_prompts_active, the rule of prompts_switch.h);
// prompts = xbox, playstation and pc pin theirs, for the pad layout in effect (prompts_live_variant_for), so a change of
// the setting or of pad_layout in the menu shows at once. prompts = nintendo pins variant 0, the game's own glyphs,
// images and diamond: on 1.4.3 it loads the live folder too (romfs.c overlay_init), so no value needs a restart.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fs.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "layout.h"
#include "nvn.h"
#include "platform/platform.h"
#include "prompts_diamond.h"
#include "prompts_live.h"
#include "prompts_live_file.h"

// 1.4.3: eui::ScreenMgr::sInstance (main+0x3acf960; its createInstance is main+0xc613d4, as in runtime/menu_cursor.c)
// and the font manager's vtable. The manager is [[ScreenMgr + 0x418] + 0x38]: main+0x2d9c54, an eui::ScreenMgr method
// found in the generated C by the three things it does, reads this + 0x418 first, takes the manager from [that + 0x38],
// tests the byte +0x3e, counts the u32 +0x38 up and clears the byte after it called the glyph cache reset on
// [manager + 0x10], which is an nn::font::TextureCache (its RTTI name is how find_manager recognises it). Setting the
// byte from the game thread makes the next ScreenMgr update of the main thread reset the cache. The same design on
// 1.0.0 (singleton main+0x463fef0, update main+0x83e2f4): Weeping of the Empire (daniel-madrid-07, MIT),
// engine/runtime/hle_fs.cpp, font_mgr_request.
#define SCREEN_MGR_SLOT 0x3acf960ull
#define MGR_VTABLE 0x391c790ull
#define MAX_INSTANCES 32
#define SIDE_FILE "prompts-live.bin"
#define SIDE_FILE_MAX (16ll << 20)

static volatile int32_t pl_track;     // the live folder and its side file are in use (prompts_live_loaded): guide images are recorded
static volatile int32_t pl_state;     // 0 not started, 1 on, -1 off
static volatile int32_t pl_variant = -1;   // the variant glyph requests are sent to; -1 before the first switch
static volatile int32_t pl_forced = -1;    // a variant forced by TOTK_PROMPTS_LIVE_FORCE or the script's PROMPTS line
static PlatMutex lock;                // the instances and the memory they point to
static uint8_t *file;
static PromptsLiveFile pf;
static struct { uint64_t addr; uint32_t tex; } inst[MAX_INSTANCES];   // guide images in guest memory (under lock)
static int ninst;
static uint32_t found_mask;           // textures with at least one instance

// ---- the glyph requests
static void obs_acquire(Cpu *c) {
    int v = __atomic_load_n(&pl_variant, __ATOMIC_RELAXED);
    if (v >= 0) c->x[1] = prompts_live_remap((uint32_t)c->x[1], v);
    rt_original(c);
}
static void obs_advance(Cpu *c) {
    int v = __atomic_load_n(&pl_variant, __ATOMIC_RELAXED);
    if (v >= 0) c->x[5] = prompts_live_remap((uint32_t)c->x[5], v);
    rt_original(c);
}
static void obs_exist(Cpu *c) {
    int v = __atomic_load_n(&pl_variant, __ATOMIC_RELAXED);
    if (v >= 0) c->x[1] = prompts_live_remap((uint32_t)c->x[1], v);
    rt_original(c);
}
HOST_OBSERVER("_ZN2nn6fontll18ScalableFontEngine15AcquireGlyphmapEjt", obs_acquire);
HOST_OBSERVER("_ZN2nn6fontll18ScalableFontEngine10GetAdvanceEPsS2_PiS3_jt", obs_advance);
HOST_OBSERVER("_ZN2nn6fontll18ScalableFontEngine15CheckGlyphExistEj", obs_exist);

// ---- guest memory
static uint64_t rd64(uint64_t a) { uint64_t v; memcpy(&v, (const void *)(uintptr_t)a, 8); return v; }
static uint32_t rd32(uint64_t a) { uint32_t v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static int ok_at(uint64_t p, uint64_t n) { return p >= 0x10000 && p < (1ull << 47) && mem_guest_readable(p, n); }

// ---- the font manager and its cache reset
// mgr = [[ScreenMgr + 0x418] + 0x38], the object whose update (main+0x2d9c54) resets the glyph cache of its
// nn::font::TextureCache when byte +0x3e is set, and counts u32 +0x38 up. 0 until the game has made it.
static uint64_t find_manager(void) {
    uint64_t sm = ok_at(MOD_MAIN_BASE + SCREEN_MGR_SLOT, 8) ? rd64(MOD_MAIN_BASE + SCREEN_MGR_SLOT) : 0;
    if (!ok_at(sm, 0x450)) return 0;
    uint64_t holder = rd64(sm + 0x418);
    if (!ok_at(holder, 0x40)) return 0;
    uint64_t m = rd64(holder + 0x38);
    if (!ok_at(m, 0x40) || rd64(m) != MOD_MAIN_BASE + MGR_VTABLE) return 0;
    uint64_t tc = rd64(m + 0x10);   // an nn::font::TextureCache, by its RTTI name
    if (!ok_at(tc, 8) || !ok_at(rd64(tc) - 8, 8)) return 0;
    uint64_t ti = rd64(rd64(tc) - 8);
    if (!ok_at(ti, 16)) return 0;
    static const char want[] = "N2nn4font12TextureCacheE";
    uint64_t name = rd64(ti + 8);
    return ok_at(name, sizeof want) && !memcmp((const void *)(uintptr_t)name, want, sizeof want) ? m : 0;
}

static int reset_wanted;                    // asked for, the manager was not there (poll tries again)
static uint64_t reset_mgr, reset_ns;        // the manager the request went to, when
static uint32_t reset_count;                // its +0x38 then
static int reset_waits;                     // a request is waiting for the game to take it
// The reset runs twice per switch. A glyph worker that was drawing a glyph of the old variant when the first reset ran
// puts it into the fresh cache afterwards, and a request set while the main thread was between its call of the reset
// and the clearing of the byte is lost with that clear; the second request, RESET_AGAIN_NS after the first was taken,
// drops both. 0: the first is not taken yet, 1: the second is due, 2: the second was asked for, 3: both done.
enum { RESET_AGAIN_NS = 150000000 };
static int reset_phase = 3;
static uint64_t reset_again_ns;

static int reset_request(void) {
    uint64_t m = find_manager();
    if (!m) return 0;
    reset_mgr = m, reset_ns = plat_now_ns(), reset_count = rd32(m + 0x38), reset_waits = 1;
    *(volatile uint8_t *)(uintptr_t)(m + 0x3e) = 1;
    return 1;
}

// ---- the guide's images
static int matches(const PromptsLiveTexture *t, uint64_t addr, int *variant) {
    for (int v = 0; v < PL_VARIANTS; v++)
        if (!memcmp((const void *)(uintptr_t)addr, t->data[v], t->size)) return *variant = v, 1;
    return 0;
}

// Under lock. Writes variant v into instance i when it still holds one of the file's images (else it is no longer the
// guide's image: the memory was reused, and the instance goes). 1 when kept.
static int rewrite(int i, int v) {
    const PromptsLiveTexture *t = &pf.tex[inst[i].tex];
    int now;
    if (!ok_at(inst[i].addr, t->size) || !matches(t, inst[i].addr, &now)) return 0;
    if (now == v) return 1;
    mem_thaw(inst[i].addr, t->size);   // a frozen 2 MiB region would fault on the write
    memcpy((void *)(uintptr_t)inst[i].addr, t->data[v], t->size);
    return 1;
}

// Under lock: drops the instances that no longer hold one of the file's images (the memory was reused); the number kept.
static int sweep(void) {
    int kept = 0, now;
    for (int i = 0; i < ninst; i++) {
        const PromptsLiveTexture *t = &pf.tex[inst[i].tex];
        if (ok_at(inst[i].addr, t->size) && matches(t, inst[i].addr, &now)) inst[kept++] = inst[i];
    }
    ninst = kept;
    return kept;
}

void prompts_live_loaded(void) { __atomic_store_n(&pl_track, 1, __ATOMIC_RELEASE); }

void prompts_live_texture_seen(int nvn_format, uint32_t width, uint32_t height, uint32_t levels, uint64_t addr,
                               uint64_t size) {
    if (!__atomic_load_n(&pl_track, __ATOMIC_ACQUIRE) || nvn_format != NVN_FORMAT_R8 || levels != 1) return;
    plat_mutex_lock(&lock);
    for (int i = 0; i < ninst; i++)
        if (inst[i].addr == addr) goto done;
    if (ninst == MAX_INSTANCES && sweep() == MAX_INSTANCES) {   // full of images still in use
        static int told;
        if (!told++) rt_log("prompts: live: %d guide images are in use already; later ones stay as loaded", MAX_INSTANCES);
        goto done;
    }
    if (!ok_at(addr, size)) goto done;
    // variant 0 of every texture first: the game's own image is what a fresh load holds
    int tex = -1, variant = 0;
    for (int v = 0; v < PL_VARIANTS && tex < 0; v++)
        for (uint32_t j = 0; j < pf.count; j++) {
            const PromptsLiveTexture *t = &pf.tex[j];
            if (t->width == width && t->height == height && t->format == 0x201 && t->size == size &&
                !memcmp((const void *)(uintptr_t)addr, t->data[v], t->size)) {
                tex = (int)j, variant = v;
                break;
            }
        }
    if (tex < 0) goto done;
    inst[ninst].addr = addr, inst[ninst].tex = (uint32_t)tex;
    found_mask |= 1u << tex;
    ninst++;
    int shown = __atomic_load_n(&pl_variant, __ATOMIC_RELAXED);
    if (shown >= 0 && shown != variant) rewrite(ninst - 1, shown);   // a late instance takes the variant in use
    rt_log("prompts: live: %s at %#llx (holds %s, now %s); textures %d/%u found", pf.tex[tex].name,
           (unsigned long long)addr, prompts_live_variant_name(variant), prompts_live_variant_name(shown),
           __builtin_popcount(found_mask), pf.count);
done:
    plat_mutex_unlock(&lock);
}

// Writes variant v into every instance; returns how many it wrote.
static int rewrite_all(int v) {
    int kept = 0;
    plat_mutex_lock(&lock);
    for (int i = 0; i < ninst; i++) {
        if (rewrite(i, v)) {
            inst[kept++] = inst[i];
            continue;
        }
        rt_log("prompts: live: %s at %#llx no longer holds the guide's image; dropped", pf.tex[inst[i].tex].name,
               (unsigned long long)inst[i].addr);
    }
    ninst = kept;
    plat_mutex_unlock(&lock);
    return kept;
}

// ---- start and the switch
// Every prompts setting on 1.4.3 asks for the live folder (romfs.c overlay_init), which calls this before
// loading it. The side file is read and parsed here and kept for init.
// Reads and parses the side file at path into out. The buffer (out points into it; free it) or NULL with the reason in
// err: the file is missing, too large, unreadable or damaged.
static uint8_t *side_read(const char *path, PromptsLiveFile *out, char *err, size_t errn) {
    int64_t size = plat_file_size(path);
    uint64_t got = 0;
    if (size <= 0 || size > SIDE_FILE_MAX) return snprintf(err, errn, "prompts-live.bin is missing or too large"), NULL;
    uint8_t *buf = plat_file_read(path, &got);
    if (!buf || got != (uint64_t)size) {
        free(buf);
        return snprintf(err, errn, "prompts-live.bin cannot be read"), NULL;
    }
    char why[160];
    if (!prompts_live_parse(buf, got, "v143", out, why, sizeof why)) {
        free(buf);
        return snprintf(err, errn, "prompts-live.bin: %s (run the setup again)", why), NULL;
    }
    return buf;
}

int prompts_live_folder_ok(const char *dir) {
    char path[2200], err[256];
    PromptsLiveFile f;
    if (snprintf(path, sizeof path, "%s/" SIDE_FILE, dir) >= (int)sizeof path) return 0;
    uint8_t *buf = side_read(path, &f, err, sizeof err);
    free(buf);
    return buf != NULL;
}

int prompts_live_prepare(const char *dir, char *why, size_t cap) {
    char path[2200];
    const char *bad = NULL;   // a side file that is missing or damaged: the player's setup has to make the folder again
    const char *gone = NULL;  // anything else
    if (rt_game_version != 143) gone = "the game is not 1.4.3";
    else if (!romfs_live_style()) gone = "live_prompts = 0";   // as it was at start: romfs.c asks for no live folder then
    else if (snprintf(path, sizeof path, "%s/" SIDE_FILE, dir) >= (int)sizeof path) gone = "its path is too long";
    else {
        free(file);
        file = side_read(path, &pf, why, cap);
        if (!file) bad = why;
    }
    static const char *const stubs[] = {"_ZN2nn6fontll18ScalableFontEngine15AcquireGlyphmapEjt",
                                        "_ZN2nn6fontll18ScalableFontEngine10GetAdvanceEPsS2_PiS3_jt",
                                        "_ZN2nn6fontll18ScalableFontEngine15CheckGlyphExistEj"};
    for (int i = 0; !bad && !gone && i < 3; i++)
        if (!ldr_plt_stub("main", stubs[i])) gone = "main does not import the nn::fontll glyph calls";
    if (bad != why) snprintf(why, cap, "%s", bad ? bad : gone ? gone : "");
    if (bad || gone) {
        free(file);
        file = NULL;
    }
    return bad ? ROMFS_PROMPTS_FAILED : gone ? ROMFS_PROMPTS_LIVE : ROMFS_PROMPTS_OK;
}

// First poll: live runs when the live folder loaded (the folder is the settings' and prompts_live_prepare's).
static void init(void) {
    const char *dir = romfs_prompts_live_dir();
    if (!dir || !file) {
        __atomic_store_n(&pl_track, 0, __ATOMIC_RELEASE);
        plat_mutex_lock(&lock);   // a texture upload still reading the side file's images finishes first
        free(file);
        file = NULL;
        ninst = 0;
        plat_mutex_unlock(&lock);
        __atomic_store_n(&pl_state, -1, __ATOMIC_RELEASE);
        return;
    }
    const char *env = getenv("TOTK_PROMPTS_LIVE_FORCE");
    if (env && *env) {
        char *end;
        long v = strtol(env, &end, 10);
        if (*end || v < 0 || v >= PL_VARIANTS) rt_log("prompts: live: TOTK_PROMPTS_LIVE_FORCE=%s is not 0..%d", env, PL_VARIANTS - 1);
        else __atomic_store_n(&pl_forced, (int32_t)v, __ATOMIC_RELAXED);
    }
    rt_log("prompts: live: on, %s, %u textures of %d variants", dir, pf.count, PL_VARIANTS);
    prompts_diamond_start(&pf);
    __atomic_store_n(&pl_state, 1, __ATOMIC_RELEASE);
}

void prompts_live_force(int v) {
    if (v >= 0 && v < PL_VARIANTS) __atomic_store_n(&pl_forced, v, __ATOMIC_RELAXED);
}

static void switch_to(int v, const char *reason) {
    uint64_t t0 = plat_now_ns();
    // The first switch to the game's own variant 0 (prompts = nintendo, or auto with a Nintendo-style input) has nothing
    // to change: the glyphs in the cache are the game's already.
    int plain = __atomic_load_n(&pl_variant, __ATOMIC_RELAXED) < 0 && v == 0;
    __atomic_store_n(&pl_variant, v, __ATOMIC_RELEASE);   // new requests first; the images and the cache follow
    prompts_diamond_want(v);                              // the diamond's panes: at the layout's next calculation
    int n = rewrite_all(v);
    if (plain) reset_wanted = 0, reset_phase = 3;
    else reset_wanted = !reset_request(), reset_phase = 0;
    rt_log("prompts: live: %s (%s); %d guide images written, font cache reset %s, %.2f ms", prompts_live_variant_name(v),
           reason, n, plain ? "not needed" : reset_wanted ? "waits for the font manager" : "requested",
           (double)(plat_now_ns() - t0) / 1e6);
}

void prompts_live_poll(void) {
    int st = __atomic_load_n(&pl_state, __ATOMIC_ACQUIRE);
    if (st < 0) return;
    if (!st) {
        init();
        if (__atomic_load_n(&pl_state, __ATOMIC_ACQUIRE) <= 0) return;
    }
    int want = __atomic_load_n(&pl_forced, __ATOMIC_RELAXED), forced = want >= 0, setting = 0, style = 0, nin = 0;
    if (!forced) {
        static unsigned seen = ~0u;   // the settings are read again when they change (game thread only)
        static int picked;
        if (cfg_version() != seen) {
            seen = cfg_version();
            picked = input_prompts_pick(cfg_get("TOTK_PROMPTS"), cfg_value("TOTK_PAD_LAYOUT"));
        }
        setting = picked;
        style = input_prompts_active(), nin = input_pad_layout_in_effect() == PAD_LAYOUT_NINTENDO;
        want = prompts_live_variant_for(setting, style, nin);   // prompts = nintendo: variant 0, the game's own
        if (want < 0) want = 0;
    }
    if (want != __atomic_load_n(&pl_variant, __ATOMIC_RELAXED)) {
        char reason[96] = "forced";
        static const char *const styles[] = {"nintendo", "xbox", "playstation", "pc", "auto"};
        if (!forced && setting == PROMPTS_AUTO)
            snprintf(reason, sizeof reason, "prompts = auto, style %s, %s layout",
                     style >= 0 && style < 4 ? styles[style] : "?", nin ? "nintendo" : "xbox");
        else if (!forced)
            snprintf(reason, sizeof reason, "prompts = %s, %s layout", styles[setting >= 0 && setting < 5 ? setting : 0],
                     nin ? "nintendo" : "xbox");
        switch_to(want, reason);
    }
    if (reset_wanted) reset_wanted = !reset_request();
    uint64_t now = plat_now_ns();
    if (reset_waits) {
        uint64_t waited = now - reset_ns;
        if (rd32(reset_mgr + 0x38) != reset_count || !*(volatile uint8_t *)(uintptr_t)(reset_mgr + 0x3e)) {
            reset_waits = 0;
            rt_log("prompts: live: font cache reset %staken after %.0f ms", reset_phase == 2 ? "(the second) " : "",
                   (double)waited / 1e6);
            if (reset_phase == 0) reset_phase = 1, reset_again_ns = now + RESET_AGAIN_NS;
            else if (reset_phase == 2) reset_phase = 3;
        } else if (waited > 3000000000ull) {
            reset_waits = 0;
            reset_phase = 3;
            rt_log("prompts: live: font cache reset NOT taken in 3 s");
        }
    }
    if (reset_phase == 1 && !reset_waits && (int64_t)(now - reset_again_ns) >= 0 && reset_request()) reset_phase = 2;
}
