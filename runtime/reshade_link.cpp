// The link to ReShade for reshade_depth (vk_reshade.c). ReShade (https://reshade.me, its add-on API headers in
// third_party/reshade, BSD-3-Clause or MIT) runs in the game's process as a Vulkan layer and picks the depth buffer its
// effects read by counting draws per depth buffer; TotK draws into several (the G-buffer's, shadow maps, the 3D models of
// its menus), so the pick changes from frame to frame and depth effects flicker (#1374, #1659). With reshade_depth on,
// totk.exe registers itself as a ReShade add-on and binds one depth of its own, made from the G-buffer every frame, to
// the DEPTH semantic before each run of the effects (ReShade's reshade_begin_effects event).
//
// Windows only (the headers find ReShade among the process's modules). Registration needs a ReShade build that loads
// add-ons (the one "with full add-on support"); without it, or without ReShade, nothing happens beyond one log line.
#include <stdint.h>

extern "C" {
#include "host.h"
}

#ifdef _WIN32
#include <windows.h>

#include <atomic>

#pragma clang diagnostic push   // the vendored headers, unmodified: MSVC attributes, brace style
#pragma clang diagnostic ignored "-Wunknown-attributes"
#pragma clang diagnostic ignored "-Wmissing-braces"
#include "third_party/reshade/reshade.hpp"
#pragma clang diagnostic pop

static std::atomic<uint64_t> g_view{0};   // the depth's VkImageView, once the first one is written
static std::atomic<int> g_state{0};       // 0 not tried, 1 registered, -1 no ReShade or it refused

static void on_begin_effects(reshade::api::effect_runtime *runtime, reshade::api::command_list *, reshade::api::resource_view,
                             reshade::api::resource_view) {
    uint64_t v = g_view.load(std::memory_order_acquire);
    if (v) runtime->update_texture_bindings("DEPTH", reshade::api::resource_view{v}, reshade::api::resource_view{v});
}

// 1 when ReShade takes the depth; tried once.
extern "C" int reshade_link_start(void) {
    int s = g_state.load(std::memory_order_acquire);
    if (s) return s > 0;
    HMODULE self = GetModuleHandleW(nullptr);
    if (!reshade::register_addon(self)) {
        g_state.store(-1, std::memory_order_release);
        rt_log("reshade_depth: no ReShade with add-on support in the process, nothing to give the depth to");
        return 0;
    }
    reshade::register_event<reshade::addon_event::reshade_begin_effects>(on_begin_effects);
    g_state.store(1, std::memory_order_release);
    rt_log("reshade_depth: registered as a ReShade add-on; its effects read the game's own depth (turn off ReShade's "
           "Generic Depth add-on)");
    return 1;
}

extern "C" void reshade_link_depth(uint64_t view) { g_view.store(view, std::memory_order_release); }

// Before the depth's image goes away (vk_reshade_release): ReShade stops binding it.
extern "C" void reshade_link_stop(void) {
    g_view.store(0, std::memory_order_release);
    if (g_state.load(std::memory_order_acquire) > 0) {
        reshade::unregister_event<reshade::addon_event::reshade_begin_effects>(on_begin_effects);
        reshade::unregister_addon(GetModuleHandleW(nullptr));
        g_state.store(0, std::memory_order_release);
    }
}
#else
extern "C" int reshade_link_start(void) {
    static int logged;
    if (!logged) logged = 1, rt_log("reshade_depth: Windows only, off");
    return 0;
}
extern "C" void reshade_link_depth(uint64_t view) { (void)view; }
extern "C" void reshade_link_stop(void) {}
#endif
