// Human-readable classification and advice for crashes and fatal runtime errors.
#pragma once
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CRASH_INTERNAL = 0,
    CRASH_DEVICE_LOST,
    CRASH_VRAM_OOM,
    CRASH_RAM_OOM,
    CRASH_GPU_DRIVER,
    CRASH_NO_VULKAN,
    CRASH_GAME_FILES,
    CRASH_MODS,
    CRASH_PROFILE_BUSY,
    CRASH_SAVE_ACCESS,
    CRASH_CPU_UNSUPPORTED,
} CrashKind;

typedef struct {
    const char *fatal_msg;
    const char *fault_what;
    const char *fault_module;
    const char *cxx_type;
    double commit_used_mb;
    double commit_limit_mb;
    int enabled_mods;
} CrashInfo;

CrashKind crash_classify(const CrashInfo *info);
void crash_explain_text(const CrashInfo *info, char *head, size_t head_cap, char *advice, size_t advice_cap);

#ifdef __cplusplus
}
#endif
