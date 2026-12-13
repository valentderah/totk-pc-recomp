// The link to ReShade for reshade_depth (vk_reshade.c). ReShade (https://reshade.me; the part of its add-on API used
// here is declared in reshade_api_min.h) runs in the game's process as a Vulkan layer and picks the depth buffer its
// effects read by counting draws per depth buffer; TotK draws into several (the G-buffer's, shadow maps, the 3D models
// of its menus), so the pick changes from frame to frame and depth effects flicker (#1374, #1659). With reshade_depth
// on, totk.exe registers itself as a ReShade add-on and binds one depth of its own, made from the G-buffer every frame,
// to the DEPTH semantic before each run of the effects (ReShade's reshade_begin_effects event).
//
// Windows only (ReShade is found among the process's modules). Registration needs a ReShade build that loads add-ons
// (the one "with full add-on support"); without it, or without ReShade, nothing happens beyond one log line.
#include <stdint.h>

extern "C" {
#include "host.h"
}

#ifdef _WIN32
#include <windows.h>

#include <atomic>

#include "reshade_api_min.h"

static std::atomic<uint64_t> g_view{0};    // the depth's VkImageView to bind; 0 until vk_reshade.c hands one over
static std::atomic<uint64_t> g_bound{0};   // the view the last run of the effects was given (reshade_link_bound)
static std::atomic<int> g_state{0};        // 0 not tried, 1 registered, -1 no ReShade or it refused
static reshade_event_fn g_unregister_event;
static reshade_unregister_addon_fn g_unregister_addon;

// ReShade's thread, before its effects render: they read our depth from here on.
static void on_begin_effects(void *runtime, void *, reshade_resource_view, reshade_resource_view) {
    uint64_t v = g_view.load(std::memory_order_acquire);
    if (v) reshade_update_texture_bindings(runtime, "DEPTH", reshade_resource_view{v}, reshade_resource_view{v});
    g_bound.store(v, std::memory_order_release);
}

// 1 when ReShade takes the depth; tried once (reshade.hpp register_addon and register_event).
extern "C" int reshade_link_start(void) {
    int s = g_state.load(std::memory_order_acquire);
    if (s) return s > 0;
    HMODULE m = reshade_module();
    auto reg = m ? (reshade_register_addon_fn)(void *)GetProcAddress(m, "ReShadeRegisterAddon") : nullptr;
    auto reg_event = m ? (reshade_event_fn)(void *)GetProcAddress(m, "ReShadeRegisterEvent") : nullptr;
    g_unregister_addon = m ? (reshade_unregister_addon_fn)(void *)GetProcAddress(m, "ReShadeUnregisterAddon") : nullptr;
    g_unregister_event = m ? (reshade_event_fn)(void *)GetProcAddress(m, "ReShadeUnregisterEvent") : nullptr;
    if (!reg || !reg_event || !g_unregister_addon || !g_unregister_event ||
        !reg(GetModuleHandleW(nullptr), RESHADE_API_VERSION)) {
        g_state.store(-1, std::memory_order_release);
        rt_log("reshade_depth: off: no ReShade with add-on support in the process, nothing to give the depth to");
        return 0;
    }
    reg_event(RESHADE_EVENT_BEGIN_EFFECTS, (void *)on_begin_effects);
    g_state.store(1, std::memory_order_release);
    rt_log("reshade_depth: registered as a ReShade add-on; its effects read the game's own depth (turn off ReShade's "
           "Generic Depth add-on)");
    return 1;
}

extern "C" void reshade_link_depth(uint64_t view) { g_view.store(view, std::memory_order_release); }

// The view the effects were last given: once it is a new one, the effects no longer read the one before.
extern "C" uint64_t reshade_link_bound(void) { return g_bound.load(std::memory_order_acquire); }

// Before the depth's images go away (vk_reshade_release): ReShade stops binding them.
extern "C" void reshade_link_stop(void) {
    g_view.store(0, std::memory_order_release);
    if (g_state.load(std::memory_order_acquire) > 0) {
        g_unregister_event(RESHADE_EVENT_BEGIN_EFFECTS, (void *)on_begin_effects);
        g_unregister_addon(GetModuleHandleW(nullptr));
        g_bound.store(0, std::memory_order_release);
        g_state.store(0, std::memory_order_release);
    }
}
#else
extern "C" int reshade_link_start(void) {
    static int logged;
    if (!logged) logged = 1, rt_log("reshade_depth: off: Windows only");
    return 0;
}
extern "C" void reshade_link_depth(uint64_t view) { (void)view; }
extern "C" uint64_t reshade_link_bound(void) { return 0; }
extern "C" void reshade_link_stop(void) {}
#endif
