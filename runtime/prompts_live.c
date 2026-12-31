// Adapted from PR #1716 (IamSwan) and PR #1641 (dx09271); font cache reset design from Weeping of the Empire
// (daniel-madrid-07, MIT, engine/runtime/hle_fs.cpp font_mgr_request).
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "layout.h"
#include "pad_family.h"
#include "platform/platform.h"
#include "prompts_diamond.h"
#include "prompts_clear.h"
#include "prompts_hud.h"
#include "prompts_live.h"

static uint64_t screen_mgr_slot(void) { return rt_game_version == 143 ? 0x3acf960ull : 0x471ae40ull; }
static uint64_t mgr_vtable(void) { return rt_game_version == 143 ? 0x391c790ull : 0x45d3960ull; }
#define BUTTON_FIRST 0xE040u
#define BUTTON_LAST 0xE068u
#define LIVE_BASE 0xF000u
#define LIVE_BLOCK 0x40u
#define LIVE_KEY_BASE 0xE900u

static PlatMutex pl_lock = PLAT_MUTEX_INIT;
static volatile int32_t pl_active;
static volatile uint32_t pl_packed;

static uint32_t pl_pack(int v, int style, int layout) {
    return ((uint32_t)(v & 0xFF) << 16) | ((uint32_t)(style & 0xFF) << 8) | (uint32_t)(layout & 0xFF);
}

static void pl_unpack(uint32_t p, int *v, int *style, int *layout) {
    *v = (int)((p >> 16) & 0xFF);
    *style = (int)((p >> 8) & 0xFF);
    *layout = (int)(p & 0xFF);
}

// The variant blocks the live folder's font holds: PL_VAR_COUNT when its hud_glyphs.bin says so, else the six of the
// setups before the Steam Deck's and the Steam Controller's (prompts_live_variant_usable)
static volatile int32_t pl_variants = PL_VAR_DECK;

int prompts_live_variant_usable(int v) {
    if (v < __atomic_load_n(&pl_variants, __ATOMIC_RELAXED)) return v;
    return v == PL_VAR_DECK || v == PL_VAR_STEAM ? PL_VAR_XBOX
           : v == PL_VAR_DECK_LABEL || v == PL_VAR_STEAM_LABEL ? PL_VAR_XBOX_LABEL : PL_VAR_NINTENDO;
}

int prompts_live_active(void) { return __atomic_load_n(&pl_active, __ATOMIC_RELAXED); }
int prompts_live_variant(void) { return (int)((__atomic_load_n(&pl_packed, __ATOMIC_ACQUIRE) >> 16) & 0xFF); }

int prompts_live_variant_for(int style, int layout, int family) {
    int by_position = layout == PAD_LAYOUT_NINTENDO;
    if (style == PROMPTS_PC) return PL_VAR_PC;
    if (style == PROMPTS_PLAYSTATION)
        return by_position ? PL_VAR_PS : PL_VAR_PS_XBOX;
    if (style == PROMPTS_XBOX) {
        if (family == PAD_FAMILY_DECK) return by_position ? PL_VAR_DECK : PL_VAR_DECK_LABEL;
        if (family == PAD_FAMILY_STEAM) return by_position ? PL_VAR_STEAM : PL_VAR_STEAM_LABEL;
        return by_position ? PL_VAR_XBOX : PL_VAR_XBOX_LABEL;
    }
    return PL_VAR_NINTENDO;
}

static int action_for_cp(uint32_t cp) {
    switch (cp) {
    case 0xE040: return B_A;
    case 0xE041: return B_B;
    case 0xE042: return B_X;
    case 0xE043: return B_Y;
    case 0xE044: return B_L;
    case 0xE045: return B_R;
    case 0xE046: return B_ZL;
    case 0xE047: return B_ZR;
    case 0xE04B: return B_PLUS;
    case 0xE04C: return B_MINUS;
    case 0xE050: return B_SL_DOWN;
    case 0xE052: return B_SL_UP;
    case 0xE056: return B_STICK_L;
    case 0xE057: return B_STICK_R;
    case 0xE058: return B_SL_RIGHT;
    case 0xE05A: return B_SL_LEFT;
    case 0xE060: return B_UP;
    case 0xE061: return B_DOWN;
    case 0xE062: return B_LEFT;
    case 0xE063: return B_RIGHT;
    default: return -1;
    }
}

uint32_t prompts_live_cp_for_pad(int pad, int layout) {
    int nintendo = layout == PAD_LAYOUT_NINTENDO;
    switch (pad) {
    case PAD_SOUTH: return nintendo ? 0xE041u : 0xE040u;
    case PAD_EAST: return nintendo ? 0xE040u : 0xE041u;
    case PAD_WEST: return nintendo ? 0xE043u : 0xE042u;
    case PAD_NORTH: return nintendo ? 0xE042u : 0xE043u;
    case PAD_L: return 0xE044u;
    case PAD_R: return 0xE045u;
    case PAD_ZL: return 0xE046u;
    case PAD_ZR: return 0xE047u;
    case PAD_START: return 0xE04Bu;
    case PAD_BACK: return 0xE04Cu;
    case PAD_LSTICK: return 0xE056u;
    case PAD_RSTICK: return 0xE057u;
    case PAD_DPAD_UP: return 0xE060u;
    case PAD_DPAD_DOWN: return 0xE061u;
    case PAD_DPAD_LEFT: return 0xE062u;
    case PAD_DPAD_RIGHT: return 0xE063u;
    default: return 0;
    }
}

static int first_key_for_action(const InputMap *m, int action) {
    int mouse_fallback = KEY_NONE;
    for (int i = 0; i < m->nkeys; i++) {
        if (m->keys[i].action != action) continue;
        int k = m->keys[i].key;
        if (k <= KEY_NONE || k >= KEY_COUNT) continue;
        // Text prompts prefer a keyboard key for Y (menus use left click as confirm).
        if (action == B_Y && k >= KEY_MOUSE_L && k <= KEY_MOUSE_X2) {
            if (mouse_fallback == KEY_NONE) mouse_fallback = k;
            continue;
        }
        return k;
    }
    return mouse_fallback;
}

static int first_pad_for_action(const InputMap *m, int action, int layout) {
    for (int i = 0; i < m->npads[layout]; i++) {
        if (m->pads[layout][i].action == action) return m->pads[layout][i].pad;
    }
    return PAD_NONE;
}

static uint32_t remap_cp(uint32_t cp) {
    if (cp < BUTTON_FIRST || cp > BUTTON_LAST) return cp;
    int v, style, layout;
    pl_unpack(__atomic_load_n(&pl_packed, __ATOMIC_ACQUIRE), &v, &style, &layout);
    int action = action_for_cp(cp);
    if (action >= 0) {
        InputMap snap;
        input_map_snapshot(&snap);
        if (style == PROMPTS_PC) {
            int key = first_key_for_action(&snap, action);
            if (key > KEY_NONE && key < KEY_COUNT) return LIVE_KEY_BASE + (uint32_t)key;
        } else {
            int p = first_pad_for_action(&snap, action, layout);
            uint32_t mapped = prompts_live_cp_for_pad(p, layout);
            if (mapped >= BUTTON_FIRST && mapped <= BUTTON_LAST)
                return LIVE_BASE + LIVE_BLOCK * (uint32_t)v + (mapped - BUTTON_FIRST);
        }
    }
    return LIVE_BASE + LIVE_BLOCK * (uint32_t)v + (cp - BUTTON_FIRST);
}

// Glyph requests, for the second clear of a switch (prompts_clear.h): when the last one ended, whether one saw the
// style change while it ran, and how many are currently inside obs_acquire.
static uint64_t acq_end_ns;
static int32_t acq_straddled;
static int32_t acq_in_flight;

static void obs_acquire(Cpu *c) {
    if (!prompts_live_active()) { rt_original(c); return; }
    __atomic_fetch_add(&acq_in_flight, 1, __ATOMIC_ACQ_REL);
    uint32_t seen = __atomic_load_n(&pl_packed, __ATOMIC_ACQUIRE);
    c->x[1] = remap_cp((uint32_t)c->x[1]);
    rt_original(c);
    __atomic_store_n(&acq_end_ns, plat_now_ns(), __ATOMIC_RELEASE);
    if (__atomic_load_n(&pl_packed, __ATOMIC_ACQUIRE) != seen)
        __atomic_store_n(&acq_straddled, 1, __ATOMIC_RELEASE);
    __atomic_fetch_sub(&acq_in_flight, 1, __ATOMIC_RELEASE);
}
static void obs_advance(Cpu *c) {
    if (prompts_live_active()) c->x[5] = remap_cp((uint32_t)c->x[5]);
    rt_original(c);
}
static void obs_exist(Cpu *c) {
    if (prompts_live_active()) c->x[1] = remap_cp((uint32_t)c->x[1]);
    rt_original(c);
}
HOST_OBSERVER("_ZN2nn6fontll18ScalableFontEngine15AcquireGlyphmapEjt", obs_acquire);
HOST_OBSERVER("_ZN2nn6fontll18ScalableFontEngine10GetAdvanceEPsS2_PiS3_jt", obs_advance);
HOST_OBSERVER("_ZN2nn6fontll18ScalableFontEngine15CheckGlyphExistEj", obs_exist);

// ---- ScreenMgr glyph-cache reset
static uint64_t rd64(uint64_t a) { uint64_t v; memcpy(&v, (const void *)(uintptr_t)a, 8); return v; }
static uint32_t rd32(uint64_t a) { uint32_t v; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }
static int ok_at(uint64_t p, uint64_t n) { return p >= 0x10000 && p < (1ull << 47) && mem_guest_readable(p, n); }

static uint64_t find_manager(void) {
    uint64_t slot = screen_mgr_slot();
    uint64_t sm = ok_at(MOD_MAIN_BASE + slot, 8) ? rd64(MOD_MAIN_BASE + slot) : 0;
    if (!ok_at(sm, 0x450)) return 0;
    uint64_t holder = rd64(sm + 0x418);
    if (!ok_at(holder, 0x40)) return 0;
    uint64_t m = rd64(holder + 0x38);
    if (!ok_at(m, 0x40) || rd64(m) != MOD_MAIN_BASE + mgr_vtable()) return 0;
    uint64_t tc = rd64(m + 0x10);
    if (!ok_at(tc, 8) || !ok_at(rd64(tc) - 8, 8)) return 0;
    uint64_t ti = rd64(rd64(tc) - 8);
    if (!ok_at(ti, 16)) return 0;
    static const char want[] = "N2nn4font12TextureCacheE";
    uint64_t name = rd64(ti + 8);
    return ok_at(name, sizeof want) && !memcmp((const void *)(uintptr_t)name, want, sizeof want) ? m : 0;
}

// Run the reset twice per switch (150 ms apart) so a glyph worker racing the first reset is cleared too, unless no glyph
// request can have raced it (prompts_clear.h): the second one redraws the text again, and it flashes twice.
enum { RESET_AGAIN_NS = 150000000ull };
static int reset_wanted;
static uint64_t reset_mgr, reset_ns, reset_again_ns;
static uint32_t reset_count;
static int reset_waits;
static int reset_phase = 3;
static uint32_t seen_gen;
static uint64_t switched_ns;   // when the last switch stored its style, 0 before the first (the start: clears twice)

static int reset_request(void) {
    uint64_t m = find_manager();
    if (!m) return 0;
    reset_mgr = m;
    reset_ns = plat_now_ns();
    reset_count = rd32(m + 0x38);
    reset_waits = 1;
    *(volatile uint8_t *)(uintptr_t)(m + 0x3e) = 1;
    return 1;
}

static void reset_tick(void) {
    uint64_t now = plat_now_ns();
    if (reset_waits && ok_at(reset_mgr, 0x40) && rd32(reset_mgr + 0x38) != reset_count) {
        reset_waits = 0;
        if (reset_phase == 0) {
            if (prompts_clear_again(switched_ns, __atomic_load_n(&acq_end_ns, __ATOMIC_ACQUIRE),
                                    __atomic_load_n(&acq_straddled, __ATOMIC_ACQUIRE) ||
                                        __atomic_load_n(&acq_in_flight, __ATOMIC_ACQUIRE) > 0)) {
                reset_phase = 1;
                reset_again_ns = now + RESET_AGAIN_NS;
            } else {
                reset_phase = 3;
                rt_log("prompts: live: no glyph request was in flight at the switch: cleared once");
            }
        } else {
            reset_phase = 3;
        }
    } else if (reset_waits && now - reset_ns > 1000000000ull) {
        reset_waits = 0;
        reset_phase = 3;
    }
    if (reset_wanted && reset_request()) {
        reset_wanted = 0;
        reset_phase = 0;
    } else if (reset_phase == 1 && now >= reset_again_ns) {
        if (reset_request()) reset_phase = 2;
        else reset_phase = 3;
    }
}

// The Button prompts setting while the live folder is in use: live and auto follow the device, any other pick keeps
// that style (a Steam Deck or Xbox pad's own names under xbox). Read again whenever the settings change.
static unsigned pick_seen;
static int env_forced;
static void apply_pick(void) {
    if (env_forced) return;
    unsigned ver = cfg_version();
    if (ver == pick_seen) return;
    pick_seen = ver;
    int pick = input_prompts_pick(cfg_get("TOTK_PROMPTS"), cfg_value("TOTK_PAD_LAYOUT"));
    if (pick == PROMPTS_XBOX) input_prompts_force_style(PROMPTS_XBOX, PAD_FAMILY_XBOX);
    else if (pick == PROMPTS_PLAYSTATION) input_prompts_force_style(PROMPTS_PLAYSTATION, PAD_FAMILY_PLAYSTATION);
    else if (pick == PROMPTS_PC || pick == PROMPTS_NINTENDO) input_prompts_force_style(pick, -1);
    else input_prompts_force_style(-1, -1);
}

void prompts_live_loaded(const char *dir) {
    if (rt_game_version != 143 && rt_game_version != 121) return;
    static const char *const stubs[] = {
        "_ZN2nn6fontll18ScalableFontEngine15AcquireGlyphmapEjt",
        "_ZN2nn6fontll18ScalableFontEngine10GetAdvanceEPsS2_PiS3_jt",
        "_ZN2nn6fontll18ScalableFontEngine15CheckGlyphExistEj",
    };
    for (int i = 0; i < 3; i++) {
        if (!ldr_plt_stub("main", stubs[i])) {
            rt_log("prompts: live off: main does not import %s", stubs[i]);
            return;
        }
    }
    // The button guide's images of the same drawings; their file also says how many variant blocks the font has
    int have = prompts_hud_load(dir, rt_game_version == 143 ? 108 : 72);
    if (have >= PL_VAR_COUNT) __atomic_store_n(&pl_variants, PL_VAR_COUNT, __ATOMIC_RELAXED);
    else rt_log("prompts: live: the folder has no Steam Deck or Steam Controller glyphs (run the setup again); "
                "those controllers show the Xbox prompts");
    const char *force = cfg_get("TOTK_PROMPTS_LIVE_FORCE");
    if (!(force && *force)) pick_seen = cfg_version() - 1;   // the first poll applies the settings' pick
    if (force && *force) {
        int deck = !strcasecmp(force, "deck") || !strcasecmp(force, "steamdeck");
        int steam = !strcasecmp(force, "steam") || !strcasecmp(force, "steamcontroller");
        int s = !strcasecmp(force, "pc") ? PROMPTS_PC
                : !strcasecmp(force, "xbox") || deck || steam ? PROMPTS_XBOX
                : !strcasecmp(force, "playstation") || !strcasecmp(force, "ps") ? PROMPTS_PLAYSTATION
                : !strcasecmp(force, "nintendo") ? PROMPTS_NINTENDO : -1;
        int f = deck ? PAD_FAMILY_DECK : steam ? PAD_FAMILY_STEAM : s == PROMPTS_XBOX ? PAD_FAMILY_XBOX : -1;
        if (s >= 0) input_prompts_force_style(s, f), env_forced = 1;
    }
    int style = input_prompts_active_style();
    int layout = input_prompts_pad_layout();
    int v = prompts_live_variant_usable(prompts_live_variant_for(style, layout, input_prompts_pad_family()));
    __atomic_store_n(&pl_packed, pl_pack(v, style, layout), __ATOMIC_RELEASE);
    seen_gen = input_prompts_generation();
    __atomic_store_n(&pl_active, 1, __ATOMIC_RELEASE);
    prompts_diamond_start();
    prompts_diamond_want(v);
    reset_wanted = 1;
    rt_log("prompts: live active (initial style %d, layout %d, variant %d)", style, layout, v);
}

void prompts_live_poll(void) {
    if (!prompts_live_active()) return;
    plat_mutex_lock(&pl_lock);
    apply_pick();
    uint32_t gen = input_prompts_generation();
    if (gen != seen_gen) {
        seen_gen = gen;
        int style = input_prompts_active_style();
        int layout = input_prompts_pad_layout();
        int v = prompts_live_variant_usable(prompts_live_variant_for(style, layout, input_prompts_pad_family()));
        __atomic_store_n(&acq_straddled, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&pl_packed, pl_pack(v, style, layout), __ATOMIC_SEQ_CST);
        switched_ns = plat_now_ns();
        if (__atomic_load_n(&acq_in_flight, __ATOMIC_SEQ_CST) > 0)
            __atomic_store_n(&acq_straddled, 1, __ATOMIC_RELEASE);
        prompts_diamond_want(v);
        if (!reset_request()) reset_wanted = 1;
        else { reset_wanted = 0; reset_phase = 0; }
        rt_log("prompts: live switched (style %d, layout %d, variant %d, gen %#x)", style, layout, v, gen);
    }
    reset_tick();
    plat_mutex_unlock(&pl_lock);
}
