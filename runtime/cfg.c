// totk.ini: file-backed defaults for the TOTK_* environment variables (docs/controls.md, totk.ini.example).
// Format: "key = value" lines, '#' or ';' at the start of a line begins a comment, [sections] only group. A key is a
// variable name without "TOTK_" (an optional TOTK_ prefix is accepted), case-insensitive. A value is the rest of the
// line, trimmed, optionally in double quotes; an empty value counts as unset. The environment wins over the file.
//
// Live settings: cfg_set changes a value in memory (readers see the new pointer; the old string is kept, so a pointer
// cfg_get handed out stays valid) and cfg_save writes only the changed keys back, keeping the rest of the file.
// Readers take no lock: an entry is complete before n_entries counts it, and value pointers are swapped atomically.
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input_map.h"
#include "platform/platform.h"

#define PREFIX "TOTK_"
#define PREFIX_LEN 5
#define CFG_MAX_KEYS 512

typedef struct { char *key, *value; int dirty, removed; } CfgEntry;   // key upper-case, without the prefix; value NULL after cfg_reset

static CfgEntry entries[CFG_MAX_KEYS];
static int n_entries;
static unsigned version;
static PlatMutex set_lock = PLAT_MUTEX_INIT;   // cfg_set, cfg_reset, cfg_save
static int save_ok = 1;                         // the last cfg_save_to wrote (or had nothing to write)

// Every name the runtime reads (and the patch sets in generated/), without the prefix. A file key outside this list is
// logged as unknown. A new variable goes here too, or its ini key logs a harmless "unknown key" line, and gets a
// description in totk.ini.example or docs/settings.md (tests/settings_doc_check.py checks both). One key per line, in
// strcmp order ('_' sorts after letters and digits), so changes that add different keys do not touch the same line;
// tests/settings_doc_check.py checks the order too.
static const char *const known[] = {
    "AB",
    "ABILITY_GUARD",
    "AB_ORDER",
    "ACHIEVEMENTS",
    "ACH_DEMO",
    "ACH_SOUND",
    "ADDR_REPORT",
    "ADRENO_DRIVER_WARNING",
    "ADRENO_TERRAIN",
    "AI_TURN_FIX",
    "AMIIBO_DIR",
    "ANISO",
    "ANV_VS_BARRIER",
    "APP_POOL",
    "AP_FIRST_US",
    "ASPECT",
    "ASPECT_PATCH",
    "ASSUME_FOCUS",
    "ASTC",
    "ASTC_BAND",
    "ASTC_BC",
    "ASTC_TIME",
    "ASYNC_PREEMPT",
    "AUDIO",
    "AUDIO_CHANNELS",
    "AUDIO_DEVICE",
    "AUDIO_DRAIN_FIX",
    "AUDIO_OFF",
    "AUDIO_PREFILL_MS",
    "AUTOBUILD_GUARD",
    "BACKGROUND_WINDOW",
    "BARRIER_MERGE",
    "BIND_A",
    "BIND_B",
    "BIND_DOWN",
    "BIND_FAST",
    "BIND_INC",
    "BIND_L",
    "BIND_LCLICK",
    "BIND_LEFT",
    "BIND_LSTICK_DOWN",
    "BIND_LSTICK_LEFT",
    "BIND_LSTICK_RIGHT",
    "BIND_LSTICK_UP",
    "BIND_MINUS",
    "BIND_PLUS",
    "BIND_R",
    "BIND_RCLICK",
    "BIND_RIGHT",
    "BIND_RSTICK_DOWN",
    "BIND_RSTICK_LEFT",
    "BIND_RSTICK_RIGHT",
    "BIND_RSTICK_UP",
    "BIND_SHAKE",
    "BIND_SKIP",
    "BIND_STATS",
    "BIND_UP",
    "BIND_WHY",
    "BIND_X",
    "BIND_Y",
    "BIND_ZL",
    "BIND_ZR",
    "BLOCK_VIEWS_3D",
    "CLIMB_FIX",
    "CLOTH_REALTIME",
    "COLOR_BRIGHTNESS",
    "COLOR_CONTRAST",
    "COLOR_GAMMA",
    "COLOR_PRESET",
    "COLOR_SATURATION",
    "CONSOLE",
    "CONTACT_DEBUG",
    "CONTACT_SHADOWS",
    "CONTROL",
    "CORE_DIAG",
    "CRIT",
    "CRIT_OUT",
    "CUBEMAP_DIV",
    "DEMOTE",
    "DESC_TEMPLATE",
    "DESTRUCT_GUARD",
    "DESWIZZLE",
    "DEVICE_PROFILE",
    "DIALOGUE_CLICK",
    "DISCORD_APP_ID",
    "DISCORD_IMAGE",
    "DISCORD_RPC",
    "DLAA",
    "DLAA_CAM_JITTER",
    "DLAA_EFFECTS_AFTER",
    "DLAA_JITTER",
    "DLAA_MASKDEBUG",
    "DLAA_MV",
    "DLAA_MVDEBUG",
    "DLAA_OBJMV",
    "DLAA_SURVEY",
    "DLAA_TIMES",
    "DLSS",
    "DLSS_CHAR_MASK",
    "DLSS_FIXED_EXPOSURE",
    "DLSS_LOD_BIAS",
    "DLSS_PRESET",
    "DLSS_REACTIVE",
    "DRAWCUT",
    "DRAWPLAN_CHECK",
    "DRAW_DISTANCE",
    "DRAW_MEMO",
    "DRAW_RUNS",
    "DUMP",
    "DUMP_BUF",
    "DUMP_DIR",
    "DUMP_LOG",
    "DYNAMIC_RES",
    "DYN_DELTA",
    "ELIDE_TEX_ISNAN",
    "EXEFS",
    "EXIT_BUTTONS",
    "FEEDBACK",
    "FEEDBACK_BOUNDS",
    "FEEDBACK_DEPTH_FIRST",
    "FEEDBACK_NARROW",
    "FEEDBACK_SPLIT",
    "FEEDBACK_SPLIT_EXACT",
    "FG_ASYNC_FLIP",
    "FG_DEBUG",
    "FG_OBJECTS",
    "FG_SHOT",
    "FG_SHOT_DIR",
    "FG_TEST",
    "FG_TIMES",
    "FIXED_RES_PATCH",
    "FIX_C0",
    "FIX_ZERO",
    "FLIGHT",
    "FLIGHT_AT",
    "FLIGHT_DIR",
    "FLIGHT_FRAMES",
    "FLIGHT_SPIKE_MS",
    "FLIGHT_THUMBS",
    "FLUSH_SPAN",
    "FOV",
    "FOV_PATCH",
    "FPS60",
    "FPS_LIMIT",
    "FRAGSKIP",
    "FRAME_GEN",
    "FRAME_QUEUE",
    "FREECAM_KEY",
    "FREECAM_PAD",
    "FREECAM_PATCH",
    "FREEZE_IDLE",
    "FREE_CORES",
    "FSR3_CHAR_MASK",
    "FSR3_DEBUG",
    "FSR3_SKIP_SPD_CLEAR",
    "FSR3_VIEW",
    "FSR4_DEBUG",
    "FSR_R11G11B10",
    "FSR_SHARPNESS",
    "FS_ELIDE",
    "FULLSCREEN",
    "FXAA",
    "GAMEPLAY_DISTANCE_SENSITIVITY",
    "GAMEPLAY_ITEM_AD",
    "GAMEPLAY_ITEM_SENSITIVITY",
    "GAMEPLAY_ITEM_WHEEL",
    "GAMEPLAY_MAP_ZOOM",
    "GAMEPLAY_MAP_ZOOM_SENSITIVITY",
    "GAMEPLAY_ROTATION_SENSITIVITY",
    "GAMEPLAY_TWEAKS_ENABLED",
    "GAMEPLAY_ULTRAHAND_C_AXIS",
    "GAMEPLAY_ULTRAHAND_DISTANCE",
    "GAMEPLAY_ULTRAHAND_ROTATE",
    "GAMEPLAY_WEAPON_SENSITIVITY",
    "GAMEPLAY_WEAPON_WHEEL",
    "GPL",
    "GPL_DRAW_BUILD",
    "GPL_PUSH",
    "GPU",
    "GPU_INDEX",
    "GPU_NAME",
    "GRASS_FADE",
    "GRASS_RANGE",
    "GYRO_AUTO_BIAS",
    "GYRO_BIAS_PAD",
    "GYRO_BIAS_X",
    "GYRO_BIAS_Y",
    "GYRO_BIAS_Z",
    "GYRO_CALIBRATION",
    "HDR",
    "HDR_GAME_NITS",
    "HDR_HUE",
    "HDR_PEAK_NITS",
    "HDR_UI_NITS",
    "HD_RUMBLE",
    "HD_RUMBLE_BT_AFTER_INPUT",
    "HD_RUMBLE_BT_CRISP_NOTES",
    "HD_RUMBLE_CRISP_NOTES",
    "HD_RUMBLE_DS4_ENABLED",
    "HD_RUMBLE_DS4_STRENGTH",
    "HD_RUMBLE_DUALSENSE_CRISP_NOTES",
    "HD_RUMBLE_DUALSENSE_HAPTICS",
    "HD_RUMBLE_DUALSENSE_HD_HAPTICS",
    "HD_RUMBLE_DUALSENSE_SPEAKER_TAPS",
    "HD_RUMBLE_DUALSENSE_SPEAKER_TAPS_VOLUME",
    "HD_RUMBLE_DUALSENSE_VOLUME",
    "HD_RUMBLE_ENVELOPE_5MS",
    "HD_RUMBLE_FREQUENCY_BOTH_BANDS",
    "HD_RUMBLE_FREQUENCY_IN_PACKET",
    "HD_RUMBLE_GAIN",
    "HD_RUMBLE_LOW_BOOST",
    "HD_RUMBLE_STEAM_PAD_TONES",
    "HD_RUMBLE_SWITCH_BT_MODE",
    "HD_RUMBLE_TRIGGER_SENSITIVITY",
    "HD_RUMBLE_TRIGGER_STRENGTH",
    "HD_RUMBLE_USB_AUTO_SLOW",
    "HD_RUMBLE_USB_INTERVAL_MS",
    "HD_RUMBLE_USB_NO_QUEUE",
    "HD_RUMBLE_XBOX_ACCENTS",
    "HD_RUMBLE_XBOX_DETAIL",
    "HD_RUMBLE_XBOX_ENABLED",
    "HD_RUMBLE_XBOX_MODE",
    "HD_RUMBLE_XBOX_REACTIVE_TRIGGERS",
    "HD_RUMBLE_XBOX_STRENGTH",
    "HD_RUMBLE_XBOX_TRIGGER_MIX",
    "HD_RUMBLE_XBOX_TRIGGER_RUMBLE",
    "HEAP_LAZY",
    "HIGHFPS_FIX",
    "HORSE_SPUR_CHIME_FIX",
    "HOST_CHECKPOINT",
    "HUD_WIDTH",
    "INJECT_US",
    "INJ_GUEST",
    "INJ_REPLAY",
    "INPUT",
    "INPUT_RECORD",
    "INPUT_SCRIPT",
    "KSPIN_US",
    "KWORK",
    "LANG",
    "LIB_PREBUILD",
    "LIB_PREBUILD_KEEP",
    "LIB_PREBUILD_THREADS",
    "LIGHTNING_FIX",
    "LOAD_OP_CLEAR",
    "LOCALE",
    "LOD_GUARD",
    "LOD_STEADY",
    "LOOP_CHECKPOINT",
    "LSTICK_DEADZONE",
    "MAP_CLICK",
    "MAP_VIEW_PATCH",
    "MEMORY",
    "MEMX",
    "MEM_MIRROR_FLOOR_MIB",
    "MEM_MIRROR_RETRY",
    "MEM_RESERVE_MIB",
    "MENU_CURSOR",
    "MENU_CURSOR_LOG",
    "MENU_ESC",
    "MENU_FONT_FONTCONFIG",
    "MENU_KEY",
    "MENU_LANG",
    "MENU_PAD",
    "MENU_TEST",
    "MENU_TEST_DIR",
    "MENU_TEST_SET",
    "MINIMAL_LAYOUT",
    "MIRROR_GAP",
    "MIRROR_LAZY",
    "MIRROR_RETRY_PACE",
    "MIRROR_SPARSE",
    "MIRROR_STG_POOL",
    "MODS_DIR",
    "MODS_DISABLED",
    "MODS_NO_CODE",
    "MODS_ORDER",
    "MODS_REBUILD",
    "MODS_WITHOUT_CODE",
    "MOD_LAYOUT",
    "MOTION",
    "MOUSE_AIM_SCALE",
    "MOUSE_DIRECT_PATCH",
    "MOUSE_MODE",
    "MOUSE_SENS",
    "MOUSE_STRIP_VERTICAL",
    "MOVIE_ASPECT",
    "MOVIE_HOST",
    "MOVIE_PACE",
    "MVOBJ_ADDR_SLOT",
    "MVOBJ_ALL",
    "MVOBJ_BANKS",
    "MVOBJ_EQUAL",
    "MVOBJ_EXACT",
    "MVOBJ_EXEC",
    "MVOBJ_NOC4",
    "MVOBJ_ONLY",
    "MVOBJ_SURFACE",
    "MVOBJ_TIMES",
    "MVPREV_CHECK",
    "MVPREV_GROW",
    "MVPREV_ID",
    "MVPREV_ID_LOG",
    "MVPREV_SKIP",
    "MVPREV_TRUST",
    "MV_CHECK",
    "MV_SURVEY",
    "NAN_MINMAX",
    "NULL_ATTACH",
    "ONE_PER_CORE",
    "OPERATION_MODE",
    "OPTREF_GUARD",
    "OQ_BATCH",
    "OUTPUT_RES",
    "PAD_BACKGROUND",
    "PAD_LAYOUT",
    "PASS_CRUMBS",
    "PATCH_OUTPUT",
    "PATCH_SCENE",
    "PCORE",
    "PCSS",
    "PCSS_K",
    "PERF_CENSUS",
    "PERF_OVERLAY",
    "PERF_OVERLAY_KEY",
    "PERF_OVERLAY_PAD",
    "PERF_SLOW_MS",
    "PIPELINE_CACHE",
    "PIPE_CACHE_LOCK",
    "PIPE_FAST_ONLY",
    "PIPE_ICON_WAIT",
    "PIPE_KEEP",
    "PIPE_MEMO",
    "PIPE_PREBUILD",
    "PIPE_SAVE_QUIET",
    "PIPE_SKIP",
    "PIPE_SYNC",
    "PIPE_WAIT",
    "PIPE_WAYS",
    "PLUGIN_TICK_OFFSET",
    "PLUGIN_TRACE",
    "POINTER_IMAGE",
    "POOL_FINI_MARKER",
    "PRESENT_LOCK_SPLIT",
    "PRESENT_READY",
    "PREWARM_XLATE",
    "PROBE_MOVIE",
    "PROBE_MOVIE_BENCH",
    "PROBE_MOVIE_SHOT",
    "PROFILE",
    "PROFILE_CHAINS",
    "PROFILE_DIR",
    "PROFILE_FRAMES",
    "PROFILE_MAIN",
    "PROFILE_RENDER",
    "PROG_TRIM",
    "PROMPTS",
    "PUSH_SKIP",
    "PUSH_STAGE",
    "QUICKLOAD_KEY",
    "QUICKSAVE",
    "QUICKSAVE_KEY",
    "QUICKSAVE_POLL",
    "RDOC",
    "RDOC_DIR",
    "RDOC_DLL",
    "REALTIME",
    "REC_ASYNC",
    "REC_COPY",
    "REC_END",
    "REC_SPIN_US",
    "REEXEC",
    "REFLEX",
    "RENDER_SCALE",
    "REPLAY_ASYNC",
    "REPLAY_CHECK",
    "REPLAY_CHUNKS",
    "REPLAY_CHUNK_DRAWS",
    "REPLAY_QUEUE_POOL_FINI",
    "REPLAY_QUEUE_WRITE_TEXELS",
    "REPLAY_SKEW_US",
    "REPLAY_STATE_CHECK",
    "REPLAY_WORKERS",
    "REPORT_GUARD",
    "RESHADE_DEPTH",
    "RESOLVE_CHECK",
    "RESTART_ACCESS",
    "RESTART_WAIT",
    "RESTBL_CACHE",
    "ROMFS",
    "ROMFS_INDEX",
    "ROMFS_MMAP",
    "ROMFS_MODS",
    "ROMFS_PATCHES",
    "ROMFS_PROOF_DIR",
    "ROMFS_VERIFY",
    "RSTICK_DEADZONE",
    "RT_FMT_LIST",
    "RUMBLE",
    "RUMBLE_CURVE",
    "RUMBLE_STRENGTH",
    "RUMBLE_TRIGGERS",
    "SCENE_UPSCALER",
    "SHADER_CACHE",
    "SHADER_MEMO",
    "SHADOW",
    "SHADOW_CASCADE_BLEND",
    "SHADOW_DEFER",
    "SHADOW_RANGE",
    "SHADOW_RES",
    "SHADOW_SCALE",
    "SHADOW_SNAP",
    "SHARED_FONTS",
    "SHARPNESS",
    "SHOTS",
    "SHOTS_DIR",
    "SHOTS_FULL",
    "SHUTTER_FIX",
    "SKIP_CS",
    "SKIP_FS",
    "SKIP_VS",
    "SPEED_PROBE",
    "SPIN",
    "SPIN_HANDOFF_US",
    "SPLIT_ALT",
    "SPLIT_ALT_DRAWS",
    "SPLIT_ALT_US",
    "SPLIT_DRAWS",
    "SPLIT_US",
    "SPLIT_VISIBILITY",
    "STARTUP_MONITOR",
    "STICK_DEADZONE",
    "STICK_SENS",
    "SWKBD_ANSWER",
    "SWKBD_TEST",
    "SYNC_AHEAD",
    "SYNC_AHEAD_PARTS",
    "SYNC_WAKE_TARGET",
    "TEST_OOM",
    "TEST_PAD",
    "TEST_PAD_RUMBLE_MS",
    "TEST_PAD_STALL",
    "TEST_PREPARE_SHADERS",
    "TEXCHK_PUSH",
    "TEX_ALIAS",
    "TEX_ASYNC",
    "TEX_BLOCK_MIB",
    "TEX_HEAP_EXTRA_MB",
    "TEX_MEMO",
    "TEX_RAW",
    "TEX_RELEASED_MIB",
    "TEX_VRAM_PRESSURE",
    "TIMER_1MS",
    "TOGGLE_ZL",
    "TRACE",
    "TXD_TRANSPOSE",
    "UBO_LEAN",
    "UBO_SNAPSHOT",
    "UB_OVERLAY",
    "UB_OVERLAY_OUT",
    "UB_REUSE",
    "UPSCALER",
    "UPSCALER_FXAA",
    "USNAP_FAST",
    "USNAP_WORKER",
    "VB_USED",
    "VERT_PLUS",
    "VKBASALT",
    "VK_DYN_A2C",
    "VK_DYN_VERTEX",
    "VK_FILL_LIMIT_MIB",
    "VK_NO_FLOAT64",
    "VK_NO_HOST_IMPORT",
    "VK_PRESENT",
    "VK_RECORDER",
    "VK_SSBO_ALIGN",
    "VK_SUBGROUP",
    "VK_SUBGROUP_PIN",
    "VK_VALIDATION",
    "VMA_BLOCK_MIB",
    "VOLUME",
    "VOLUME_MASK_BIAS",
    "VOLUME_MUSIC",
    "VOLUME_SFX",
    "VOLUME_VOICE",
    "VRAM_HEADROOM",
    "VRAM_LIMIT_FRAMES",
    "VRAM_LIMIT_MIB",
    "VS_OUTS",
    "WALK_KEY",
    "WALK_SCALE",
    "WB_EAGER",
    "WB_EXACT",
    "WB_FAST",
    "WB_FENCE_LIMIT",
    "WB_GRASS_LAG",
    "WB_MERGE",
    "WINDOW_SIZE",
    "XLATE",
    "XLATE_ID",
    "XLATE_KEEP",
    "XLATE_PROCS",
    "ZSTD_CHECK",
    "ZSTD_NATIVE",
};

// The totk.ini section a key cfg_set may write goes to when the file lacks it (totk.ini.example's sections).
static const struct { const char *key, *section; } sections[] = {
    {"FPS_LIMIT", "frame rate"},
    {"FPS60", "frame rate"},
    {"FRAME_QUEUE", "frame rate"},
    {"FRAME_GEN", "frame rate"},
    {"REALTIME", "frame rate"},
    {"CLOTH_REALTIME", "frame rate"},
    {"AI_TURN_FIX", "frame rate"},
    {"HIGHFPS_FIX", "frame rate"},
    {"CLIMB_FIX", "frame rate"},
    {"AUDIO_DRAIN_FIX", "frame rate"},
    {"SHUTTER_FIX", "frame rate"},
    {"LIGHTNING_FIX", "frame rate"},
    {"HORSE_SPUR_CHIME_FIX", "frame rate"},
    {"FULLSCREEN", "display"},
    {"STARTUP_MONITOR", "display"},
    {"WINDOW_SIZE", "display"},
    {"PERF_OVERLAY", "display"},
    {"VK_PRESENT", "display"},
    {"GPU_INDEX", "display"},
    {"OUTPUT_RES", "display"},
    {"RENDER_SCALE", "display"},
    {"UPSCALER", "display"},
    {"HUD_WIDTH", "display"},
    {"SHARPNESS", "display"},
    {"DRAW_DISTANCE", "display"},
    {"DYNAMIC_RES", "display"},
    {"ASPECT", "display"},
    {"MOVIE_ASPECT", "display"},
    {"FOV", "display"},
    {"VERT_PLUS", "display"},
    {"ANISO", "display"},
    {"LOD_STEADY", "display"},
    {"COLOR_PRESET", "display"},
    {"COLOR_BRIGHTNESS", "display"},
    {"COLOR_CONTRAST", "display"},
    {"COLOR_SATURATION", "display"},
    {"COLOR_GAMMA", "display"},
    {"HDR", "display"},
    {"HDR_PEAK_NITS", "display"},
    {"HDR_GAME_NITS", "display"},
    {"HDR_UI_NITS", "display"},
    {"HDR_HUE", "display"},
    {"SHADOW_RES", "display"},
    {"SCENE_UPSCALER", "display"},
    {"DLAA", "display"},
    {"DLSS", "display"},
    {"FSR3_CHAR_MASK", "display"},
    {"FSR_SHARPNESS", "display"},
    {"DLSS_PRESET", "display"},
    {"DLSS_CHAR_MASK", "display"},
    {"DLSS_FIXED_EXPOSURE", "display"},
    {"DLSS_LOD_BIAS", "display"},
    {"DLAA_EFFECTS_AFTER", "display"},
    {"REFLEX", "display"},
    {"FXAA", "display"},
    {"UPSCALER_FXAA", "display"},
    {"DEVICE_PROFILE", "display"},
    {"ASSUME_FOCUS", "display"},
    {"DISCORD_RPC", "discord"},
    {"DISCORD_APP_ID", "discord"},
    {"DISCORD_IMAGE", "discord"},
    {"ACHIEVEMENTS", "achievements"},
    {"ACH_SOUND", "achievements"},
    {"ACH_DEMO", "achievements"},
    {"CONSOLE", "diagnostics"},
    {"CONTROL", "companion apps"},
    {"SHADOW_SCALE", "display"},
    {"SHADOW_RANGE", "display"},
    {"SHADOW_CASCADE_BLEND", "display"},
    {"GRASS_FADE", "display"},
    {"GRASS_RANGE", "display"},
    {"CONTACT_SHADOWS", "display"},
    {"RESHADE_DEPTH", "display"},
    {"PCSS", "display"},
    {"MODS_DIR", "mods"},
    {"MODS_ORDER", "mods"},
    {"MODS_DISABLED", "mods"},
    {"MODS_NO_CODE", "mods"},
    {"MODS_REBUILD", "mods"},
    {"MODS_WITHOUT_CODE", "mods"},
    {"RESTBL_CACHE", "mods"},
    {"TEX_HEAP_EXTRA_MB", "mods"},
    {"MENU_LANG", "language"},
    {"MENU_FONT_FONTCONFIG", "language"},
    {"LANG", "language"},
    {"OPERATION_MODE", "language"},
    {"VOLUME", "audio"},
    {"VOLUME_MUSIC", "audio"},
    {"VOLUME_SFX", "audio"},
    {"VOLUME_VOICE", "audio"},
    {"AUDIO_CHANNELS", "audio"},
    {"AUDIO_DEVICE", "audio"},
    {"AUDIO_PREFILL_MS", "audio"},
    {"PCORE", "performance"},
    {"MOTION", "input"},
    {"GYRO_CALIBRATION", "input"},
    {"GYRO_AUTO_BIAS", "input"},
    {"RUMBLE_STRENGTH", "input"},
    {"RUMBLE_CURVE", "input"},
    {"RUMBLE_TRIGGERS", "input"},
    {"HD_RUMBLE", "input"},
    {"HD_RUMBLE_BT_AFTER_INPUT", "input"},
    {"HD_RUMBLE_BT_CRISP_NOTES", "input"},
    {"HD_RUMBLE_CRISP_NOTES", "input"},
    {"HD_RUMBLE_DS4_ENABLED", "input"},
    {"HD_RUMBLE_DS4_STRENGTH", "input"},
    {"HD_RUMBLE_DUALSENSE_CRISP_NOTES", "input"},
    {"HD_RUMBLE_DUALSENSE_HAPTICS", "input"},
    {"HD_RUMBLE_DUALSENSE_HD_HAPTICS", "input"},
    {"HD_RUMBLE_DUALSENSE_SPEAKER_TAPS", "input"},
    {"HD_RUMBLE_DUALSENSE_SPEAKER_TAPS_VOLUME", "input"},
    {"HD_RUMBLE_DUALSENSE_VOLUME", "input"},
    {"HD_RUMBLE_ENVELOPE_5MS", "input"},
    {"HD_RUMBLE_FREQUENCY_BOTH_BANDS", "input"},
    {"HD_RUMBLE_FREQUENCY_IN_PACKET", "input"},
    {"HD_RUMBLE_GAIN", "input"},
    {"HD_RUMBLE_LOW_BOOST", "input"},
    {"HD_RUMBLE_STEAM_PAD_TONES", "input"},
    {"HD_RUMBLE_SWITCH_BT_MODE", "input"},
    {"HD_RUMBLE_TRIGGER_SENSITIVITY", "input"},
    {"HD_RUMBLE_TRIGGER_STRENGTH", "input"},
    {"HD_RUMBLE_USB_AUTO_SLOW", "input"},
    {"HD_RUMBLE_USB_INTERVAL_MS", "input"},
    {"HD_RUMBLE_USB_NO_QUEUE", "input"},
    {"HD_RUMBLE_XBOX_ACCENTS", "input"},
    {"HD_RUMBLE_XBOX_DETAIL", "input"},
    {"HD_RUMBLE_XBOX_ENABLED", "input"},
    {"HD_RUMBLE_XBOX_MODE", "input"},
    {"HD_RUMBLE_XBOX_REACTIVE_TRIGGERS", "input"},
    {"HD_RUMBLE_XBOX_STRENGTH", "input"},
    {"HD_RUMBLE_XBOX_TRIGGER_MIX", "input"},
    {"HD_RUMBLE_XBOX_TRIGGER_RUMBLE", "input"},
    {"GYRO_BIAS_X", "input"},
    {"GYRO_BIAS_Y", "input"},
    {"GYRO_BIAS_Z", "input"},
    {"GYRO_BIAS_PAD", "input"},
    {"PAD_BACKGROUND", "input"},
    {"PAD_LAYOUT", "input"},
    {"MENU_KEY", "input"},
    {"MENU_ESC", "input"},
    {"MENU_PAD", "input"},
    {"PERF_OVERLAY_KEY", "input"},
    {"PERF_OVERLAY_PAD", "input"},
    {"PROMPTS", "input"},
    {"STICK_DEADZONE", "input"},
    {"LSTICK_DEADZONE", "input"},
    {"RSTICK_DEADZONE", "input"},
    {"STICK_SENS", "input"},
    {"MENU_CURSOR", "input"},
    {"MAP_CLICK", "input"},
    {"DIALOGUE_CLICK", "input"},
    {"POINTER_IMAGE", "input"},
    {"QUICKSAVE", "input"},
    {"QUICKSAVE_KEY", "input"},
    {"QUICKLOAD_KEY", "input"},
    {"EXIT_BUTTONS", "input"},
    {"MOUSE_MODE", "input"},
    {"MOUSE_SENS", "input"},
    {"MOUSE_AIM_SCALE", "input"},
    {"MOUSE_STRIP_VERTICAL", "input"},
    {"WALK_KEY", "input"},
    {"TOGGLE_ZL", "input"},
    {"WALK_SCALE", "input"},
    {"FREECAM_PATCH", "input"},
    {"FREECAM_PAD", "input"},
    {"FREECAM_KEY", "input"},
    {"INPUT_RECORD", "input"},
    {"BIND_A", "input"},
    {"BIND_B", "input"},
    {"BIND_X", "input"},
    {"BIND_Y", "input"},
    {"BIND_LCLICK", "input"},
    {"BIND_RCLICK", "input"},
    {"BIND_L", "input"},
    {"BIND_R", "input"},
    {"BIND_ZL", "input"},
    {"BIND_ZR", "input"},
    {"BIND_PLUS", "input"},
    {"BIND_MINUS", "input"},
    {"BIND_LEFT", "input"},
    {"BIND_UP", "input"},
    {"BIND_RIGHT", "input"},
    {"BIND_DOWN", "input"},
    {"BIND_LSTICK_LEFT", "input"},
    {"BIND_LSTICK_UP", "input"},
    {"BIND_LSTICK_RIGHT", "input"},
    {"BIND_LSTICK_DOWN", "input"},
    {"BIND_RSTICK_LEFT", "input"},
    {"BIND_RSTICK_UP", "input"},
    {"BIND_RSTICK_RIGHT", "input"},
    {"BIND_RSTICK_DOWN", "input"},
    {"BIND_SHAKE", "input"},
    {"ASYNC_PREEMPT", "performance"},
    {"HOST_CHECKPOINT", "performance"},
    {"LOOP_CHECKPOINT", "performance"},
    {"REPLAY_ASYNC", "performance"},
    {"REPLAY_WORKERS", "performance"},
    {"FREE_CORES", "performance"},
    {"TIMER_1MS", "performance"},
    {"PIPE_WAIT", "performance"},
    {"PIPE_SKIP", "performance"},
    {"PIPE_ICON_WAIT", "performance"},
    {"BARRIER_MERGE", "performance"},
    {"FEEDBACK_BOUNDS", "performance"},
    {"FEEDBACK_DEPTH_FIRST", "performance"},
    {"FEEDBACK_NARROW", "performance"},
    {"FEEDBACK_SPLIT", "performance"},
    {"FEEDBACK_SPLIT_EXACT", "performance"},
    {"LIB_PREBUILD", "performance"},
    {"LIB_PREBUILD_THREADS", "performance"},
    {"PIPE_PREBUILD", "performance"},
    {"PIPE_FAST_ONLY", "performance"},
    {"PREWARM_XLATE", "performance"},
    {"GPL", "performance"},
    {"GPL_PUSH", "performance"},
    {"ASTC", "performance"},
    {"MEMORY", "performance"},
    {"MIRROR_LAZY", "performance"},
    {"CUBEMAP_DIV", "performance"},
    {"ELIDE_TEX_ISNAN", "performance"},
    {"TEX_ALIAS", "performance"},
    {"TEX_VRAM_PRESSURE", "performance"},
    {"TEX_RELEASED_MIB", "performance"},
    {"TEX_RAW", "performance"},
    {"TEX_BLOCK_MIB", "performance"},
    {"VMA_BLOCK_MIB", "performance"},
    {"ASTC_BC", "performance"},
    {"ASTC_BAND", "performance"},
    {"LOD_GUARD", "performance"},
    {"FIX_C0", "performance"},
    {"FIX_ZERO", "performance"},
    {"DEMOTE", "performance"},
    {"BIND_SKIP", "performance"},
    {"SHADER_MEMO", "performance"},
    {"PIPE_MEMO", "performance"},
    {"MEMX", "performance"},
    {"BIND_INC", "performance"},
    {"BIND_FAST", "performance"},
    {"UBO_LEAN", "performance"},
    {"DRAW_MEMO", "performance"},
    {"DRAW_RUNS", "performance"},
    {"USNAP_FAST", "performance"},
    {"USNAP_WORKER", "performance"},
    {"RESTART_ACCESS", "performance"},
    {"PIPE_KEEP", "performance"},
    {"PIPE_WAYS", "performance"},
    {"PROG_TRIM", "performance"},
    {"REC_COPY", "performance"},
    {"TEX_MEMO", "performance"},
    {"TEXCHK_PUSH", "performance"},
    {"VB_USED", "performance"},
    {"DESC_TEMPLATE", "performance"},
    {"SYNC_AHEAD", "performance"},
    {"SHADOW_DEFER", "performance"},
    {"PUSH_SKIP", "performance"},
    {"SPLIT_DRAWS", "performance"},
    {"SPLIT_US", "performance"},
    {"SPLIT_VISIBILITY", "performance"},
    {"VK_VALIDATION", "performance"},
    {"VK_DYN_VERTEX", "performance"},
    {"VK_DYN_A2C", "performance"},
    {"VK_SUBGROUP_PIN", "performance"},
    {"OPTREF_GUARD", "performance"},
    {"ABILITY_GUARD", "performance"},
    {"REPORT_GUARD", "performance"},
    {"AUTOBUILD_GUARD", "performance"},
    {"DESTRUCT_GUARD", "performance"},
    {"TRACE", "diagnostics"},
    {"FLIGHT", "diagnostics"},
    {"PASS_CRUMBS", "diagnostics"},
    {"ADDR_REPORT", "diagnostics"},
    {"FLIGHT_SPIKE_MS", "diagnostics"},
    {"WB_FENCE_LIMIT", "diagnostics"},
    {"WB_MERGE", "diagnostics"},
    {"WB_EXACT", "diagnostics"},
    {"WB_EAGER", "diagnostics"},
    {"WB_FAST", "diagnostics"},
    {"WB_GRASS_LAG", "diagnostics"},
    {"MV_SURVEY", "diagnostics"},
    {"PLUGIN_TRACE", "diagnostics"},
    {"GAMEPLAY_TWEAKS_ENABLED", "gameplay tweaks"},
    {"GAMEPLAY_ULTRAHAND_ROTATE", "gameplay tweaks"},
    {"GAMEPLAY_ULTRAHAND_C_AXIS", "gameplay tweaks"},
    {"GAMEPLAY_ULTRAHAND_DISTANCE", "gameplay tweaks"},
    {"GAMEPLAY_ITEM_WHEEL", "gameplay tweaks"},
    {"GAMEPLAY_ITEM_AD", "gameplay tweaks"},
    {"GAMEPLAY_MAP_ZOOM", "gameplay tweaks"},
    {"GAMEPLAY_MAP_ZOOM_SENSITIVITY", "gameplay tweaks"},
    {"GAMEPLAY_ROTATION_SENSITIVITY", "gameplay tweaks"},
    {"GAMEPLAY_DISTANCE_SENSITIVITY", "gameplay tweaks"},
    {"GAMEPLAY_ITEM_SENSITIVITY", "gameplay tweaks"},
    {"GAMEPLAY_WEAPON_WHEEL", "gameplay tweaks"},
    {"GAMEPLAY_WEAPON_SENSITIVITY", "gameplay tweaks"},
};

// The settings the menu shows: the value in effect when the key is unset, and what the key accepts. The only place a
// default lives: consumers read cfg_value / cfg_int / cfg_double / cfg_bool. A row with an empty default has no fixed
// value (it depends on the machine); its consumer reads cfg_get and keeps an "unset" branch.
#define LIVE 1
#define RESTART 0
static const CfgMeta metas[] = {
    // Screen
    {"FULLSCREEN", "0", "0|1", LIVE},
    {"STARTUP_MONITOR", "0", NULL, RESTART},
    {"WINDOW_SIZE", "1920x1080", NULL, LIVE},
    {"VK_PRESENT", "mailbox", "mailbox|fifo|immediate", LIVE},
    {"GPU_INDEX", "", NULL, RESTART},
    {"PERF_OVERLAY", "off", "off|fps|full", LIVE},
    {"OUTPUT_RES", "1920x1080", NULL, RESTART},
    {"RENDER_SCALE", "game", "game|50|67|75|100|125|150|200", RESTART},
    {"HUD_WIDTH", "full", "full|21:9|16:9", RESTART},
    {"DRAW_DISTANCE", "off", "off|subtle|balanced|extended", RESTART},
    {"DYNAMIC_RES", "1", "0|1", LIVE},   // resolution.c res_dynres_live
    {"UPSCALER", "fsr", "fsr|bilinear", LIVE},
    {"SHARPNESS", "80", "0..100", LIVE},
    {"SCENE_UPSCALER", "off", "off|dlss|fsr3|fsr4|xess", RESTART},
    {"DLAA", "0", "0|1", RESTART},
    {"DLSS", "dlaa", "dlaa|quality|balanced|performance|ultra_performance", LIVE},
    {"FSR3_CHAR_MASK", "0", "0..100", LIVE},
    {"FSR_SHARPNESS", "80", "0..100", LIVE},   // vk_dlaa.c fsr_evaluate
    {"DLSS_PRESET", "default", "default|k|j|m|l", LIVE},
    {"DLSS_FIXED_EXPOSURE", "0", "0|1", LIVE},
    {"DLSS_LOD_BIAS", "-1", "-1..0", LIVE},   // vk_dlaa.c dlss_mode
    {"DLAA_EFFECTS_AFTER", "0", "0|1", LIVE},
    {"DLSS_CHAR_MASK", "65", "0|35|65|100", LIVE},
    {"REFLEX", "off", "off|auto|on|boost", RESTART},
    {"FXAA", "1", "0|1", LIVE},
    {"UPSCALER_FXAA", "0", "0|1", LIVE},   // vk_dlaa.c scene_fxaa_copy
    {"LOD_STEADY", "0", "0|1", RESTART},   // sets steady
    {"ASPECT", "fit", "fit|stretch", LIVE},
    {"MOVIE_ASPECT", "keep", "keep|stretch", LIVE},
    {"FOV", "100", "70..140", LIVE},
    {"VERT_PLUS", "0", "0|1", LIVE},   // resolution.c res_fov_live
    {"ANISO", "game", "game|2|4|8|16", RESTART},   // vk_texture.c sampler_features
    // colour adjustment (vk_color.c); the preset is the menu's, the four values are what the present uses
    {"COLOR_PRESET", "default", "default|vivid|clarity|custom", LIVE},
    {"COLOR_BRIGHTNESS", "0", "-30..30", LIVE},
    {"COLOR_CONTRAST", "100", "70..150", LIVE},
    {"COLOR_SATURATION", "100", "50..200", LIVE},
    {"COLOR_GAMMA", "1", "0.8..1.2", LIVE},
    // HDR output (vk_hdr.c): on at start (the tonemap shader is swapped as shaders load); the nits apply at once
    {"HDR", "0", "0|1", RESTART},
    {"HDR_PEAK_NITS", "1000", "400..10000", LIVE},
    {"HDR_GAME_NITS", "203", "80..500", LIVE},
    {"HDR_UI_NITS", "203", "80..500", LIVE},
    {"HDR_HUE", "70", "0..100", LIVE},
    {"DEVICE_PROFILE", "auto", "auto|desktop|deck", RESTART},
    {"SHADOW_RES", "game", "game|256|512|768|1024|1536|2048", RESTART},
    {"SHADOW_SCALE", "1", "1..4", RESTART},
    {"SHADOW_RANGE", "100", "50..400", RESTART},
    {"SHADOW_CASCADE_BLEND", "0", "0|1", RESTART},
    {"GRASS_FADE", "0", "0|1", LIVE},   // frame_rate.c grass_fade_live
    {"GRASS_RANGE", "100", "50..400", RESTART},
    {"CONTACT_SHADOWS", "0", "0..100", RESTART},
    {"RESHADE_DEPTH", "0", "0|1", RESTART},   // vk_reshade.c, reshade_link.cpp
    {"PCSS", "0", "0..200", RESTART},
    // Game
    {"FPS_LIMIT", "60", "30|40|45|60|72|80|90|120|144|display", LIVE},
    {"FPS60", "1", "0|1", LIVE},
    {"FRAME_QUEUE", "0", "0|1", LIVE},
    {"FRAME_GEN", "off", "off|fsr3", LIVE},   // the generator; vk_fg.cpp vk_fg_engine maps it
    {"FG_ASYNC_FLIP", "0", "0|1", RESTART},   // vk_backend.c / gfx_present.c: decouple FG flip pacing from blit submission
    {"REALTIME", "1", "0|1", RESTART},
    {"CLOTH_REALTIME", "1", "0|1", RESTART},
    {"MODS_REBUILD", "auto", "auto|off", RESTART},
    {"MODS_WITHOUT_CODE", "0", "0|1", RESTART},   // 1: a mod is used without the code module it cannot run (mods.c)
    {"RESTBL_CACHE", "0", "0|1", RESTART},   // romfs.c: reuse merged resource size table across starts
    {"TEX_HEAP_EXTRA_MB", "0", NULL, RESTART},
    {"AUDIO_PREFILL_MS", "20", NULL, RESTART},
    {"PCORE", "1", "0|1", RESTART},
    {"AI_TURN_FIX", "1", "0|1", RESTART},   // romfs.c: 1.2.1 Colgera turn rate
    {"HIGHFPS_FIX", "1", "0|1", RESTART},
    {"CLIMB_FIX", "1", "0|1", RESTART},
    {"AUDIO_DRAIN_FIX", "1", "0|1", RESTART},
    {"SHUTTER_FIX", "1", "0|1", RESTART},
    {"LIGHTNING_FIX", "1", "0|1", RESTART},
    {"HORSE_SPUR_CHIME_FIX", "1", "0|1", RESTART},
    {"LANG", "", "ja|en-US|fr|de|it|es|zh-CN|ko|nl|pt|ru|zh-TW|en-GB|fr-CA|es-419|zh-Hans|zh-Hant|pt-BR", RESTART},
    {"OPERATION_MODE", "docked", "docked|handheld", RESTART},
    {"ASSUME_FOCUS", "1", "0|1", LIVE},   // read on every focus change (ov_system.c)
    // Sound, Controls, Menu
    {"VOLUME", "100", "0..100", LIVE},
    {"VOLUME_MUSIC", "100", "0..100", LIVE},
    {"VOLUME_SFX", "100", "0..100", LIVE},
    {"VOLUME_VOICE", "100", "0..100", LIVE},
    {"AUDIO_CHANNELS", "stereo", "auto|stereo|5.1", RESTART},
    {"AUDIO_DEVICE", "", NULL, LIVE},   // audio_mixer.c output_worker: a device name, empty for the system default
    {"MOTION", "1", "0|1", LIVE},
    {"GYRO_CALIBRATION", "1", "0|1", LIVE},
    {"GYRO_AUTO_BIAS", "0", "0|1", LIVE},
    {"RUMBLE_STRENGTH", "130", "0..300", LIVE},
    {"RUMBLE_CURVE", "0.6", "0.2..1.5", LIVE},
    // Written by the Calibrate gyro row (motion_fusion.c save_bias), not by hand; read by input.c pad_bias_select when a
    // controller connects and gyro_bias_pad names it.
    {"GYRO_BIAS_X", "", NULL, RESTART},
    {"GYRO_BIAS_Y", "", NULL, RESTART},
    {"GYRO_BIAS_Z", "", NULL, RESTART},
    {"GYRO_BIAS_PAD", "", NULL, RESTART},
    {"RUMBLE_TRIGGERS", "0", "0|1", LIVE},
    {"HD_RUMBLE", "1", "0|1", LIVE},
    {"PAD_LAYOUT", "auto", "auto|nintendo|xbox", LIVE},
    {"MENU_KEY", "f1", NULL, LIVE},
    {"MENU_ESC", "1", "0|1", LIVE},
    {"MENU_PAD", "default", NULL, LIVE},
    {"PERF_OVERLAY_KEY", "f10", NULL, LIVE},
    {"PERF_OVERLAY_PAD", "default", NULL, LIVE},
    {"PAD_BACKGROUND", "auto", "auto|0|1", RESTART},   // input.c start: SDL's background joystick events (#971, #1462)
    {"PROMPTS", "live", "nintendo|xbox|playstation|pc|auto|live", RESTART},
    {"STICK_DEADZONE", "8", "0..50", LIVE},
    {"STICK_SENS", "1", "0.1..3", RESTART},
    {"LSTICK_DEADZONE", "", "0..50", LIVE},
    {"RSTICK_DEADZONE", "", "0..50", LIVE},
    {"MOUSE_MODE", "direct", "stick|direct", LIVE},
    {"MOUSE_SENS", "1", "0..10", LIVE},
    {"MOUSE_AIM_SCALE", "1", "0.1..3", LIVE},
    {"MOUSE_STRIP_VERTICAL", "0", "0|1", LIVE},   // input.c: vertical mouse steps in D-pad quick lists (2D strip mods)
    {"MENU_CURSOR", "1", "0|1", LIVE},
    {"MAP_CLICK", "0", "0|1", LIVE},   // input.c: the left mouse button is A on the Purah Pad's map
    {"DIALOGUE_CLICK", "0", "0|1", LIVE},   // menu_cursor.c: in a dialogue box left click is B, right click A
    {"POINTER_IMAGE", "0", "0|1", LIVE},    // input_win.c / input_sdl.c: the game window's own pointer (cursor_art.c)
    {"QUICKSAVE", "0", "0|1", LIVE},        // quicksave.c: one key saves (an autosave), another loads it
    // Half-Life's keys; a key name or none
    {"QUICKSAVE_KEY", "f6", NULL, LIVE},
    {"QUICKLOAD_KEY", "f7", NULL, LIVE},
    {"EXIT_BUTTONS", "0", "0|1", RESTART},   // exit_buttons.c: Exit to Desktop on the System tab (patch set, 1.4.3)
    {"WALK_KEY", "none", NULL, LIVE},
    {"TOGGLE_ZL", "0", "0|1", LIVE},
    {"WALK_SCALE", "0.51", "0.2..0.9", LIVE},
    // freecam.c: the patch set of its hook (off: the game's camera code as shipped), then the combo and key that step it
    {"FREECAM_PATCH", "0", "0|1", RESTART},
    {"FREECAM_PAD", "none", NULL, LIVE},
    {"FREECAM_KEY", "none", NULL, LIVE},
    // Gameplay Tweaks
    {"GAMEPLAY_TWEAKS_ENABLED", "0", "0|1", LIVE},
    {"GAMEPLAY_ULTRAHAND_ROTATE", "1", "0|1", LIVE},
    {"GAMEPLAY_ULTRAHAND_C_AXIS", "1", "0|1", LIVE},
    {"GAMEPLAY_ULTRAHAND_DISTANCE", "1", "0|1", LIVE},
    {"GAMEPLAY_ITEM_WHEEL", "1", "0|1", LIVE},
    {"GAMEPLAY_ITEM_AD", "1", "0|1", LIVE},
    {"GAMEPLAY_MAP_ZOOM", "1", "0|1", LIVE},
    {"GAMEPLAY_MAP_ZOOM_SENSITIVITY", "1", "0.25..4", LIVE},
    {"GAMEPLAY_ROTATION_SENSITIVITY", "1", "0.25..4", LIVE},
    {"GAMEPLAY_DISTANCE_SENSITIVITY", "1", "0.25..4", LIVE},
    {"GAMEPLAY_ITEM_SENSITIVITY", "1", "0.25..4", LIVE},
    {"GAMEPLAY_WEAPON_WHEEL", "1", "0|1", LIVE},
    {"GAMEPLAY_WEAPON_SENSITIVITY", "1", "0.25..4", LIVE},
    {"MENU_LANG", "", "en|ru|pt-BR|zh-Hans|de|fr|es|it|nl|ja|ko|vi", LIVE},
    // plat_font_path on Linux: 1 asks fontconfig which file draws the language, 0 keeps the fixed distribution
    // paths. A rebuild of the atlas reads it, so a change shows on the next window size or language switch.
    {"MENU_FONT_FONTCONFIG", "1", "0|1", LIVE},
    {"AMIIBO_DIR", "", NULL, LIVE},
    // Discord Rich Presence (discord_rpc.c): off by default, the Game tab of the settings menu switches it.
    {"DISCORD_RPC", "0", "0|1", LIVE},
    {"DISCORD_APP_ID", "1567232599846293504", NULL, LIVE},
    {"DISCORD_IMAGE", "totk_512x512", NULL, LIVE},
    // Achievements & statistics (stats.c, ach_sound.c): on by default; the Achievements tab switches it.
    {"ACHIEVEMENTS", "1", "0|1", LIVE},
    {"ACH_SOUND", "1", "0|1", LIVE},
    {"ACH_DEMO", "0", NULL, LIVE},
    // loadwin.c: 1 keeps the console window of a game run and shows no loading window
    {"CONSOLE", "0", "0|1", RESTART},
    // the control socket for companion apps (control.c): a port, 0 off; the Menu tab switches it
    {"CONTROL", "0", NULL, LIVE},
    // Advanced: scheduling
    {"ASYNC_PREEMPT", "1", "0|1|2", RESTART},
    {"HOST_CHECKPOINT", "1", "0|1", RESTART},
    {"LOOP_CHECKPOINT", "1", "0|1", RESTART},
    {"REPLAY_ASYNC", "0", "0|1", RESTART},
    {"REPLAY_WORKERS", "0", "0..16", RESTART},
    {"REPLAY_CHUNKS", "0", "0..64", RESTART},
    {"REPLAY_CHUNK_DRAWS", "128", "1..100000", RESTART},
    {"REPLAY_STATE_CHECK", "0", "0|1", RESTART},
    {"REPLAY_SKEW_US", "0", "0..100000", RESTART},
    // With REPLAY_ASYNC: 0 drains the replay queue at nvnMemoryPoolFinalize / nvnTextureWriteTexels as before
    // (vk_backend.c vk_be_pool_fini, vk_be_write_texels) instead of queueing the teardown or the image write.
    {"REPLAY_QUEUE_POOL_FINI", "1", "0|1", RESTART},
    {"REPLAY_QUEUE_WRITE_TEXELS", "1", "0|1", RESTART},
    {"SYNC_AHEAD", "1", "0|1|check", RESTART},
    {"OQ_BATCH", "1", "0|1", RESTART},
    {"SHADOW_DEFER", "1", "0|1", RESTART},
    {"FREE_CORES", "0", "0|1", RESTART},
    {"TIMER_1MS", "1", "0|1", RESTART},
    // shaders and pipelines
    {"PIPE_WAIT", "default", "default|draw", RESTART},
    {"PIPE_SKIP", "fullscreen", "strict|any|fullscreen", RESTART},
    {"PIPE_ICON_WAIT", "1", "0|1", RESTART},
    {"BARRIER_MERGE", "1", "0|1", RESTART},
    {"ADRENO_DRIVER_WARNING", "1", "0|1", RESTART},   // vk_device.c warn_adreno_driver
    {"FEEDBACK_BOUNDS", "1", "0|1|force|check|ab", RESTART},
    {"FEEDBACK_DEPTH_FIRST", "1", "0|1|ab", RESTART},
    {"FEEDBACK_NARROW", "0", "0|1|ab", RESTART},
    {"FEEDBACK_SPLIT", "1", "0|1|ab", RESTART},
    {"FEEDBACK_SPLIT_EXACT", "1", "0|1|ab", RESTART},
    {"LIB_PREBUILD", "1", "0|1", RESTART},
    {"LIB_PREBUILD_THREADS", "", "1..64", RESTART},
    {"PIPE_PREBUILD", "1", "0|1", RESTART},
    {"PIPE_FAST_ONLY", "0", "0|1", RESTART},
    {"PREWARM_XLATE", "", "1..64", RESTART},
    {"GPL", "1", "0|1", RESTART},
    {"GPL_PUSH", "1", "0|1", RESTART},
    // textures and memory
    {"ASTC", "auto", "auto|gpu|native|cpu", RESTART},
    {"MEMORY", "auto", "auto|import|mirror|verify", RESTART},
    // vk_memory.c lazy granules: 1 copies only the 64 KiB granules of a mirror the replay uses; count and poison test it
    {"MIRROR_LAZY", "0", "0|1|count|poison", RESTART},
    {"CUBEMAP_DIV", "0", "0|1|ab", RESTART},   // frame_rate.c: throttle 1.4.3 cubemap/IBL probe updates to 30 Hz
    {"ELIDE_TEX_ISNAN", "0", "0|1", RESTART},   // vk_pipeline.c spirv_elide_tex_isnan
    {"TEX_ALIAS", "1", "0|1", RESTART},
    {"TEX_VRAM_PRESSURE", "90", "0..100", RESTART},
    {"TEX_RELEASED_MIB", "256", "0..65536", RESTART},
    {"TEX_RAW", "1", "0|1", RESTART},
    {"TEX_BLOCK_MIB", "64", "0..1024", RESTART},
    {"VMA_BLOCK_MIB", "64", "0..1024", RESTART},
    {"ASTC_BC", "", "0|1", RESTART},
    {"ASTC_BAND", "1", "0|1", RESTART},
    {"ZSTD_NATIVE", "1", "0|1", RESTART},
    {"ZSTD_CHECK", "0", "0|1", RESTART},
    // crash guards: code patch sets (recomp/patches-v*.txt) over game reads that crash on stale data
    {"OPTREF_GUARD", "1", "0|1", RESTART},
    {"ABILITY_GUARD", "1", "0|1", RESTART},
    {"REPORT_GUARD", "1", "0|1", RESTART},
    {"AUTOBUILD_GUARD", "1", "0|1", RESTART},
    {"DESTRUCT_GUARD", "1", "0|1", RESTART},
    // render fixes
    {"LOD_GUARD", "1", "0|1", RESTART},
    {"FIX_C0", "1", "0|1", RESTART},
    {"FIX_ZERO", "1", "0|1", RESTART},
    {"DEMOTE", "", "0|1", RESTART},   // vk_pipeline.c spirv_demote: 1 on AMD's own driver, else 0
    {"BIND_SKIP", "1", "0|1", RESTART},
    {"SHADER_MEMO", "1", "0|1", RESTART},
    {"PIPE_MEMO", "1", "0|1", RESTART},
    {"MEMX", "1", "0|1|check", RESTART},
    // The group switches (GROUPS below): a member read takes its group's row when the group is unset (cfg_get)
    {"BIND_INC", "1", "0|1|check|ab", RESTART},
    {"BIND_FAST", "1", "0|1|check|ab", RESTART},
    {"UBO_LEAN", "1", "0|1|check|ab", RESTART},
    {"DRAW_MEMO", "1", "0|1|check|ab", RESTART},
    {"DRAW_RUNS", "1", "0|1|ab", RESTART},
    {"USNAP_FAST", "1", "0|1|check|ab", RESTART},
    {"USNAP_WORKER", "0", "0|1|ab", RESTART},
    {"RESTART_ACCESS", "1", "0|1|ab", RESTART},   // vk_exec.c: Intel GPUs on the feedback restart path only
    {"PIPE_KEEP", "1", "0|1|check|ab", RESTART},
    {"PIPE_WAYS", "1", "0|1|ab", RESTART},
    {"PROG_TRIM", "1", "0|1|check|ab", RESTART},
    {"REC_COPY", "1", "0|1|check|ab", RESTART},
    {"TEX_MEMO", "1", "0|1", RESTART},
    {"TEXCHK_PUSH", "1", "0|1|check|ab", RESTART},
    {"VB_USED", "1", "0|1", RESTART},
    {"DESC_TEMPLATE", "1", "0|1", RESTART},
    {"PUSH_SKIP", "1", "0|1", RESTART},
    {"SPLIT_DRAWS", "64", "0..1000", RESTART},
    {"SPLIT_US", "1000", "0..20000", RESTART},
    {"SPLIT_VISIBILITY", "1", "0|1|ab", RESTART},
    // Vulkan
    {"VK_VALIDATION", "0", "0|1", RESTART},
    {"VK_DYN_VERTEX", "", "0|1", RESTART},
    {"VK_DYN_A2C", "", "0|1", RESTART},
    {"VK_SUBGROUP_PIN", "1", "0|1", RESTART},
    // diagnostics
    {"TRACE", "", NULL, RESTART},
    {"FLIGHT", "0", "0|1", RESTART},
    {"FLIGHT_SPIKE_MS", "100", "0..60000", RESTART},
    {"WB_FENCE_LIMIT", "65536", "0..1073741824", RESTART},
    {"WB_MERGE", "1", "0|1", RESTART},
    {"WB_EXACT", "1", "0|1", RESTART},
    {"WB_FAST", "1", "0|1", RESTART},
    {"WB_GRASS_LAG", "1", "0|1", RESTART},   // vk_texture.c: previous grass cut map; 0 keeps only the newest copy
    {"WB_EAGER", "1", "0|1|check", RESTART},   // vk_texture.c: part of sync_ahead; 0 and check for comparing
    {"PASS_CRUMBS", "", "0|1", RESTART},   // vk_crumbs.c pass marks; unset: VK_AMD_buffer_marker, host-side recording elsewhere
    {"ADDR_REPORT", "0", "0|1", RESTART},   // vk_device.c GPU address map for device faults
    {"PLUGIN_TRACE", "0", "0|1", RESTART},   // plugin_init.c: the first call of each mod plugin hook entry
    {"INPUT_RECORD", "", NULL, RESTART},
};

static int is_known(const char *key) {
    for (size_t i = 0; i < sizeof known / sizeof *known; i++)
        if (!strcmp(known[i], key)) return 1;
    return !strncmp(key, "CHEAT_", 6);   // cheats.c and the cheat patch sets (tools/cheats.py)
}

static void clear(void) {
    for (int i = 0; i < n_entries; i++) free(entries[i].key), free(entries[i].value);
    n_entries = 0;
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = 0;
    return s;
}

// The upper-case key without the prefix, in place.
static char *norm_key(char *key) {
    for (char *p = key; *p; p++) *p = (char)toupper((unsigned char)*p);
    return strncmp(key, PREFIX, PREFIX_LEN) ? key : key + PREFIX_LEN;
}

// Enhanced-branch haptics keys that may remain in a shared totk.ini: preserve silently without warning spam.
static int is_compat_ignored(const char *key) {
    static const char *const compat[] = {
        "HAPTICS_ADAPTIVE_TRIGGERS", "HAPTICS_BODY", "HAPTICS_CLIMB", "HAPTICS_MODE",
        "HAPTICS_SENSOR_PRIORITY", "HAPTICS_SPEAKER", "HAPTICS_TRIGGER_VIBRATION",
        "HAPTICS_WALK", "SPEAKER_ROUTING", "VCM_SPEAKER_COUPLING",
    };
    for (size_t i = 0; i < sizeof compat / sizeof *compat; i++)
        if (!strcmp(key, compat[i])) return 1;
    return 0;
}

static void add(char *key, char *value, int line) {
    key = norm_key(key);
    size_t vl = strlen(value);
    if (vl >= 2 && value[0] == '"' && value[vl - 1] == '"') value[vl - 1] = 0, value++;
    if (!*key) return;
    if (!is_known(key) && !is_compat_ignored(key)) rt_log("cfg: totk.ini line %d: unknown key '%s'", line, key);
    if (!*value) return;   // "key =" leaves the setting at its default
    for (int i = 0; i < n_entries; i++)
        if (!strcmp(entries[i].key, key)) {   // a repeated key: the later line wins
            free(entries[i].value);
            entries[i].value = strdup(value);
            return;
        }
    if (n_entries == CFG_MAX_KEYS) return;
    entries[n_entries++] = (CfgEntry){strdup(key), strdup(value), 0, 0};
}

// 0.1.9 had the Xbox prompts as a pad layout: pad_layout = xbox_prompts is pad_layout = nintendo with prompts = xbox.
// Read as those two, which the menu shows and the next cfg_save writes; a prompts line of the file's own wins. The
// value still works from the environment (input_pad_layout_pick, input_prompts_pick).
static void migrate(void) {
    CfgEntry *layout = NULL, *prompts = NULL;
    for (int i = 0; i < n_entries; i++) {
        if (!strcmp(entries[i].key, "PAD_LAYOUT")) layout = &entries[i];
        if (!strcmp(entries[i].key, "PROMPTS")) prompts = &entries[i];
    }
    if (!layout || strcasecmp(layout->value, "xbox_prompts")) return;
    free(layout->value);
    layout->value = strdup("nintendo");
    layout->dirty = 1;
    if (!prompts && n_entries < CFG_MAX_KEYS) entries[n_entries++] = (CfgEntry){strdup("PROMPTS"), strdup("xbox"), 1, 0};
    rt_log("cfg: totk.ini pad_layout = xbox_prompts is read as pad_layout = nintendo and prompts = %s",
           prompts ? prompts->value : "xbox");
}

// The setup accepts CR, LF and CRLF. Use the same boundaries when reading settings and editing the file.
static size_t line_size(const char *s, size_t n, size_t *body) {
    size_t i = 0;
    while (i < n && s[i] != '\r' && s[i] != '\n') i++;
    *body = i;
    if (i < n && s[i] == '\r') i++;
    if (i < n && s[i] == '\n') i++;
    return i;
}

int cfg_load(const char *path) {
    clear();
    uint64_t size = 0;
    uint8_t *data = plat_file_read(path, &size);
    if (!data) return 0;
    char *p = (char *)data;
    if (size >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3)) p += 3;   // editors add a BOM
    const char *end = (char *)data + size;
    for (int line = 1; p < end && *p; line++) {
        size_t body, span = line_size(p, (size_t)(end - p), &body);
        p[body] = 0;
        char *s = trim(p);
        char *eq = strchr(s, '=');
        if (*s && *s != '#' && *s != ';' && *s != '[') {
            if (!eq) rt_log("cfg: totk.ini line %d: no '=' in '%s'", line, s);
            else {
                *eq = 0;
                add(trim(s), trim(eq + 1), line);
            }
        }
        p += span;
    }
    free(data);
    migrate();
    return 1;
}

// ---- device profiles: defaults for a known machine, below the environment and totk.ini and above the table, so any
// key the player sets wins and resetting a key in the menu returns to the profile's value. TOTK_DEVICE_PROFILE = auto
// (default: the Steam Deck when the firmware says so), desktop (none) or deck.
//
// The Steam Deck (LCD Jupiter, OLED Galileo; 1280x800, 16:10, 4 Zen 2 cores, RDNA 2 with 8 CUs sharing 16 GB): the game
// at the screen's 1280x800 with its own 5/6 scene (the aspect patch gives the camera its 16:10, resolution.c, and the
// romfs-patches-1280x800 overlay the HUD's);
// fullscreen and vsync, as gamescope composes Game Mode; Steam Deck LCD (Jupiter) is 60 Hz (40-60 Hz, default 40 fps)
// while Steam Deck OLED (Galileo) is 90 Hz (default 45 fps, evenly dividing 90 Hz at 2 refreshes per frame).
// Starting points to replace with measured ones (docs/tester-guide.md, Steam Deck).
static const struct { const char *key, *value; } DECK[] = {
    {"FULLSCREEN", "1"}, {"WINDOW_SIZE", "1280x800"}, {"OUTPUT_RES", "1280x800"}, {"RENDER_SCALE", "game"},
    {"VK_PRESENT", "fifo"}, {"FPS_LIMIT", "40"},
};
static int profile = -1;   // 0 none, 1 Steam Deck (LCD/generic), 2 Steam Deck OLED (Galileo)

static int read_line(const char *path, char *out, size_t n) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int ok = fgets(out, (int)n, f) != NULL;
    fclose(f);
    out[ok ? strcspn(out, "\r\n") : 0] = 0;
    return ok;
}

// The Steam Deck: Valve's board, product Galileo (OLED, 2) or Jupiter (LCD, 1) under /sys/class/dmi/id; checked before
// SteamDeck=1 so OLED still resolves to 2 when Steam sets SteamDeck=1.
static int on_steam_deck(void) {
    char vendor[64], product[64];
    if (read_line("/sys/class/dmi/id/board_vendor", vendor, sizeof vendor) && !strcmp(vendor, "Valve") &&
        read_line("/sys/class/dmi/id/product_name", product, sizeof product)) {
        if (!strcmp(product, "Galileo")) return 2;
        if (!strcmp(product, "Jupiter")) return 1;
    }
    const char *env = getenv("SteamDeck");
    return env && !strcmp(env, "1") ? 1 : 0;
}

static const char *raw_get(const char *name);

static int profile_of(void) {
    int p = __atomic_load_n(&profile, __ATOMIC_ACQUIRE);
    if (p >= 0) return p;
    const char *set = raw_get(PREFIX "DEVICE_PROFILE");
    if (set && !strcmp(set, "deck")) p = 1;
    else if (set && *set && strcmp(set, "auto")) p = 0;
    else p = on_steam_deck();
    __atomic_store_n(&profile, p, __ATOMIC_RELEASE);
    return p;
}

const char *cfg_device_profile(void) { return profile_of() ? "deck" : "desktop"; }

// Performance switches that only make sense together are set as one group switch (docs/settings.md). The runtime
// keeps reading each member under its own key (cfg_get("TOTK_SHADER_KEY"), rt_knob("SHADER_KEY")), and the code's
// comments name the members by those keys; raw_get resolves a member key to its group's, so every member takes the
// group's value and a member key set in the environment or totk.ini does nothing (the members are not in known[]). A
// group that keeps a member's name (TOTK_USNAP_FAST, TOTK_BIND_FAST) is not listed for that member. A group neither
// the environment nor totk.ini sets (or sets empty) takes its metas[] row's default: cfg_get answers the group key and
// each member key with it, so a member's own fallback (rt_knob's def) never applies and one row turns a group on or
// off by default. One member reads
// the group's value differently: bind_dirty (vk_exec_draw.c bind_inc_base) runs its own check, which is bind_inc's
// check, only under TOTK_BIND_INC=check, where TOTK_BIND_FAST 1 and check both mean check; elsewhere TOTK_BIND_FAST=check
// runs bind_dirty on (1), so bind_fast's and slot_desc's checks have the sparse path to compare with.
static const struct { const char *member, *group; } GROUPS[] = {
    {PREFIX "SHADER_KEY", PREFIX "DRAW_MEMO"},
    {PREFIX "FB_KEY", PREFIX "DRAW_MEMO"},
    {PREFIX "DRAWREST", PREFIX "DRAW_MEMO"},
    {PREFIX "USNAP_HINT", PREFIX "USNAP_FAST"},
    {PREFIX "USNAP_BINDS", PREFIX "USNAP_FAST"},
    {PREFIX "PIPE_KEYGEN", PREFIX "PIPE_KEEP"},
    {PREFIX "PIPE_VI", PREFIX "PIPE_KEEP"},
    {PREFIX "PROG_OBJ", PREFIX "PROG_TRIM"},
    {PREFIX "DRAWTRIM", PREFIX "PROG_TRIM"},
    {PREFIX "BIND_DIRTY", PREFIX "BIND_FAST"},
    {PREFIX "SLOT_DESC", PREFIX "BIND_FAST"},
    {PREFIX "DESCWRITE", PREFIX "REC_COPY"},
    {PREFIX "MAINCOPY", PREFIX "REC_COPY"},
    {PREFIX "ENDHAND", PREFIX "REC_COPY"},
};

static const char *group_of(const char *name) {
    for (size_t i = 0; i < sizeof GROUPS / sizeof *GROUPS; i++)
        if (!strcasecmp(GROUPS[i].member, name)) return GROUPS[i].group;
    return name;
}

// The group key (TOTK_DRAW_MEMO, ...) of a group key or a member key, else NULL.
static const char *group_key(const char *name) {
    for (size_t i = 0; i < sizeof GROUPS / sizeof *GROUPS; i++)
        if (!strcasecmp(GROUPS[i].member, name) || !strcasecmp(GROUPS[i].group, name)) return GROUPS[i].group;
    return NULL;
}

static const char *raw_get(const char *name) {
    if (!strncmp(name, PREFIX, PREFIX_LEN)) name = group_of(name);
    const char *e = getenv(name);
    if (e || strncmp(name, PREFIX, PREFIX_LEN)) return e;
    int n = __atomic_load_n(&n_entries, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++)
        if (!strcasecmp(entries[i].key, name + PREFIX_LEN)) return __atomic_load_n(&entries[i].value, __ATOMIC_ACQUIRE);
    return NULL;
}

// ---- the screen's shape (desktop): a primary display of another shape than 16:9 gives output_res a default of that
// shape while neither the environment nor totk.ini sets it, so the first start fills the screen instead of a 16:9
// picture between black bars. The sizes are the ones the installer lays the HUD out for (installer/steps.py
// ASPECT_SIZES, ui/menu.cpp row_output_res): of the display's shape within 1%, the smallest at least 1080 high that fits
// the display, else the largest that fits. A 16:9 display, an unknown one or one of another shape keeps 1920x1080.
// Xbox, PlayStation and keyboard prompts need their folder for that size's shape too (romfs-patches-<style>-<w>x<h>,
// written by installer/steps.py Shapes for the style totk.ini selects and the connected displays' shapes): they
// keep 1920x1080 when it is missing, as in a source build without make_romfs_patches.py --prompts <style> --aspect or
// after a switch of prompts in the menu, where a default of another shape would trade the prompts the player chose for
// the Switch ones.
static const unsigned SHAPED[][2] = {
    {2560, 1080}, {3440, 1440}, {3840, 1600}, {5120, 2160},             // 21:9
    {3840, 1080}, {5120, 1440}, {7680, 2160},                           // 32:9
    {1280, 800}, {1680, 1050}, {1920, 1200}, {2560, 1600},              // 16:10
    {1920, 1280}, {2160, 1440}, {2256, 1504}, {2880, 1920}, {3000, 2000}, // 3:2
    {1440, 1080}, {1600, 1200}, {2048, 1536}, {2732, 2048},             // 4:3 (CRT monitors, iPads)
    {2340, 1080}, {3120, 1440}, {2400, 1080}, {3200, 1440},             // 19.5:9 and 20:9 (phones, streamed)
};

// The shapes a UI layout can be made for (tools/ultrawide_layout.py works on any aspect ratio between these): from 4:3
// to 32:9, 1% either side. A shape between them that SHAPED does not list takes a folder of its own exact size.
#define SHAPE_MIN (4.0 / 3.0 * 0.99)
#define SHAPE_MAX (32.0 / 9.0 * 1.01)

// The folder size of w x h's shape: of SHAPED within 1% of its aspect ratio, the closest, the first of equal ones
// (5120x2160 takes 2560x1080). The UI layout depends on the aspect ratio alone (tools/ultrawide_layout.py apply), so
// the setup writes one romfs-patches-<w>x<h> per shape, named after this size (installer/screens.py shape_size, the
// same rule), and romfs.c overlay_init looks for it. A shape SHAPED does not list but within SHAPE_MIN..SHAPE_MAX (a
// phone's 13:6 screen streamed to, say) is its own folder, w x h itself, which the setup and the game's background
// generator make as they make the listed ones. 0 for 16:9 and outside that range (portrait screens).
int cfg_shape_size(unsigned w, unsigned h, unsigned out[2]) {
    if (!w || !h) return 0;
    double r = (double)w / h, err = 0;
    if (fabs(r / (16.0 / 9.0) - 1) <= 0.01) return 0;
    int best = -1;
    for (int i = 0; i < (int)(sizeof SHAPED / sizeof *SHAPED); i++) {
        double e = fabs((double)SHAPED[i][0] / SHAPED[i][1] / r - 1);
        if (e <= 0.01 && (best < 0 || e < err)) best = i, err = e;
    }
    if (best >= 0) {
        out[0] = SHAPED[best][0], out[1] = SHAPED[best][1];
        return 1;
    }
    if (r < SHAPE_MIN || r > SHAPE_MAX) return 0;
    out[0] = w, out[1] = h;
    return 1;
}

static char screen_res[16];   // set once by cfg_init, "" for none
// Which pad and keyboard prompts' folders have a manifest at screen_res's shape (<folder>-<screen_res>; set once by
// cfg_init): the folders input_map.c input_prompts_folder names
#define SCREEN_FOLDERS 6
static const char *const screen_folders[SCREEN_FOLDERS] = {"romfs-patches-xbox", "romfs-patches-xbox-label",
                                                           "romfs-patches-playstation", "romfs-patches-playstation-xbox",
                                                           "romfs-patches-pc", "romfs-patches-live"};
static int screen_prompts[SCREEN_FOLDERS];

// Whether the prompts in effect have their folder at screen_res: the folder input_map.c input_prompts_pick and
// input_prompts_folder pick at start. The game's own prompts need none.
static int shape_keeps_prompts(void) {
    const char *layout = raw_get(PREFIX "PAD_LAYOUT");
    const char *want = input_prompts_folder(input_prompts_pick(raw_get(PREFIX "PROMPTS"), layout), layout);
    for (int i = 0; want && i < SCREEN_FOLDERS; i++)
        if (!strcmp(screen_folders[i], want)) return screen_prompts[i];
    return 1;
}

static void screen_default(void) {
    int sw, sh;
    if (!plat_screen_size(&sw, &sh)) return;
    double r = (double)sw / sh;
    if (fabs(r / (16.0 / 9.0) - 1) <= 0.01) return;
    int best = -1, fit = -1;
    for (int i = 0; i < (int)(sizeof SHAPED / sizeof *SHAPED); i++) {
        unsigned w = SHAPED[i][0], h = SHAPED[i][1];
        if (fabs((double)w / h / r - 1) > 0.01 || w > (unsigned)sw || h > (unsigned)sh) continue;
        if (fit < 0 || w > SHAPED[fit][0]) fit = i;   // the largest that fits
        if (h >= 1080 && (best < 0 || w < SHAPED[best][0])) best = i;
    }
    if (best < 0) best = fit;
    if (best < 0) return;
    snprintf(screen_res, sizeof screen_res, "%ux%u", SHAPED[best][0], SHAPED[best][1]);
    for (int i = 0; i < SCREEN_FOLDERS; i++)
        screen_prompts[i] = romfs_shaped_prompts_ready(screen_folders[i], SHAPED[best][0], SHAPED[best][1]);
    if (!raw_get(PREFIX "OUTPUT_RES") && shape_keeps_prompts())
        rt_log("cfg: the display is %dx%d: output_res defaults to %s, its shape (totk.ini output_res sets another)", sw,
               sh, screen_res);
}

int cfg_screen_size(unsigned out[2]) {
    unsigned w = 0, h = 0;
    if (raw_get(PREFIX "OUTPUT_RES") || !screen_res[0] || sscanf(screen_res, "%ux%u", &w, &h) != 2) return 0;
    out[0] = w, out[1] = h;
    return 1;
}

const char *cfg_get(const char *name) {
    const char *v = raw_get(name);
    if (strncmp(name, PREFIX, PREFIX_LEN)) return v;
    if (!v || !*v) {   // an unset group: its metas[] default, for every member (GROUPS)
        const char *g = group_key(name);
        const CfgMeta *m = g ? cfg_meta(g) : NULL;
        if (m) return m->def;
    }
    if (v) return v;
    int p = profile_of();
    if (!p)
        return screen_res[0] && !strcasecmp(name + PREFIX_LEN, "OUTPUT_RES") && shape_keeps_prompts() ? screen_res
                                                                                                         : NULL;
    if (p == 2 && !strcasecmp(name + PREFIX_LEN, "FPS_LIMIT")) return "45";
    for (size_t i = 0; i < sizeof DECK / sizeof *DECK; i++)
        if (!strcasecmp(DECK[i].key, name + PREFIX_LEN)) return DECK[i].value;
    return NULL;
}

// Whether name's value comes from the player (the environment or totk.ini), not a profile or the table.
int cfg_is_set(const char *name) { return raw_get(name) != NULL; }

unsigned cfg_version(void) { return __atomic_load_n(&version, __ATOMIC_ACQUIRE); }

int cfg_from_env(const char *name) { return getenv(name) != NULL; }

void cfg_set(const char *name, const char *value) {
    if (strncmp(name, PREFIX, PREFIX_LEN) || !value) return;
    char key[64];
    snprintf(key, sizeof key, "%s", name + PREFIX_LEN);
    for (char *p = key; *p; p++) *p = (char)toupper((unsigned char)*p);
    plat_mutex_lock(&set_lock);
    int i = 0, n = n_entries;
    while (i < n && strcmp(entries[i].key, key)) i++;
    if (i < n) {
        if (!entries[i].value || strcmp(entries[i].value, value)) {
            __atomic_store_n(&entries[i].value, strdup(value), __ATOMIC_RELEASE);   // the old string stays for readers
            entries[i].dirty = 1;
        }
        entries[i].removed = 0;   // a value set after cfg_reset replaces the line instead of deleting it
    } else if (n < CFG_MAX_KEYS) {
        entries[n] = (CfgEntry){strdup(key), strdup(value), 1, 0};
        __atomic_store_n(&n_entries, n + 1, __ATOMIC_RELEASE);
    }
    __atomic_add_fetch(&version, 1, __ATOMIC_RELEASE);
    plat_mutex_unlock(&set_lock);
}

int cfg_reset(const char *const *keys, int n) {
    int done = 0;
    plat_mutex_lock(&set_lock);
    for (int k = 0; k < n; k++) {
        char key[64], var[80];
        snprintf(key, sizeof key, "%s", keys[k]);
        const char *name = norm_key(key);
        snprintf(var, sizeof var, PREFIX "%s", name);
        if (getenv(var)) continue;   // the environment wins; the file line stays
        int i = 0;
        while (i < n_entries && strcmp(entries[i].key, name)) i++;
        if (i == n_entries) {   // no value in memory ("key =" in the file): the line still has to go
            if (i == CFG_MAX_KEYS) continue;
            entries[i] = (CfgEntry){strdup(name), NULL, 0, 1};
            __atomic_store_n(&n_entries, i + 1, __ATOMIC_RELEASE);
        } else if (entries[i].value) {
            __atomic_store_n(&entries[i].value, NULL, __ATOMIC_RELEASE);   // the old string stays for readers
            entries[i].dirty = 0;
            entries[i].removed = 1;   // cfg_save_to deletes the key's lines
            done++;
        } else {
            entries[i].removed = 1;
        }
    }
    if (done) __atomic_add_fetch(&version, 1, __ATOMIC_RELEASE);
    plat_mutex_unlock(&set_lock);
    return done;
}

int cfg_last_save_ok(void) { return __atomic_load_n(&save_ok, __ATOMIC_ACQUIRE); }

void cfg_each_active(void (*cb)(const char *key, const char *value, int from_env, void *ctx), void *ctx) {
    int n = __atomic_load_n(&n_entries, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++) {
        const char *v = __atomic_load_n(&entries[i].value, __ATOMIC_ACQUIRE);
        if (v) cb(entries[i].key, v, 0, ctx);
    }
    for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
        char var[80];
        snprintf(var, sizeof var, PREFIX "%s", known[i]);
        const char *e = getenv(var);
        if (e) cb(known[i], e, 1, ctx);
    }
}

const CfgMeta *cfg_meta(const char *key) {
    char k[64];
    snprintf(k, sizeof k, "%s", key);
    const char *name = norm_key(k);
    for (size_t i = 0; i < sizeof metas / sizeof *metas; i++)
        if (!strcmp(metas[i].key, name)) return &metas[i];
    return NULL;
}

const CfgMeta *cfg_meta_at(int i) { return i >= 0 && (size_t)i < sizeof metas / sizeof *metas ? &metas[i] : NULL; }

const char *cfg_value(const char *name) {
    const char *e = cfg_get(name);
    if (e && *e) return e;
    const CfgMeta *m = cfg_meta(name);
    if (!m) rt_fatal("cfg: %s has no row in the settings table", name);
    return m->def;
}

// Check both components before narrowing. Scanning straight into a 32-bit integer can turn a huge
// dimension into a valid preset, and accepting a prefix lets the menu and the renderer disagree.
static int parse_display_size(const char *text, int window, unsigned out[2]) {
    char *end;
    long w = strtol(text, &end, 10);
    if (end == text || *end != 'x' || w < (window ? 640 : 1280) || w > 7680) return 0;
    const char *height = end + 1;
    long h = strtol(height, &end, 10);
    if (end == height || *end || h < (window ? 360 : 720) || h > 4320) return 0;
    out[0] = (unsigned)w;
    out[1] = (unsigned)h;
    return 1;
}

int cfg_display_size(const char *name, unsigned out[2]) {
    int window = !strcmp(name, "TOTK_WINDOW_SIZE");
    if (parse_display_size(cfg_value(name), window, out)) return 1;
    parse_display_size(cfg_meta(name)->def, window, out);
    return 0;
}

// The row's default as a number, for a set value that does not parse.
static double default_number(const char *name) {
    return strtod(cfg_meta(name)->def, NULL);
}

double cfg_double(const char *name) {
    const char *v = cfg_value(name);
    char *end;
    double d = strtod(v, &end);
    return end == v || *end || !isfinite(d) ? default_number(name) : d;
}

int cfg_int(const char *name) {
    const char *v = cfg_value(name);
    char *end;
    long long l = strtoll(v, &end, 10);
    return end == v || *end || l < INT_MIN || l > INT_MAX ? (int)default_number(name) : (int)l;
}

int cfg_bool(const char *name) { return strcmp(cfg_value(name), "0") != 0; }

int cfg_perf_overlay_pad_enabled(void) {
    return strcasecmp(cfg_value("TOTK_PERF_OVERLAY_PAD"), "none") != 0;
}

// ---- cfg_save: the file as lines, each with its line ending
typedef struct { const char *s; size_t n, body; } Line;   // n includes the line ending, body excludes it

static int line_count(const char *p, size_t size) {
    int n = 0;
    for (size_t at = 0, body; at < size; n++) at += line_size(p + at, size - at, &body);
    return n;
}

// The line's text without its ending, BOM and surrounding blanks, into out.
static void line_text(const Line *l, int first, char *out, size_t cap) {
    size_t n = l->body;
    const char *s = l->s;
    if (first && n >= 3 && !memcmp(s, "\xEF\xBB\xBF", 3)) s += 3, n -= 3;
    if (n >= cap) n = cap - 1;
    memcpy(out, s, n);
    out[n] = 0;
    char *t = trim(out);
    memmove(out, t, strlen(t) + 1);
}

// The key of a "key = value" line (comment = 0) or of a commented "# key = value" line (comment = 1), normalised,
// into key; 0 when the line is not one.
static int line_key(const char *text, int comment, char *key, size_t cap) {
    if (comment) {
        if (*text != '#' && *text != ';') return 0;
        text++;
        while (*text == ' ' || *text == '\t') text++;
    }
    if (!*text || *text == '#' || *text == ';' || *text == '[') return 0;
    const char *eq = strchr(text, '=');
    if (!eq) return 0;
    size_t n = (size_t)(eq - text);
    while (n && (text[n - 1] == ' ' || text[n - 1] == '\t')) n--;
    if (!n || n >= cap) return 0;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)text[i]) && text[i] != '_') return 0;
    char tmp[128];
    memcpy(tmp, text, n);
    tmp[n] = 0;
    snprintf(key, cap, "%s", norm_key(tmp));
    return 1;
}

// The section name of a "[name]" line, lower-case, into out; 0 when the line is not one.
static int line_section(const char *text, char *out, size_t cap) {
    if (*text != '[') return 0;
    const char *e = strchr(text, ']');
    if (!e) return 0;
    char tmp[128];
    size_t n = (size_t)(e - text - 1);
    if (n >= sizeof tmp) n = sizeof tmp - 1;
    memcpy(tmp, text + 1, n);
    tmp[n] = 0;
    snprintf(out, cap, "%s", trim(tmp));
    for (char *p = out; *p; p++) *p = (char)tolower((unsigned char)*p);
    return 1;
}

typedef struct { char *buf; size_t n, cap; } Out;
static void put(Out *o, const char *s, size_t n) {
    if (o->n + n + 1 > o->cap) {
        o->cap = (o->n + n + 1) * 2;
        o->buf = realloc(o->buf, o->cap);
        if (!o->buf) rt_fatal("cfg: out of memory writing totk.ini");
    }
    memcpy(o->buf + o->n, s, n);
    o->n += n;
}
static void puts_(Out *o, const char *s) { put(o, s, strlen(s)); }

static const char *section_of(const char *key) {
    for (size_t i = 0; i < sizeof sections / sizeof *sections; i++)
        if (!strcmp(sections[i].key, key)) return sections[i].section;
    if (!strncmp(key, "CHEAT_", 6)) return "cheats";   // cheats.c: one key per cheat of the cheat file
    return NULL;
}

// "key = value" + eol for entry e (key lower-case)
static void put_entry(Out *o, const CfgEntry *e, const char *eol) {
    char k[64];
    snprintf(k, sizeof k, "%s", e->key);
    for (char *p = k; *p; p++) *p = (char)tolower((unsigned char)*p);
    puts_(o, k);
    puts_(o, " = ");
    puts_(o, e->value);
    puts_(o, eol);
}

int cfg_save_to(const char *path) {
    plat_mutex_lock(&set_lock);
    int n = n_entries, any = 0;
    for (int i = 0; i < n; i++) any |= entries[i].dirty | entries[i].removed;
    if (!any) {
        __atomic_store_n(&save_ok, 1, __ATOMIC_RELEASE);
        plat_mutex_unlock(&set_lock);
        return 1;
    }
    uint64_t size = 0;
    uint8_t *data = plat_file_read(path, &size);
    if (!data && plat_file_exists(path) && plat_file_size(path) != 0) {
        // the file is there but unreadable (locked, transient error): rebuilding it from nothing would lose its lines
        rt_log("cfg: cannot read %s, nothing written", path);
        __atomic_store_n(&save_ok, 0, __ATOMIC_RELEASE);
        plat_mutex_unlock(&set_lock);
        return 0;
    }
    const char *text = data ? (const char *)data : "";
    int nl = data ? line_count(text, size) : 0;
    Line *lines = calloc((size_t)nl + 1, sizeof *lines);
    // after[i]: entries to write after line i (-1 = none); replace[i]: the entry whose value line i now carries
    int *replace = malloc(sizeof(int) * ((size_t)nl + 1)), *after_key = malloc(sizeof(int) * (size_t)(n + 1));
    char *drop = calloc((size_t)nl + 1, 1);   // lines of a reset key
    if (!lines || !replace || !after_key || !drop) rt_fatal("cfg: out of memory writing totk.ini");
    size_t at = 0;
    const char *eol = "\n";   // new lines follow the first ending; existing lines retain their own
    for (int i = 0; i < nl; i++) {
        size_t body, span = line_size(text + at, size - at, &body);
        lines[i] = (Line){text + at, span, body};
        if (i == 0 && span > body) eol = span - body == 2 ? "\r\n" : text[body] == '\r' ? "\r" : "\n";
        at += span;
        replace[i] = -1;
    }
    char t[1024], k[128], sec[128];
    for (int e = 0; e < n; e++) {
        after_key[e] = -2;   // -2 clean, -1 append in a new section at the end, >= 0 insert after that line
        if (entries[e].removed)
            for (int i = 0; i < nl; i++) {
                line_text(&lines[i], i == 0, t, sizeof t);
                if (line_key(t, 0, k, sizeof k) && !strcmp(k, entries[e].key)) drop[i] = 1;
            }
        if (!entries[e].dirty) continue;
        int last = -1;
        for (int i = 0; i < nl; i++) {
            line_text(&lines[i], i == 0, t, sizeof t);
            if (line_key(t, 0, k, sizeof k) && !strcmp(k, entries[e].key)) last = i;
        }
        if (last >= 0) {
            replace[last] = e;
            continue;
        }
        const char *want = section_of(entries[e].key);
        int in = 0, example = -1, tail = -1;
        for (int i = 0; i < nl && want; i++) {
            line_text(&lines[i], i == 0, t, sizeof t);
            if (line_section(t, sec, sizeof sec)) {
                in = !strcmp(sec, want);
                if (in) tail = i;
                continue;
            }
            if (!in) continue;
            if (*t) tail = i;
            if (line_key(t, 1, k, sizeof k) && !strcmp(k, entries[e].key)) example = i;
        }
        after_key[e] = example >= 0 ? example : tail;
    }
    Out o = {0};
    for (int i = 0; i < nl; i++) {
        if (drop[i]) {
            // A reset removes the key, not the file's UTF-8 marker.
            if (i == 0 && size >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3)) put(&o, text, 3);
        } else if (replace[i] >= 0) {
            // keep the line's indentation and key spelling, put the new value after " = "
            const char *s = lines[i].s;
            size_t len = lines[i].n;
            if (i == 0 && len >= 3 && !memcmp(s, "\xEF\xBB\xBF", 3)) put(&o, s, 3), s += 3, len -= 3;
            const char *eq = memchr(s, '=', len);
            size_t kn = (size_t)(eq - s);
            while (kn && (s[kn - 1] == ' ' || s[kn - 1] == '\t')) kn--;
            put(&o, s, kn);
            puts_(&o, " = ");
            puts_(&o, entries[replace[i]].value);
            put(&o, lines[i].s + lines[i].body, lines[i].n - lines[i].body);
        } else {
            put(&o, lines[i].s, lines[i].n);
        }
        for (int e = 0; e < n; e++)
            if (after_key[e] == i) {
                if (o.n && o.buf[o.n - 1] != '\n' && o.buf[o.n - 1] != '\r') puts_(&o, eol);
                put_entry(&o, &entries[e], eol);
            }
    }
    // keys whose section the file lacks: one new section each, at the end
    for (int e = 0; e < n; e++) {
        if (after_key[e] != -1) continue;
        const char *want = section_of(entries[e].key);
        if (o.n && o.buf[o.n - 1] != '\n' && o.buf[o.n - 1] != '\r') puts_(&o, eol);
        if (want) {
            if (o.n) puts_(&o, eol);
            puts_(&o, "[");
            puts_(&o, want);
            puts_(&o, "]");
            puts_(&o, eol);
        }
        put_entry(&o, &entries[e], eol);
        // the following keys of the same new section go right after this one
        for (int f = e + 1; f < n && want; f++)
            if (after_key[f] == -1 && section_of(entries[f].key) && !strcmp(section_of(entries[f].key), want)) {
                put_entry(&o, &entries[f], eol);
                after_key[f] = -3;
            }
    }
    int ok = plat_file_write_atomic(path, o.buf ? o.buf : "", o.n);
    if (ok)
        for (int e = 0; e < n; e++) entries[e].dirty = entries[e].removed = 0;
    else
        rt_log("cfg: cannot write %s", path);
    __atomic_store_n(&save_ok, ok ? 1 : 0, __ATOMIC_RELEASE);
    free(o.buf);
    free(drop);
    free(after_key);
    free(replace);
    free(lines);
    free(data);
    plat_mutex_unlock(&set_lock);
    return ok;
}

static char ini_path[1024];

static int find_ini(void) {
    if (ini_path[0]) return 1;
    char path[1024];
    if (!plat_exe_path(path, sizeof path)) return 0;
    char *cut = plat_last_sep(path);
    if (!cut) cut = strrchr(path, '/');
    if (!cut || cut + 10 >= path + sizeof path) return 0;
    strcpy(cut + 1, "totk.ini");
    snprintf(ini_path, sizeof ini_path, "%s", path);
    return 1;
}

int cfg_save(void) {
    if (find_ini()) return cfg_save_to(ini_path);
    __atomic_store_n(&save_ok, 0, __ATOMIC_RELEASE);
    return 0;
}

static void load_ini(void) {
    if (!find_ini()) return;
    if (!cfg_load(ini_path)) {
        rt_log("cfg: no settings file at %s", ini_path);
        return;
    }
    rt_log("cfg: read %s: %d keys", ini_path, n_entries);
    for (int i = 0; i < n_entries; i++) {
        char var[128];
        snprintf(var, sizeof var, PREFIX "%s", entries[i].key);
        if (getenv(var)) rt_log("cfg: %s is set in the environment and overrides totk.ini", var);
    }
}

void cfg_init(void) {
    load_ini();
    if (!profile_of()) screen_default();
    if (profile_of())
        rt_log("cfg: device profile Steam Deck%s: defaults for the keys totk.ini does not set (TOTK_DEVICE_PROFILE=desktop "
               "turns it off)", profile_of() == 2 ? " OLED" : "");
}

// scene_upscaler, or for a totk.ini that predates it the dlaa switch it replaced: dlaa = 1 is DLSS, anything else off.
// FSR is never the answer for a player who did not pick it. An unknown value is off.
const char *cfg_scene_upscaler(void) {
    if (!cfg_is_set("TOTK_SCENE_UPSCALER")) return cfg_bool("TOTK_DLAA") ? "dlss" : "off";
    const char *v = cfg_value("TOTK_SCENE_UPSCALER");
    return !strcmp(v, "dlss") ? "dlss" : !strcmp(v, "fsr3") ? "fsr3" : !strcmp(v, "fsr4") ? "fsr4"
         : !strcmp(v, "xess") ? "xess" : "off";
}
