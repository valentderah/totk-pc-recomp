// Advanced tab: High Frame Rate Fixes (moved from Mods), Scheduling, Shaders, Textures & Memory,
// Render Fixes, Vulkan, Diagnostics, and Reset All Settings.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#include "ui/menu_tabs.h"
#include "ui/option_rows.h"

extern "C" {
#include "bug_report.h"
#include "cfg.h"
#include "platform/platform.h"
#include "sysinfo.h"
#include "ui_text.h"
int vk_exec_replay_workers(void);
}

static const char *const kAdvancedKeys[] = {
    "REALTIME", "CLOTH_REALTIME", "HIGHFPS_FIX", "CLIMB_FIX", "AIM_YAW_FIX",
    "ASYNC_PREEMPT", "HOST_CHECKPOINT", "SYNC_AHEAD", "REPLAY_ASYNC", "REPLAY_WORKERS", "TIMER_1MS",
    "PCORE", "AUDIO_PREFILL_MS", "PAD_BACKGROUND",
    "PIPE_WAIT", "PIPE_SKIP", "LIB_PREBUILD", "LIB_PREBUILD_THREADS", "PIPE_PREBUILD", "PREWARM_XLATE", "GPL", "PIPE_FAST_ONLY",
    "ASTC", "MEMORY", "TEX_ALIAS", "TEX_VRAM_PRESSURE", "ASTC_BC", "TEX_HEAP_EXTRA_MB",
    "MODS_REBUILD", "MODS_WITHOUT_CODE", "RESTBL_CACHE",
    "LOD_GUARD", "FIX_C0", "FIX_ZERO", "BIND_SKIP", "SHADER_MEMO", "PIPE_MEMO", "TEX_MEMO",
    "DESC_TEMPLATE", "PUSH_SKIP", "SPLIT_DRAWS",
    "VK_VALIDATION", "VK_DYN_VERTEX", "VK_DYN_A2C", "VK_SUBGROUP_PIN",
#ifdef _WIN32
    "RESHADE_DEPTH",
#endif
    "TRACE", "FLIGHT", "FLIGHT_SPIKE_MS", "PASS_CRUMBS", "CONSOLE", "ADDR_REPORT", "INPUT_RECORD",
};

int tab_advanced_keys(const char *const **out) {
    *out = kAdvancedKeys;
    return (int)(sizeof kAdvancedKeys / sizeof *kAdvancedKeys);
}

static void row_threads(const char *key, UiTextId label, UiTextId desc) {
    static const char *const vals[] = {"", "1", "2", "4", "6", "8", "12", "16", "24", "32", "48", "64"};
    enum { N = sizeof vals / sizeof *vals };
    const char *names[N];
    names[0] = menu_text(UI_MENU_AUTO);
    for (int i = 1; i < N; i++) names[i] = vals[i];
    opt_choice_list(key, label, vals, names, N, desc);
}

static void row_replay_workers(void) {
    static const char *const vals[] = {"0", "2", "3", "4", "6", "8", "12", "16"};
    enum { N = sizeof vals / sizeof *vals };
    const char *names[N];
    names[0] = menu_text(UI_MENU_OFF);
    for (int i = 1; i < N; i++) names[i] = vals[i];
    static char now[64];
    char n[16];
    int w = vk_exec_replay_workers();
    snprintf(n, sizeof n, "%d", w);
    if (w >= 0) snprintf(now, sizeof now, menu_text(UI_MENU_REPLAY_WORKERS_NOW), w ? n : menu_text(UI_MENU_OFF));
    opt_choice_list("TOTK_REPLAY_WORKERS", UI_MENU_REPLAY_WORKERS, vals, names, N, UI_MENU_REPLAY_WORKERS_DESC, -1,
                    w >= 0 ? now : nullptr);
}

static void row_set_or_not(const char *key, UiTextId label, UiTextId desc, const char *on_value) {
    const char *vals[] = {"", on_value}, *names[] = {menu_text(UI_MENU_OFF), menu_text(UI_MENU_ON)};
    opt_choice_list(key, label, vals, names, 2, desc, *cfg_value(key) ? 1 : 0);
}

static bool validation_layer_present(void) {
    static int have = -1;
    if (have < 0) {
        uint32_t n = 0;
        vkEnumerateInstanceLayerProperties(&n, nullptr);
        VkLayerProperties *l = (VkLayerProperties *)calloc(n ? n : 1, sizeof *l);
        if (l && vkEnumerateInstanceLayerProperties(&n, l) >= 0)
            for (uint32_t i = 0; i < n && have <= 0; i++) have = !strcmp(l[i].layerName, "VK_LAYER_KHRONOS_validation");
        free(l);
        if (have < 0) have = 0;
    }
    return have != 0;
}

void tab_advanced_rows(float scale) {
    (void)scale;
    static uint64_t copy_until, log_until;
    static int copy_res, log_res;
    opt_text(UI_MENU_ADV_WARNING, true);

    // High Frame Rate Fixes (moved from Mods)
    opt_group(UI_MENU_GROUP_HIGHFPS);
    opt_toggle("TOTK_REALTIME", UI_MENU_REALTIME, UI_MENU_REALTIME_DESC);
    opt_toggle("TOTK_CLOTH_REALTIME", UI_MENU_CLOTH_REALTIME, UI_MENU_CLOTH_REALTIME_DESC);
    opt_toggle("TOTK_HIGHFPS_FIX", UI_MENU_HIGHFPS_FIX, UI_MENU_HIGHFPS_FIX_DESC);
    opt_toggle("TOTK_CLIMB_FIX", UI_MENU_CLIMB_FIX, UI_MENU_CLIMB_FIX_DESC);
    opt_toggle("TOTK_AIM_YAW_FIX", UI_MENU_AIM_YAW_FIX, UI_MENU_AIM_YAW_FIX_DESC);

    opt_group(UI_MENU_GROUP_SCHED);
    static const UiTextId preempt[] = {UI_MENU_PREEMPT_OFF, UI_MENU_PREEMPT_ON, UI_MENU_PREEMPT_INHERIT};
    opt_choice("TOTK_ASYNC_PREEMPT", UI_MENU_ASYNC_PREEMPT, preempt, 3, UI_MENU_ASYNC_PREEMPT_DESC);
    opt_toggle("TOTK_HOST_CHECKPOINT", UI_MENU_HOST_CHECKPOINT, UI_MENU_HOST_CHECKPOINT_DESC);
    opt_toggle("TOTK_SYNC_AHEAD", UI_MENU_SYNC_AHEAD, UI_MENU_SYNC_AHEAD_DESC);
    opt_toggle("TOTK_REPLAY_ASYNC", UI_MENU_REPLAY_ASYNC, UI_MENU_REPLAY_ASYNC_DESC);
    row_replay_workers();
    opt_toggle("TOTK_TIMER_1MS", UI_MENU_TIMER_1MS, UI_MENU_TIMER_1MS_DESC);
    opt_toggle("TOTK_PCORE", UI_MENU_PCORE, UI_MENU_PCORE_DESC);
    opt_slider("TOTK_AUDIO_PREFILL_MS", UI_MENU_AUDIO_PREFILL, 10, 60, UI_MENU_AUDIO_PREFILL_DESC, 5, "%.0f ms");
    static const UiTextId pad_bg[] = {UI_MENU_AUTO, UI_MENU_OFF, UI_MENU_ON};
    opt_choice("TOTK_PAD_BACKGROUND", UI_MENU_PAD_BACKGROUND, pad_bg, 3, UI_MENU_PAD_BACKGROUND_DESC);

    opt_group(UI_MENU_GROUP_SHADERS);
    static const UiTextId wait[] = {UI_MENU_PIPE_WAIT_DEFAULT, UI_MENU_PIPE_WAIT_DRAW};
    opt_choice("TOTK_PIPE_WAIT", UI_MENU_PIPE_WAIT, wait, 2, UI_MENU_PIPE_WAIT_DESC);
    static const UiTextId skip[] = {UI_MENU_PIPE_SKIP_STRICT, UI_MENU_PIPE_SKIP_ANY, UI_MENU_PIPE_SKIP_FULLSCREEN};
    opt_choice("TOTK_PIPE_SKIP", UI_MENU_PIPE_SKIP, skip, 3, UI_MENU_PIPE_SKIP_DESC);
    opt_toggle("TOTK_LIB_PREBUILD", UI_MENU_LIB_PREBUILD, UI_MENU_LIB_PREBUILD_DESC);
    row_threads("TOTK_LIB_PREBUILD_THREADS", UI_MENU_LIB_PREBUILD_THREADS, UI_MENU_LIB_PREBUILD_THREADS_DESC);
    opt_toggle("TOTK_PIPE_PREBUILD", UI_MENU_PIPE_PREBUILD, UI_MENU_PIPE_PREBUILD_DESC);
    row_threads("TOTK_PREWARM_XLATE", UI_MENU_PREWARM_XLATE, UI_MENU_PREWARM_XLATE_DESC);
    opt_toggle("TOTK_GPL", UI_MENU_GPL, UI_MENU_GPL_DESC);
    opt_toggle("TOTK_PIPE_FAST_ONLY", UI_MENU_PIPE_FAST_ONLY, UI_MENU_PIPE_FAST_ONLY_DESC);

    opt_group(UI_MENU_GROUP_TEXMEM);
    static const UiTextId astc[] = {UI_MENU_ASTC_AUTO, UI_MENU_ASTC_GPU, UI_MENU_ASTC_NATIVE, UI_MENU_ASTC_CPU};
    opt_choice("TOTK_ASTC", UI_MENU_ASTC, astc, 4, UI_MENU_ASTC_DESC);
    static const UiTextId mem[] = {UI_MENU_MEMORY_AUTO, UI_MENU_MEMORY_IMPORT, UI_MENU_MEMORY_MIRROR,
                                   UI_MENU_MEMORY_VERIFY};
    opt_choice("TOTK_MEMORY", UI_MENU_MEMORY, mem, 4, UI_MENU_MEMORY_DESC);
    opt_toggle("TOTK_TEX_ALIAS", UI_MENU_TEX_ALIAS, UI_MENU_TEX_ALIAS_DESC);
    opt_slider("TOTK_TEX_VRAM_PRESSURE", UI_MENU_TEX_VRAM_PRESSURE, 0, 100, UI_MENU_TEX_VRAM_PRESSURE_DESC, 1, "%.0f%%");
    static const UiTextId astc_bc[] = {UI_MENU_AUTO, UI_MENU_OFF, UI_MENU_ON};
    opt_choice("TOTK_ASTC_BC", UI_MENU_ASTC_BC, astc_bc, 3, UI_MENU_ASTC_BC_DESC);
    static const char *const heap_vals[] = {"0", "64", "128", "256", "512"};
    const char *heap_names[] = {menu_text(UI_MENU_AUTO), "64 MiB", "128 MiB", "256 MiB", "512 MiB"};
    opt_choice_list("TOTK_TEX_HEAP_EXTRA_MB", UI_MENU_TEX_HEAP_EXTRA, heap_vals, heap_names, 5,
                    UI_MENU_TEX_HEAP_EXTRA_DESC);

    opt_group(UI_MENU_GROUP_MODS_ADV);
    static const UiTextId mod_rebuild[] = {UI_MENU_AUTO, UI_MENU_OFF};
    opt_choice("TOTK_MODS_REBUILD", UI_MENU_MODS_REBUILD, mod_rebuild, 2, UI_MENU_MODS_REBUILD_DESC);
    opt_toggle("TOTK_MODS_WITHOUT_CODE", UI_MENU_MODS_WITHOUT_CODE_GLOBAL, UI_MENU_MODS_WITHOUT_CODE_GLOBAL_DESC);
    opt_toggle("TOTK_RESTBL_CACHE", UI_MENU_RESTBL_CACHE, UI_MENU_RESTBL_CACHE_DESC);

    opt_group(UI_MENU_GROUP_FIXES);
    opt_toggle("TOTK_LOD_GUARD", UI_MENU_LOD_GUARD, UI_MENU_LOD_GUARD_DESC);
    opt_toggle("TOTK_FIX_C0", UI_MENU_FIX_C0, UI_MENU_FIX_C0_DESC);
    opt_toggle("TOTK_FIX_ZERO", UI_MENU_FIX_ZERO, UI_MENU_FIX_ZERO_DESC);
    opt_toggle("TOTK_BIND_SKIP", UI_MENU_BIND_SKIP, UI_MENU_BIND_SKIP_DESC);
    opt_toggle("TOTK_SHADER_MEMO", UI_MENU_SHADER_MEMO, UI_MENU_SHADER_MEMO_DESC);
    opt_toggle("TOTK_PIPE_MEMO", UI_MENU_PIPE_MEMO, UI_MENU_PIPE_MEMO_DESC);
    opt_toggle("TOTK_TEX_MEMO", UI_MENU_TEX_MEMO, UI_MENU_TEX_MEMO_DESC);
    opt_toggle("TOTK_DESC_TEMPLATE", UI_MENU_DESC_TEMPLATE, UI_MENU_DESC_TEMPLATE_DESC);
    opt_toggle("TOTK_PUSH_SKIP", UI_MENU_PUSH_SKIP, UI_MENU_PUSH_SKIP_DESC);
    opt_slider("TOTK_SPLIT_DRAWS", UI_MENU_SPLIT_DRAWS, 0, 1000, UI_MENU_SPLIT_DRAWS_DESC, 8, "%.0f");

    opt_group(UI_MENU_GROUP_VULKAN);
    if (!validation_layer_present() && !cfg_bool("TOTK_VK_VALIDATION")) opt_disable_next(UI_MENU_VK_VALIDATION_MISSING);
    opt_toggle("TOTK_VK_VALIDATION", UI_MENU_VK_VALIDATION, UI_MENU_VK_VALIDATION_DESC);
    static const UiTextId dyn[] = {UI_MENU_AUTO, UI_MENU_OFF, UI_MENU_ON};
    opt_choice("TOTK_VK_DYN_VERTEX", UI_MENU_VK_DYN_VERTEX, dyn, 3, UI_MENU_VK_DYN_VERTEX_DESC);
    opt_choice("TOTK_VK_DYN_A2C", UI_MENU_VK_DYN_A2C, dyn, 3, UI_MENU_VK_DYN_A2C_DESC);
    opt_toggle("TOTK_VK_SUBGROUP_PIN", UI_MENU_VK_SUBGROUP_PIN, UI_MENU_VK_SUBGROUP_PIN_DESC);
#ifdef _WIN32
    opt_toggle("TOTK_RESHADE_DEPTH", UI_MENU_RESHADE_DEPTH, UI_MENU_RESHADE_DEPTH_DESC);
#endif

    opt_group(UI_MENU_GROUP_DIAG);
    row_set_or_not("TOTK_TRACE", UI_MENU_TRACE, UI_MENU_TRACE_DESC, "perf");
    opt_toggle("TOTK_FLIGHT", UI_MENU_FLIGHT, UI_MENU_FLIGHT_DESC);
    opt_slider("TOTK_FLIGHT_SPIKE_MS", UI_MENU_FLIGHT_SPIKE_MS, 20, 1000, UI_MENU_FLIGHT_SPIKE_MS_DESC, 10, "%.0f");
    opt_choice("TOTK_PASS_CRUMBS", UI_MENU_PASS_CRUMBS, dyn, 3, UI_MENU_PASS_CRUMBS_DESC);
#ifdef _WIN32
    opt_toggle("TOTK_CONSOLE", UI_MENU_CONSOLE, UI_MENU_CONSOLE_DESC);
#endif
    opt_toggle("TOTK_ADDR_REPORT", UI_MENU_ADDR_REPORT, UI_MENU_ADDR_REPORT_DESC);
    static char rec_path[600];
    if (!rec_path[0]) {
        char dir[512];
        snprintf(rec_path, sizeof rec_path, "%s/input-record.txt", sysinfo_log_folder(dir, sizeof dir) ? dir : ".");
    }
    row_set_or_not("TOTK_INPUT_RECORD", UI_MENU_INPUT_RECORD, UI_MENU_INPUT_RECORD_DESC, rec_path);
    if (opt_button("##open_log", UI_MENU_OPEN_LOG, UI_MENU_OPEN_LOG_DESC,
                   menu_action_value(log_until, log_res, UI_MENU_OPEN_LOG))) {
        char dir[512];
        bool ok = sysinfo_log_folder(dir, sizeof dir) && plat_open_folder(dir);
        if (!ok) menu_action_done(log_until, log_res, false);
    }
    if (opt_button("##copy_info", UI_MENU_COPY_INFO, UI_MENU_COPY_INFO_DESC,
                   menu_action_value(copy_until, copy_res, UI_MENU_COPY_INFO_DONE))) {
        static char text[16384];
        menu_action_done(copy_until, copy_res, sysinfo_text(text, sizeof text) > 0 && plat_clipboard_set(text));
    }
    static uint64_t report_until;
    static int report_res;
    if (opt_button("##bug_report", UI_MENU_BUG_REPORT, UI_MENU_BUG_REPORT_DESC,
                   menu_action_value(report_until, report_res, UI_MENU_BUG_REPORT_DONE))) {
        char zpath[1280], dir[512];
        bool ok = bug_report_create(nullptr, nullptr, zpath, sizeof zpath) != 0;
        if (ok && sysinfo_log_folder(dir, sizeof dir)) plat_open_folder(dir);
        menu_action_done(report_until, report_res, ok);
    }
    if (opt_button("##reset", UI_MENU_RESET, UI_MENU_RESET_DESC))
        menu_request_reset_all();
}
