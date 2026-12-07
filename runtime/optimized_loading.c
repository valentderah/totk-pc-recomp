// 1.4.3 loading-screen pacing. Resource, collision and navigation readiness stay native.
#include "host.h"
#include "input.h"
#include "optimized_loading.h"
#include "platform/platform.h"
#if __has_include("patches.h")
#include "patches.h"
#endif
#ifdef RT_PATCH_PAGE
enum { IDLE, WORKING, CLOSING };
static int state, loading_set = -1;
int optimized_loading_working(void) {
    return __atomic_load_n(&state, __ATOMIC_ACQUIRE) == WORKING;
}

// Called by the overlay render thread, including when its settings window is closed.
int optimized_loading_screen(void) {
    static uint64_t next, started;
    static int played;
    if (!rt_patch_enabled(loading_set)) return 0;
    uint64_t now = plat_now_ns();
    int before = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
    if (now < next) return before != IDLE;
    next = now + (before ? 8000000 : 50000000);
    if (!played) {
        played = menu_ui_open("PlayerStatus_00");
        if (!played) return 0;
    }
    int visible = menu_ui_open("LoadingFade_00");
    if (visible && !before) {
        started = now;
        __atomic_store_n(&state, WORKING, __ATOMIC_RELEASE);
    } else if (!visible && before) {
        __atomic_store_n(&state, IDLE, __ATOMIC_RELEASE);
        rt_log("optimized loading: zone transition %.3f s", (now - started) / 1e9);
    }
    return visible;
}

void f_7003adfcc0(Cpu *c) {
    (void)c;
    int expected = WORKING;
    __atomic_compare_exchange_n(&state, &expected, CLOSING, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

void f_7003adfcd0(Cpu *c) {
    // All five outro tracks must finish. The animator rejects rates above a nonempty track's length.
    uint64_t screen = c->x[19];
    unsigned limit = 16;
    float rate = 1.f;
    if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) && mem_guest_readable(screen, 0x208)) {
        for (unsigned i = 0; i < 5; ++i) {
            uint64_t track, descriptor;
            uint16_t frames;
            memcpy(&track, (const void *)(uintptr_t)(screen + 0x1c0 + 16*i), 8);
            if (!mem_guest_readable(track, 0x20)) { limit = 1; break; }
            memcpy(&descriptor, (const void *)(uintptr_t)(track + 0x18), 8);
            if (!mem_guest_readable(descriptor, 10)) { limit = 1; break; }
            memcpy(&frames, (const void *)(uintptr_t)(descriptor + 8), 2);
            if (frames && frames < limit) limit = frames;
        }
        rate = (float)limit;
    }
    uint32_t bits;
    memcpy(&bits, &rate, sizeof bits);
    c->v[8] = bits;
}

void f_7003adfce0(Cpu *c) {
    c->x[16] = optimized_loading_working() ? 127 : 31; // native per-update actor budget, minus one
}

__attribute__((constructor)) static void register_loading(void) {
    if (rt_game_version != 143) return;
    loading_set = rt_patch_set("optimizedloading");
    rt_register_host(RT_PATCH_PAGE + 0xcc0, f_7003adfcc0);
    rt_register_host(RT_PATCH_PAGE + 0xcd0, f_7003adfcd0);
    rt_register_host(RT_PATCH_PAGE + 0xce0, f_7003adfce0);
}
#else
int optimized_loading_working(void) { return 0; }
int optimized_loading_screen(void) { return 0; }
#endif
