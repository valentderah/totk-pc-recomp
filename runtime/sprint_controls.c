// Optional 1.4.3 gameplay controls. Classify L3 at the pad, but change only the
// in-game Dash and Crouch actions: the native Cancel button never changes.
#include "cfg.h"
#include "dispatch.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "platform/platform.h"
#include "stick_sprint.h"
#include "ui/menu.h"
#if __has_include("patches.h")
#include "patches.h"
#endif
#include <math.h>

static PlatMutex lock = PLAT_MUTEX_INIT;
static StickSprint state;
static int enabled;

void sprint_controls_refresh(void) {
    if (rt_game_version != 143) return;
    int use = cfg_bool("TOTK_STICK_SPRINT");
    plat_mutex_lock(&lock);
    if (enabled != use) {
        memset(&state, 0, sizeof state);
        __atomic_store_n(&enabled, use, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&lock);
    rt_patch_switch(rt_patch_set("sticksprint"), use);
}

static int interface_open(void) {
    char name[64];
    uint64_t focus;
    return menu_is_open() || menu_ui_focus(name, sizeof name, &focus) ||
           menu_ui_open("AppMenuBG_00") || menu_ui_open("LoadingFade_00") ||
           menu_ui_open("EventFade_00") || menu_ui_open("MessageDialog_00");
}

void sprint_controls_sample(uint64_t buttons, int32_t lx, int32_t ly, int gameplay) {
    if (!__atomic_load_n(&enabled, __ATOMIC_ACQUIRE)) return;
    const uint64_t selectors = (1u << B_PLUS) | (1u << B_MINUS) | (1u << B_L) |
        (1u << B_LEFT) | (1u << B_UP) | (1u << B_RIGHT) | (1u << B_DOWN);
    int allowed = gameplay && !(buttons & selectors) && !interface_open();
    float x = lx / 32767.0f, y = ly / 32767.0f;
    plat_mutex_lock(&lock);
    if (enabled) stick_sprint_sample(&state, !!(buttons & (1u << B_B)), !!(buttons & (1u << B_STICK_L)),
                                    sqrtf(x*x + y*y), allowed, plat_now_ns());
    plat_mutex_unlock(&lock);
}

#ifdef RT_PATCH_PAGE
static uint64_t pointer_at(uint64_t base, unsigned offset) {
    uint64_t p = 0;
    if (base && mem_guest_readable(base + offset, sizeof p))
        memcpy(&p, (const void *)(uintptr_t)(base + offset), sizeof p);
    return p;
}

void f_7003adfd00(Cpu *c) {
    // At the two virtual-key stores in PlayerVirtualKey, x19 is the action node,
    // x8 carries pressed keys and x21 held keys. Sample the semantic stick magnitude.
    uint64_t actor = pointer_at(pointer_at(pointer_at(c->x[19], 8), 8), 0x1f8);
    uint64_t component = pointer_at(pointer_at(actor, 0x228), 0x3a8);
    uint64_t mag = pointer_at(component, 0x98);
    float stick = 0;
    if (!mag || !mem_guest_readable(mag, sizeof stick)) return;
    memcpy(&stick, (const void *)(uintptr_t)mag, sizeof stick);
    int allowed = !interface_open();
    plat_mutex_lock(&lock);
    if (enabled) stick_sprint_apply(&state, &c->x[8], &c->x[21], stick, allowed, plat_now_ns());
    plat_mutex_unlock(&lock);
}
__attribute__((constructor)) static void register_stick_sprint(void) {
    if (rt_game_version == 143) rt_register_host(RT_PATCH_PAGE + 0xd00, f_7003adfd00);
}
#endif
