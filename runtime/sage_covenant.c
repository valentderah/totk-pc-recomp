// While the sage picker is open the game keeps its own wheel and pause state. B closes it without opening Map.
// One guest pad reader at a time owns input and guest calls. The overlay only reads the display state.
#include <stdint.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "layout.h"
#include "platform/platform.h"
#include "sage_covenant.h"
#include "sage_cast.h"
#include "sage_fire.h"
#include "sage_prompt.h"

#define DPAD_BITS (1ull << B_LEFT | 1ull << B_UP | 1ull << B_RIGHT | 1ull << B_DOWN)
#define GAME_CLOSE_MS 500

enum { M_IDLE, M_SAGE, M_CLOSING };

static int g_badge;
static int g_show_prompt = 1;
static int g_mode;
static uint64_t g_previous;
static uint64_t g_wait_release;
static int g_cast_dir;   // Dispatched only after the native wheel closes. B leaves it at SAGE_DIR_NONE.
static uint64_t g_cast_at;
static uint64_t g_closing_ms;

static int32_t g_ui_active;
static int32_t g_ui_dir;
static uint64_t g_ui_opened_ns;

int sage_covenant_badge_visible(void) { return __atomic_load_n(&g_badge, __ATOMIC_RELAXED); }

static int dir_from_buttons(uint64_t b) {
    if (b & (1ull << B_UP)) return SAGE_DIR_UP;
    if (b & (1ull << B_RIGHT)) return SAGE_DIR_RIGHT;
    if (b & (1ull << B_DOWN)) return SAGE_DIR_DOWN;
    if (b & (1ull << B_LEFT)) return SAGE_DIR_LEFT;
    return SAGE_DIR_NONE;
}

static void set_picker_open(int open) {
    g_mode = open ? M_SAGE : M_IDLE;
    __atomic_store_n(&g_ui_opened_ns, open ? plat_now_ns() : 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_ui_dir, SAGE_DIR_NONE, __ATOMIC_RELAXED);
    __atomic_store_n(&g_ui_active, open, __ATOMIC_RELEASE);
}

int sage_covenant_ui_active(void) { return __atomic_load_n(&g_ui_active, __ATOMIC_ACQUIRE); }
int sage_covenant_ui_dir(void) { return __atomic_load_n(&g_ui_dir, __ATOMIC_RELAXED); }

float sage_covenant_ui_seconds(void) {
    uint64_t opened = __atomic_load_n(&g_ui_opened_ns, __ATOMIC_RELAXED);
    return opened ? (float)((plat_now_ns() - opened) / 1e9) : 0.0f;
}

// GameDataMgr (1.4.3) stores the Bool records and an open-addressed hash-to-index map.
// Resolve it from the current manager so loading a save never reuses old record addresses.
static const uint32_t kBaseHash[SAGE_COUNT] = {0x3D8E285Bu, 0x9A01509Du, 0x0695F2C9u, 0xE39184A3u};
static const uint32_t kPlusHash[SAGE_COUNT] = {0x82507BBDu, 0x83F90D87u, 0x20C68248u, 0x01F5D8AEu};
static const uint32_t kSummonHash[SAGE_COUNT] = {0x90FC8BE3u, 0x4B598322u, 0xC4CE50B4u, 0x0993DEF3u};

static int game_flag(uint64_t table, uint32_t count, uint64_t map, uint32_t capacity, uint32_t hash) {
    uint32_t index = hash % capacity;
    for (uint32_t n = 0; n < capacity; n++) {
        uint64_t entry = map + 8ull * index;
        if (LD32(entry) == hash) {
            uint32_t record = LD32(entry + 4);
            if (record >= count) return 0;
            uint64_t address = table + 0x18ull * record;
            return LD64(address) == MOD_MAIN_BASE + 0x39418e8 && LD8(address + 0x16);
        }
        index = (index + 1) % capacity;
    }
    return 0;
}

void sage_covenant_slots(SageSlotState out[SAGE_COUNT]) {
    memset(out, 0, sizeof(*out) * SAGE_COUNT);
    if (rt_game_version != 143) return;
    uint64_t mgr = LD64(MOD_MAIN_BASE + 0x3ad66b0);
    if (!mgr || !mem_guest_readable(mgr, 0x30)) return;
    uint64_t table = LD64(mgr + 0x18), map = LD64(mgr + 0x20);
    uint32_t count = LD32(mgr + 0x10), capacity = LD32(mgr + 0x2c);
    if (!count || count > 65536 || capacity != count * 2 || !mem_guest_readable(table, count * 0x18ull) ||
        !mem_guest_readable(map, capacity * 8ull)) return;
    for (int i = 0; i < SAGE_COUNT; i++) {
        out[i].unlocked = game_flag(table, count, map, capacity, kBaseHash[i]) ||
                          game_flag(table, count, map, capacity, kPlusHash[i]);
        out[i].summoned = out[i].unlocked && game_flag(table, count, map, capacity, kSummonHash[i]);
    }
    sage_cast_status(out);
}

// ---- the map-wedge interception
static void wheel_input(uint64_t *buttons) {
    static unsigned seen = UINT32_MAX;
    static int enabled;
    unsigned version = cfg_version();
    if (version != seen) {
        int was_enabled = enabled, old_prompt = g_show_prompt;
        enabled = rt_game_version == 143 && cfg_bool("TOTK_SAGE_COVENANT");
        // Keep a way to use abilities even when an old profile has both settings off.
        g_show_prompt = !enabled || cfg_bool("TOTK_SAGE_PROMPT");
        if (enabled != was_enabled || g_show_prompt != old_prompt)
            rt_log("sage: wheel %s, nearby prompts %s", enabled ? "on" : "off", g_show_prompt ? "on" : "off");
        seen = version;
        if (was_enabled && !enabled) {
            if (g_mode != M_IDLE) rt_log("sage: off, closing the sage screen");
            set_picker_open(0);
            g_cast_dir = SAGE_DIR_NONE;
            g_wait_release = g_previous = 0;
            __atomic_store_n(&g_badge, 0, __ATOMIC_RELAXED);
        }
    }
    sage_fire_input(buttons, enabled);
    if (!enabled) return;

    uint64_t raw = *buttons, previous = g_previous;
    g_previous = raw;
    g_wait_release &= raw;
    int cursor = -1, id = 0;
    int held = !!(raw & (1ull << B_L));
    int was_held = !!(previous & (1ull << B_L));
    if (!held && !was_held && g_mode == M_IDLE) {
        *buttons &= ~g_wait_release;
        return;
    }
    int wheel = menu_ui_wheel(&cursor, &id);
    __atomic_store_n(&g_badge, wheel && held && g_mode == M_IDLE ? 1 + (id == 1) : 0, __ATOMIC_RELAXED);

    if (g_mode == M_IDLE) {
        // Take back the L release on Map and keep the native wheel open behind the picker.
        if (was_held && !held && wheel && id == 1) {
            g_cast_dir = SAGE_DIR_NONE;
            g_wait_release = 0;
            set_picker_open(1);
            rt_log("sage: Map wedge selected, opening the sage screen (cursor %d)", cursor);
        }
    } else if (!wheel) {
        if (g_mode == M_CLOSING) {
            // Let the close animation release the player. Hide held keys until release.
            g_cast_at = plat_now_ms() + 80;
            g_wait_release = raw & (DPAD_BITS | (1ull << B_B) | (1ull << B_L));
        }
        set_picker_open(0);
    } else if (g_mode == M_CLOSING) {
        if (plat_now_ms() - g_closing_ms > GAME_CLOSE_MS) {
            rt_log("sage: the native wheel did not close, resetting");
            g_cast_dir = SAGE_DIR_NONE;
            set_picker_open(0);
        } else {
            *buttons |= 1ull << B_B;   // Cancel instead of releasing onto Map.
        }
    } else {
        int cancel = !!(raw & (1ull << B_B));
        int dir = cancel ? SAGE_DIR_NONE : dir_from_buttons(raw & ~previous);
        if (!(raw & DPAD_BITS) || dir) __atomic_store_n(&g_ui_dir, dir, __ATOMIC_RELAXED);
        if (dir) {
            SageSlotState slots[SAGE_COUNT];
            sage_covenant_slots(slots);
            SageSlotState *slot = &slots[dir - 1];
            if (!slot->ready) {
                rt_log("sage: direction %d unavailable, summoned=%d cooldown=%.2f", dir, slot->summoned, slot->cooldown);
                return;
            }
            static const char *const names[] = {"", "up", "right", "down", "left"};
            rt_log("sage: cast direction %s", names[dir]);
        }
        if (cancel || dir) {
            if (cancel) rt_log("sage: B, leaving the sage screen");
            g_cast_dir = dir;
            g_mode = M_CLOSING;
            g_closing_ms = plat_now_ms();
        }
    }
    *buttons &= ~g_wait_release;
}

void sage_covenant_poll(void *cpu, int64_t sample, uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    // Several guest threads read the pad. A guest call can itself poll or wait for another reader,
    // so release the lock before calling into the game. Overlapping and late samples apply only the
    // wheel's input overrides to their own pad state, without advancing edges or dispatching twice.
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static int64_t newest;
    static int busy;
    static uint64_t suppress, force;
    plat_mutex_lock(&lock);
    int advance = !busy && sample > newest;
    if (sample > newest) newest = sample;
    if (advance) {
        busy = 1;
        uint64_t raw = *buttons;
        wheel_input(buttons);
        suppress = raw & ~*buttons;
        force = *buttons & ~raw;
        // Hold Map's L until an advancing poll can handle the release.
        if (sage_covenant_badge_visible() == 2) force |= 1ull << B_L;
    } else {
        *buttons = (*buttons & ~suppress) | force;
    }
    if (g_mode != M_IDLE) {
        *buttons |= 1ull << B_L;
        *buttons &= ~(1ull << B_R | DPAD_BITS);
        *lx = *ly = *rx = *ry = 0;
    }
    plat_mutex_unlock(&lock);
    if (!advance) return;

    sage_prompt_update(g_show_prompt);
    sage_fire_poll(cpu);
    sage_cast_poll();
    if (g_mode == M_IDLE && g_cast_dir && plat_now_ms() >= g_cast_at) {
        int dir = g_cast_dir;
        g_cast_dir = 0;
        if (plat_now_ms() - g_cast_at < GAME_CLOSE_MS) sage_cast(cpu, dir);
    }
    plat_mutex_lock(&lock);
    busy = 0;
    plat_mutex_unlock(&lock);
}
