// Human-readable classification and player advice for crashes and fatal errors (crash_explain.h).
#include "crash_explain.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "ui_text.h"

static int contains_nocase(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return 0;
    for (; *hay; hay++) {
        size_t i = 0;
        while (needle[i] && tolower((unsigned char)hay[i]) == tolower((unsigned char)needle[i])) i++;
        if (!needle[i]) return 1;
    }
    return 0;
}

static int msg_has(const CrashInfo *info, const char *needle) {
    return (info->fatal_msg && contains_nocase(info->fatal_msg, needle)) ||
           (info->fault_what && contains_nocase(info->fault_what, needle)) ||
           (info->cxx_type && contains_nocase(info->cxx_type, needle));
}

static int is_gpu_driver_module(const char *mod) {
    if (!mod || !mod[0]) return 0;
    static const char *const drivers[] = {
        "nvoglv", "nvgpucomp", "nvwgf", "libnvidia",
        "amdvlk", "amdxc", "atiumd", "atig6",
        "igvk", "igc64", "igd",
        "qcdx",
        "libvulkan_radeon", "libvulkan_intel", "libvulkan_nouveau", "libvulkan_lvp", "libvulkan_virtio",
        "libLLVM", "radeonsi",
    };
    for (size_t i = 0; i < sizeof drivers / sizeof *drivers; i++)
        if (contains_nocase(mod, drivers[i])) return 1;
    return 0;
}

static int msg_has_vk_code(const CrashInfo *info, const char *prefix) {
    const char *s = info->fatal_msg;
    if (!s || !s[0]) return 0;
    size_t plen = strlen(prefix);
    for (const char *p = s; (p = strstr(p, prefix)) != NULL; p += plen) {
        unsigned char next = (unsigned char)p[plen];
        if (next < '0' || next > '9') return 1;
    }
    return 0;
}

CrashKind crash_classify(const CrashInfo *info) {
    if (!info) return CRASH_INTERNAL;

    if (msg_has(info, "profile is already in use")) return CRASH_PROFILE_BUSY;

    if (msg_has(info, "fs: cannot make the save working copy") ||
        msg_has(info, "fs: cannot complete an interrupted save commit") ||
        msg_has(info, "fs: cannot delete an unfinished save commit") ||
        msg_has(info, "fs: cannot roll back") ||
        msg_has(info, "fs: cannot create directory") ||
        msg_has(info, "fs: host save")) {
        return CRASH_SAVE_ACCESS;
    }

    if (msg_has(info, "RomFS image") ||
        msg_has(info, "RomFS index") ||
        msg_has(info, "this build has no RomFS") ||
        msg_has(info, "RomFS read failure") ||
        msg_has(info, "loader: cannot read") ||
        msg_has(info, "has SHA-256") ||
        msg_has(info, "is not an NSO") ||
        msg_has(info, "LZ4 data is corrupt") ||
        msg_has(info, "generated C and game files differ")) {
        return CRASH_GAME_FILES;
    }

    if (msg_has(info, "RomFS overlay") ||
        msg_has(info, "plugin-init:") ||
        msg_has(info, "plugins:")) {
        return CRASH_MODS;
    }

    if (msg_has(info, "device lost") || msg_has_vk_code(info, "(-4")) return CRASH_DEVICE_LOST;

    if (msg_has(info, "OUT_OF_DEVICE_MEMORY") || msg_has_vk_code(info, "(-2")) {
        return CRASH_VRAM_OOM;
    }

    if (msg_has(info, "std::bad_alloc") || msg_has(info, "bad_alloc") ||
        msg_has(info, "out of memory") || msg_has(info, "cannot allocate") ||
        msg_has(info, "allocation") || msg_has(info, "OUT_OF_HOST_MEMORY") ||
        msg_has_vk_code(info, "(-1") ||
        (msg_has(info, "commit ") && msg_has(info, "failed")) ||
        (info->commit_limit_mb > 0.0 && info->commit_used_mb >= 0.95 * info->commit_limit_mb)) {
        return CRASH_RAM_OOM;
    }

    if (is_gpu_driver_module(info->fault_module)) return CRASH_GPU_DRIVER;

    if (msg_has(info, "no usable Vulkan device") ||
        msg_has(info, "no Vulkan surface") ||
        msg_has(info, "window creation failed") ||
        msg_has(info, "vkCreateSampler failed") ||
        msg_has(info, "vk: ") ||
        msg_has(info, "Vulkan")) {
        return CRASH_NO_VULKAN;
    }

    if (msg_has(info, "illegal instruction") || msg_has(info, "SIGILL") || msg_has(info, "x86-64-v3")) {
        return CRASH_CPU_UNSUPPORTED;
    }

    return CRASH_INTERNAL;
}

void crash_explain_text(const CrashInfo *info, char *head, size_t head_cap, char *advice, size_t advice_cap) {
    CrashKind k = crash_classify(info);
    UiTextId h = UI_CRASH_INTERNAL_HEAD;
    UiTextId a = UI_CRASH_INTERNAL_ADVICE;
    switch (k) {
    case CRASH_DEVICE_LOST: h = UI_CRASH_DEVICE_LOST_HEAD; a = UI_CRASH_DEVICE_LOST_ADVICE; break;
    case CRASH_VRAM_OOM: h = UI_CRASH_VRAM_OOM_HEAD; a = UI_CRASH_VRAM_OOM_ADVICE; break;
    case CRASH_RAM_OOM: h = UI_CRASH_RAM_OOM_HEAD; a = UI_CRASH_RAM_OOM_ADVICE; break;
    case CRASH_GPU_DRIVER: h = UI_CRASH_GPU_DRIVER_HEAD; a = UI_CRASH_GPU_DRIVER_ADVICE; break;
    case CRASH_NO_VULKAN: h = UI_CRASH_NO_VULKAN_HEAD; a = UI_CRASH_NO_VULKAN_ADVICE; break;
    case CRASH_GAME_FILES: h = UI_CRASH_GAME_FILES_HEAD; a = UI_CRASH_GAME_FILES_ADVICE; break;
    case CRASH_MODS: h = UI_CRASH_MODS_HEAD; a = UI_CRASH_MODS_ADVICE; break;
    case CRASH_PROFILE_BUSY: h = UI_CRASH_PROFILE_BUSY_HEAD; a = UI_CRASH_PROFILE_BUSY_ADVICE; break;
    case CRASH_SAVE_ACCESS: h = UI_CRASH_SAVE_ACCESS_HEAD; a = UI_CRASH_SAVE_ACCESS_ADVICE; break;
    case CRASH_CPU_UNSUPPORTED: h = UI_CRASH_CPU_HEAD; a = UI_CRASH_CPU_ADVICE; break;
    case CRASH_INTERNAL: default: h = UI_CRASH_INTERNAL_HEAD; a = UI_CRASH_INTERNAL_ADVICE; break;
    }
    if (head && head_cap) snprintf(head, head_cap, "%s", menu_text(h));
    if (advice && advice_cap) {
        int n = snprintf(advice, advice_cap, "%s", menu_text(a));
        if (info && info->enabled_mods > 0 && (k == CRASH_INTERNAL || k == CRASH_DEVICE_LOST) &&
            n >= 0 && (size_t)n + 2 < advice_cap) {
            n += snprintf(advice + n, advice_cap - (size_t)n, " ");
            if (n >= 0 && (size_t)n < advice_cap)
                snprintf(advice + n, advice_cap - (size_t)n, menu_text(UI_CRASH_MODS_NOTE), info->enabled_mods);
        }
    }
}
