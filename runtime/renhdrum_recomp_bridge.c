/* renhdrum_recomp_bridge.c - Generic RenHDrum 0.7.1 bridge for static recompilations
   Authentic HD Rumble for Nintendo Switch Pro Controller (USB & Bluetooth),
   Switch 2 Pro Controller (USB, experimental), DualSense / Edge (USB 4-ch 48 kHz +
   speaker + reactive triggers, Bluetooth 0x36 Opus + triggers / 0x32), Xbox One S
   (4 motors + Direct mode), and Steam Controller 2026 grips (experimental).
   Loaded dynamically at run time (no import library needed).
   MIT OR Apache-2.0 / GPL-3.0 compatibility */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#if defined(__has_include)
#  if __has_include("renhdrum_recomp_bridge.h")
#    include "renhdrum_recomp_bridge.h"
#  else
#    include "rh_bridge.h"
#  endif
#else
#  include "renhdrum_recomp_bridge.h"
#endif

#include <math.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "cfg.h"
#ifdef _WIN32
#include <io.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmdeviceapi.h>
#include <propsys.h>
typedef WCHAR rh_path_char;
#define RH_PATH_(s) L##s
#define RH_PATH(s) RH_PATH_(s)
#define RH_LIB_NAME "renhdrum.dll"
#define rh_path_len wcslen
#define rh_path_fopen _wfopen
#else
#include <unistd.h>
#include "renhdrum_posix.h"
typedef char rh_path_char;
#define RH_PATH(s) s
#define RH_LIB_NAME "librenhdrum-linux-x64.so"
#define rh_path_len strlen
#define rh_path_fopen fopen
#endif

#define RH_STALE_US 250000LL
#define RH_RESEND_US 40000LL
#define RH_MAX_PADS 8
#define DS_CHUNK_FRAMES 256
#define RH_DS_AUDIO_MAX_ATTEMPTS 10
#define RH_BT_FAIL_WINDOW_NS 500000000LL
#define RH_BT_FAIL_MIN_COUNT 3
#define RH_BT_WRITE_TIMEOUT_NS 500000000LL
#define RH_STEAM_TAIL_NS 100000000LL
#define RH_PRO2_FAILS_MAX 100
#define RH_DETACH_WORKER_WAIT_MS 250u

#ifndef RENHDRUM_PRO2_REPORT_SIZE
typedef struct RenHdcPro2 RenHdcPro2;
#define RENHDRUM_PRO2_REPORT_SIZE 64
#endif

/* Calls renhdrum_check_abi through a loaded function pointer with this build's header values. */
#define RENHDRUM_CHECK_ABI_WITH(fn) \
    (fn)(RENHDRUM_VERSION, (uint32_t)sizeof(RenHdcConfig), (uint32_t)sizeof(RenHdcSettings), \
         (uint32_t)sizeof(RenHdcOption), (uint32_t)sizeof(RenHdcDeviceInfo))

#ifndef RENHDRUM_ABI_COMPATIBLE
#define RENHDRUM_ABI_COMPATIBLE(v) ((((uint32_t)(v)) >> 16) == ((uint32_t)RENHDRUM_VERSION >> 16) && ((uint32_t)(v)) >= (uint32_t)RENHDRUM_VERSION)
#endif

#ifndef SDLCALL
#if defined(_WIN32) && !defined(_WIN64)
#define SDLCALL __cdecl
#else
#define SDLCALL
#endif
#endif

void hos_log(const char *fmt, ...);
int64_t hos_now_ns(void);
int hos_sdl_init(uint32_t subsystems);

static void rh_load_proc(void *dst, HMODULE mod, const char *name) {
    FARPROC p = GetProcAddress(mod, name);
    memcpy(dst, &p, sizeof(p));
}

static int rh_env_disabled(void) {
    const char *e1 = getenv("HOOKSHOT_RENHDRUM");
    const char *e2 = getenv("HOS_RENHDRUM");
    if (e1 && strcmp(e1, "0") == 0) return 1;
    if (e2 && strcmp(e2, "0") == 0) return 1;
    return 0;
}

static int rh_env_bt_level(void) {
    const char *e = getenv("HOOKSHOT_BT_LEVEL");
    if (!e || !*e) e = getenv("HOS_BT_LEVEL");
    if (!e || !*e) return 0;
    int lv = atoi(e);
    return (lv >= 1 && lv <= 4) ? lv : 0;
}

/* ---- RenHDrum DLL function table ---- */
static SRWLOCK rh_init_lock = SRWLOCK_INIT;
static volatile LONG rh_switch_gen = 2; /* 1 = Switch 1, 2 = Switch 2 (default) */
static rh_path_char rh_exe_dir[MAX_PATH];
static int rh_has_exe_dir = 0;
static char rh_load_err[256];

static struct {
    int tried;
    HMODULE dll;
    uint32_t (*version)(void);
    RenHdcEngine *(*create)(bool, bool);
    void (*destroy)(RenHdcEngine *);
    int32_t (*defaults)(RenHdcSettings *);
    int32_t (*apply)(RenHdcEngine *, const RenHdcSettings *);
    int32_t (*push)(RenHdcEngine *, int64_t, bool, float, float, float, float);
    int32_t (*tick)(RenHdcEngine *, int64_t, uint8_t *);
    void (*set_nx2_mode)(int32_t);

    /* Settings table & value store (optional for minimal mock DLLs) */
    int32_t (*resolve_pure)(const RenHdcConfig *, RenHdcSettings *);
    int32_t (*resolve)(const RenHdcConfig *, RenHdcSettings *);
    const RenHdcOption *(*options)(int32_t *, int32_t *);
    RenHdcStore *(*store_create)(void);
    void (*store_destroy)(RenHdcStore *);
    int32_t (*store_get)(const RenHdcStore *, const char *, int32_t *);
    int32_t (*store_set)(RenHdcStore *, const char *, int32_t);
    int32_t (*store_reset)(RenHdcStore *);
    int32_t (*store_is_rec)(const RenHdcStore *, bool *);
    int32_t (*store_to_config)(const RenHdcStore *, RenHdcConfig *);
    float (*store_shape)(const RenHdcStore *, float);

    /* DualSense DSP & HD Haptics */
    RenHdcDualSenseDsp *(*ds_create)(int32_t, bool);
    void (*ds_destroy)(RenHdcDualSenseDsp *);
    int32_t (*ds_set_half_target)(RenHdcDualSenseDsp *, bool, float, float, float, float);
    int32_t (*ds_set_speaker)(RenHdcDualSenseDsp *, int32_t);
    int32_t (*ds_set_game_speaker)(RenHdcDualSenseDsp *, int32_t); /* optional (0.9.0+) */
    int32_t (*ds_fill_f32)(RenHdcDualSenseDsp *, float *, size_t);
    int32_t (*ds_build_bt_report)(RenHdcDualSenseDsp *, uint8_t, uint8_t *);
    int32_t (*ds_build_bt36_report)(RenHdcDualSenseDsp *, const uint8_t *, uint8_t, uint8_t *);
    int32_t (*ds_touch_hit)(RenHdcDualSenseDsp *, const RenHdcTouchInfo *, int32_t, float); /* optional (0.9.0+) */
    int32_t (*ds_touch_push)(RenHdcDualSenseDsp *, int32_t, const float *, size_t); /* optional (0.9.0+) */
    void (*ds_touch_reset)(RenHdcDualSenseDsp *); /* optional (0.9.0+) */
    RenHdcTriTrigger *(*tri_create)(void);
    void (*tri_destroy)(RenHdcTriTrigger *);
    int32_t (*tri_update)(RenHdcTriTrigger *, uint32_t, uint8_t, float, float, float, float, bool, uint8_t *);
    void (*tri_note_action)(RenHdcTriTrigger *, uint32_t);
    int32_t (*tri_update_xbox)(RenHdcTriTrigger *, uint32_t, uint8_t, float, float, float, float, bool, uint16_t *); /* 0.8.0+ */
    int32_t (*tri_set_xbox_enabled)(RenHdcTriTrigger *, bool); /* optional (0.9.0+) */
    int32_t (*trigger_scale_force)(const uint8_t *, int32_t, uint8_t *); /* optional (0.9.0+) */
    uint16_t (*trigger_scale_xbox)(uint16_t, int32_t); /* optional (0.9.0+) */
    int32_t (*tri_set_force_set)(RenHdcTriTrigger *, int32_t); /* optional (0.9.0+) */
    int32_t (*tri_set_sensitivity)(RenHdcTriTrigger *, int32_t); /* optional (0.9.0+) */
    RenHdcTriggerPreset *(*preset_create)(void);
    void (*preset_destroy)(RenHdcTriggerPreset *);
    void (*preset_set)(RenHdcTriggerPreset *, uint8_t, float, uint32_t);
    int32_t (*preset_tick)(RenHdcTriggerPreset *, uint32_t, uint8_t *);
    void (*preset_set_strength)(RenHdcTriggerPreset *, int32_t); /* optional (0.7.2+) */
    int32_t (*hd_speaker_block)(int32_t, uint8_t *);
    int32_t (*hd_trigger_block)(int32_t, const uint8_t *, uint8_t *);
    int32_t (*fly_trigger_report)(int32_t, const uint8_t *, uint8_t *); /* optional: Flydigi Apex 5 force triggers */

    /* HD Haptics+: Trigger director, game audio, and sound table (optional) */
    RenHdcTriggerDirector *(*dir_create)(void);
    void (*dir_destroy)(RenHdcTriggerDirector *);
    void (*dir_intent)(RenHdcTriggerDirector *, uint8_t, uint8_t, float, uint32_t);
    void (*dir_item)(RenHdcTriggerDirector *, uint8_t, uint8_t);
    void (*dir_item_by_code)(RenHdcTriggerDirector *, uint8_t, int32_t);
    int32_t (*dir_set_item_rules)(RenHdcTriggerDirector *, const char *);
    void (*dir_pull)(RenHdcTriggerDirector *, uint8_t, float, uint32_t);
    void (*dir_racing)(RenHdcTriggerDirector *, float, int8_t, bool, uint32_t); /* optional */
    void (*dir_racing_charge)(RenHdcTriggerDirector *, int32_t); /* optional */
    void (*dir_racing_impact)(RenHdcTriggerDirector *, int32_t); /* optional */
    void (*dir_ammo)(RenHdcTriggerDirector *, uint8_t, int32_t);
    void (*dir_game_rumble)(RenHdcTriggerDirector *, float, uint32_t);
    int32_t (*dir_tick)(RenHdcTriggerDirector *, uint8_t, uint32_t, uint8_t *);
    int32_t (*dir_tick_xbox)(RenHdcTriggerDirector *, uint8_t, uint32_t, uint16_t *); /* optional */
    void (*dir_set_strength)(RenHdcTriggerDirector *, int32_t); /* optional (0.7.2+) */
    int32_t (*dir_owner_set)(RenHdcTriggerDirector *, uint8_t, int32_t); /* optional (0.9.0+) */
    int32_t (*check_abi)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t); /* optional (0.9.0+) */

    int32_t (*game_audio_sync_store)(RenHdcDualSenseDsp *, const RenHdcStore *);
    int32_t (*game_audio_route)(const RenHdcDualSenseDsp *, const RenHdcStore *, int32_t);
    int32_t (*game_audio_push)(RenHdcDualSenseDsp *, uint32_t, int32_t, const float *, size_t, int32_t, int32_t);
    int32_t (*game_audio_headphones)(RenHdcDualSenseDsp *, int32_t);
    int32_t (*ds_play_material)(RenHdcDualSenseDsp *, int32_t, float); /* optional (0.9.0+) */

    RenHdcSoundTable *(*snd_create)(void);
    void (*snd_destroy)(RenHdcSoundTable *);
    int32_t (*snd_add_bars)(RenHdcSoundTable *, const uint8_t *, size_t);
    int32_t (*snd_set_rules)(RenHdcSoundTable *, const char *);
    int32_t (*snd_classify_wave)(const RenHdcSoundTable *, const uint8_t *, size_t);
    int32_t (*snd_name_of)(const RenHdcSoundTable *, uint32_t, char *, size_t);

    /* Xbox One S rumble & Direct mode */
    RenHdcXboxRumble *(*xb_create)(bool);
    RenHdcXboxRumble *(*xb_create_motors)(bool, int32_t); /* 0.8.0+: 2 or 4 motors; absent in older cores */
    void (*xb_destroy)(RenHdcXboxRumble *);
    int32_t (*xb_push)(RenHdcXboxRumble *, int64_t, bool, float, float, float, float);
    int32_t (*xb_tick)(RenHdcXboxRumble *, int64_t, uint16_t *);
    int32_t (*xb_resend)(RenHdcXboxRumble *);
    int32_t (*xb_set_trigger_rumble)(RenHdcXboxRumble *, bool); /* optional (0.9.0+) */
    RenHdcXboxDirect *(*xb_direct_create)(void);
    void (*xb_direct_destroy)(RenHdcXboxDirect *);
    int32_t (*xb_direct_push)(RenHdcXboxDirect *, const RenHdcStore *, int64_t, bool, float, float, bool, uint16_t *);
    int32_t (*xb_direct_tick)(RenHdcXboxDirect *, int64_t, bool, uint16_t *);

    /* Steam Controller 2026 grips */
    RenHdcDualSenseDsp *(*sv_create)(int32_t, bool);
    RenHdcDualSenseDsp *(*sv_create_ex)(int32_t, bool, bool);
    int32_t (*sv_build)(RenHdcDualSenseDsp *, uint8_t, uint8_t *);
    int32_t (*sv_mode_tick)(RenHdcDualSenseDsp *, uint8_t, uint64_t, bool, uint8_t *);
    int32_t (*sv_mode_off)(uint8_t, uint8_t *);

    /* Switch 2 Pro Controller (experimental) */
    RenHdcPro2 *(*pro2_create)(uint16_t);
    void (*pro2_destroy)(RenHdcPro2 *);
    int32_t (*pro2_push)(RenHdcPro2 *, int64_t, bool, float, float, float, float);
    int32_t (*pro2_build)(RenHdcPro2 *, int64_t, uint8_t *);
    int32_t (*pro2_silent)(RenHdcPro2 *, uint8_t *);
    RenHdcJoyCon2 *(*jc2_create)(bool, uint16_t); /* optional (0.9.0+) */
    void (*jc2_destroy)(RenHdcJoyCon2 *);
    int32_t (*jc2_push)(RenHdcJoyCon2 *, int64_t, bool, float, float, float, float);
    int32_t (*jc2_solo)(RenHdcJoyCon2 *, bool);
    int32_t (*jc2_build)(RenHdcJoyCon2 *, int64_t, uint8_t *);
    int32_t (*jc2_silent)(RenHdcJoyCon2 *, uint8_t *);
    RenHdcValveTone *(*tone_create)(int32_t); /* optional (0.9.0+) */
    void (*tone_destroy)(RenHdcValveTone *);
    int32_t (*tone_push)(RenHdcValveTone *, int64_t, bool, float, float, float, float);
    int32_t (*tone_build)(RenHdcValveTone *, int64_t, uint8_t *);
    int32_t (*tone_stop)(RenHdcValveTone *, bool, uint8_t *);

    /* Synthesized effects (optional; all eight present = fx_ok, otherwise rh_fx_* do nothing) */
    RenHdcFx *(*fx_create)(int32_t);
    void (*fx_destroy)(RenHdcFx *);
    int32_t (*fx_play)(RenHdcFx *, uint32_t, float, float, float, uint32_t);
    int32_t (*fx_loop)(RenHdcFx *, uint32_t, float, float, uint32_t);
    int32_t (*fx_state)(RenHdcFx *, uint32_t, uint32_t);
    int32_t (*fx_mix)(RenHdcFx *, uint32_t, const RenHdSideSample *, const RenHdSideSample *,
                      RenHdSideSample *, RenHdSideSample *);
    int32_t (*fx_pulse)(RenHdcFx *, uint8_t, uint32_t, float *);
    int32_t (*fx_gate)(RenHdcFx *, uint32_t, uint32_t, uint32_t);
    int fx_ok;
} rh;

/* ---- SDL3 / SDL2 dynamic dispatch ---- */
/* Matches SDL_hid_device_info layout in SDL3 (including bus_type). */
typedef struct RhSdlHidInfo {
    char *path;
    unsigned short vendor_id;
    unsigned short product_id;
    wchar_t *serial_number;
    unsigned short release_number;
    wchar_t *manufacturer_string;
    wchar_t *product_string;
    unsigned short usage_page;
    unsigned short usage;
    int interface_number;
    int interface_class;
    int interface_subclass;
    int interface_protocol;
    int bus_type;
    struct RhSdlHidInfo *next;
} RhSdlHidInfo;

static struct {
    int tried;
    int is_sdl3;
    uint16_t (*get_vid)(void *);
    uint16_t (*get_pid)(void *);
    int (*get_conn)(void *);
    void *(*get_joy)(void *);
    uint32_t (*get_joy_id)(void *);
    bool (*is_joy_virtual)(uint32_t);
    int (*send_effect)(void *, const void *, int);
    void (*close_pad)(void *);
    int (*rumble_pad)(void *, uint16_t, uint16_t, uint32_t);
    void (*free_mem)(void *);
    int (*get_type)(void *);
    uint64_t (*get_steam_handle)(void *);
    int (*rumble_joy)(void *, uint16_t, uint16_t, uint32_t);
    int (*rumble_joy_trig)(void *, uint16_t, uint16_t, uint32_t);
    int16_t (*get_axis)(void *, int);
    int (*get_button3)(void *, int);
    uint8_t (*get_button2)(void *, int);
    uint32_t (*get_joy_props)(void *);
    int (*get_bool_prop)(uint32_t, const char *, int);

    /* Patched SDL3 HD Rumble transport modes (optional; NULL on stock SDL3) */
    int (SDLCALL *hd_set_no_queue)(void *, int, int, int);
    int (SDLCALL *hd_set_no_queue_bt)(void *, int, int);
    int (SDLCALL *hd_set_bt_after_input)(void *, int);

    /* HID & device paths */
    const char *(*get_gamepad_path)(void *);
    const char *(*get_controller_path)(void *);
    const char *(*get_joy_path)(void *);
    RhSdlHidInfo *(*hid_enumerate)(unsigned short, unsigned short);
    void (*hid_free_enumeration)(RhSdlHidInfo *);
    void *(*hid_open_path)(const char *);
    int (*hid_write)(void *, const void *, size_t);
    int (*hid_send_feature_report)(void *, const unsigned char *, size_t);
    int (*hid_read_timeout)(void *, unsigned char *, size_t, int);
    int (*hid_close)(void *);
    const char *(*get_error)(void);

    /* SDL3 version & hints */
    int (SDLCALL *get_version)(void);
    const char *(SDLCALL *get_hint)(const char *);
    bool (SDLCALL *set_hint)(const char *, const char *);

    /* SDL3 properties & audio */
    uint32_t (*get_gamepad_props)(void *);
    uint32_t (*get_audio_dev_props)(uint32_t);
    const char *(*get_string_prop)(uint32_t, const char *, const char *);
    uint32_t *(*get_playback_devs)(int *);
    const char *(*get_dev_name)(uint32_t);
    int (*get_dev_format)(uint32_t, void *, int *);
    void *(*open_audio_stream)(uint32_t, const void *, void (SDLCALL *)(void *, void *, int, int), void *);
    int (*resume_audio_stream)(void *);
    int (*pause_audio_stream)(void *);
    int (*clear_audio_stream)(void *);
    void (*destroy_audio_stream)(void *);
    int (*put_audio_data)(void *, const void *, int);

    /* SDL2 audio & power */
    int (*get_power)(void *);
    int (*get_num_audio_devs)(int);
    const char *(*get_audio_dev_name)(int, int);
    uint32_t (*open_audio_device)(const char *, int, const void *, void *, int);
    void (*pause_audio_device)(uint32_t, int);
    void (*close_audio_device)(uint32_t);
} sdl;

static void init_sdl(void) {
    if (sdl.tried) return;
#ifdef _WIN32
    HMODULE m = GetModuleHandleA("SDL3.dll");
    if (!m) m = GetModuleHandleA("SDL2.dll");
#else
    HMODULE m = dlopen("libSDL3.so.0", RTLD_NOW | RTLD_NOLOAD);
    if (!m) m = dlopen("libSDL2-2.0.so.0", RTLD_NOW | RTLD_NOLOAD);
#endif
    if (!m) return;
    sdl.tried = 1;
    if (GetProcAddress(m, "SDL_GetGamepadVendor") != NULL) {
        sdl.is_sdl3 = 1;
        rh_load_proc(&sdl.get_vid, m, "SDL_GetGamepadVendor");
        rh_load_proc(&sdl.get_pid, m, "SDL_GetGamepadProduct");
        rh_load_proc(&sdl.get_conn, m, "SDL_GetGamepadConnectionState");
        rh_load_proc(&sdl.get_joy, m, "SDL_GetGamepadJoystick");
        rh_load_proc(&sdl.get_joy_id, m, "SDL_GetJoystickID");
        rh_load_proc(&sdl.is_joy_virtual, m, "SDL_IsJoystickVirtual");
        rh_load_proc(&sdl.send_effect, m, "SDL_SendJoystickEffect");
        rh_load_proc(&sdl.close_pad, m, "SDL_CloseGamepad");
        rh_load_proc(&sdl.rumble_pad, m, "SDL_RumbleGamepad");
        rh_load_proc(&sdl.free_mem, m, "SDL_free");
        rh_load_proc(&sdl.get_type, m, "SDL_GetGamepadType");
        rh_load_proc(&sdl.get_steam_handle, m, "SDL_GetGamepadSteamHandle");
        rh_load_proc(&sdl.rumble_joy, m, "SDL_RumbleJoystick");
        rh_load_proc(&sdl.rumble_joy_trig, m, "SDL_RumbleJoystickTriggers");
        rh_load_proc(&sdl.get_axis, m, "SDL_GetGamepadAxis");
        rh_load_proc(&sdl.get_button3, m, "SDL_GetGamepadButton");
        rh_load_proc(&sdl.get_joy_props, m, "SDL_GetJoystickProperties");
        rh_load_proc(&sdl.get_bool_prop, m, "SDL_GetBooleanProperty");
        rh_load_proc(&sdl.get_version, m, "SDL_GetVersion");
        rh_load_proc(&sdl.get_hint, m, "SDL_GetHint");
        rh_load_proc(&sdl.set_hint, m, "SDL_SetHint");
        rh_load_proc(&sdl.hd_set_no_queue, m, "SDL_HDRumbleSetNoQueue");
        rh_load_proc(&sdl.hd_set_no_queue_bt, m, "SDL_HDRumbleSetNoQueueBluetooth");
        rh_load_proc(&sdl.hd_set_bt_after_input, m, "SDL_HDRumbleSetBluetoothAfterInput");

        rh_load_proc(&sdl.get_gamepad_path, m, "SDL_GetGamepadPath");
        rh_load_proc(&sdl.get_joy_path, m, "SDL_GetJoystickPath");
        rh_load_proc(&sdl.hid_enumerate, m, "SDL_hid_enumerate");
        rh_load_proc(&sdl.hid_free_enumeration, m, "SDL_hid_free_enumeration");
        rh_load_proc(&sdl.hid_open_path, m, "SDL_hid_open_path");
        rh_load_proc(&sdl.hid_write, m, "SDL_hid_write");
        rh_load_proc(&sdl.hid_send_feature_report, m, "SDL_hid_send_feature_report");
        rh_load_proc(&sdl.hid_read_timeout, m, "SDL_hid_read_timeout");
        rh_load_proc(&sdl.hid_close, m, "SDL_hid_close");
        rh_load_proc(&sdl.get_error, m, "SDL_GetError");

        rh_load_proc(&sdl.get_gamepad_props, m, "SDL_GetGamepadProperties");
        rh_load_proc(&sdl.get_audio_dev_props, m, "SDL_GetAudioDeviceProperties");
        rh_load_proc(&sdl.get_string_prop, m, "SDL_GetStringProperty");
        rh_load_proc(&sdl.get_playback_devs, m, "SDL_GetAudioPlaybackDevices");
        rh_load_proc(&sdl.get_dev_name, m, "SDL_GetAudioDeviceName");
        rh_load_proc(&sdl.get_dev_format, m, "SDL_GetAudioDeviceFormat");
        rh_load_proc(&sdl.open_audio_stream, m, "SDL_OpenAudioDeviceStream");
        rh_load_proc(&sdl.resume_audio_stream, m, "SDL_ResumeAudioStreamDevice");
        rh_load_proc(&sdl.pause_audio_stream, m, "SDL_PauseAudioStreamDevice");
        rh_load_proc(&sdl.clear_audio_stream, m, "SDL_ClearAudioStream");
        rh_load_proc(&sdl.destroy_audio_stream, m, "SDL_DestroyAudioStream");
        rh_load_proc(&sdl.put_audio_data, m, "SDL_PutAudioStreamData");
    } else {
        sdl.is_sdl3 = 0;
        rh_load_proc(&sdl.get_vid, m, "SDL_GameControllerGetVendor");
        rh_load_proc(&sdl.get_pid, m, "SDL_GameControllerGetProduct");
        rh_load_proc(&sdl.get_joy, m, "SDL_GameControllerGetJoystick");
        rh_load_proc(&sdl.send_effect, m, "SDL_JoystickSendEffect");
        if (!sdl.send_effect) rh_load_proc(&sdl.send_effect, m, "SDL_GameControllerSendEffect");
        rh_load_proc(&sdl.close_pad, m, "SDL_GameControllerClose");
        rh_load_proc(&sdl.rumble_pad, m, "SDL_GameControllerRumble");
        rh_load_proc(&sdl.get_power, m, "SDL_JoystickCurrentPowerLevel");
        rh_load_proc(&sdl.get_type, m, "SDL_GameControllerGetType");
        rh_load_proc(&sdl.get_steam_handle, m, "SDL_GameControllerGetSteamHandle");
        rh_load_proc(&sdl.rumble_joy, m, "SDL_JoystickRumble");
        rh_load_proc(&sdl.rumble_joy_trig, m, "SDL_JoystickRumbleTriggers");
        rh_load_proc(&sdl.get_axis, m, "SDL_GameControllerGetAxis");
        rh_load_proc(&sdl.get_button2, m, "SDL_GameControllerGetButton");

        rh_load_proc(&sdl.get_controller_path, m, "SDL_GameControllerPath");
        rh_load_proc(&sdl.get_joy_path, m, "SDL_JoystickPath");
        rh_load_proc(&sdl.hid_open_path, m, "SDL_hid_open_path");
        rh_load_proc(&sdl.hid_write, m, "SDL_hid_write");
        rh_load_proc(&sdl.hid_read_timeout, m, "SDL_hid_read_timeout");
        rh_load_proc(&sdl.hid_close, m, "SDL_hid_close");

        rh_load_proc(&sdl.get_num_audio_devs, m, "SDL_GetNumAudioDevices");
        rh_load_proc(&sdl.get_audio_dev_name, m, "SDL_GetAudioDeviceName");
        rh_load_proc(&sdl.open_audio_device, m, "SDL_OpenAudioDevice");
        rh_load_proc(&sdl.pause_audio_device, m, "SDL_PauseAudioDevice");
        rh_load_proc(&sdl.close_audio_device, m, "SDL_CloseAudioDevice");
    }
}

static int sdl_ok(int r) {
    return sdl.is_sdl3 ? (r & 0xFF) != 0 : r == 0;
}

static int rh_sdl_get_axis(void *pad, int axis) {
    if (!pad || !sdl.get_axis) return 0;
    return (int)sdl.get_axis(pad, axis);
}

static int rh_sdl_get_button(void *pad, int button) {
    if (!pad) return 0;
    if (sdl.is_sdl3 && sdl.get_button3) return (sdl.get_button3(pad, button) & 0xFF) != 0;
    if (!sdl.is_sdl3 && sdl.get_button2) return sdl.get_button2(pad, button) != 0;
    return 0;
}

/* ---- Settings store + renhdrum.ini ---- */
static SRWLOCK rh_store_lock = SRWLOCK_INIT;
static const RenHdcOption *rh_opts = NULL;
static int32_t rh_opt_count = 0;
static int32_t rh_opt_stride = 0;
static RenHdcStore *rh_store = NULL;
static RenHdcTriggerDirector *rh_dir = NULL;
static RenHdcSoundTable *rh_snd_tbl = NULL;
static char *rh_saved_item_rules = NULL;
static char *rh_saved_snd_rules = NULL;
static volatile LONG rh_director_ready = 0;
static volatile LONG rh_snd_tbl_ready = 0;
static volatile LONG rh_load_tried_fast = 0;

static uint32_t rh_now_ms(void) {
    return (uint32_t)((hos_now_ns() / 1000) / 1000);
}

typedef struct RhUserOpts {
    int enable_hd_rumble;
    int dualsense_haptics;
    int dualsense_hd_haptics;
    int dualsense_volume;
    int dualsense_crisp_notes;
    int xbox_enabled;
    int xbox_strength;
    int xbox_direct;
    int xbox_trigger_rumble;
    int xbox_reactive_triggers;
    int ds4_enabled;
    int ds4_strength;
    int flydigi_triggers;
    int trigger_strength;
    int trigger_sensitivity;
} RhUserOpts;

static int rh_store_get_locked(const char *key, int fallback) {
    int32_t v = fallback;
    if (rh_store && rh.store_get && rh.store_get(rh_store, key, &v) == RENHDRUM_OK) {
        return (int)v;
    }
    return fallback;
}

static RhUserOpts rh_read_opts(void) {
    RhUserOpts u;
    AcquireSRWLockShared(&rh_store_lock);
    u.enable_hd_rumble = rh_store_get_locked("enable_hd_rumble", 1) != 0;
    u.dualsense_haptics = rh_store_get_locked("dualsense_haptics", 1) != 0;
    u.dualsense_hd_haptics = rh_store_get_locked("dualsense_hd_haptics", 1) != 0;
    u.dualsense_volume = rh_store_get_locked("dualsense_volume", 100);
    if (u.dualsense_volume < 10) u.dualsense_volume = 10;
    if (u.dualsense_volume > 100) u.dualsense_volume = 100;
    u.dualsense_crisp_notes = rh_store_get_locked("dualsense_crisp_notes", 1) != 0;
    u.xbox_enabled = rh_store_get_locked("xbox_enabled", 1) != 0;
    u.xbox_strength = rh_store_get_locked("xbox_strength", 100);
    if (u.xbox_strength < 0) u.xbox_strength = 0;
    if (u.xbox_strength > 1000) u.xbox_strength = 1000;
    u.xbox_direct = rh_store_get_locked("xbox_mode", 0) == 1;
    u.xbox_trigger_rumble = rh_store_get_locked("xbox_trigger_rumble", 1) != 0;
    u.xbox_reactive_triggers = rh_store_get_locked("xbox_reactive_triggers", 1) != 0;
    u.ds4_enabled = rh_store_get_locked("ds4_enabled", 1) != 0;
    u.ds4_strength = rh_store_get_locked("ds4_strength", 100);
    if (u.ds4_strength < 0) u.ds4_strength = 0;
    if (u.ds4_strength > 200) u.ds4_strength = 200;
    u.flydigi_triggers = rh_store_get_locked("flydigi_triggers", 4);
    if (u.flydigi_triggers < 0) u.flydigi_triggers = 0;
    if (u.flydigi_triggers > 4) u.flydigi_triggers = 4;
    u.trigger_strength = rh_store_get_locked("trigger_strength", 100);
    if (u.trigger_strength < 0) u.trigger_strength = 0;
    if (u.trigger_strength > 125) u.trigger_strength = 125;
    u.trigger_sensitivity = rh_store_get_locked("trigger_sensitivity", 1);
    if (u.trigger_sensitivity < 0) u.trigger_sensitivity = 0;
    if (u.trigger_sensitivity > 2) u.trigger_sensitivity = 2;
    ReleaseSRWLockShared(&rh_store_lock);
    return u;
}

static float rh_shape_amp(float amplitude) {
    float shaped = amplitude;
    AcquireSRWLockShared(&rh_store_lock);
    if (rh_store && rh.store_shape) {
        shaped = rh.store_shape(rh_store, amplitude);
    }
    ReleaseSRWLockShared(&rh_store_lock);
    return shaped;
}

static int rh_build_exe_sibling_path(const rh_path_char *filename, rh_path_char *out_path, size_t out_cap) {
    if (!rh_has_exe_dir) return 0;
    size_t dlen = rh_path_len(rh_exe_dir);
    size_t flen = rh_path_len(filename) + 1;
    if (dlen + flen > out_cap) return 0;
    memcpy(out_path, rh_exe_dir, dlen * sizeof(rh_path_char));
    memcpy(out_path + dlen, filename, flen * sizeof(rh_path_char));
    return 1;
}

int rh_migrate_trigger_strength(int has_ds_str, int ds_str, int has_fly, int fly_mode,
                                int has_ds_hd, int ds_hd, int *out_strength, int *out_follow) {
    if (has_ds_str) {
        int s = ds_str < 0 ? 0 : (ds_str > 3 ? 3 : ds_str);
        if (out_strength) *out_strength = (s + 1) * 25;
        if (out_follow) *out_follow = has_ds_hd ? (ds_hd != 0) : 1;
        return 1;
    }
    if (has_fly) {
        if (fly_mode <= 0) {
            if (out_strength) *out_strength = 0;
            if (out_follow) *out_follow = has_ds_hd ? (ds_hd != 0) : 1;
        } else if (fly_mode == 1) {
            if (out_strength) *out_strength = 100;
            if (out_follow) *out_follow = has_ds_hd ? (ds_hd != 0) : 0;
        } else if (fly_mode == 2) {
            if (out_strength) *out_strength = 50;
            if (out_follow) *out_follow = has_ds_hd ? (ds_hd != 0) : 1;
        } else if (fly_mode == 3) {
            if (out_strength) *out_strength = 75;
            if (out_follow) *out_follow = has_ds_hd ? (ds_hd != 0) : 1;
        } else {
            if (out_strength) *out_strength = 100;
            if (out_follow) *out_follow = has_ds_hd ? (ds_hd != 0) : 1;
        }
        return 1;
    }
    return 0;
}

static int rh_cfg_key_for_opt(const char *opt_key, char *out, size_t cap) {
    if (!opt_key || !*opt_key || cap < 18) return 0;
    if (strcmp(opt_key, "enable_hd_rumble") == 0) {
        snprintf(out, cap, "TOTK_HD_RUMBLE");
        return 1;
    }
    const char *prefix = "TOTK_HD_RUMBLE_";
    size_t plen = strlen(prefix);
    size_t klen = strlen(opt_key);
    if (plen + klen + 1 > cap) return 0;
    memcpy(out, prefix, plen);
    for (size_t i = 0; i < klen; i++) {
        out[plen + i] = (char)toupper((unsigned char)opt_key[i]);
    }
    out[plen + klen] = '\0';
    return 1;
}

static void rh_ini_load_locked(void) {
    if (!rh_store || !rh.store_set || !rh_opts || rh_opt_count <= 0 ||
        rh_opt_stride < (int32_t)sizeof(RenHdcOption)) return;
    for (int32_t i = 0; i < rh_opt_count; i++) {
        const RenHdcOption *opt = (const RenHdcOption *)((const uint8_t *)rh_opts +
                                  (size_t)i * (size_t)rh_opt_stride);
        if (!opt->key || !*opt->key) continue;
        char cfg_key[96];
        if (!rh_cfg_key_for_opt(opt->key, cfg_key, sizeof(cfg_key))) continue;
        const char *val_str = cfg_get(cfg_key);
        if (!val_str || !*val_str) continue;
        char *end = NULL;
        long val = strtol(val_str, &end, 10);
        if (end != val_str && *end == '\0') {
            rh.store_set(rh_store, opt->key, (int32_t)val);
        }
    }
}

static SRWLOCK rh_ini_lock = SRWLOCK_INIT;

static void rh_ini_save(void) {
    int32_t count = 0;
    int *vals = NULL;
    int *defs = NULL;
    const char **keys = NULL;

    AcquireSRWLockShared(&rh_store_lock);
    if (rh_store && rh.store_get && rh_opts && rh_opt_count > 0 &&
        rh_opt_stride >= (int32_t)sizeof(RenHdcOption)) {
        count = rh_opt_count;
        vals = (int *)malloc((size_t)count * sizeof(int));
        defs = (int *)malloc((size_t)count * sizeof(int));
        keys = (const char **)malloc((size_t)count * sizeof(const char *));
        if (vals && defs && keys) {
            for (int32_t i = 0; i < count; i++) {
                const RenHdcOption *opt = (const RenHdcOption *)((const uint8_t *)rh_opts +
                                          (size_t)i * (size_t)rh_opt_stride);
                keys[i] = opt->key;
                defs[i] = (int)opt->def;
                int32_t v = opt->def;
                if (opt->key) rh.store_get(rh_store, opt->key, &v);
                vals[i] = (int)v;
            }
        } else {
            free(vals);
            free(defs);
            free(keys);
            vals = NULL;
            defs = NULL;
            keys = NULL;
            count = 0;
        }
    }
    ReleaseSRWLockShared(&rh_store_lock);

    if (count <= 0) return;

    AcquireSRWLockExclusive(&rh_ini_lock);
    for (int32_t i = 0; i < count; i++) {
        if (!keys[i] || strcmp(keys[i], "enable_hd_rumble") == 0) continue;
        char cfg_key[96];
        if (!rh_cfg_key_for_opt(keys[i], cfg_key, sizeof(cfg_key))) continue;
        if (vals[i] == defs[i]) {
            const char *rk = cfg_key;
            cfg_reset(&rk, 1);
        } else {
            char buf[32];
            snprintf(buf, sizeof(buf), "%d", vals[i]);
            cfg_set(cfg_key, buf);
        }
    }
    (void)cfg_save();
    ReleaseSRWLockExclusive(&rh_ini_lock);

    free(defs);
    free(vals);
    free(keys);
}

static int rh_resolve_pro_settings(RenHdcSettings *out, int bt) {
    if (!rh.defaults || rh.defaults(out) != RENHDRUM_OK) return 0;

    int used_store = 0;
    if (rh.store_to_config) {
        RenHdcConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        AcquireSRWLockShared(&rh_store_lock);
        if (rh_store && rh.store_to_config(rh_store, &cfg) == RENHDRUM_OK) {
            used_store = 1;
        }
        ReleaseSRWLockShared(&rh_store_lock);
        if (used_store) {
            if (rh.resolve_pure) {
                rh.resolve_pure(&cfg, out);
            } else if (rh.resolve) {
                rh.resolve(&cfg, out);
            }
        }
    }

    if (bt) {
        int env_lv = rh_env_bt_level();
        if (env_lv) {
            out->bluetooth_level = env_lv;
        } else if (!used_store) {
            out->bluetooth_level = 4;
        }
    }
    return 1;
}

#define RH_NO_QUEUE_ENVELOPE_GAP_MS 10

static void rh_clear_pro_transport(void *joy) {
    if (!sdl.is_sdl3 || !joy) return;
    if (sdl.hd_set_no_queue) sdl.hd_set_no_queue(joy, 0, 0, 0);
    if (sdl.hd_set_no_queue_bt) sdl.hd_set_no_queue_bt(joy, 0, 0);
    if (sdl.hd_set_bt_after_input) sdl.hd_set_bt_after_input(joy, 0);
}

static void rh_apply_pro_transport(void *joy, RenHdcSettings *s, int bt) {
    if (!s) return;
    if (!sdl.is_sdl3 || !joy || !sdl.hd_set_no_queue || !sdl.hd_set_no_queue_bt || !sdl.hd_set_bt_after_input) {
        /* Stock SDL3 queues every write: keep transport flags off so the core paces writes */
        s->usb_no_queue = false;
        s->bt_after_input = false;
        s->bt_fast = false;
        return;
    }
    rh_clear_pro_transport(joy);
    if (bt) {
        s->usb_no_queue = false;
        s->bt_fast = s->enabled && s->bt_fast && s->bt_after_input &&
                     sdl.hd_set_no_queue_bt(joy, 1, RH_NO_QUEUE_ENVELOPE_GAP_MS) == 1;
        s->bt_after_input = s->enabled && s->bt_after_input && !s->bt_fast &&
                            sdl.hd_set_bt_after_input(joy, 1) == 1;
    } else {
        int gap_ms = s->envelope_5ms ? RH_NO_QUEUE_ENVELOPE_GAP_MS : (int)s->usb_interval_ms;
        s->usb_no_queue = s->enabled && s->usb_no_queue &&
                          sdl.hd_set_no_queue(joy, 1, gap_ms, (int)s->usb_pause_ms) == 1;
        s->bt_after_input = false;
        s->bt_fast = false;
    }
}

/* ---- Connected slot tracking (matched to host MAX_PADS slots) ---- */
static SRWLOCK rh_pads_lock = SRWLOCK_INIT;
static void *rh_conn_pads[RH_MAX_PADS];
static int rh_slot_claimed[RH_MAX_PADS];
static int rh_slot_stand_in[RH_MAX_PADS];
static volatile LONG rh_enabled = 1;
static volatile LONG rh_enabled_host_set = 0;
static volatile LONG rh_shutting_down = 0;

static void rh_pads_clear_claimed(void) {
    AcquireSRWLockExclusive(&rh_pads_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) rh_slot_claimed[i] = 0;
    ReleaseSRWLockExclusive(&rh_pads_lock);
}

static void rh_pads_track(void *pad) {
    if (!pad) return;
    AcquireSRWLockExclusive(&rh_pads_lock);
    int free_slot = -1;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (rh_conn_pads[i] == pad) {
            ReleaseSRWLockExclusive(&rh_pads_lock);
            return;
        }
        if (!rh_conn_pads[i] && free_slot < 0) free_slot = i;
    }
    if (free_slot >= 0) {
        rh_conn_pads[free_slot] = pad;
        rh_slot_claimed[free_slot] = 0;
        rh_slot_stand_in[free_slot] = 0;
    }
    ReleaseSRWLockExclusive(&rh_pads_lock);
}

static void rh_pads_set_claimed(void *pad, int claimed) {
    if (!pad) return;
    AcquireSRWLockExclusive(&rh_pads_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (rh_conn_pads[i] == pad) {
            rh_slot_claimed[i] = claimed ? 1 : 0;
            break;
        }
    }
    ReleaseSRWLockExclusive(&rh_pads_lock);
}

static void rh_pads_untrack(void *pad) {
    AcquireSRWLockExclusive(&rh_pads_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (!pad || rh_conn_pads[i] == pad) {
            rh_conn_pads[i] = NULL;
            rh_slot_claimed[i] = 0;
            rh_slot_stand_in[i] = 0;
        }
    }
    ReleaseSRWLockExclusive(&rh_pads_lock);
}

static void rh_pads_mark_stand_in(void *pad) {
    AcquireSRWLockExclusive(&rh_pads_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (rh_conn_pads[i] && rh_conn_pads[i] == pad) rh_slot_stand_in[i] = 1;
    }
    ReleaseSRWLockExclusive(&rh_pads_lock);
}

static int rh_stand_in_tracked(void) {
    int any = 0;
    AcquireSRWLockShared(&rh_pads_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (rh_conn_pads[i] && rh_slot_stand_in[i]) any = 1;
    }
    ReleaseSRWLockShared(&rh_pads_lock);
    return any;
}

static int rh_pads_count(void) {
    int n = 0;
    AcquireSRWLockShared(&rh_pads_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (rh_conn_pads[i]) n++;
    }
    ReleaseSRWLockShared(&rh_pads_lock);
    return n;
}

int rh_pad_claimed(int i) {
    if (i < 0 || i >= RH_MAX_PADS) return 0;
    AcquireSRWLockShared(&rh_pads_lock);
    int claimed = (rh_conn_pads[i] != NULL && rh_slot_claimed[i] != 0) ? 1 : 0;
    ReleaseSRWLockShared(&rh_pads_lock);
    return claimed;
}

int rh_pad_is_claimed(void *pad) {
    if (!pad) return 0;
    int claimed = 0;
    AcquireSRWLockShared(&rh_pads_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (rh_conn_pads[i] == pad) {
            claimed = (rh_slot_claimed[i] != 0) ? 1 : 0;
            break;
        }
    }
    ReleaseSRWLockShared(&rh_pads_lock);
    return claimed;
}

/* ---- Pro Controller state ---- */
static SRWLOCK rh_lock = SRWLOCK_INIT;
static RenHdcEngine *rh_engine;
static void *rh_active_pad;
static void *rh_joy;
static int rh_is_bt;
static int rh_usb_no_queue;
static uint8_t rh_last_pkt[10];
static int rh_has_last_pkt;
static int64_t rh_last_send_us;
static int64_t rh_at[2];
static int rh_muted[2];

static int rh_pkt_is_silent(const uint8_t p[10]) {
    static const uint8_t neutral[4] = {0x00, 0x01, 0x40, 0x40};
    return memcmp(p + 2, neutral, 4) == 0 && memcmp(p + 6, neutral, 4) == 0;
}

/* ---- Switch 2 Pro Controller state (experimental) ---- */
static SRWLOCK rh_pro2_lock = SRWLOCK_INIT;
static RenHdcPro2 *rh_pro2;
static void *rh_pro2_pad;
static void *rh_pro2_joy;
static int64_t rh_pro2_at[2];
static int rh_pro2_muted[2];
static int rh_pro2_fails;

static void rh_pro2_send_silent(RenHdcPro2 *h, void *target, int count) {
    if (!h || !target || !rh.pro2_silent || !sdl.send_effect) return;
    uint8_t pkt[RENHDRUM_PRO2_REPORT_SIZE];
    for (int i = 0; i < count; i++) {
        if (rh.pro2_silent(h, pkt) == RENHDRUM_OK) {
            sdl.send_effect(target, pkt, RENHDRUM_PRO2_REPORT_SIZE);
        }
    }
}

static void rh_wait_worker_idle(uint32_t timeout_ms);

static int rh_pro2_detach(void *pad) {
    AcquireSRWLockExclusive(&rh_pro2_lock);
    if (!rh_pro2 || (pad && rh_pro2_pad != pad)) {
        ReleaseSRWLockExclusive(&rh_pro2_lock);
        return 0;
    }
    RenHdcPro2 *h = rh_pro2;
    void *target = rh_pro2_joy ? rh_pro2_joy : rh_pro2_pad;
    rh_pro2 = NULL;
    rh_pro2_pad = NULL;
    rh_pro2_joy = NULL;
    rh_pro2_at[0] = rh_pro2_at[1] = 0;
    rh_pro2_muted[0] = rh_pro2_muted[1] = 0;
    rh_pro2_fails = 0;
    ReleaseSRWLockExclusive(&rh_pro2_lock);

    rh_wait_worker_idle(RH_DETACH_WORKER_WAIT_MS);
    rh_pro2_send_silent(h, target, 3);
    if (rh.pro2_destroy) rh.pro2_destroy(h);
    return 1;
}

/* ---- Joy-Con 2 halves (index 0 = left, 1 = right; experimental) ---- */
typedef struct RhJc2 {
    RenHdcJoyCon2 *h;
    void *pad;
    void *joy;
    int64_t at[2];
    int muted[2];
    int fails;
    int64_t held_us; /* pkt waits for its turn since then, 0 = nothing waits */
    uint8_t pkt[RENHDRUM_JOYCON2_REPORT_SIZE];
} RhJc2;
/* Two halves share one radio: the right one sends about half a period after the left one. */
#define RH_JC2_GAP_US 7000
static SRWLOCK rh_jc2_lock = SRWLOCK_INIT;
static RhJc2 rh_jc2[2];
static int64_t rh_jc2_left_us; /* last send of the left half */

static void rh_jc2_free(RhJc2 *j, int silent) {
    uint8_t pkt[RENHDRUM_JOYCON2_REPORT_SIZE];
    for (int i = 0; silent && i < 3 && sdl.send_effect; i++) {
        if (rh.jc2_silent(j->h, pkt) == RENHDRUM_OK) sdl.send_effect(j->joy, pkt, sizeof(pkt));
    }
    rh.jc2_destroy(j->h);
}

static void rh_jc2_detach(void *pad) {
    RhJc2 old[2];
    memset(old, 0, sizeof(old));
    AcquireSRWLockExclusive(&rh_jc2_lock);
    for (int i = 0; i < 2; i++) {
        if (rh_jc2[i].h && (!pad || rh_jc2[i].pad == pad)) {
            old[i] = rh_jc2[i];
            memset(&rh_jc2[i], 0, sizeof(rh_jc2[i]));
        }
    }
    ReleaseSRWLockExclusive(&rh_jc2_lock);
    if (!old[0].h && !old[1].h) return;
    rh_wait_worker_idle(RH_DETACH_WORKER_WAIT_MS);
    for (int i = 0; i < 2; i++) {
        if (old[i].h) rh_jc2_free(&old[i], 1);
    }
}

static int rh_jc2_push(void *pad, int side, int64_t now_us, float al, float fl, float ah, float fh) {
    int took = 0;
    AcquireSRWLockExclusive(&rh_jc2_lock);
    for (int i = 0; i < 2; i++) {
        RhJc2 *j = &rh_jc2[i];
        if (!j->h || (pad && j->pad != pad)) continue;
        /* One half plays both sides when the game drives it alone, or when it is the only one connected. */
        rh.jc2_solo(j->h, pad != NULL || !rh_jc2[1 - i].h);
        rh.jc2_push(j->h, now_us, side == 1, al, fl, ah, fh);
        j->at[side] = now_us;
        j->muted[side] = 0;
        took = 1;
    }
    ReleaseSRWLockExclusive(&rh_jc2_lock);
    return took;
}

static int rh_jc2_active(void *pad) {
    AcquireSRWLockShared(&rh_jc2_lock);
    int on = 0;
    for (int i = 0; i < 2; i++) on |= rh_jc2[i].h && (!pad || rh_jc2[i].pad == pad);
    ReleaseSRWLockShared(&rh_jc2_lock);
    return on;
}

/* ---- Steam Deck trackpad tones (feature report 0xEA via SDL_SendJoystickEffect or HID interface 2; option steam_pad_tones) ----
   Tones and SDL's normal rumble drive the same two actuators, so only one of them runs: the pad is claimed while the
   option is on and SDL or HID takes the report, and goes back to the normal rumble otherwise.
   Locking: rh_deck_lock protects the tone state; rh_deck_hid_lock protects rh_deck_hid during open, write and close.
   Never acquire rh_deck_lock while holding rh_deck_hid_lock (or vice versa). */
static SRWLOCK rh_deck_lock = SRWLOCK_INIT;
static SRWLOCK rh_deck_hid_lock = SRWLOCK_INIT;
static RenHdcValveTone *rh_deck;
static void *rh_deck_pad;
static void *rh_deck_joy;
static void *rh_deck_hid;
static int rh_deck_direct_only; /* 1 = Steam Input stand-in pad: skip SDL, go straight to HID interface 2 */
static int rh_deck_hid_allowed; /* 1 = direct HID fallback is permitted on this OS/pad */
static int rh_deck_probed;      /* 0 = not tried yet, 1 = SDL, 2 = HID interface 2, -1 = refused */
static int rh_deck_owns;        /* tones replace the normal rumble */
static int rh_deck_fails;
static volatile LONG rh_deck_gen;
#define RH_DECK_FAILS_MAX 20

static int rh_deck_has_hid(void) {
    return sdl.is_sdl3 && sdl.hid_enumerate && sdl.hid_free_enumeration &&
           sdl.hid_open_path && sdl.hid_send_feature_report && sdl.hid_close;
}

static int rh_deck_hid_is_allowed(void *joy, int direct_only) {
    if (direct_only) return 1;
#ifdef __linux__
    /* On Linux, opening hidraw of interface 2 causes hid-steam to hide its /dev/input gamepad.
       Only open HID when SDL already holds hidraw; /dev/input/... or missing path keeps normal rumble. */
    const char *path = (sdl.get_joy_path && joy) ? sdl.get_joy_path(joy) : NULL;
    return path && strncmp(path, "/dev/hidraw", 11) == 0;
#else
    (void)joy;
    return 1;
#endif
}

static int rh_deck_hid_open_and_send(LONG gen, const uint8_t *pkt, size_t len) {
    int res = -1;
    AcquireSRWLockExclusive(&rh_deck_hid_lock);
    if (InterlockedCompareExchange(&rh_deck_gen, 0, 0) != gen) {
        ReleaseSRWLockExclusive(&rh_deck_hid_lock);
        return 0;
    }
    if (rh_deck_hid) {
        sdl.hid_close(rh_deck_hid);
        rh_deck_hid = NULL;
    }
    RhSdlHidInfo *devs = sdl.hid_enumerate(0x28DE, 0x1205);
    void *hid = NULL;
    int found = 0;
    for (RhSdlHidInfo *d = devs; d; d = d->next) {
        if (d->interface_number == 2 && d->path && d->path[0] != '\0') {
            found = 1;
            hid = sdl.hid_open_path(d->path);
            break;
        }
    }
    if (devs) sdl.hid_free_enumeration(devs);
    if (!found) {
        res = -1;
    } else if (!hid) {
        res = -2;
    } else if (sdl.hid_send_feature_report(hid, pkt, len) >= 0) {
        rh_deck_hid = hid;
        res = 1;
    } else {
        sdl.hid_close(hid);
        res = -3;
    }
    ReleaseSRWLockExclusive(&rh_deck_hid_lock);
    return res;
}

static int rh_deck_hid_send(LONG gen, const uint8_t *pkt, size_t len) {
    int res = 0;
    AcquireSRWLockExclusive(&rh_deck_hid_lock);
    if (InterlockedCompareExchange(&rh_deck_gen, 0, 0) == gen && rh_deck_hid) {
        res = sdl.hid_send_feature_report(rh_deck_hid, pkt, len) >= 0 ? 1 : -1;
    }
    ReleaseSRWLockExclusive(&rh_deck_hid_lock);
    return res;
}

static void rh_deck_hid_close_if_gen(LONG gen) {
    AcquireSRWLockExclusive(&rh_deck_hid_lock);
    if (InterlockedCompareExchange(&rh_deck_gen, 0, 0) == gen && rh_deck_hid) {
        sdl.hid_close(rh_deck_hid);
        rh_deck_hid = NULL;
    }
    ReleaseSRWLockExclusive(&rh_deck_hid_lock);
}

static int rh_tones_on(void) {
    AcquireSRWLockShared(&rh_store_lock);
    int on = rh_store_get_locked("steam_pad_tones", 0) != 0;
    ReleaseSRWLockShared(&rh_store_lock);
    return on;
}

static void rh_deck_detach(void *pad) {
    AcquireSRWLockExclusive(&rh_deck_lock);
    if (!rh_deck || (pad && rh_deck_pad != pad)) {
        ReleaseSRWLockExclusive(&rh_deck_lock);
        return;
    }
    RenHdcValveTone *t = rh_deck;
    void *joy = rh_deck_joy;
    int probed = rh_deck_probed;
    rh_deck = NULL;
    rh_deck_pad = rh_deck_joy = NULL;
    rh_deck_direct_only = rh_deck_hid_allowed = 0;
    rh_deck_probed = rh_deck_owns = rh_deck_fails = 0;
    InterlockedIncrement(&rh_deck_gen);
    ReleaseSRWLockExclusive(&rh_deck_lock);
    rh_wait_worker_idle(RH_DETACH_WORKER_WAIT_MS);
    uint8_t pkt[RENHDRUM_VALVE_TONE_MAX_SIZE];
    if (probed == 1 && sdl.send_effect && joy) {
        for (int s = 0; s < 2; s++) {
            int n = rh.tone_stop(t, s == 1, pkt);
            if (n > 0) sdl.send_effect(joy, pkt, n);
        }
    }
    AcquireSRWLockExclusive(&rh_deck_hid_lock);
    if (rh_deck_hid) {
        if (probed == 2 || probed == 0) {
            for (int s = 0; s < 2; s++) {
                int n = rh.tone_stop(t, s == 1, pkt);
                if (n > 0 && sdl.hid_send_feature_report) {
                    sdl.hid_send_feature_report(rh_deck_hid, pkt, (size_t)n);
                }
            }
        }
        if (sdl.hid_close) sdl.hid_close(rh_deck_hid);
        rh_deck_hid = NULL;
    }
    ReleaseSRWLockExclusive(&rh_deck_hid_lock);
    rh.tone_destroy(t);
}

static int rh_deck_active(void) {
    AcquireSRWLockShared(&rh_deck_lock);
    int on = rh_deck != NULL;
    ReleaseSRWLockShared(&rh_deck_lock);
    return on;
}

static int rh_deck_owned(void *pad) {
    AcquireSRWLockShared(&rh_deck_lock);
    int on = rh_deck && rh_deck_owns && rh_deck_pad == pad;
    ReleaseSRWLockShared(&rh_deck_lock);
    return on;
}

/* Hands the pad over between tones and the normal rumble. Worker thread only. */
static void rh_deck_hand_over(void) {
    void *pad = NULL;
    const int on = InterlockedCompareExchange(&rh_enabled, 1, 1) != 0 && rh_tones_on();
    AcquireSRWLockExclusive(&rh_deck_lock);
    const int own = rh_deck && rh_deck_probed > 0 && on;
    if (rh_deck && own != rh_deck_owns) {
        rh_deck_owns = own;
        pad = rh_deck_pad;
    }
    ReleaseSRWLockExclusive(&rh_deck_lock);
    if (!pad) return;
    if (own && sdl.rumble_pad) sdl.rumble_pad(pad, 0, 0, 0);
    rh_pads_set_claimed(pad, own);
}

static void rh_deck_step(int64_t now_us) {
    uint8_t pkt[2][RENHDRUM_VALVE_TONE_MAX_SIZE];
    int len[2] = {0, 0};
    int probed = 0, direct_only = 0, hid_allowed = 0;
    LONG gen = 0;
    void *joy = NULL;
    AcquireSRWLockExclusive(&rh_deck_lock);
    if (rh_deck && rh_deck_probed >= 0) {
        joy = rh_deck_joy;
        probed = rh_deck_probed;
        direct_only = rh_deck_direct_only;
        hid_allowed = rh_deck_hid_allowed;
        gen = InterlockedCompareExchange(&rh_deck_gen, 0, 0);
        for (int i = 0; i < 2; i++) {
            len[i] = rh.tone_build(rh_deck, now_us, pkt[i]);
            if (len[i] <= 0) break;
        }
    }
    ReleaseSRWLockExclusive(&rh_deck_lock);
    for (int i = 0; i < 2 && len[i] > 0; i++) {
        if (probed == 0) {
            int next_probed = -1;
            int sdl_tried = 0;
            if (!direct_only && sdl.send_effect && joy) {
                sdl_tried = 1;
                if (sdl_ok(sdl.send_effect(joy, pkt[i], len[i]))) {
                    next_probed = 1;
                }
            }
            if (next_probed < 0) {
                if (hid_allowed && rh_deck_has_hid()) {
                    int hid_res = rh_deck_hid_open_and_send(gen, pkt[i], (size_t)len[i]);
                    if (hid_res == 1) {
                        next_probed = 2;
                    } else if (hid_res == 0) {
                        break;
                    } else if (hid_res == -1) {
                        hos_log("renhdrum: steam deck: HID interface 2 not found, normal rumble only");
                    } else if (hid_res == -2) {
                        const char *err = sdl.get_error ? sdl.get_error() : "";
                        hos_log("renhdrum: steam deck: cannot open HID interface 2 (%s), normal rumble only",
                                err ? err : "");
                    } else {
                        hos_log("renhdrum: steam deck: HID interface 2 refused haptic reports, normal rumble only");
                    }
                } else if (sdl_tried) {
                    hos_log("renhdrum: steam deck: this SDL refuses haptic reports (needs SDL 3.5.2), normal rumble only");
                }
            } else {
                hos_log("renhdrum: on (steam deck trackpad tones, experimental)");
            }
            if (next_probed == 2) {
                hos_log("renhdrum: on (steam deck trackpad tones via HID, experimental)");
            }
            AcquireSRWLockExclusive(&rh_deck_lock);
            if (rh_deck && InterlockedCompareExchange(&rh_deck_gen, 0, 0) == gen) {
                rh_deck_probed = next_probed;
            }
            ReleaseSRWLockExclusive(&rh_deck_lock);
            probed = next_probed;
            if (probed <= 0) break;
            continue;
        }

        int ok = 0;
        if (probed == 1) {
            ok = (sdl.send_effect && joy) ? sdl_ok(sdl.send_effect(joy, pkt[i], len[i])) : 0;
        } else if (probed == 2) {
            int wr = rh_deck_hid_send(gen, pkt[i], (size_t)len[i]);
            if (wr == 0) break;
            ok = (wr > 0);
        }

        int lost = 0;
        AcquireSRWLockExclusive(&rh_deck_lock);
        if (rh_deck && InterlockedCompareExchange(&rh_deck_gen, 0, 0) == gen) {
            rh_deck_fails = ok ? 0 : rh_deck_fails + 1;
            if (rh_deck_fails >= RH_DECK_FAILS_MAX) {
                rh_deck_probed = -1;
                lost = 1;
            }
        }
        ReleaseSRWLockExclusive(&rh_deck_lock);
        if (lost) {
            if (probed == 2) rh_deck_hid_close_if_gen(gen);
            hos_log("renhdrum: steam deck: haptic reports failing, using normal rumble");
            break;
        }
    }
    rh_deck_hand_over();
}

/* ---- DualSense state (per-pad slots; lock order: restart_lock -> tri_lock -> lock -> dsp_lock -> audio_claim_lock) ---- */
/* An IMPACT_PULSE beats layer 1 this long: the core pulse length (IMPACT_DURATION_MS 150 in RenHDrum). */
#define RH_PULSE_BEATS_TRI_MS 150
static const uint8_t RH_TRIG_OFF[11] = {0x05};
static volatile LONG rh_trig_strength_pct = 100;
static volatile LONG rh_trig_sens = 1;         /* 0 Low, 1 Normal, 2 High */
static volatile LONG rh_trig_test_gen = 0;     /* bumped when Test vibration is pressed */
static volatile LONG64 rh_test_until_us = 0;   /* active Test rumble window end (us) */
static volatile LONG rh_test_pulse_toggle = 0; /* alternates test pitch on rapid presses */

/* Single force-scaling point for every 11-byte trigger effect (DualSense USB/BT and Flydigi Apex 5). */
static void scale_trigger_effect(const uint8_t in11[11], int pct, uint8_t out11[11]) {
    if (rh.trigger_scale_force) {
        rh.trigger_scale_force(in11, pct, out11);
    } else {
        memcpy(out11, pct <= 0 ? RH_TRIG_OFF : in11, 11);
    }
}

/* Single force-scaling point for Xbox trigger motor levels. */
static uint16_t scale_xbox_trigger(uint16_t level, int pct) {
    if (rh.trigger_scale_xbox) return rh.trigger_scale_xbox(level, pct);
    return pct <= 0 ? 0 : level;
}

static RenHdcTriTrigger *make_tri_trigger(void) {
    if (!rh.tri_create) return NULL;
    RenHdcTriTrigger *t = rh.tri_create();
    if (t) {
        if (rh.tri_set_force_set) rh.tri_set_force_set(t, 1);
        if (rh.tri_set_sensitivity)
            rh.tri_set_sensitivity(t, (int)InterlockedCompareExchange(&rh_trig_sens, 1, 1));
    }
    return t;
}

typedef struct RhTrigTest {
    RenHdcTriTrigger *tri[2];
    uint32_t seen_gen;
    uint32_t start_ms[2];
    uint8_t active[2];
    uint16_t xbox_lvl[2];
} RhTrigTest;

static void trig_test_init(RhTrigTest *tt) {
    memset(tt, 0, sizeof *tt);
    tt->seen_gen = (uint32_t)InterlockedCompareExchange(&rh_trig_test_gen, 0, 0);
}

static void trig_test_drop(RhTrigTest *tt) {
    for (int s = 0; s < 2; s++) {
        if (tt->tri[s] && rh.tri_destroy) rh.tri_destroy(tt->tri[s]);
        tt->tri[s] = NULL;
        tt->active[s] = 0;
        tt->xbox_lvl[s] = 0;
    }
}

static void trig_test_sample(uint32_t dt, float *al, float *fl, float *ah, float *fh, int *done) {
    *done = 0;
    if (dt < 60u) {
        *al = 0.20f; *fl = 180.0f; *ah = 0.01f; *fh = 250.0f;
    } else if (dt < 350u) {
        *al = 0.0f; *fl = 160.0f; *ah = 0.0f; *fh = 320.0f;
    } else if (dt < 600u) {
        *al = 0.60f; *fl = 160.0f; *ah = 0.10f; *fh = 320.0f;
    } else {
        *al = 0.0f; *fl = 160.0f; *ah = 0.0f; *fh = 320.0f;
        *done = 1;
    }
}

static int trig_test_step_ds(RhTrigTest *tt, uint32_t ms, const int depth[2], uint8_t out_eff[2][11]) {
    const uint32_t gen = (uint32_t)InterlockedCompareExchange(&rh_trig_test_gen, 0, 0);
    if (gen != tt->seen_gen) {
        tt->seen_gen = gen;
        for (int s = 0; s < 2; s++) {
            tt->active[s] = 0;
            if (depth[s] > 12) {
                if (tt->tri[s] && rh.tri_destroy) rh.tri_destroy(tt->tri[s]);
                tt->tri[s] = make_tri_trigger();
                tt->start_ms[s] = ms;
                tt->active[s] = tt->tri[s] != NULL;
            }
        }
    }
    int mask = 0;
    for (int s = 0; s < 2; s++) {
        if (!tt->active[s]) continue;
        const int32_t signed_dt = (int32_t)(ms - tt->start_ms[s]);
        const uint32_t dt = signed_dt < 0 ? 0u : (uint32_t)signed_dt;
        float al, fl, ah, fh;
        int done = 0;
        trig_test_sample(dt, &al, &fl, &ah, &fh, &done);
        if (done) {
            tt->active[s] = 0;
            if (tt->tri[s] && rh.tri_destroy) rh.tri_destroy(tt->tri[s]);
            tt->tri[s] = NULL;
            memcpy(out_eff[s], RH_TRIG_OFF, 11);
            mask |= 1 << s;
        } else if (tt->tri[s] && rh.tri_update) {
            if (rh.tri_update(tt->tri[s], ms, (uint8_t)(depth[s] > 12 ? depth[s] : 13),
                              al, fl, ah, fh, true, out_eff[s]) == 1) {
                mask |= 1 << s;
            }
        }
    }
    return mask;
}

static int trig_test_step_xbox(RhTrigTest *tt, uint32_t ms, const int depth[2]) {
    const uint32_t gen = (uint32_t)InterlockedCompareExchange(&rh_trig_test_gen, 0, 0);
    if (gen != tt->seen_gen) {
        tt->seen_gen = gen;
        for (int s = 0; s < 2; s++) {
            tt->active[s] = 0;
            tt->xbox_lvl[s] = 0;
            if (depth[s] > 12) {
                if (tt->tri[s] && rh.tri_destroy) rh.tri_destroy(tt->tri[s]);
                tt->tri[s] = make_tri_trigger();
                tt->start_ms[s] = ms;
                tt->active[s] = tt->tri[s] != NULL;
            }
        }
    }
    int active_any = 0;
    for (int s = 0; s < 2; s++) {
        if (!tt->active[s]) { tt->xbox_lvl[s] = 0; continue; }
        const int32_t signed_dt = (int32_t)(ms - tt->start_ms[s]);
        const uint32_t dt = signed_dt < 0 ? 0u : (uint32_t)signed_dt;
        float al, fl, ah, fh;
        int done = 0;
        trig_test_sample(dt, &al, &fl, &ah, &fh, &done);
        if (done) {
            tt->active[s] = 0;
            tt->xbox_lvl[s] = 0;
            if (tt->tri[s] && rh.tri_destroy) rh.tri_destroy(tt->tri[s]);
            tt->tri[s] = NULL;
        } else if (tt->tri[s] && rh.tri_update_xbox) {
            uint16_t lv = 0;
            if (rh.tri_update_xbox(tt->tri[s], ms, (uint8_t)(depth[s] > 12 ? depth[s] : 13),
                                   al, fl, ah, fh, true, &lv) >= 0) {
                tt->xbox_lvl[s] = lv;
            }
            active_any = 1;
        }
    }
    return active_any;
}

void rh_trigger_test_start(void) {
    InterlockedIncrement(&rh_trig_test_gen);
}
typedef struct RhDsSlot {
    SRWLOCK restart_lock;
    SRWLOCK tri_lock;
    SRWLOCK lock;
    SRWLOCK dsp_lock;
    int active;
    void *pad;
    void *joy;
    uint16_t vid;
    uint16_t pid;
    int is_bt;
    char hid_path[512];
    char sdl_container_id[128];
    RenHdcDualSenseDsp *dsp;
    int dsp_vol;
    int dsp_crisp;
    void *audio_stream;
    uint32_t audio_device;
    uint32_t dev2;
    char audio_name[256];
    int audio_attempts;
    int audio_opening;
    uint32_t audio_open_gen;
    int64_t next_audio_retry_us;
    int64_t next_audio_check_us;
    void *bt_hid;
    HANDLE bt_thread;
    volatile LONG bt_run;
    volatile LONG bt_warned;
    int bt_unsupported;
    int bt_starting;
    int64_t bt_next_retry_us;
    int64_t bt_last_reopen_us;
    int speaker_on;
    int speaker_logged;
    int trigger_logged;
    int bt_report36;
    RenHdcTriTrigger *tri[2];
    float tri_sample[2][4];
    int tri_fresh[2];
    RenHdcTriggerPreset *preset[2];
    LONG preset_gen[2];
    int preset_active[2];
    uint32_t pulse_until_ms[2];   /* 6c round 1: until then an IMPACT_PULSE beats layer 1 (0 = none pending) */
    uint8_t preset_last[2][11];   /* the last bytes a running preset sent (6a: back after a layer-1 effect) */
    uint8_t tri_last[2][11];
    int tri_last_valid[2];
    int dir_active[2];
    int trig_held[2];
    int trig_off;
    uint8_t raw_trig[2][11];
    uint8_t sent_trig[2][11];
    int last_trig_pct;
    RhTrigTest trig_test;
    uint8_t bt_effect[2][11];
    int bt_effect_set[2];
    int bt_release_once[2];
    int64_t at[2];
    int muted[2];
} RhDsSlot;

static RhDsSlot rh_ds_slots[RH_MAX_PADS];
static SRWLOCK rh_ds_audio_claim_lock = SRWLOCK_INIT;
static uint32_t rh_claimed_audio_devs[RH_MAX_PADS];
static char rh_claimed_audio_names[RH_MAX_PADS][256];
static volatile LONG rh_presets_ready = 0;
static volatile LONG rh_preset_packed[2];
static volatile LONG rh_preset_gen[2];
static volatile LONG rh_preset_manual[2];
static volatile LONG rh_trig_external[2]; /* host game owns the trigger of this side (rh_trigger_external) */
#ifdef RENHDRUM_LAB_BENCH
static volatile LONG rh_lab_spk_route = 0x38;
#endif

/* ---- Xbox One S state ---- */
static SRWLOCK rh_xb_lock = SRWLOCK_INIT;
static RenHdcXboxRumble *rh_xb;
static RenHdcXboxDirect *rh_xb_direct;
static void *rh_xb_pad;
static void *rh_xb_joy;
static int rh_xb_triggers;
/* 0 = Xbox One S style (4 motors); 1 = Xbox 360 / XInput pad without trigger motors (2 motors, triggers folded into
   the grips by the core); 2 = DualShock 4 (2 motors); 3 = Flydigi Apex 5 (2 motors). The 2-motor kinds never use
   Direct mode. */
static int rh_xb_kind;
static int rh_xb_strength = 100;
static int rh_xb_direct_mode;
static int rh_xb_trigger_rumble = 1;
static int rh_xb_reactive_triggers = 1;
static int64_t rh_xb_at[2];
static int rh_xb_muted[2];
/* Situation triggers (4-motor pads only; same state machine as the DualSense). The level replaces the trigger motor
   value while above 0. All touched under rh_xb_lock. */
static RenHdcTriTrigger *rh_xb_tri[2];
static float rh_xb_tri_sample[2][4];
static int rh_xb_tri_fresh[2];
static uint16_t rh_xb_tri_level[2];
static uint16_t rh_xb_kart_level[2];
static int rh_xb_tri_due;
static int64_t rh_xb_trig_sent_us;
static uint16_t rh_xb_trig_sent[2];
static uint16_t rh_xb_made[4];  /* last motors the core made, replayed when only the trigger level changed */
static RhTrigTest rh_xb_trig_test;

/* ---- Steam Controller 2026 grips state ---- */
static SRWLOCK rh_sv_lock = SRWLOCK_INIT;
static RenHdcDualSenseDsp *rh_sv_dsp;
static void *rh_sv_pad;
static void *rh_sv_hid;
static HANDLE rh_sv_thread;
static volatile LONG rh_sv_run;
static uint8_t rh_sv_format;
static int rh_sv_vol = 100;
static int rh_sv_crisp = 1;
static int64_t rh_sv_at[2];
static int rh_sv_muted[2];
static RenHdcValveTone *rh_sv_tone; /* trackpad tones, only the grips thread writes to rh_sv_hid */

/* ---- Worker thread ---- */
static HANDLE rh_thread;
static volatile LONG rh_run;
static volatile LONG rh_worker_tid;
static SRWLOCK rh_worker_sync_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE rh_worker_sync_cv = CONDITION_VARIABLE_INIT;
static uint64_t rh_worker_epoch; /* odd while rh_worker is mid-iteration; even between iterations */

static void rh_wait_worker_idle(uint32_t timeout_ms) {
    if (InterlockedCompareExchange(&rh_worker_tid, 0, 0) == (LONG)GetCurrentThreadId()) return;

    AcquireSRWLockExclusive(&rh_worker_sync_lock);
    uint64_t ep = rh_worker_epoch;
    if ((ep & 1u) != 0) {
        ULONGLONG start = GetTickCount64();
        while (rh_worker_epoch == ep) {
            ULONGLONG elapsed = GetTickCount64() - start;
            if (elapsed >= (ULONGLONG)timeout_ms) break;
            DWORD wait_ms = (DWORD)((ULONGLONG)timeout_ms - elapsed);
            if (wait_ms == 0) wait_ms = 1;
            SleepConditionVariableSRW(&rh_worker_sync_cv, &rh_worker_sync_lock, wait_ms, 0);
        }
        if (rh_worker_epoch == ep) {
            ReleaseSRWLockExclusive(&rh_worker_sync_lock);
            hos_log("renhdrum: rh_detach timed out waiting %u ms for worker thread", (unsigned)timeout_ms);
            return;
        }
    }
    ReleaseSRWLockExclusive(&rh_worker_sync_lock);
}

#ifdef RENHDRUM_LAB_BENCH
static volatile LONG rh_lab_xbox_hold_on;

static int rh_lab_xbox_held(void) {
    return InterlockedCompareExchange(&rh_lab_xbox_hold_on, 0, 0) != 0;
}

void rh_lab_xbox_hold(int on) {
    InterlockedExchange(&rh_lab_xbox_hold_on, on ? 1 : 0);
    if (on) rh_wait_worker_idle(100);
}
#endif

/* ---- Helper: HID path resolution ---- */
static const char *rh_pad_hid_path(void *pad) {
    void *joy = sdl.get_joy ? sdl.get_joy(pad) : pad;
    const char *path = NULL;
    if (sdl.is_sdl3 && sdl.get_gamepad_path) path = sdl.get_gamepad_path(pad);
    if (!sdl.is_sdl3 && sdl.get_controller_path) path = sdl.get_controller_path(pad);
    if ((!path || !*path) && sdl.get_joy_path && joy) path = sdl.get_joy_path(joy);
    return path;
}

static int rh_ds_hid_path_in_use(const char *path, int ignore_slot) {
    if (!path || !*path) return 0;
    int in_use = 0;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (i == ignore_slot) continue;
        AcquireSRWLockShared(&rh_ds_slots[i].lock);
        if (rh_ds_slots[i].active && rh_ds_slots[i].hid_path[0] != '\0' &&
            _stricmp(rh_ds_slots[i].hid_path, path) == 0) {
            in_use = 1;
        }
        ReleaseSRWLockShared(&rh_ds_slots[i].lock);
        if (in_use) break;
    }
    return in_use;
}

static void *rh_open_bt_hid_strict(const char *path, int ignore_slot, int *out_reason) {
    if (out_reason) *out_reason = 0;
    if (!path || !*path) {
        if (out_reason) *out_reason = 1;
        return NULL;
    }
    if (rh_ds_hid_path_in_use(path, ignore_slot)) {
        if (out_reason) *out_reason = 2;
        return NULL;
    }
    if (!sdl.hid_open_path) {
        if (out_reason) *out_reason = 3;
        return NULL;
    }
    void *hid_dev = sdl.hid_open_path(path);
    if (!hid_dev && out_reason) *out_reason = 3;
    return hid_dev;
}

static int rh_ds_is_audio_dev_claimed(uint32_t dev_id) {
    if (dev_id == 0) return 0;
    int claimed = 0;
    AcquireSRWLockShared(&rh_ds_audio_claim_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (rh_claimed_audio_devs[i] == dev_id) {
            claimed = 1;
            break;
        }
    }
    ReleaseSRWLockShared(&rh_ds_audio_claim_lock);
    return claimed;
}

static int rh_ds_claim_audio_dev(uint32_t dev_id) {
    if (dev_id == 0) return 0;
    AcquireSRWLockExclusive(&rh_ds_audio_claim_lock);
    int free_i = -1;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (rh_claimed_audio_devs[i] == dev_id) {
            ReleaseSRWLockExclusive(&rh_ds_audio_claim_lock);
            return 0;
        }
        if (rh_claimed_audio_devs[i] == 0 && free_i < 0) free_i = i;
    }
    if (free_i < 0) {
        ReleaseSRWLockExclusive(&rh_ds_audio_claim_lock);
        return 0;
    }
    rh_claimed_audio_devs[free_i] = dev_id;
    ReleaseSRWLockExclusive(&rh_ds_audio_claim_lock);
    return 1;
}

static void rh_ds_release_audio_dev(uint32_t dev_id) {
    if (dev_id == 0) return;
    AcquireSRWLockExclusive(&rh_ds_audio_claim_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (rh_claimed_audio_devs[i] == dev_id) {
            rh_claimed_audio_devs[i] = 0;
        }
    }
    ReleaseSRWLockExclusive(&rh_ds_audio_claim_lock);
}

static int rh_ds_is_audio_name_claimed(const char *name) {
    if (!name || !*name) return 0;
    int claimed = 0;
    AcquireSRWLockShared(&rh_ds_audio_claim_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (rh_claimed_audio_names[i][0] != '\0' && _stricmp(rh_claimed_audio_names[i], name) == 0) {
            claimed = 1;
            break;
        }
    }
    ReleaseSRWLockShared(&rh_ds_audio_claim_lock);
    return claimed;
}

static int rh_ds_claim_audio_name(const char *name) {
    if (!name || !*name) return 0;
    AcquireSRWLockExclusive(&rh_ds_audio_claim_lock);
    int free_i = -1;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (rh_claimed_audio_names[i][0] != '\0' && _stricmp(rh_claimed_audio_names[i], name) == 0) {
            ReleaseSRWLockExclusive(&rh_ds_audio_claim_lock);
            return 0;
        }
        if (rh_claimed_audio_names[i][0] == '\0' && free_i < 0) free_i = i;
    }
    if (free_i < 0) {
        ReleaseSRWLockExclusive(&rh_ds_audio_claim_lock);
        return 0;
    }
    snprintf(rh_claimed_audio_names[free_i], sizeof(rh_claimed_audio_names[free_i]), "%s", name);
    ReleaseSRWLockExclusive(&rh_ds_audio_claim_lock);
    return 1;
}

static void rh_ds_release_audio_name(const char *name) {
    if (!name || !*name) return;
    AcquireSRWLockExclusive(&rh_ds_audio_claim_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (rh_claimed_audio_names[i][0] != '\0' && _stricmp(rh_claimed_audio_names[i], name) == 0) {
            rh_claimed_audio_names[i][0] = '\0';
        }
    }
    ReleaseSRWLockExclusive(&rh_ds_audio_claim_lock);
}

/* ---- 3-tier DualSense USB audio matching (SDL 3.6+ -> Windows Container ID -> claimed fallback) ---- */
#ifdef _WIN32
typedef struct RhDevPropKey {
    GUID fmtid;
    ULONG pid;
} RhDevPropKey;

static const RhDevPropKey RH_DEVPKEY_CONTAINER_ID = {
    {0x8c7ed206u, 0x3f8au, 0x4827u, {0xb3u, 0xabu, 0xaeu, 0x9eu, 0x1fu, 0xaeu, 0xfcu, 0x6cu}}, 2u
};
static const RhDevPropKey RH_DEVPKEY_INSTANCE_ID = {
    {0x78c34fc8u, 0x104au, 0x4acau, {0x9eu, 0xa4u, 0x52u, 0x4du, 0x52u, 0x99u, 0x6eu, 0x57u}}, 256u
};
static const PROPERTYKEY RH_PKEY_CONTAINER_ID = {
    {0x8c7ed206u, 0x3f8au, 0x4827u, {0xb3u, 0xabu, 0xaeu, 0x9eu, 0x1fu, 0xaeu, 0xfcu, 0x6cu}}, 2u
};
static const PROPERTYKEY RH_PKEY_FRIENDLY_NAME = {
    {0xa45c254eu, 0xdf1cu, 0x4efdu, {0x80u, 0x20u, 0x67u, 0xd1u, 0x46u, 0xa8u, 0x50u, 0xe0u}}, 14u
};
static const GUID RH_CLSID_MMDEV_ENUM = {
    0xbcde0395u, 0xe52fu, 0x467cu, {0x8eu, 0x3du, 0xc4u, 0x57u, 0x92u, 0x91u, 0x69u, 0x2eu}
};
static const GUID RH_IID_IMMDEV_ENUM = {
    0xa95664d2u, 0x9614u, 0x4f35u, {0xa7u, 0x46u, 0xdeu, 0x8du, 0xb6u, 0x36u, 0x17u, 0xe6u}
};

static SRWLOCK rh_win_cid_lock = SRWLOCK_INIT;
static struct {
    int tried;
    HMODULE cfgmgr32;
    HMODULE ole32;
    DWORD (WINAPI *cm_get_iface_prop)(const WCHAR *, const RhDevPropKey *, ULONG *, PBYTE, PULONG, ULONG);
    DWORD (WINAPI *cm_locate_devnode)(DWORD *, const WCHAR *, ULONG);
    DWORD (WINAPI *cm_get_devnode_prop)(DWORD, const RhDevPropKey *, ULONG *, PBYTE, PULONG, ULONG);
    HRESULT (WINAPI *co_init_ex)(LPVOID, DWORD);
    HRESULT (WINAPI *co_create_inst)(const GUID *, LPUNKNOWN, DWORD, const GUID *, LPVOID *);
    void (WINAPI *co_uninit)(void);
    HRESULT (WINAPI *propvar_clear)(PROPVARIANT *);
} win_cid_api;

static void rh_win_audio_api_init(void) {
    AcquireSRWLockExclusive(&rh_win_cid_lock);
    if (!win_cid_api.tried) {
        win_cid_api.tried = 1;
        win_cid_api.cfgmgr32 = LoadLibraryExW(L"cfgmgr32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (win_cid_api.cfgmgr32) {
            rh_load_proc(&win_cid_api.cm_get_iface_prop, win_cid_api.cfgmgr32, "CM_Get_Device_Interface_PropertyW");
            rh_load_proc(&win_cid_api.cm_locate_devnode, win_cid_api.cfgmgr32, "CM_Locate_DevNodeW");
            rh_load_proc(&win_cid_api.cm_get_devnode_prop, win_cid_api.cfgmgr32, "CM_Get_DevNode_PropertyW");
        }
        win_cid_api.ole32 = LoadLibraryExW(L"ole32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (win_cid_api.ole32) {
            rh_load_proc(&win_cid_api.co_init_ex, win_cid_api.ole32, "CoInitializeEx");
            rh_load_proc(&win_cid_api.co_create_inst, win_cid_api.ole32, "CoCreateInstance");
            rh_load_proc(&win_cid_api.co_uninit, win_cid_api.ole32, "CoUninitialize");
            rh_load_proc(&win_cid_api.propvar_clear, win_cid_api.ole32, "PropVariantClear");
        }
    }
    ReleaseSRWLockExclusive(&rh_win_cid_lock);
}

#else
typedef struct GUID { uint32_t Data1; uint16_t Data2, Data3; uint8_t Data4[8]; } GUID;
#endif

static int rh_guid_is_null(const GUID *g) {
    static const GUID zero = {0};
    return !g || memcmp(g, &zero, sizeof(GUID)) == 0;
}

static int rh_hex_val(int ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static int rh_parse_hex_u32(const char *s, int n, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) {
        int d = rh_hex_val((unsigned char)s[i]);
        if (d < 0) return 0;
        v = (v << 4) | (uint32_t)d;
    }
    *out = v;
    return 1;
}

static int rh_parse_guid_utf8(const char *s, GUID *out) {
    if (!s || !out) return 0;
    size_t len = strlen(s);
    if (len == 38 && s[0] == '{' && s[37] == '}') {
        s++;
        len = 36;
    }
    if (len != 36) return 0;
    if (s[8] != '-' || s[13] != '-' || s[18] != '-' || s[23] != '-') return 0;
    uint32_t d1 = 0, d2 = 0, d3 = 0, b01 = 0, b27 = 0, b45 = 0;
    if (!rh_parse_hex_u32(s, 8, &d1) ||
        !rh_parse_hex_u32(s + 9, 4, &d2) ||
        !rh_parse_hex_u32(s + 14, 4, &d3) ||
        !rh_parse_hex_u32(s + 19, 4, &b01) ||
        !rh_parse_hex_u32(s + 24, 6, &b27) ||
        !rh_parse_hex_u32(s + 30, 6, &b45)) {
        return 0;
    }
    GUID g;
    g.Data1 = (unsigned long)d1;
    g.Data2 = (unsigned short)d2;
    g.Data3 = (unsigned short)d3;
    g.Data4[0] = (unsigned char)((b01 >> 8) & 0xFFu);
    g.Data4[1] = (unsigned char)(b01 & 0xFFu);
    g.Data4[2] = (unsigned char)((b27 >> 16) & 0xFFu);
    g.Data4[3] = (unsigned char)((b27 >> 8) & 0xFFu);
    g.Data4[4] = (unsigned char)(b27 & 0xFFu);
    g.Data4[5] = (unsigned char)((b45 >> 16) & 0xFFu);
    g.Data4[6] = (unsigned char)((b45 >> 8) & 0xFFu);
    g.Data4[7] = (unsigned char)(b45 & 0xFFu);
    if (rh_guid_is_null(&g)) return 0;
    *out = g;
    return 1;
}

#ifdef _WIN32
static int rh_parse_guid_wstr(const wchar_t *s, GUID *out) {
    if (!s || !out) return 0;
    char buf[64];
    int i = 0;
    while (s[i] != L'\0') {
        if (i >= (int)sizeof(buf) - 1 || s[i] < 0 || s[i] > 127) return 0;
        buf[i] = (char)s[i];
        i++;
    }
    buf[i] = '\0';
    return rh_parse_guid_utf8(buf, out);
}
#endif

static int rh_is_null_guid_str(const char *s) {
    if (!s || !*s) return 1;
    return _stricmp(s, "00000000-0000-0000-0000-000000000000") == 0 ||
           _stricmp(s, "{00000000-0000-0000-0000-000000000000}") == 0;
}

static int rh_container_id_equal(const char *a, const char *b) {
    if (rh_is_null_guid_str(a) || rh_is_null_guid_str(b)) return 0;
    GUID ga, gb;
    int pa = rh_parse_guid_utf8(a, &ga);
    int pb = rh_parse_guid_utf8(b, &gb);
    if (pa && pb) return memcmp(&ga, &gb, sizeof(GUID)) == 0;
    if (pa != pb) return 0;
    return strcmp(a, b) == 0;
}

typedef struct RhAudioCandidate {
    uint32_t dev_id;
    const char *name;
    int channels;
    const char *sdl_container_id;
    int already_claimed;
} RhAudioCandidate;

static int rh_ds_pick_audio_candidate(const RhAudioCandidate *cands, int count,
                                      const char *pad_sdl_container_id,
                                      const char win_names[][256], const int *win_unique, int win_count,
                                      int *out_tier) {
    if (out_tier) *out_tier = 0;
    if (!cands || count <= 0) return -1;

    const int have_pad_sdl_cid = !rh_is_null_guid_str(pad_sdl_container_id);

    /* Tier 1: SDL 3.6+ runtime container ID properties (cross-platform). */
    if (have_pad_sdl_cid) {
        for (int i = 0; i < count; i++) {
            if (cands[i].already_claimed || cands[i].channels < 4) continue;
            if (cands[i].sdl_container_id &&
                rh_container_id_equal(pad_sdl_container_id, cands[i].sdl_container_id)) {
                if (out_tier) *out_tier = 1;
                return i;
            }
        }
    }

    /* Tier 2: Windows runtime Container ID (matched via unique FriendlyName). */
    int had_unique_win_name = 0;
    if (win_names && win_unique && win_count > 0) {
        for (int k = 0; k < win_count; k++) {
            if (!win_unique[k] || win_names[k][0] == '\0') continue;
            had_unique_win_name = 1;
            for (int i = 0; i < count; i++) {
                if (cands[i].already_claimed || cands[i].channels < 4 || !cands[i].name) continue;
                /* Known differing container IDs must never match. */
                if (have_pad_sdl_cid && !rh_is_null_guid_str(cands[i].sdl_container_id) &&
                    !rh_container_id_equal(pad_sdl_container_id, cands[i].sdl_container_id)) {
                    continue;
                }
                if (strcmp(cands[i].name, win_names[k]) == 0) {
                    if (out_tier) *out_tier = 2;
                    return i;
                }
            }
        }
    }

    /* If we know the pad's Container ID (from SDL or a unique Windows lookup) and no matching speaker
       is available yet, return -1 so the caller retries instead of claiming another controller's speaker. */
    if (have_pad_sdl_cid || had_unique_win_name) {
        return -1;
    }

    /* Tier 3: fallback by DualSense device name + claimed list order (only when Container ID is unknown
       or Windows FriendlyNames are ambiguous). */
    for (int i = 0; i < count; i++) {
        if (cands[i].already_claimed || cands[i].channels < 4 || !cands[i].name) continue;
        if (strstr(cands[i].name, "DualSense") || strstr(cands[i].name, "Wireless Controller")) {
            if (out_tier) *out_tier = 3;
            return i;
        }
    }
    return -1;
}

static int rh_ds_need_win_lookup(int first_tier, const char *hid_path) {
    return (first_tier != 1 && hid_path && hid_path[0]) ? 1 : 0;
}

#ifdef _WIN32
static int rh_win_hid_container_id(const char *hid_path_utf8, GUID *out_guid) {
    if (!hid_path_utf8 || !*hid_path_utf8 || !out_guid) return 0;
    rh_win_audio_api_init();
    if (!win_cid_api.cm_get_iface_prop) return 0;

    WCHAR wpath[512];
    int wlen = MultiByteToWideChar(CP_UTF8, 0, hid_path_utf8, -1, wpath, (int)(sizeof(wpath) / sizeof(wpath[0])));
    if (wlen <= 0) return 0;

    GUID g = {0};
    ULONG ptype = 0;
    ULONG cb = (ULONG)sizeof(g);
    if (win_cid_api.cm_get_iface_prop(wpath, &RH_DEVPKEY_CONTAINER_ID, &ptype, (PBYTE)&g, &cb, 0) == 0 &&
        ptype == 0x0000000Du /* DEVPROP_TYPE_GUID */ && cb == sizeof(GUID) && !rh_guid_is_null(&g)) {
        *out_guid = g;
        return 1;
    }

    if (win_cid_api.cm_locate_devnode && win_cid_api.cm_get_devnode_prop) {
        WCHAR inst_id[256];
        ULONG itype = 0;
        ULONG icb = (ULONG)sizeof(inst_id);
        if (win_cid_api.cm_get_iface_prop(wpath, &RH_DEVPKEY_INSTANCE_ID, &itype, (PBYTE)inst_id, &icb, 0) == 0 &&
            itype == 0x00000012u /* DEVPROP_TYPE_STRING */ && icb >= sizeof(WCHAR)) {
            inst_id[sizeof(inst_id) / sizeof(inst_id[0]) - 1] = L'\0';
            DWORD devinst = 0;
            if (win_cid_api.cm_locate_devnode(&devinst, inst_id, 0) == 0) {
                memset(&g, 0, sizeof(g));
                ptype = 0;
                cb = (ULONG)sizeof(g);
                if (win_cid_api.cm_get_devnode_prop(devinst, &RH_DEVPKEY_CONTAINER_ID, &ptype, (PBYTE)&g, &cb, 0) == 0 &&
                    ptype == 0x0000000Du && cb == sizeof(GUID) && !rh_guid_is_null(&g)) {
                    *out_guid = g;
                    return 1;
                }
            }
        }
    }
    return 0;
}

static int rh_win_read_prop_container_id(IPropertyStore *ps, GUID *out_guid) {
    if (!ps || !out_guid) return 0;
    PROPVARIANT pv;
    memset(&pv, 0, sizeof(pv));
    if (FAILED(ps->lpVtbl->GetValue(ps, &RH_PKEY_CONTAINER_ID, &pv))) return 0;
    int ok = 0;
    if (pv.vt == VT_LPWSTR && pv.pwszVal) {
        ok = rh_parse_guid_wstr(pv.pwszVal, out_guid);
    } else if (pv.vt == VT_CLSID && pv.puuid && !rh_guid_is_null(pv.puuid)) {
        *out_guid = *pv.puuid;
        ok = 1;
    }
    if (win_cid_api.propvar_clear) win_cid_api.propvar_clear(&pv);
    return ok;
}

static int rh_win_read_prop_friendly_name(IPropertyStore *ps, char *out_utf8, int cap) {
    if (!ps || !out_utf8 || cap <= 0) return 0;
    out_utf8[0] = '\0';
    PROPVARIANT pv;
    memset(&pv, 0, sizeof(pv));
    if (FAILED(ps->lpVtbl->GetValue(ps, &RH_PKEY_FRIENDLY_NAME, &pv))) return 0;
    int ok = 0;
    if (pv.vt == VT_LPWSTR && pv.pwszVal && pv.pwszVal[0] != L'\0') {
        int n = WideCharToMultiByte(CP_UTF8, 0, pv.pwszVal, -1, out_utf8, cap, NULL, NULL);
        if (n > 0) ok = 1;
    }
    if (win_cid_api.propvar_clear) win_cid_api.propvar_clear(&pv);
    return ok;
}

static int rh_win_find_audio_names_by_container_id(const GUID *target_cid,
                                                   char out_names[][256], int out_unique[], int max_names) {
    if (!target_cid || rh_guid_is_null(target_cid) || !out_names || !out_unique || max_names <= 0) return 0;
    rh_win_audio_api_init();
    if (!win_cid_api.co_init_ex || !win_cid_api.co_create_inst || !win_cid_api.co_uninit) return 0;

    HRESULT co_hr = win_cid_api.co_init_ex(NULL, COINIT_MULTITHREADED);
    int need_uninit = SUCCEEDED(co_hr) ? 1 : 0;
    if (FAILED(co_hr) && co_hr != RPC_E_CHANGED_MODE) return 0;

    IMMDeviceEnumerator *enumerator = NULL;
    IMMDeviceCollection *collection = NULL;
    int found = 0;
    if (SUCCEEDED(win_cid_api.co_create_inst(&RH_CLSID_MMDEV_ENUM, NULL, CLSCTX_ALL,
                                             &RH_IID_IMMDEV_ENUM, (void **)&enumerator)) && enumerator &&
        SUCCEEDED(enumerator->lpVtbl->EnumAudioEndpoints(enumerator, eRender, DEVICE_STATE_ACTIVE, &collection)) &&
        collection) {
        UINT ep_count = 0;
        collection->lpVtbl->GetCount(collection, &ep_count);
        for (UINT i = 0; i < ep_count && found < max_names; i++) {
            IMMDevice *dev = NULL;
            if (FAILED(collection->lpVtbl->Item(collection, i, &dev)) || !dev) continue;
            IPropertyStore *ps = NULL;
            if (SUCCEEDED(dev->lpVtbl->OpenPropertyStore(dev, STGM_READ, &ps)) && ps) {
                GUID cid = {0};
                if (rh_win_read_prop_container_id(ps, &cid) && memcmp(&cid, target_cid, sizeof(GUID)) == 0) {
                    if (rh_win_read_prop_friendly_name(ps, out_names[found], 256)) {
                        out_unique[found] = 1;
                        found++;
                    }
                }
                ps->lpVtbl->Release(ps);
            }
            dev->lpVtbl->Release(dev);
        }
        if (found > 0) {
            for (int k = 0; k < found; k++) {
                int label_matches = 0;
                for (UINT i = 0; i < ep_count; i++) {
                    IMMDevice *dev = NULL;
                    if (FAILED(collection->lpVtbl->Item(collection, i, &dev)) || !dev) continue;
                    IPropertyStore *ps = NULL;
                    if (SUCCEEDED(dev->lpVtbl->OpenPropertyStore(dev, STGM_READ, &ps)) && ps) {
                        char label[256];
                        if (rh_win_read_prop_friendly_name(ps, label, sizeof(label)) &&
                            strcmp(label, out_names[k]) == 0) {
                            label_matches++;
                        }
                        ps->lpVtbl->Release(ps);
                    }
                    dev->lpVtbl->Release(dev);
                }
                if (label_matches != 1) out_unique[k] = 0;
            }
        }
    }
    if (collection) collection->lpVtbl->Release(collection);
    if (enumerator) enumerator->lpVtbl->Release(enumerator);
    if (need_uninit) win_cid_api.co_uninit();
    return found;
}
#else
/* No system lookup here: matching uses SDL's container id, then the first free device. */
static int rh_win_hid_container_id(const char *hid_path_utf8, GUID *out_guid) {
    (void)hid_path_utf8; (void)out_guid;
    return 0;
}
static int rh_win_find_audio_names_by_container_id(const GUID *target_cid,
                                                   char out_names[][256], int out_unique[], int max_names) {
    (void)target_cid; (void)out_names; (void)out_unique; (void)max_names;
    return 0;
}
#endif

static int rh_ds_render_slot_frames(int slot_idx, float *out, int frames) {
    if (!out || frames <= 0) return -1;
    if (slot_idx < 0 || slot_idx >= RH_MAX_PADS) {
        memset(out, 0, (size_t)frames * 4 * sizeof(float));
        return -1;
    }
    RhDsSlot *slot = &rh_ds_slots[slot_idx];
    AcquireSRWLockExclusive(&slot->dsp_lock);
    int res = -1;
    if (slot->dsp && rh.ds_fill_f32) {
        res = rh.ds_fill_f32(slot->dsp, out, (size_t)frames);
    }
    ReleaseSRWLockExclusive(&slot->dsp_lock);
    if (res < 0) {
        memset(out, 0, (size_t)frames * 4 * sizeof(float));
    }
    return res;
}

int rh_ds_render_frames(float *out, int frames) {
    if (!out || frames <= 0) return -1;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockExclusive(&slot->dsp_lock);
        if (slot->dsp && rh.ds_fill_f32) {
            int res = rh.ds_fill_f32(slot->dsp, out, (size_t)frames);
            ReleaseSRWLockExclusive(&slot->dsp_lock);
            if (res < 0) memset(out, 0, (size_t)frames * 4 * sizeof(float));
            return res;
        }
        ReleaseSRWLockExclusive(&slot->dsp_lock);
    }
    memset(out, 0, (size_t)frames * 4 * sizeof(float));
    return -1;
}

static void SDLCALL ds_audio_stream_cb(void *userdata, void *stream, int additional_amount, int total_amount) {
    (void)total_amount;
    if (additional_amount <= 0 || !stream) return;
    int slot_idx = (int)(intptr_t)userdata;
    int bytes_per_frame = 4 * (int)sizeof(float);
    int frames_needed = additional_amount / bytes_per_frame;
    if (frames_needed <= 0) return;

    float chunk[DS_CHUNK_FRAMES * 4];
    while (frames_needed > 0) {
        int cur_frames = frames_needed < DS_CHUNK_FRAMES ? frames_needed : DS_CHUNK_FRAMES;
        rh_ds_render_slot_frames(slot_idx, chunk, cur_frames);
        if (sdl.put_audio_data) {
            sdl.put_audio_data(stream, chunk, cur_frames * bytes_per_frame);
        }
        frames_needed -= cur_frames;
    }
}

static void SDLCALL ds_audio_dev_cb(void *userdata, uint8_t *stream, int len) {
    if (len <= 0 || !stream) return;
    int slot_idx = (int)(intptr_t)userdata;
    int bytes_per_frame = 4 * (int)sizeof(float);
    int frames_needed = len / bytes_per_frame;
    float chunk[DS_CHUNK_FRAMES * 4];
    uint8_t *dst = stream;

    while (frames_needed > 0) {
        int cur_frames = frames_needed < DS_CHUNK_FRAMES ? frames_needed : DS_CHUNK_FRAMES;
        rh_ds_render_slot_frames(slot_idx, chunk, cur_frames);
        memcpy(dst, chunk, (size_t)cur_frames * (size_t)bytes_per_frame);
        dst += (size_t)cur_frames * (size_t)bytes_per_frame;
        frames_needed -= cur_frames;
    }
    int rem = len - (int)(dst - stream);
    if (rem > 0) memset(dst, 0, (size_t)rem);
}

static int rh_has_trigger_preset_api(void) {
    return rh.preset_create && rh.preset_destroy && rh.preset_set && rh.preset_tick;
}

static int rh_has_trigger_director_api(void) {
    return rh.dir_create && rh.dir_destroy && rh.dir_intent && rh.dir_item &&
           rh.dir_item_by_code && rh.dir_set_item_rules && rh.dir_pull &&
           rh.dir_ammo && rh.dir_game_rumble && rh.dir_tick;
}

static int rh_has_sound_table_api(void) {
    return rh.snd_create && rh.snd_destroy && rh.snd_add_bars &&
           rh.snd_set_rules && rh.snd_classify_wave && rh.snd_name_of;
}

#define RH_TOUCH_MAP_CAP 16

typedef struct RhTouchMapEntry {
    int host_id;
    int32_t pad_id[RH_MAX_PADS];
    uint32_t seq;
} RhTouchMapEntry;

static SRWLOCK rh_touch_lock = SRWLOCK_INIT; /* leaf lock */
static RhTouchMapEntry rh_touch_map[RH_TOUCH_MAP_CAP];
static int rh_touch_next_id = 1;
static uint32_t rh_touch_next_seq = 1;
static volatile LONG rh_touch_used = 0;
static volatile LONG rh_touch_used_ever = 0;

static int rh_has_touch_api(void) {
    return rh.ds_touch_hit && rh.ds_touch_push && rh.ds_touch_reset;
}

/* Caller holds slot->dsp_lock (exclusive) or owns a freshly created DSP. */
static void rh_ds_apply_speaker_locked(RenHdcDualSenseDsp *dsp, int on) {
    if (!dsp || !rh.ds_set_speaker) return;
    int ever = InterlockedCompareExchange(&rh_touch_used_ever, 0, 0) != 0;
    if (!on) {
        if (ever && rh.ds_set_game_speaker) rh.ds_set_game_speaker(dsp, 0);
        rh.ds_set_speaker(dsp, 0);
        return;
    }
    int use_touch = InterlockedCompareExchange(&rh_touch_used, 0, 0) != 0;
    int game_sounds = 0;
    if (use_touch && rh.ds_set_game_speaker) {
        AcquireSRWLockShared(&rh_store_lock);
        game_sounds = rh_store_get_locked("dualsense_game_sounds", 1) != 0;
        ReleaseSRWLockShared(&rh_store_lock);
    }
    if (use_touch && game_sounds && rh.ds_set_game_speaker) {
        rh.ds_set_speaker(dsp, 0);
        rh.ds_set_game_speaker(dsp, 1);
    } else {
        if (ever && rh.ds_set_game_speaker) rh.ds_set_game_speaker(dsp, 0);
        rh.ds_set_speaker(dsp, RENHDRUM_HD_HAPTICS_SPEAKER_PERCENT);
    }
}

static void rh_ds_sync_game_audio_dsp(RenHdcDualSenseDsp *dsp) {
    if (!dsp || !rh.game_audio_sync_store) return;
    AcquireSRWLockShared(&rh_store_lock);
    if (rh_store) {
        rh.game_audio_sync_store(dsp, rh_store);
    }
    ReleaseSRWLockShared(&rh_store_lock);
}

static void rh_ds_sync_game_audio_slot(int slot_idx) {
    if (slot_idx < 0 || slot_idx >= RH_MAX_PADS || !rh.game_audio_sync_store) return;
    RhDsSlot *slot = &rh_ds_slots[slot_idx];
    AcquireSRWLockShared(&slot->dsp_lock);
    if (slot->dsp) {
        AcquireSRWLockShared(&rh_store_lock);
        if (rh_store) {
            rh.game_audio_sync_store(slot->dsp, rh_store);
        }
        ReleaseSRWLockShared(&rh_store_lock);
    }
    ReleaseSRWLockShared(&slot->dsp_lock);
}

static void rh_game_audio_sync_all(void) {
    if (!rh.game_audio_sync_store) return;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        rh_ds_sync_game_audio_slot(i);
    }
}

static int rh_has_hd_haptics_api(void) {
    return rh.ds_set_speaker && rh.hd_speaker_block && rh.hd_trigger_block &&
           rh.tri_create && rh.tri_destroy && rh.tri_update;
}

/* Ask the trigger director to forget its last sent kart packet on a RenHDrum-owned side
   so the next tick re-emits any active resistance (e.g. after bridge-side Off or re-attach).
   Skips any side currently owned by the game. Takes rh_store_lock exclusively so no worker
   tick observes the transient EXTERNAL state. */
static void rh_dir_resync_side(int side) {
    if (side != 0 && side != 1) return;
    if (InterlockedCompareExchange(&rh_trig_external[side], 0, 0) != 0) return;
    if (InterlockedCompareExchange(&rh_director_ready, 0, 0) == 0) return;
    AcquireSRWLockExclusive(&rh_store_lock);
    if (rh_dir && rh.dir_owner_set && InterlockedCompareExchange(&rh_trig_external[side], 0, 0) == 0) {
        rh.dir_owner_set(rh_dir, (uint8_t)side, RENHDRUM_TRIGGER_OWNER_EXTERNAL);
        rh.dir_owner_set(rh_dir, (uint8_t)side, RENHDRUM_TRIGGER_OWNER_RENHDRUM);
    }
    ReleaseSRWLockExclusive(&rh_store_lock);
}

static void rh_ds_reset_power_reduction(void *joy) {
    if (!joy || !sdl.send_effect) return;
    uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
    memset(blk, 0, sizeof(blk));
    /* valid_flag1 bit 0x40 enables motor power reduction control; byte 36 = 0 clears reduction; valid_flag0 = 0 (no rumble flags). */
    blk[1] = 0x40;
    sdl.send_effect(joy, blk, RENHDRUM_DS5_EFFECTS_SIZE);
}

/* Trigger engines of one slot, caller holds slot->lock. 1 = first trigger engine of this pad (log it).
   *created (may be NULL) is set when a trigger engine is new, so the director has to send its effect again. */
static int rh_slot_make_triggers(RhDsSlot *slot, int *created) {
    int first = 0;
    for (int s = 0; s < 2; s++) {
        if (!slot->tri[s]) {
            slot->tri[s] = make_tri_trigger();
            if (slot->tri[s]) {
                if (created) *created = 1;
                if (!slot->trigger_logged) {
                    slot->trigger_logged = 1;
                    first = 1;
                }
            }
        }
        if (rh_has_trigger_preset_api() && !slot->preset[s]) {
            slot->preset[s] = rh.preset_create();
            slot->preset_gen[s] = InterlockedCompareExchange(&rh_preset_gen[s], 0, 0);
            slot->preset_active[s] = 0;
            slot->pulse_until_ms[s] = 0;
            slot->tri_last_valid[s] = 0;
            slot->dir_active[s] = 0;
            memset(slot->tri_last[s], 0, sizeof(slot->tri_last[s]));
            slot->tri_last[s][0] = 0x05;
        }
    }
    return first;
}

/* 1 = there was something to drop, so the pad needs an Off effect. */
static int rh_slot_drop_triggers(RhDsSlot *slot) {
    int had = 0;
    trig_test_drop(&slot->trig_test);
    for (int s = 0; s < 2; s++) {
        slot->dir_active[s] = 0;
        if (slot->tri[s]) {
            rh.tri_destroy(slot->tri[s]);
            slot->tri[s] = NULL;
            had = 1;
        }
        if (slot->preset[s]) {
            if (rh.preset_destroy) rh.preset_destroy(slot->preset[s]);
            slot->preset[s] = NULL;
            slot->preset_active[s] = 0;
            slot->pulse_until_ms[s] = 0;
            had = 1;
        }
    }
    return had;
}

static void rh_ds_sync_hd_haptics_slot(int slot_idx) {
    if (slot_idx < 0 || slot_idx >= RH_MAX_PADS) return;
    RhDsSlot *slot = &rh_ds_slots[slot_idx];
    RhUserOpts u = rh_read_opts();

    AcquireSRWLockExclusive(&slot->tri_lock);
    void *joy = NULL;
    int open_speaker = 0;
    int close_speaker = 0;
    int off_triggers = 0;
    int tri_created = 0;
    int log_speaker = 0;
    int log_trigger = 0;

    AcquireSRWLockExclusive(&slot->lock);
    if (!slot->active || !slot->dsp || !slot->joy) {
        ReleaseSRWLockExclusive(&slot->lock);
        ReleaseSRWLockExclusive(&slot->tri_lock);
        return;
    }
    joy = slot->joy;
    int want = rh_has_hd_haptics_api() && u.enable_hd_rumble &&
               u.dualsense_haptics && u.dualsense_hd_haptics;
    int bt36 = want && slot->is_bt && rh.ds_build_bt36_report != NULL;
    slot->bt_report36 = bt36;

    if (want && slot->pad) {
        log_trigger = rh_slot_make_triggers(slot, &tri_created);
    } else {
        off_triggers = rh_slot_drop_triggers(slot);
    }

    if (!slot->is_bt) {
        if (want && (slot->audio_stream || slot->dev2) && !slot->speaker_on) {
            AcquireSRWLockExclusive(&slot->dsp_lock);
            if (slot->dsp) {
                rh_ds_apply_speaker_locked(slot->dsp, 1);
            }
            ReleaseSRWLockExclusive(&slot->dsp_lock);
            slot->speaker_on = 1;
            open_speaker = 1;
            if (!slot->speaker_logged) {
                slot->speaker_logged = 1;
                log_speaker = 1;
            }
        } else if (!want && slot->speaker_on) {
            AcquireSRWLockExclusive(&slot->dsp_lock);
            if (slot->dsp) {
                rh_ds_apply_speaker_locked(slot->dsp, 0);
            }
            ReleaseSRWLockExclusive(&slot->dsp_lock);
            slot->speaker_on = 0;
            close_speaker = 1;
        } else if (slot->speaker_on) {
            AcquireSRWLockExclusive(&slot->dsp_lock);
            if (slot->dsp) {
                rh_ds_apply_speaker_locked(slot->dsp, 1);
            }
            ReleaseSRWLockExclusive(&slot->dsp_lock);
        }
    } else {
        AcquireSRWLockExclusive(&slot->dsp_lock);
        if (slot->dsp) {
            rh_ds_apply_speaker_locked(slot->dsp, bt36);
        }
        if (!want) {
            memset(slot->bt_effect_set, 0, sizeof(slot->bt_effect_set));
            memset(slot->bt_release_once, 0, sizeof(slot->bt_release_once));
        }
        ReleaseSRWLockExclusive(&slot->dsp_lock);
    }
    if (off_triggers) {
        slot->trig_held[0] = slot->trig_held[1] = 0;
    }
    ReleaseSRWLockExclusive(&slot->lock);

    if (off_triggers) {
        AcquireSRWLockExclusive(&slot->dsp_lock);
        memset(slot->bt_effect_set, 0, sizeof(slot->bt_effect_set));
        memset(slot->bt_release_once, 0, sizeof(slot->bt_release_once));
        ReleaseSRWLockExclusive(&slot->dsp_lock);
        if (rh.hd_trigger_block && sdl.send_effect) {
            for (int is_right = 0; is_right <= 1; is_right++) {
                if (InterlockedCompareExchange(&rh_trig_external[is_right], 0, 0) != 0) continue;
                uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
                if (rh.hd_trigger_block(is_right, NULL, blk) == RENHDRUM_OK) {
                    sdl.send_effect(joy, blk, RENHDRUM_DS5_EFFECTS_SIZE);
                }
            }
        }
    }
    ReleaseSRWLockExclusive(&slot->tri_lock);

    if (tri_created || off_triggers) {
        rh_dir_resync_side(0);
        rh_dir_resync_side(1);
    }

    if (open_speaker && rh.hd_speaker_block && sdl.send_effect) {
        uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
        if (rh.hd_speaker_block(1, blk) == RENHDRUM_OK) {
#ifdef RENHDRUM_LAB_BENCH
            blk[7] = (uint8_t)InterlockedCompareExchange(&rh_lab_spk_route, 0, 0);
#endif
            sdl.send_effect(joy, blk, RENHDRUM_DS5_EFFECTS_SIZE);
        }
        if (log_speaker) {
            hos_log("renhdrum: dualsense speaker on (%d%%)", RENHDRUM_HD_HAPTICS_SPEAKER_PERCENT);
        }
    }
    if (log_trigger) {
        hos_log("renhdrum: dualsense trigger kick on");
    }
    if (close_speaker && rh.hd_speaker_block && sdl.send_effect) {
        uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
        if (rh.hd_speaker_block(0, blk) == RENHDRUM_OK) {
            sdl.send_effect(joy, blk, RENHDRUM_DS5_EFFECTS_SIZE);
        }
    }
}

static void rh_ds_finish_audio_open(RhDsSlot *slot, uint32_t open_gen) {
    AcquireSRWLockExclusive(&slot->lock);
    if (slot->audio_open_gen == open_gen) {
        slot->audio_opening = 0;
    }
    ReleaseSRWLockExclusive(&slot->lock);
}

#define RH_SDL_AUDIO_INIT_MAX 32

/* SDL counts SDL_InitSubSystem calls in 8 bits: the 256th unbalanced call wraps the count to 0, SDL starts audio again
   and the game's own stream dies. Take SDL audio once for all pads and keep it. The cap also covers a host that
   reports success as 0; a negative value is a failure. */
static void rh_sdl_audio_init_once(void) {
    static volatile LONG held;
    static volatile LONG tries;
    if (InterlockedCompareExchange(&held, 0, 0) != 0) return;
    if (InterlockedCompareExchange(&tries, 0, 0) >= RH_SDL_AUDIO_INIT_MAX) return;
    InterlockedIncrement(&tries);
    if (hos_sdl_init(0x10 /* HOS_SDL_AUDIO */) > 0) InterlockedExchange(&held, 1);
}

static void rh_ds_try_open_audio(int slot_idx) {
    if (slot_idx < 0 || slot_idx >= RH_MAX_PADS) return;
    RhDsSlot *slot = &rh_ds_slots[slot_idx];
    void *pad = NULL;
    int attempts = 0;
    uint32_t open_gen = 0;
    char hid_path[512];
    char sdl_cid[128];

    AcquireSRWLockExclusive(&slot->lock);
    if (!slot->active || !slot->dsp || slot->is_bt || slot->audio_stream || slot->dev2 || slot->audio_opening) {
        ReleaseSRWLockExclusive(&slot->lock);
        return;
    }
    slot->audio_opening = 1;
    open_gen = ++slot->audio_open_gen;
    slot->audio_attempts++;
    attempts = slot->audio_attempts;
    pad = slot->pad;
    memcpy(hid_path, slot->hid_path, sizeof(hid_path));
    memcpy(sdl_cid, slot->sdl_container_id, sizeof(sdl_cid));
    ReleaseSRWLockExclusive(&slot->lock);

    rh_sdl_audio_init_once();

    if (sdl.is_sdl3) {
        if (!sdl.get_playback_devs || !sdl.get_dev_name || !sdl.get_dev_format || !sdl.open_audio_stream) {
            rh_ds_finish_audio_open(slot, open_gen);
            return;
        }
        int count = 0;
        uint32_t *devs = sdl.get_playback_devs(&count);
        if (!devs) {
            rh_ds_finish_audio_open(slot, open_gen);
            return;
        }

        int cand_cap = count > 64 ? 64 : count;
        RhAudioCandidate cands[64];
        int cspecs_ch[64];
        int cspecs_freq[64];
        char cand_cids[64][128];
        int cand_n = 0;
        for (int i = 0; i < cand_cap; i++) {
            const char *name = sdl.get_dev_name(devs[i]);
            struct { uint32_t format; int channels, freq; } spec = {0, 0, 0};
            int sample_frames = 0;
            int got_fmt = sdl.get_dev_format(devs[i], &spec, &sample_frames);
            cand_cids[cand_n][0] = '\0';
            if (sdl.get_audio_dev_props && sdl.get_string_prop) {
                uint32_t aprops = sdl.get_audio_dev_props(devs[i]);
                if (aprops) {
                    const char *acid = sdl.get_string_prop(aprops, "SDL.audio.device.container_id", NULL);
                    if (acid && *acid) snprintf(cand_cids[cand_n], sizeof(cand_cids[cand_n]), "%s", acid);
                }
            }
            cands[cand_n].dev_id = devs[i];
            cands[cand_n].name = name;
            cands[cand_n].channels = got_fmt ? spec.channels : 0;
            cands[cand_n].sdl_container_id = cand_cids[cand_n][0] ? cand_cids[cand_n] : NULL;
            cands[cand_n].already_claimed = rh_ds_is_audio_dev_claimed(devs[i]);
            cspecs_ch[cand_n] = got_fmt ? spec.channels : 0;
            cspecs_freq[cand_n] = got_fmt ? spec.freq : 0;
            cand_n++;
        }

        char win_names[8][256];
        int win_unique[8] = {0};
        int win_count = 0;
        int have_win_cid = 0;
        int tier = 0;
        (void)rh_ds_pick_audio_candidate(cands, cand_n, sdl_cid[0] ? sdl_cid : NULL, NULL, NULL, 0, &tier);
        if (rh_ds_need_win_lookup(tier, hid_path)) {
            GUID hid_cid = {0};
            if (rh_win_hid_container_id(hid_path, &hid_cid)) {
                have_win_cid = 1;
                win_count = rh_win_find_audio_names_by_container_id(&hid_cid, win_names, win_unique, 8);
            }
        }
        uint32_t matched = 0;
        int matched_ch = 0;
        int matched_freq = 0;
        int matched_tier = 0;
        char matched_name[256] = "";
        if (!(tier != 1 && have_win_cid && win_count == 0)) {
            for (int tries = 0; tries < cand_n; tries++) {
                tier = 0;
                int pick = rh_ds_pick_audio_candidate(cands, cand_n, sdl_cid[0] ? sdl_cid : NULL,
                                                      win_names, win_unique, win_count, &tier);
                if (pick < 0) break;
                if (rh_ds_claim_audio_dev(cands[pick].dev_id)) {
                    matched = cands[pick].dev_id;
                    matched_ch = cspecs_ch[pick];
                    matched_freq = cspecs_freq[pick];
                    matched_tier = tier;
                    snprintf(matched_name, sizeof(matched_name), "%s", cands[pick].name ? cands[pick].name : "DualSense");
                    break;
                }
                cands[pick].already_claimed = 1;
            }
        }
        if (!matched) {
            if (sdl.free_mem) sdl.free_mem(devs);
            rh_ds_finish_audio_open(slot, open_gen);
            if (attempts == RH_DS_AUDIO_MAX_ATTEMPTS) {
                hos_log("renhdrum: dualsense usb slot %d: no matching audio device after %d attempts, keeping standard rumble",
                        slot_idx, attempts);
            }
            return;
        }

        struct { uint32_t format; int channels, freq; } desired = {0x8120 /* SDL_AUDIO_F32 */, 4, 48000};
        void *st = sdl.open_audio_stream(matched, &desired, ds_audio_stream_cb, (void *)(intptr_t)slot_idx);
        if (sdl.free_mem) sdl.free_mem(devs);
        if (!st) {
            rh_ds_release_audio_dev(matched);
            rh_ds_finish_audio_open(slot, open_gen);
            hos_log("renhdrum: dualsense usb slot %d audio stream open failed (dev=%u \"%s\")",
                    slot_idx, (unsigned)matched, matched_name);
            return;
        }
        if (sdl.resume_audio_stream) sdl.resume_audio_stream(st);

        int keep = 0;
        AcquireSRWLockExclusive(&slot->lock);
        if (slot->active && slot->pad == pad && slot->audio_open_gen == open_gen &&
            slot->dsp != NULL && slot->audio_stream == NULL) {
            slot->audio_stream = st;
            slot->audio_device = matched;
            slot->next_audio_check_us = hos_now_ns() / 1000 + 5000000LL;
            keep = 1;
        }
        if (slot->audio_open_gen == open_gen) {
            slot->audio_opening = 0;
        }
        ReleaseSRWLockExclusive(&slot->lock);

        if (!keep) {
            if (sdl.pause_audio_stream) sdl.pause_audio_stream(st);
            if (sdl.clear_audio_stream) sdl.clear_audio_stream(st);
            if (sdl.destroy_audio_stream) sdl.destroy_audio_stream(st);
            rh_ds_release_audio_dev(matched);
            return;
        }

        if (sdl.rumble_pad && pad) {
            sdl.rumble_pad(pad, 0, 0, 0);
        }
        rh_pads_set_claimed(pad, 1);
        const char *match_str = matched_tier == 1 ? "sdl36_container_id"
                              : matched_tier == 2 ? "win_container_id"
                                                  : "fallback_order";
        hos_log("renhdrum: dualsense usb slot %d audio opened dev=%u \"%s\" (%d ch, %d Hz, match=%s, attempt %d)",
                slot_idx, (unsigned)matched, matched_name[0] ? matched_name : "DualSense",
                matched_ch, matched_freq, match_str, attempts);
        rh_ds_sync_hd_haptics_slot(slot_idx);
    } else {
        if (!sdl.get_num_audio_devs || !sdl.get_audio_dev_name || !sdl.open_audio_device) {
            rh_ds_finish_audio_open(slot, open_gen);
            return;
        }
        int count = sdl.get_num_audio_devs(0);
        if (count <= 0) {
            rh_ds_finish_audio_open(slot, open_gen);
            return;
        }

        int cand_cap = count > 64 ? 64 : count;
        RhAudioCandidate cands[64];
        int cand_n = 0;
        for (int i = 0; i < cand_cap; i++) {
            const char *name = sdl.get_audio_dev_name(i, 0);
            cands[cand_n].dev_id = (uint32_t)(i + 1);
            cands[cand_n].name = name;
            cands[cand_n].channels = 4; /* SDL2 does not expose device channel count before open */
            cands[cand_n].sdl_container_id = NULL;
            cands[cand_n].already_claimed = (!name || rh_ds_is_audio_name_claimed(name)) ? 1 : 0;
            cand_n++;
        }

        char win_names[8][256];
        int win_unique[8] = {0};
        int win_count = 0;
        int have_win_cid = 0;
        if (hid_path[0]) {
            GUID hid_cid = {0};
            if (rh_win_hid_container_id(hid_path, &hid_cid)) {
                have_win_cid = 1;
                win_count = rh_win_find_audio_names_by_container_id(&hid_cid, win_names, win_unique, 8);
            }
        }

        char matched_name[256] = "";
        int matched_tier = 0;
        if (!(have_win_cid && win_count == 0)) {
            for (int tries = 0; tries < cand_n; tries++) {
                int tier = 0;
                int pick = rh_ds_pick_audio_candidate(cands, cand_n, NULL, win_names, win_unique, win_count, &tier);
                if (pick < 0 || !cands[pick].name) break;
                if (rh_ds_claim_audio_name(cands[pick].name)) {
                    snprintf(matched_name, sizeof(matched_name), "%s", cands[pick].name);
                    matched_tier = tier;
                    break;
                }
                cands[pick].already_claimed = 1;
            }
        }
        if (!matched_name[0]) {
            rh_ds_finish_audio_open(slot, open_gen);
            if (attempts == RH_DS_AUDIO_MAX_ATTEMPTS) {
                hos_log("renhdrum: dualsense usb slot %d: no matching audio device after %d attempts, keeping standard rumble",
                        slot_idx, attempts);
            }
            return;
        }

        typedef struct {
            int freq;
            uint16_t format;
            uint8_t channels;
            uint8_t silence;
            uint16_t samples;
            uint16_t padding;
            uint32_t size;
            void (SDLCALL *callback)(void *, uint8_t *, int);
            void *userdata;
        } SDL2_AudioSpec;

        SDL2_AudioSpec want, have;
        memset(&want, 0, sizeof(want));
        want.freq = 48000;
        want.format = 0x8120;
        want.channels = 4;
        want.samples = 512;
        want.callback = ds_audio_dev_cb;
        want.userdata = (void *)(intptr_t)slot_idx;

        uint32_t dev = sdl.open_audio_device(matched_name, 0, &want, &have, 0);
        if (!dev) {
            rh_ds_release_audio_name(matched_name);
            rh_ds_finish_audio_open(slot, open_gen);
            hos_log("renhdrum: dualsense usb slot %d audio open failed (\"%s\", SDL2)", slot_idx, matched_name);
            return;
        }
        if (sdl.pause_audio_device) sdl.pause_audio_device(dev, 0);

        int keep = 0;
        AcquireSRWLockExclusive(&slot->lock);
        if (slot->active && slot->pad == pad && slot->audio_open_gen == open_gen &&
            slot->dsp != NULL && slot->dev2 == 0) {
            slot->dev2 = dev;
            snprintf(slot->audio_name, sizeof(slot->audio_name), "%s", matched_name);
            keep = 1;
        }
        if (slot->audio_open_gen == open_gen) {
            slot->audio_opening = 0;
        }
        ReleaseSRWLockExclusive(&slot->lock);

        if (!keep) {
            if (sdl.pause_audio_device) sdl.pause_audio_device(dev, 1);
            if (sdl.close_audio_device) sdl.close_audio_device(dev);
            rh_ds_release_audio_name(matched_name);
            return;
        }

        if (sdl.rumble_pad && pad) {
            sdl.rumble_pad(pad, 0, 0, 0);
        }
        rh_pads_set_claimed(pad, 1);
        const char *match_str = matched_tier == 2 ? "win_container_id" : "fallback_order";
        hos_log("renhdrum: dualsense usb slot %d audio opened dev=%u \"%s\" (%d ch, %d Hz, match=%s, attempt %d, SDL2)",
                slot_idx, (unsigned)dev, matched_name, (int)have.channels, have.freq, match_str, attempts);
        rh_ds_sync_hd_haptics_slot(slot_idx);
    }
}

/* ---- DualSense Bluetooth sender & restart ---- */
static int rh_ds_build_bt_trigger_state(RhDsSlot *slot, uint8_t out47[RENHDRUM_DS5_EFFECTS_SIZE]) {
    if (!slot->bt_effect_set[0] && !slot->bt_effect_set[1] &&
        !slot->bt_release_once[0] && !slot->bt_release_once[1]) return 0;
    if (!rh.hd_trigger_block) return 0;
    memset(out47, 0, RENHDRUM_DS5_EFFECTS_SIZE);
    int any = 0;
    for (int s = 0; s < 2; s++) {
        uint8_t one[RENHDRUM_DS5_EFFECTS_SIZE];
        if (slot->bt_release_once[s]) {
            slot->bt_release_once[s] = 0;
            if (rh.hd_trigger_block(s, NULL, one) == RENHDRUM_OK) {
                for (size_t k = 0; k < RENHDRUM_DS5_EFFECTS_SIZE; k++) out47[k] |= one[k];
                any = 1;
            }
            continue;
        }
        if (!slot->bt_effect_set[s]) continue;
        if (InterlockedCompareExchange(&rh_trig_external[s], 0, 0) != 0) continue; /* game-owned trigger */
        if (rh.hd_trigger_block(s, slot->bt_effect[s], one) == RENHDRUM_OK) {
            for (size_t k = 0; k < RENHDRUM_DS5_EFFECTS_SIZE; k++) out47[k] |= one[k];
            any = 1;
        }
    }
    return any;
}

#ifdef RENHDRUM_LAB_BENCH
/* Hardware-testing variants for DualSense Bluetooth report 0x32 / 0x36.
   Compiled only for Lab Bench (-DRENHDRUM_LAB_BENCH); omitted from normal host bridges. */
typedef struct RhBtLabOpts {
    int bt32_buf;            /* -1 = unset (default 64); 0..255 overrides report 0x32 byte 9 */
    int bt36_haptics_buf;    /* -1 = unset (keep 64); 0..255 overrides report 0x36 byte 9 only */
    int bt32_fill_all5;      /* 1 = copy byte 9 into bytes 5..8 of report 0x32 */
    int reset_counter_idle;  /* 1 = reset packet 0x11 counter (byte 10) to 0 after an idle gap */
} RhBtLabOpts;

static int rh_bt_lab_env_byte(const char *name) {
    const char *v = getenv(name);
    if (!v || !*v) return -1;
    char *end = NULL;
    long n = strtol(v, &end, 0);
    if (end == v || *end != '\0' || n < 0 || n > 255) return -1;
    return (int)n;
}

static int rh_bt_lab_env_flag(const char *name) {
    const char *v = getenv(name);
    return (v && strcmp(v, "1") == 0) ? 1 : 0;
}

static RhBtLabOpts rh_bt_lab_read_opts(void) {
    RhBtLabOpts o;
    o.bt32_buf = rh_bt_lab_env_byte("RENHDRUM_BT32_BUFFER");
    o.bt36_haptics_buf = rh_bt_lab_env_byte("RENHDRUM_BT36_HAPTICS_BUFFER");
    o.bt32_fill_all5 = rh_bt_lab_env_flag("RENHDRUM_BT32_FILL_ALL5");
    o.reset_counter_idle = rh_bt_lab_env_flag("RENHDRUM_BT_RESET_COUNTER_IDLE");
    return o;
}

static uint32_t rh_bt_lab_crc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    uint8_t hdr = 0xA2u;
    crc ^= hdr;
    for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static void rh_bt_lab_patch_report(const RhBtLabOpts *o, int combined, uint8_t *pkt, size_t len,
                                   int *was_idle, uint8_t *counter) {
    if (len < 15) return;
    int dirty = 0;
    if (!combined) {
        if (o->bt32_buf >= 0 && pkt[9] != (uint8_t)o->bt32_buf) {
            pkt[9] = (uint8_t)o->bt32_buf;
            dirty = 1;
        }
        if (o->bt32_fill_all5) {
            uint8_t b = pkt[9];
            for (int i = 5; i <= 8; i++) {
                if (pkt[i] != b) {
                    pkt[i] = b;
                    dirty = 1;
                }
            }
        }
    } else {
        if (o->bt36_haptics_buf >= 0 && pkt[9] != (uint8_t)o->bt36_haptics_buf) {
            pkt[9] = (uint8_t)o->bt36_haptics_buf;
            dirty = 1;
        }
        uint8_t route = (uint8_t)InterlockedCompareExchange(&rh_lab_spk_route, 0, 0);
        if (len > 20 && (pkt[20] == 0x30u || pkt[20] == 0x38u) && pkt[20] != route) {
            pkt[20] = route;
            dirty = 1;
        }
    }
    if (o->reset_counter_idle) {
        if (*was_idle) {
            *counter = 0;
            *was_idle = 0;
        }
        uint8_t c = (*counter)++;
        if (pkt[10] != c) {
            pkt[10] = c;
            dirty = 1;
        }
    }
    if (dirty) {
        uint32_t crc = rh_bt_lab_crc32(pkt, len - 4);
        pkt[len - 4] = (uint8_t)(crc & 0xFFu);
        pkt[len - 3] = (uint8_t)((crc >> 8) & 0xFFu);
        pkt[len - 2] = (uint8_t)((crc >> 16) & 0xFFu);
        pkt[len - 1] = (uint8_t)((crc >> 24) & 0xFFu);
    }
}

void rh_lab_speaker_route(int route) {
    int r = (route == 0x30) ? 0x30 : 0x38;
    InterlockedExchange(&rh_lab_spk_route, (LONG)r);
    if (!rh.hd_speaker_block || !sdl.send_effect) return;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->lock);
        void *joy = (slot->active && !slot->is_bt && slot->speaker_on) ? slot->joy : NULL;
        if (joy) {
            uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
            if (rh.hd_speaker_block(1, blk) == RENHDRUM_OK) {
                blk[7] = (uint8_t)r;
                sdl.send_effect(joy, blk, RENHDRUM_DS5_EFFECTS_SIZE);
            }
        }
        ReleaseSRWLockShared(&slot->lock);
    }
}
#endif

typedef struct RhBtFailWindow {
    int64_t first_ns, last_ns;
    int count;
} RhBtFailWindow;

/* Tracks consecutive Bluetooth write failures; returns 1 when at least RH_BT_FAIL_MIN_COUNT
   failures span at least RH_BT_FAIL_WINDOW_NS from first failure start to last failure end. */
static int rh_bt_fail_note(RhBtFailWindow *w, int64_t start_ns, int64_t end_ns, int failed) {
    if (!w) return 0;
    if (!failed) {
        w->count = 0;
        w->first_ns = 0;
        w->last_ns = 0;
        return 0;
    }
    if (w->count == 0 || (start_ns - w->last_ns) > RH_BT_FAIL_WINDOW_NS) {
        w->first_ns = start_ns;
        w->count = 0;
    }
    w->count++;
    w->last_ns = end_ns;
    return w->count >= RH_BT_FAIL_MIN_COUNT && (w->last_ns - w->first_ns) >= RH_BT_FAIL_WINDOW_NS;
}

static DWORD WINAPI rh_ds_bt_worker(void *arg) {
    int slot_idx = (int)(intptr_t)arg;
    RhDsSlot *slot = &rh_ds_slots[slot_idx];
    uint8_t report142[RENHDRUM_DS5_BT_REPORT_SIZE];
    uint8_t report36[RENHDRUM_DS5_BT36_REPORT_SIZE];
    int64_t next = hos_now_ns();
    int64_t last_signal = 0;
    int64_t stats_at = next;
    int sent = 0, failed = 0;
    RhBtFailWindow fail_win = {0, 0, 0};
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
#ifdef RENHDRUM_LAB_BENCH
    RhBtLabOpts lab_opts = rh_bt_lab_read_opts();
    int lab_was_idle = 1;
    uint8_t lab_counter = 0;
    if (lab_opts.bt32_buf >= 0 || lab_opts.bt36_haptics_buf >= 0 ||
        lab_opts.bt32_fill_all5 || lab_opts.reset_counter_idle) {
        hos_log("renhdrum: lab-bench bt variants: bt32_buf=%d bt36_buf9=%d bt32_fill5=%d reset_ctr_idle=%d",
                lab_opts.bt32_buf, lab_opts.bt36_haptics_buf,
                lab_opts.bt32_fill_all5, lab_opts.reset_counter_idle);
    }
#endif

    AcquireSRWLockShared(&slot->lock);
    void *hid = slot->active ? slot->bt_hid : NULL;
    ReleaseSRWLockShared(&slot->lock);

    while (hid && InterlockedCompareExchange(&slot->bt_run, 1, 1) == 1) {
        next += RENHDRUM_DS5_BT_PERIOD_NS;

        AcquireSRWLockExclusive(&slot->dsp_lock);
        RenHdcDualSenseDsp *dsp = slot->dsp;
        int combined = slot->bt_report36 && rh.ds_build_bt36_report != NULL;
        int r = -1;
        if (dsp) {
            if (combined) {
                uint8_t state47[RENHDRUM_DS5_EFFECTS_SIZE];
                int have_state = rh_ds_build_bt_trigger_state(slot, state47);
                r = rh.ds_build_bt36_report(dsp, have_state ? state47 : NULL, 0, report36);
            } else if (rh.ds_build_bt_report) {
                r = rh.ds_build_bt_report(dsp, RENHDRUM_DS5_BT_BUFFER_LENGTH_DEFAULT, report142);
            }
        }
        ReleaseSRWLockExclusive(&slot->dsp_lock);

        if (!dsp || (!combined && !rh.ds_build_bt_report)) {
            break;
        }

        int64_t now = hos_now_ns();
        if (r == 1) last_signal = now;

        int send_now = combined
            ? (r == 1)
            : (r >= 0 && last_signal != 0 && (now - last_signal < 2000000000LL));
        bool fail_give_up = false;
        bool write_timed_out = false;
        if (send_now) {
#ifdef RENHDRUM_LAB_BENCH
            rh_bt_lab_patch_report(&lab_opts, combined,
                                   combined ? report36 : report142,
                                   combined ? sizeof(report36) : sizeof(report142),
                                   &lab_was_idle, &lab_counter);
#endif
            int w = -1;
            int64_t write_start_ns = hos_now_ns();
            if (sdl.hid_write) {
                w = combined ? sdl.hid_write(hid, report36, sizeof(report36))
                             : sdl.hid_write(hid, report142, sizeof(report142));
            }
            if (w < 0) {
                int64_t fail_now = hos_now_ns();
                failed++;
                if ((fail_now - write_start_ns) >= RH_BT_WRITE_TIMEOUT_NS) {
                    write_timed_out = true;
                }
                if (rh_bt_fail_note(&fail_win, write_start_ns, fail_now, 1)) {
                    fail_give_up = true;
                }
            } else {
                sent++;
                rh_bt_fail_note(&fail_win, write_start_ns, write_start_ns, 0);
            }
        }
#ifdef RENHDRUM_LAB_BENCH
        else {
            lab_was_idle = 1;
        }
#endif

        if (write_timed_out || fail_give_up) {
            if (write_timed_out) {
                hos_log("renhdrum: dualsense bt haptics write timed out, reopening HID handle");
            } else if (InterlockedExchange(&slot->bt_warned, 1) == 0) {
                hos_log("renhdrum: dualsense bt haptics writes failing, using standard rumble");
            }
            void *pad = NULL;
            AcquireSRWLockExclusive(&slot->lock);
            if (slot->active) {
                pad = slot->pad;
                if (write_timed_out) {
                    int64_t cur_us = hos_now_ns() / 1000;
                    if (slot->bt_last_reopen_us == 0 || (cur_us - slot->bt_last_reopen_us) >= 10000000LL) {
                        slot->bt_next_retry_us = 0;
                    }
                }
            }
            ReleaseSRWLockExclusive(&slot->lock);
            if (pad) rh_pads_set_claimed(pad, 0);
            break;
        }

        int64_t after = hos_now_ns();
        if (after - stats_at >= 5000000000LL) {
            if (sent > 0 || failed > 0) {
                hos_log("renhdrum: dualsense bt haptics: %d reports/s, %d failed", sent / 5, failed);
            }
            sent = failed = 0;
            stats_at = after;
        }

        if (next > after) {
            int64_t ns = next - after;
            if (timer) {
                LARGE_INTEGER due;
                due.QuadPart = -(ns / 100 > 0 ? ns / 100 : 1);
                if (SetWaitableTimerEx(timer, &due, 0, NULL, NULL, NULL, 0)) {
                    WaitForSingleObject(timer, INFINITE);
                    continue;
                }
            }
            if (ns >= 2000000LL) Sleep((DWORD)((ns - 1000000LL) / 1000000LL));
            while (hos_now_ns() < next) SwitchToThread();
        } else {
            /* Behind schedule: drop missed slots instead of bursting catch-up packets. */
            next = after;
        }
    }

    if (timer) CloseHandle(timer);
    InterlockedExchange(&slot->bt_run, 0);
    return 0;
}

static void rh_ds_restart_bt(int slot_idx) {
    if (slot_idx < 0 || slot_idx >= RH_MAX_PADS) return;
    RhDsSlot *slot = &rh_ds_slots[slot_idx];
    AcquireSRWLockExclusive(&slot->restart_lock);

    HANDLE old_th = NULL;
    void *old_hid = NULL;
    char hid_path[512];

    AcquireSRWLockExclusive(&slot->lock);
    if (!slot->active || !slot->is_bt || !slot->dsp) {
        slot->bt_starting = 0;
        ReleaseSRWLockExclusive(&slot->lock);
        ReleaseSRWLockExclusive(&slot->restart_lock);
        return;
    }
    old_th = slot->bt_thread;
    old_hid = slot->bt_hid;
    slot->bt_thread = NULL;
    slot->bt_hid = NULL;
    slot->bt_last_reopen_us = hos_now_ns() / 1000;
    InterlockedExchange(&slot->bt_run, 0);
    memcpy(hid_path, slot->hid_path, sizeof(hid_path));
    ReleaseSRWLockExclusive(&slot->lock);

    if (old_th) {
        DWORD w = WaitForSingleObject(old_th, 2000);
        CloseHandle(old_th);
        if (w != WAIT_OBJECT_0) {
            AcquireSRWLockExclusive(&slot->lock);
            slot->bt_starting = 0;
            ReleaseSRWLockExclusive(&slot->lock);
            ReleaseSRWLockExclusive(&slot->restart_lock);
            return;
        }
    }
    if (old_hid && sdl.hid_close) sdl.hid_close(old_hid);

    int open_reason = 0;
    void *hid_dev = rh_open_bt_hid_strict(hid_path, slot_idx, &open_reason);
    if (!hid_dev) {
        AcquireSRWLockExclusive(&slot->lock);
        slot->bt_starting = 0;
        ReleaseSRWLockExclusive(&slot->lock);
        ReleaseSRWLockExclusive(&slot->restart_lock);
        return;
    }

    void *pad = NULL;
    int started = 0;
    AcquireSRWLockExclusive(&slot->lock);
    if (slot->active && slot->is_bt && slot->dsp && !slot->bt_hid && !slot->bt_thread) {
        slot->bt_hid = hid_dev;
        pad = slot->pad;
        InterlockedExchange(&slot->bt_warned, 0);
        InterlockedExchange(&slot->bt_run, 1);
        slot->bt_thread = CreateThread(NULL, 0, rh_ds_bt_worker, (void *)(intptr_t)slot_idx, 0, NULL);
        started = slot->bt_thread != NULL;
        if (!started) {
            InterlockedExchange(&slot->bt_run, 0);
            slot->bt_hid = NULL;
        }
    }
    slot->bt_starting = 0;
    ReleaseSRWLockExclusive(&slot->lock);

    if (!started) {
        if (sdl.hid_close) sdl.hid_close(hid_dev);
        ReleaseSRWLockExclusive(&slot->restart_lock);
        return;
    }

    if (sdl.rumble_pad && pad) sdl.rumble_pad(pad, 0, 0, 0);
    rh_pads_set_claimed(pad, 1);
    ReleaseSRWLockExclusive(&slot->restart_lock);
    rh_ds_sync_hd_haptics_slot(slot_idx);
    hos_log("renhdrum: dualsense bt slot %d restarted on HID \"%s\"", slot_idx, hid_path);
}

/* ---- Flydigi Apex 5 force triggers ----
   The grips go through SDL like any two-motor pad. The triggers need the pad's vendor HID collection, which SDL does
   not list on every version, so it is found through Windows and opened with SDL's HID calls. rh_fly_slot is not one
   of rh_ds_slots: it only carries the trigger engines, so rh_ds_trigger_step picks the effect exactly as for a
   DualSense and queues it here instead of sending it. Everything in rh_fly is touched under rh_fly_slot.tri_lock. */
#define RH_FLY_GAP_US 20000LL   /* every write delays the pad's input reports */
#define RH_FLY_ACK_MS 40        /* the pad answers within 15 ms, over the 2.4 GHz receiver about 2 % go missing */
#define RH_FLY_TRIES 4
#define RH_FLY_FREE_MS 150      /* longest wait for the answers when both triggers are freed; the caller may be the game */
#define RH_FLY_FAILS_MAX 5      /* a write can block the worker for up to a second before it fails */
static RhDsSlot rh_fly_slot;
static struct {
    void *hid;
    uint8_t want[2][RENHDRUM_FLYDIGI_REPORT_SIZE];
    uint8_t sent[2][RENHDRUM_FLYDIGI_REPORT_SIZE]; /* the last effect the pad has, all 0 = none or not known */
    uint8_t wait[RENHDRUM_FLYDIGI_REPORT_SIZE];    /* written, not acknowledged yet; wait[0] = 0: none */
    int64_t wait_until_us;
    int tries[2];
    int used[2];   /* the bridge wrote to this side, so it has to free it */
    int64_t next_us;
    int turn;   /* side that goes first, so a busy side cannot starve the other */
    int fails;
} rh_fly;

/* Path of the one Apex 5 command collection. Returns how many there are; the path is only usable when that is 1,
   because nothing ties a second pad's collection to its SDL gamepad. Windows only: elsewhere the grips still work. */
static int rh_fly_find(char *out, size_t cap) {
#ifndef _WIN32
    (void)out;
    (void)cap;
    return 0;
#else
    static const GUID hid_class = {0x4D1E55B2, 0xF16F, 0x11CF, {0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}};
    ULONG (WINAPI *list_size)(ULONG *, const GUID *, const WCHAR *, ULONG) = NULL;
    ULONG (WINAPI *list)(const GUID *, const WCHAR *, WCHAR *, ULONG, ULONG) = NULL;
    BOOLEAN (WINAPI *get_pp)(HANDLE, void **) = NULL;
    BOOLEAN (WINAPI *free_pp)(void *) = NULL;
    LONG (WINAPI *get_caps)(void *, USHORT *) = NULL;
    int found = 0;
    HMODULE cm = LoadLibraryExW(L"cfgmgr32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE hid = LoadLibraryExW(L"hid.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (cm && hid) {
        rh_load_proc(&list_size, cm, "CM_Get_Device_Interface_List_SizeW");
        rh_load_proc(&list, cm, "CM_Get_Device_Interface_ListW");
        rh_load_proc(&get_pp, hid, "HidD_GetPreparsedData");
        rh_load_proc(&free_pp, hid, "HidD_FreePreparsedData");
        rh_load_proc(&get_caps, hid, "HidP_GetCaps");
    }
    ULONG n = 0;
    WCHAR *paths = NULL;
    if (list_size && list && get_pp && free_pp && get_caps && list_size(&n, &hid_class, NULL, 0) == 0 && n > 1) {
        paths = (WCHAR *)calloc(n, sizeof(WCHAR));
    }
    if (paths && list(&hid_class, NULL, paths, n, 0) == 0) {
        for (WCHAR *p = paths; *p; p += wcslen(p) + 1) {
            char path[512];
            if (!WideCharToMultiByte(CP_UTF8, 0, p, -1, path, (int)sizeof(path), NULL, NULL)) continue;
            for (char *c = path; *c; c++) *c = (char)tolower((unsigned char)*c);
            if (!strstr(path, "vid_37d7&pid_2501")) continue;
            HANDLE f = CreateFileW(p, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (f == INVALID_HANDLE_VALUE) continue;
            void *pp = NULL;
            USHORT caps[32] = {0};   /* HIDP_CAPS: usage, usage page, input and output report sizes, ... */
            if (get_pp(f, &pp)) {
                (void)get_caps(pp, caps);
                free_pp(pp);
            }
            CloseHandle(f);
            if (caps[0] == 1 && caps[1] == 0xFFA0 && caps[3] == RENHDRUM_FLYDIGI_REPORT_SIZE) {
                if (found++ == 0) snprintf(out, cap, "%s", path);
            }
        }
    }
    free(paths);
    if (hid) FreeLibrary(hid);
    if (cm) FreeLibrary(cm);
    return found;
#endif
}

/* Read what the pad sent; 1 = it acknowledged this trigger report. The answer repeats mode and parameters but not the
   side, so only one report is in flight at a time. The handle also gets the pad's other reports (it can stream its
   sensors) and the answers to other programs, so ms limits the whole wait and not each read. With an SDL that cannot
   read, every write counts as acknowledged. */
static int rh_fly_acked(const uint8_t *report, int ms) {
    if (!sdl.hid_read_timeout) return 1;
    uint8_t in[64];
    const int64_t end_ns = hos_now_ns() + ms * 1000000LL;
    for (int i = 0; i < 256; i++) {   /* reports already waiting are read even when the time is up */
        const int64_t left_ns = end_ns - hos_now_ns();
        const int n = sdl.hid_read_timeout(rh_fly.hid, in, sizeof(in), left_ns > 0 ? (int)((left_ns + 999999) / 1000000) : 0);
        if (n <= 0) return 0;
        if (n >= 13 && in[0] == 4 && in[1] == 0x5A && in[2] == 0xA5 && in[3] == report[3] && in[6] == 1 /* success */ &&
            memcmp(in + 7, report + 7, 6) == 0) {
            return 1;
        }
    }
    return 0;
}

/* The pad keeps an effect until told otherwise, so free both triggers. Only when the bridge sent one: a profile the
   user set in Flydigi's own app stays untouched in a game that never uses the triggers. The sides take turns, so each
   gets its command at least once before the time runs out. Caller holds tri_lock. */
static void rh_fly_release(void) {
    const int64_t end_ns = hos_now_ns() + RH_FLY_FREE_MS * 1000000LL;
    int todo[2] = {rh_fly.hid && rh_fly.used[0], rh_fly.hid && rh_fly.used[1]};
    /* An answer still on its way would confirm the wrong command below, and a lost one would not be repeated. */
    if (rh_fly.hid && rh_fly.wait[0]) (void)rh_fly_acked(rh_fly.wait, RH_FLY_ACK_MS);
    for (int k = 0; k < 2 * RH_FLY_TRIES; k++) {
        const int s = k & 1;
        uint8_t r[RENHDRUM_FLYDIGI_REPORT_SIZE];
        if (!todo[s]) continue;
        if (k >= 2 && hos_now_ns() + 10000000LL >= end_ns) break;
        if (rh.fly_trigger_report(s, NULL, r) != RENHDRUM_OK) break;
        Sleep(10);   /* the pad can miss a command that follows another one within 4 ms */
        if (sdl.hid_write(rh_fly.hid, r, sizeof(r)) <= 0) break;   /* the pad is gone */
        int64_t left_ms = (end_ns - hos_now_ns()) / 1000000;
        if (left_ms < 0) left_ms = 0;
        if (rh_fly_acked(r, left_ms < RH_FLY_ACK_MS ? (int)left_ms : RH_FLY_ACK_MS)) todo[s] = 0;
    }
    memset(rh_fly.sent, 0, sizeof(rh_fly.sent));
    memset(rh_fly.used, 0, sizeof(rh_fly.used));
    memset(rh_fly.wait, 0, sizeof(rh_fly.wait));
    memset(rh_fly.want, 0, sizeof(rh_fly.want));
}

/* "flydigi_triggers" (CHOICE 0..4 = Off / Rumble only / Light / Medium / Strong) strength as percent. */
static volatile LONG rh_fly_trig_strength_pct = 100;

/* Caller holds rh_store_lock. */
static int rh_fly_trig_mode(void) {
    int m = rh_store_get_locked("flydigi_triggers", 4);
    if (m < 0) m = 0;
    if (m > 4) m = 4;
    return m;
}

static int rh_fly_trig_strength(int mode) {
    return mode == 2 ? 50 : mode == 3 ? 75 : 100;
}

/* True if any DualSense slot is active with trigger engines. Must be called without holding rh_store_lock. */
static int rh_any_ds_triggers(void) {
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->lock);
        int has = slot->active && (slot->tri[0] || slot->tri[1]);
        ReleaseSRWLockShared(&slot->lock);
        if (has) return 1;
    }
    return 0;
}

/* Trigger engines on or off with the flydigi_triggers setting (0 = Off, 1..4 = enabled). */
static void rh_fly_sync(void) {
    AcquireSRWLockShared(&rh_store_lock);
    const int mode = rh_fly_trig_mode();
    ReleaseSRWLockShared(&rh_store_lock);
    const int want = mode != 0;
    int log_on = 0;
    int created = 0;
    AcquireSRWLockExclusive(&rh_fly_slot.tri_lock);
    if (rh_fly.hid) {
        AcquireSRWLockExclusive(&rh_fly_slot.lock);
        int off = 0;
        if (want) log_on = rh_slot_make_triggers(&rh_fly_slot, &created);
        else off = rh_slot_drop_triggers(&rh_fly_slot);
        ReleaseSRWLockExclusive(&rh_fly_slot.lock);
        if (off) rh_fly_release();
    }
    ReleaseSRWLockExclusive(&rh_fly_slot.tri_lock);
    if (created && mode >= 2) {
        rh_dir_resync_side(0);
        rh_dir_resync_side(1);
    }
    if (log_on) hos_log("renhdrum: flydigi apex 5 force triggers on");
}

static void rh_fly_close(void) {
    AcquireSRWLockExclusive(&rh_fly_slot.tri_lock);
    AcquireSRWLockExclusive(&rh_fly_slot.lock);
    if (rh_fly_slot.active) (void)rh_slot_drop_triggers(&rh_fly_slot);
    rh_fly_slot.active = 0;
    rh_fly_slot.pad = rh_fly_slot.joy = NULL;
    rh_fly_slot.trigger_logged = 0;
    ReleaseSRWLockExclusive(&rh_fly_slot.lock);
    if (rh_fly.hid) {
        rh_fly_release();
        sdl.hid_close(rh_fly.hid);
        rh_fly.hid = NULL;
    }
    ReleaseSRWLockExclusive(&rh_fly_slot.tri_lock);
}

static void rh_fly_open(void *pad, void *joy) {
    if (!rh.fly_trigger_report || !rh.tri_create || !rh.tri_destroy || !rh.tri_update ||
        !sdl.hid_open_path || !sdl.hid_write || !sdl.hid_close) {
        hos_log("renhdrum: flydigi apex 5: force triggers need a newer " RH_LIB_NAME " or SDL, grips only");
        return;
    }
    char path[512];
    const int n = rh_fly_find(path, sizeof(path));
    void *hid = n == 1 ? sdl.hid_open_path(path) : NULL;
    if (!hid) {
        hos_log("renhdrum: flydigi apex 5: %s, grips only",
                n > 1 ? "more than one pad connected" : n ? "cannot open the trigger interface" : "no trigger interface");
        return;
    }
    AcquireSRWLockExclusive(&rh_fly_slot.tri_lock);
    memset(&rh_fly, 0, sizeof(rh_fly));
    rh_fly.hid = hid;
    AcquireSRWLockExclusive(&rh_fly_slot.lock);
    rh_fly_slot.pad = pad;
    rh_fly_slot.joy = joy;
    rh_fly_slot.tri_fresh[0] = rh_fly_slot.tri_fresh[1] = 0;
    rh_fly_slot.trig_off = 0;
    rh_fly_slot.last_trig_pct = -1;
    memcpy(rh_fly_slot.raw_trig[0], RH_TRIG_OFF, 11);
    memcpy(rh_fly_slot.raw_trig[1], RH_TRIG_OFF, 11);
    memcpy(rh_fly_slot.sent_trig[0], RH_TRIG_OFF, 11);
    memcpy(rh_fly_slot.sent_trig[1], RH_TRIG_OFF, 11);
    trig_test_init(&rh_fly_slot.trig_test);
    rh_fly_slot.active = 1;
    ReleaseSRWLockExclusive(&rh_fly_slot.lock);
    ReleaseSRWLockExclusive(&rh_fly_slot.tri_lock);
    rh_fly_sync();
}

static int rh_fly_has_triggers(void) {
    AcquireSRWLockShared(&rh_fly_slot.lock);
    const int has = rh_fly_slot.active && (rh_fly_slot.tri[0] || rh_fly_slot.tri[1]);
    ReleaseSRWLockShared(&rh_fly_slot.lock);
    return has;
}

/* The newest effect per side wins. Caller holds tri_lock.
   Skip an Off report on a side the bridge has never touched, so an idle pad keeps any Flydigi app profile. */
static void rh_fly_queue(int is_right, const uint8_t effect11[11]) {
    if (!rh_fly.used[is_right] && effect11[0] == 0x05) {
        rh_fly.want[is_right][0] = 0;
        return;
    }
    (void)rh.fly_trigger_report(is_right, effect11, rh_fly.want[is_right]);
}

/* At most one write per RH_FLY_GAP_US, and none for an effect the pad already has. A write that fails or is not
   acknowledged may still have reached the pad, so from then on the pad's effect is not known and the newest one goes
   out again, also when that is the one from before the write. */
static void rh_fly_flush(int64_t now_us) {
    int lost = 0;
    AcquireSRWLockExclusive(&rh_fly_slot.tri_lock);
    if (rh_fly.hid && rh_fly.wait[0]) {
        const int s = rh_fly.wait[6] == 2;
        const int ok = rh_fly_acked(rh_fly.wait, 0);
        if (ok || now_us >= rh_fly.wait_until_us) {
            if (ok || ++rh_fly.tries[s] >= RH_FLY_TRIES) {   /* never answered: stop repeating this one */
                memcpy(rh_fly.sent[s], rh_fly.wait, sizeof(rh_fly.sent[s]));
                rh_fly.tries[s] = 0;
            } else {
                memset(rh_fly.sent[s], 0, sizeof(rh_fly.sent[s]));
            }
            rh_fly.wait[0] = 0;
        }
    }
    for (int k = 0; k < 2 && rh_fly.hid && !rh_fly.wait[0] && now_us >= rh_fly.next_us; k++) {
        const int s = rh_fly.turn ^ k;
        if (!rh_fly.want[s][0] || memcmp(rh_fly.want[s], rh_fly.sent[s], sizeof(rh_fly.sent[s])) == 0) continue;
        rh_fly.next_us = now_us + RH_FLY_GAP_US;
        rh_fly.turn = !s;
        k = 2;
        if (sdl.hid_write(rh_fly.hid, rh_fly.want[s], sizeof(rh_fly.want[s])) > 0) {
            memcpy(rh_fly.wait, rh_fly.want[s], sizeof(rh_fly.wait));
            rh_fly.wait_until_us = now_us + RH_FLY_ACK_MS * 1000LL;
            rh_fly.used[s] = 1;
            rh_fly.fails = 0;
        } else {
            memset(rh_fly.sent[s], 0, sizeof(rh_fly.sent[s]));
            if (++rh_fly.fails >= RH_FLY_FAILS_MAX) lost = 1;
        }
    }
    ReleaseSRWLockExclusive(&rh_fly_slot.tri_lock);
    if (lost) {
        rh_fly_close();
        hos_log("renhdrum: flydigi apex 5: trigger writes keep failing, grips only");
    }
}

static const uint8_t OFF_EFFECT11[11] = {0x05};

/* Send an 11-byte trigger effect through the single force-scaling point (caller holds tri_lock, lock). */
static void rh_ds_emit_trigger_locked(RhDsSlot *slot, int is_right, const uint8_t raw11[11], int pct, int bt36,
                                      void *joy, int *send_usb, uint8_t out_scaled[11]) {
    scale_trigger_effect(raw11, pct, out_scaled);
    memcpy(slot->raw_trig[is_right], raw11, 11);
    memcpy(slot->sent_trig[is_right], out_scaled, 11);
    slot->trig_held[is_right] = (out_scaled[0] != 0x05 && out_scaled[0] != 0x00) ? 1 : 0;
    *send_usb = 0;
    if (slot == &rh_fly_slot) {
        rh_fly_queue(is_right, out_scaled);
    } else if (bt36) {
        AcquireSRWLockExclusive(&slot->dsp_lock);
        if (out_scaled[0] == 0x05) {
            slot->bt_effect_set[is_right] = 0;
            slot->bt_release_once[is_right] = 1;
        } else {
            memcpy(slot->bt_effect[is_right], out_scaled, 11);
            slot->bt_effect_set[is_right] = 1;
            slot->bt_release_once[is_right] = 0;
        }
        ReleaseSRWLockExclusive(&slot->dsp_lock);
    } else if (joy && rh.hd_trigger_block && sdl.send_effect) {
        *send_usb = 1;
    }
}

/* One trigger of a DualSense slot or of rh_fly_slot. */
static void rh_ds_trigger_step(RhDsSlot *slot, int64_t now_us, int is_right,
                               int use_dir, int dir_ticked, const uint8_t dir_out[11], int hd_trig_on) {
    if (!rh.tri_update) return;

    AcquireSRWLockExclusive(&slot->tri_lock);
    if (InterlockedCompareExchange(&rh_trig_external[is_right], 0, 0) != 0) {
        /* The game owns this trigger: no Tier 1 / preset / director output, nothing for the BT 0x36 report. */
        AcquireSRWLockExclusive(&slot->lock);
        slot->dir_active[is_right] = 0;
        AcquireSRWLockExclusive(&slot->dsp_lock);
        slot->bt_effect_set[is_right] = 0;
        ReleaseSRWLockExclusive(&slot->dsp_lock);
        ReleaseSRWLockExclusive(&slot->lock);
        ReleaseSRWLockExclusive(&slot->tri_lock);
        return;
    }
    void *pad = NULL;
    void *joy = NULL;
    const int trig_pct = (int)InterlockedCompareExchange(
        slot == &rh_fly_slot ? &rh_fly_trig_strength_pct : &rh_trig_strength_pct, 100, 100);
    AcquireSRWLockShared(&slot->lock);
    if (slot->active && slot->pad && slot->joy && (slot->tri[is_right] || trig_pct <= 0 || slot->trig_off)) {
        pad = slot->pad;
        joy = slot->joy;
    }
    ReleaseSRWLockShared(&slot->lock);
    if (!pad || !joy) {
        ReleaseSRWLockExclusive(&slot->tri_lock);
        return;
    }

    int axis = rh_sdl_get_axis(pad, is_right ? 5 : 4);
    if (axis < 0) axis = 0;
    if (axis > 32767) axis = 32767;
    uint8_t depth = (uint8_t)(axis * 255 / 32767);
    int both_depth[2] = {0, 0};
    {
        int other_axis = rh_sdl_get_axis(pad, is_right ? 4 : 5);
        if (other_axis < 0) other_axis = 0;
        if (other_axis > 32767) other_axis = 32767;
        both_depth[is_right] = (int)depth;
        both_depth[!is_right] = (int)(other_axis * 255 / 32767);
    }

    /* Action buttons (exclude BACK=4, GUIDE=5, START=6, paddles, touchpad, misc) + opposite trigger */
    static const int action_buttons[12] = {0, 1, 2, 3, 7, 8, 9, 10, 11, 12, 13, 14};
    int other_action = both_depth[!is_right] > 12;
    for (size_t i = 0; !other_action && i < 12; i++) {
        other_action = rh_sdl_get_button(pad, action_buttons[i]);
    }

    uint8_t effect11[11];
    uint8_t scaled11[11];
    int changed = 0;
    int bt36 = 0;
    int send_usb = 0;
    int log_pulse = 0, log_pulse_tri = 0;   /* logged after slot->lock is released */
    static uint32_t pulse_log_ms[2];
    AcquireSRWLockExclusive(&slot->lock);
    if (slot->active) {
        uint32_t now_ms = (uint32_t)(now_us / 1000);
        bt36 = slot->bt_report36;
        joy = slot->joy;

        /* At 0%, send Off once and release both triggers until strength rises above 0. */
        if (trig_pct <= 0) {
            trig_test_drop(&slot->trig_test);
            if (!slot->trig_off) {
                (void)rh_slot_drop_triggers(slot);
                slot->trig_off = 1;
                slot->last_trig_pct = 0;
                for (int s = 0; s < 2; s++) {
                    int su = 0;
                    uint8_t sc[11];
                    rh_ds_emit_trigger_locked(slot, s, RH_TRIG_OFF, 0, bt36, joy, &su, sc);
                    if (su && joy && rh.hd_trigger_block && sdl.send_effect) {
                        uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
                        if (rh.hd_trigger_block(s, sc, blk) == RENHDRUM_OK) {
                            sdl.send_effect(joy, blk, RENHDRUM_DS5_EFFECTS_SIZE);
                        }
                    }
                }
            }
            ReleaseSRWLockExclusive(&slot->lock);
            ReleaseSRWLockExclusive(&slot->tri_lock);
            return;
        }
        if (slot->trig_off) {
            slot->trig_off = 0;
            for (int s = 0; s < 2; s++) {
                memcpy(slot->raw_trig[s], RH_TRIG_OFF, 11);
                memcpy(slot->sent_trig[s], RH_TRIG_OFF, 11);
            }
            slot->last_trig_pct = -1;
            if (slot != &rh_fly_slot || rh_fly.hid) (void)rh_slot_make_triggers(slot, NULL);
        }
        if (!slot->tri[is_right]) {
            ReleaseSRWLockExclusive(&slot->lock);
            ReleaseSRWLockExclusive(&slot->tri_lock);
            return;
        }
        const int pct_changed = (slot->last_trig_pct != trig_pct);
        if (is_right == 1 || slot->last_trig_pct < 0) slot->last_trig_pct = trig_pct;

        /* Test vibration pulses held triggers without calling tri_note_action. */
        uint8_t out_test[2][11];
        const int test_mask = (is_right == 0) ? trig_test_step_ds(&slot->trig_test, now_ms, both_depth, out_test) : 0;
        const int in_test = slot->trig_test.active[0] || slot->trig_test.active[1] || test_mask != 0;
        if (in_test) {
            for (int s = 0; s < 2; s++) {
                if (test_mask & (1 << s)) {
                    int su = 0;
                    uint8_t sc[11];
                    rh_ds_emit_trigger_locked(slot, s, out_test[s], trig_pct, bt36, joy, &su, sc);
                    if (su && joy && rh.hd_trigger_block && sdl.send_effect) {
                        uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
                        if (rh.hd_trigger_block(s, sc, blk) == RENHDRUM_OK) {
                            sdl.send_effect(joy, blk, RENHDRUM_DS5_EFFECTS_SIZE);
                        }
                    }
                } else if (pct_changed && slot->trig_test.active[s] &&
                           slot->raw_trig[s][0] != 0x05 && slot->raw_trig[s][0] != 0x00) {
                    uint8_t rescaled[11];
                    scale_trigger_effect(slot->raw_trig[s], trig_pct, rescaled);
                    if (memcmp(rescaled, slot->sent_trig[s], 11) != 0) {
                        int su = 0;
                        uint8_t sc[11];
                        rh_ds_emit_trigger_locked(slot, s, slot->raw_trig[s], trig_pct, bt36, joy, &su, sc);
                        if (su && joy && rh.hd_trigger_block && sdl.send_effect) {
                            uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
                            if (rh.hd_trigger_block(s, sc, blk) == RENHDRUM_OK) {
                                sdl.send_effect(joy, blk, RENHDRUM_DS5_EFFECTS_SIZE);
                            }
                        }
                    }
                }
            }
            ReleaseSRWLockExclusive(&slot->lock);
            ReleaseSRWLockExclusive(&slot->tri_lock);
            return;
        }

        /* use_dir was decided before the axis reads above, which wait while the game thread polls SDL. A preset the
           host set meanwhile must not be taken as the director's leftover and dropped. rh_trigger_preset raises manual
           before gen, so reading gen first means: a new gen here always comes with its manual flag. */
        const LONG g = InterlockedCompareExchange(&rh_preset_gen[is_right], 0, 0);
        if (use_dir && InterlockedCompareExchange(&rh_preset_manual[is_right], 0, 0) != 0) use_dir = dir_ticked = 0;
        if (other_action && rh.tri_note_action) {
            rh.tri_note_action(slot->tri[is_right], now_ms);
        }
        int fresh = slot->tri_fresh[is_right];
        slot->tri_fresh[is_right] = 0;
        const float *s = slot->tri_sample[is_right];
        uint8_t tri_eff[11];
        int tri_changed = rh.tri_update(slot->tri[is_right], now_ms, depth,
                                        s[0], s[1], s[2], s[3], fresh != 0, tri_eff);
        if (tri_changed == 1) {
            memcpy(slot->tri_last[is_right], tri_eff, 11);
            slot->tri_last_valid[is_right] = (tri_eff[0] != 0x05);
        }
        if (use_dir) {
            if (slot->preset[is_right] && rh.preset_set && rh.preset_tick) {
                int had_manual = slot->preset_active[is_right] || slot->pulse_until_ms[is_right] != 0;
                if (g != slot->preset_gen[is_right] || had_manual) {
                    uint8_t tmp11[11];
                    slot->preset_gen[is_right] = g;
                    rh.preset_set(slot->preset[is_right], RENHDRUM_TRIG_OFF, 0.0f, now_ms);
                    (void)rh.preset_tick(slot->preset[is_right], now_ms, tmp11);
                    slot->preset_active[is_right] = 0;
                    slot->pulse_until_ms[is_right] = 0;
                    if (had_manual && !dir_ticked) {
                        memcpy(effect11, slot->tri_last_valid[is_right] ? slot->tri_last[is_right] : OFF_EFFECT11, 11);
                        changed = 1;
                    }
                }
            }
            if (dir_ticked) {
                memcpy(effect11, dir_out, 11);
                changed = 1;
                slot->dir_active[is_right] = (dir_out[0] != 0x05);
            } else if (!slot->dir_active[is_right] && !changed && tri_changed == 1) {
                memcpy(effect11, tri_eff, 11);
                changed = 1;
            }
        } else {
            int was_dir = slot->dir_active[is_right];
            slot->dir_active[is_right] = 0;
            if (slot == &rh_fly_slot && !hd_trig_on) {
                /* Rumble only on Apex 5: ignore host trigger presets and play layer 1 kicks only. */
                if (slot->preset_active[is_right] || slot->pulse_until_ms[is_right]) {
                    slot->preset_active[is_right] = 0;
                    slot->pulse_until_ms[is_right] = 0;
                    was_dir = 1;
                }
                if (tri_changed == 1) {
                    memcpy(effect11, tri_eff, 11);
                    changed = 1;
                }
            } else if (slot->preset[is_right] && rh.preset_set && rh.preset_tick) {
                if (g != slot->preset_gen[is_right]) {
                    slot->preset_gen[is_right] = g;
                    LONG packed = InterlockedCompareExchange(&rh_preset_packed[is_right], 0, 0);
                    uint8_t pid = (uint8_t)((packed >> 16) & 0xFF);
                    float plvl = (float)(packed & 0xFFFF) / 1000.0f;
                    /* Presets stay at 100%; trigger_strength scales once right before sending. */
                    if (rh.preset_set_strength) rh.preset_set_strength(slot->preset[is_right], 100);
                    rh.preset_set(slot->preset[is_right], pid, plvl, now_ms);
                    if (pid == 12) {   /* IMPACT_PULSE: for RH_PULSE_BEATS_TRI_MS it beats layer 1 */
                        slot->pulse_until_ms[is_right] = now_ms + RH_PULSE_BEATS_TRI_MS;
                        if (now_ms - pulse_log_ms[is_right] >= 200) {
                            pulse_log_ms[is_right] = now_ms;
                            log_pulse = 1;
                            log_pulse_tri = slot->tri_last_valid[is_right];
                        }
                    }
                }
                const int in_pulse = slot->pulse_until_ms[is_right] && now_ms < slot->pulse_until_ms[is_right];
                uint8_t p11[11];
                int pt = rh.preset_tick(slot->preset[is_right], now_ms, p11);
                if (pt == 1) {
                    slot->preset_active[is_right] = p11[0] != 0x05;
                    if (slot->preset_active[is_right]) memcpy(slot->preset_last[is_right], p11, 11);
                }
                if (in_pulse && pt == 1) {
                    memcpy(effect11, p11, 11);
                    changed = 1;
                } else if (in_pulse) {
                    /* pulse holds the trigger */
                } else if (slot->tri_last_valid[is_right]) {
                    if (tri_changed == 1) memcpy(effect11, tri_eff, 11), changed = 1;
                } else if (pt == 1) {
                    memcpy(effect11, p11, 11);
                    changed = 1;
                } else if (tri_changed == 1) {
                    memcpy(effect11, slot->preset_active[is_right] ? slot->preset_last[is_right] : OFF_EFFECT11, 11);
                    changed = 1;
                }
                if (slot->pulse_until_ms[is_right] && !in_pulse) {
                    slot->pulse_until_ms[is_right] = 0;
                    if (!changed) {
                        memcpy(effect11, slot->tri_last_valid[is_right] ? slot->tri_last[is_right]
                                         : slot->preset_active[is_right] ? slot->preset_last[is_right] : OFF_EFFECT11, 11);
                        changed = 1;
                    }
                }
            } else if (tri_changed == 1) {
                memcpy(effect11, tri_eff, 11);
                changed = 1;
            }
            if (was_dir && !hd_trig_on && !changed) {
                memcpy(effect11, slot->tri_last_valid[is_right] ? slot->tri_last[is_right] : OFF_EFFECT11, 11);
                changed = 1;
            }
        }
        /* Live strength change while holding a trigger re-scales the last raw effect immediately. */
        if (!changed && pct_changed && slot->raw_trig[is_right][0] != 0x05 && slot->raw_trig[is_right][0] != 0x00) {
            uint8_t rescaled[11];
            scale_trigger_effect(slot->raw_trig[is_right], trig_pct, rescaled);
            if (memcmp(rescaled, slot->sent_trig[is_right], 11) != 0) {
                memcpy(effect11, slot->raw_trig[is_right], 11);
                changed = 1;
            }
        }
        if (changed == 1) {
            rh_ds_emit_trigger_locked(slot, is_right, effect11, trig_pct, bt36, joy, &send_usb, scaled11);
        }
    }
    ReleaseSRWLockExclusive(&slot->lock);

    if (log_pulse) hos_log("trigger: pulse side=%d tri=%d", is_right, log_pulse_tri);
    if (send_usb && joy && rh.hd_trigger_block && sdl.send_effect) {
        uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
        if (rh.hd_trigger_block(is_right, scaled11, blk) == RENHDRUM_OK) {
            sdl.send_effect(joy, blk, RENHDRUM_DS5_EFFECTS_SIZE);
        }
    }
    ReleaseSRWLockExclusive(&slot->tri_lock);
}

static int rh_ds_detach_slot(int slot_idx, int untrack_pad) {
    if (slot_idx < 0 || slot_idx >= RH_MAX_PADS) return 0;
    RhDsSlot *slot = &rh_ds_slots[slot_idx];

    AcquireSRWLockExclusive(&slot->restart_lock);
    AcquireSRWLockExclusive(&slot->tri_lock);
    AcquireSRWLockExclusive(&slot->lock);
    if (!slot->active) {
        ReleaseSRWLockExclusive(&slot->lock);
        ReleaseSRWLockExclusive(&slot->tri_lock);
        ReleaseSRWLockExclusive(&slot->restart_lock);
        return 0;
    }

    void *pad = slot->pad;
    void *joy = slot->joy;
    void *stream = slot->audio_stream;
    uint32_t audio_dev = slot->audio_device;
    uint32_t dev2 = slot->dev2;
    char audio_name[256];
    memcpy(audio_name, slot->audio_name, sizeof(audio_name));
    void *bt_hid = slot->bt_hid;
    HANDLE bt_th = slot->bt_thread;
    int speaker_on = slot->speaker_on;
    RenHdcTriTrigger *tri0 = slot->tri[0];
    RenHdcTriTrigger *tri1 = slot->tri[1];
    RenHdcTriggerPreset *preset0 = slot->preset[0];
    RenHdcTriggerPreset *preset1 = slot->preset[1];
    int had_tri = (tri0 != NULL || tri1 != NULL || preset0 != NULL || preset1 != NULL);

    AcquireSRWLockExclusive(&slot->dsp_lock);
    RenHdcDualSenseDsp *dsp = slot->dsp;
    slot->dsp = NULL;
    memset(slot->bt_effect_set, 0, sizeof(slot->bt_effect_set));
    memset(slot->bt_release_once, 0, sizeof(slot->bt_release_once));
    ReleaseSRWLockExclusive(&slot->dsp_lock);
    slot->trig_held[0] = slot->trig_held[1] = 0;

    /* Destroy audio stream under slot->lock (AudioCallback only takes dsp_lock, which sees dsp == NULL) */
    if (stream) {
        if (sdl.pause_audio_stream) sdl.pause_audio_stream(stream);
        if (sdl.clear_audio_stream) sdl.clear_audio_stream(stream);
        if (sdl.destroy_audio_stream) sdl.destroy_audio_stream(stream);
    }
    rh_ds_release_audio_dev(audio_dev);

    slot->active = 0;
    slot->pad = NULL;
    slot->joy = NULL;
    slot->vid = 0;
    slot->pid = 0;
    slot->is_bt = 0;
    slot->hid_path[0] = '\0';
    slot->sdl_container_id[0] = '\0';
    slot->audio_stream = NULL;
    slot->audio_device = 0;
    slot->dev2 = 0;
    slot->audio_name[0] = '\0';
    slot->audio_opening = 0;
    slot->audio_open_gen++;
    slot->bt_hid = NULL;
    slot->bt_thread = NULL;
    slot->bt_last_reopen_us = 0;
    slot->speaker_on = 0;
    slot->bt_report36 = 0;
    slot->tri[0] = NULL;
    slot->tri[1] = NULL;
    slot->tri_fresh[0] = slot->tri_fresh[1] = 0;
    slot->preset[0] = NULL;
    slot->preset[1] = NULL;
    slot->preset_gen[0] = slot->preset_gen[1] = 0;
    slot->preset_active[0] = slot->preset_active[1] = 0;
    slot->pulse_until_ms[0] = slot->pulse_until_ms[1] = 0;
    slot->tri_last_valid[0] = slot->tri_last_valid[1] = 0;
    slot->dir_active[0] = slot->dir_active[1] = 0;
    slot->trig_off = 0;
    slot->last_trig_pct = -1;
    trig_test_drop(&slot->trig_test);
    memset(slot->tri_last, 0, sizeof(slot->tri_last));
    memcpy(slot->raw_trig[0], RH_TRIG_OFF, 11);
    memcpy(slot->raw_trig[1], RH_TRIG_OFF, 11);
    memcpy(slot->sent_trig[0], RH_TRIG_OFF, 11);
    memcpy(slot->sent_trig[1], RH_TRIG_OFF, 11);
    InterlockedExchange(&slot->bt_run, 0);
    ReleaseSRWLockExclusive(&slot->lock);

    if (tri0 && rh.tri_destroy) rh.tri_destroy(tri0);
    if (tri1 && rh.tri_destroy) rh.tri_destroy(tri1);
    if (preset0 && rh.preset_destroy) rh.preset_destroy(preset0);
    if (preset1 && rh.preset_destroy) rh.preset_destroy(preset1);
    if (had_tri && joy && rh.hd_trigger_block && sdl.send_effect) {
        for (int is_right = 0; is_right <= 1; is_right++) {
            uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
            if (rh.hd_trigger_block(is_right, NULL, blk) == RENHDRUM_OK) {
                sdl.send_effect(joy, blk, RENHDRUM_DS5_EFFECTS_SIZE);
            }
        }
    }
    ReleaseSRWLockExclusive(&slot->tri_lock);

    if (speaker_on && joy && rh.hd_speaker_block && sdl.send_effect) {
        uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
        if (rh.hd_speaker_block(0, blk) == RENHDRUM_OK) {
            sdl.send_effect(joy, blk, RENHDRUM_DS5_EFFECTS_SIZE);
        }
    }
    if (dev2) {
        if (sdl.pause_audio_device) sdl.pause_audio_device(dev2, 1);
        if (sdl.close_audio_device) sdl.close_audio_device(dev2);
    }
    rh_ds_release_audio_name(audio_name);
    if (bt_th) {
        DWORD w = WaitForSingleObject(bt_th, 2000);
        CloseHandle(bt_th);
        if (w != WAIT_OBJECT_0) {
            hos_log("renhdrum: DualSense BT worker did not stop within 2000 ms (wait=0x%lx); skipping hid_close/ds_destroy",
                    (unsigned long)w);
            bt_hid = NULL;
            dsp = NULL;
        }
    }
    if (bt_hid && sdl.hid_close) sdl.hid_close(bt_hid);
    if (dsp && rh.ds_destroy) rh.ds_destroy(dsp);

    ReleaseSRWLockExclusive(&slot->restart_lock);

    rh_touch_reset();
    rh_wait_worker_idle(RH_DETACH_WORKER_WAIT_MS);

    if (pad) {
        if (untrack_pad) rh_pads_untrack(pad);
        else rh_pads_set_claimed(pad, 0);
    }
    return 1;
}

/* ---- Steam Controller 2026 grips (HID 0x86 mode + 0x88 reports) ---- */
static void rh_sv_legacy_mode(void *hid, uint8_t op, uint8_t format) {
    static const uint8_t channels[2] = {2, 5};
    if (!sdl.hid_write) return;
    for (int i = 0; i < 2; i++) {
        const uint8_t r[4] = {0x86, op, channels[i], format};
        sdl.hid_write(hid, r, sizeof(r));
    }
}

static void rh_sv_send_mode_off(void *hid, uint8_t format) {
    if (!hid || !sdl.hid_write) return;
    if (rh.sv_mode_off) {
        uint8_t reports[RENHDRUM_VALVE_GRIP_MODE_REPORTS_SIZE];
        const uint8_t fmts[2] = {format, 0};
        for (int f = 0; f < 2; f++) {
            if (rh.sv_mode_off(fmts[f], reports) == RENHDRUM_VALVE_GRIP_MODE_REPORT_COUNT) {
                sdl.hid_write(hid, reports, RENHDRUM_VALVE_GRIP_MODE_REPORT_SIZE);
                sdl.hid_write(hid, reports + RENHDRUM_VALVE_GRIP_MODE_REPORT_SIZE,
                              RENHDRUM_VALVE_GRIP_MODE_REPORT_SIZE);
            }
        }
        return;
    }
    rh_sv_legacy_mode(hid, 1, format);
    rh_sv_legacy_mode(hid, 1, 0);
}

static DWORD WINAPI rh_sv_worker(void *arg) {
    (void)arg;
    uint8_t report[RENHDRUM_VALVE_GRIP_REPORT_SIZE];
    uint8_t mode_reports[RENHDRUM_VALVE_GRIP_MODE_REPORTS_SIZE];

    AcquireSRWLockExclusive(&rh_sv_lock);
    void *hid = rh_sv_hid;
    const uint8_t format = rh_sv_format;
    void *pad = rh_sv_pad;
    ReleaseSRWLockExclusive(&rh_sv_lock);

    const int use_mode_tick = (rh.sv_mode_tick != NULL && rh.sv_mode_off != NULL);
    const int64_t period = format == RENHDRUM_VALVE_GRIP_FORMAT_MULAW_8K
        ? (int64_t)RENHDRUM_VALVE_GRIP_PERIOD_NS_8K
        : (int64_t)RENHDRUM_VALVE_GRIP_PERIOD_NS_4K;
    int gave_up = 0;

    if (!use_mode_tick) {
        rh_sv_legacy_mode(hid, 1, 0);
        Sleep(10);
        rh_sv_legacy_mode(hid, 2, format);
        Sleep(200);
    }

    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    int64_t next = hos_now_ns();
    int64_t last_signal = 0;
    RhBtFailWindow fail_win = {0, 0, 0};
    bool write_stalled = false;
    int toned = 0; /* a trackpad packet went out, so stop both sides on exit */

    while (InterlockedCompareExchange(&rh_sv_run, 1, 1) == 1) {
        next += period;
        int64_t now = hos_now_ns();
        int built = -1;
        int mode_count = 0;

        AcquireSRWLockExclusive(&rh_sv_lock);
        RenHdcDualSenseDsp *dsp = rh_sv_dsp;
        if (dsp && rh.sv_build) {
            built = rh.sv_build(dsp, format, report);
            if (use_mode_tick && built >= 0) {
                mode_count = rh.sv_mode_tick(dsp, format, (uint64_t)now, write_stalled, mode_reports);
            }
        }
        ReleaseSRWLockExclusive(&rh_sv_lock);

        if (!dsp) break;

        uint8_t tone_pkt[RENHDRUM_VALVE_TONE_MAX_SIZE];
        int tone_len = 0;
        AcquireSRWLockExclusive(&rh_sv_lock);
        if (rh_sv_tone) tone_len = rh.tone_build(rh_sv_tone, now / 1000, tone_pkt);
        ReleaseSRWLockExclusive(&rh_sv_lock);
        if (tone_len > 0 && sdl.hid_write) {
            sdl.hid_write(hid, tone_pkt, (size_t)tone_len);
            toned = 1;
        }

        write_stalled = false;
        bool fail_give_up = false;
        if (mode_count == RENHDRUM_VALVE_GRIP_MODE_REPORT_COUNT && sdl.hid_write) {
            for (int i = 0; i < mode_count; i++) {
                int64_t m0 = hos_now_ns();
                int w = sdl.hid_write(hid, mode_reports + i * RENHDRUM_VALVE_GRIP_MODE_REPORT_SIZE,
                                      RENHDRUM_VALVE_GRIP_MODE_REPORT_SIZE);
                int64_t m1 = hos_now_ns();
                if (w < 0) {
                    write_stalled = true;
                    fail_give_up = (rh_bt_fail_note(&fail_win, m0, m1, 1) != 0);
                } else {
                    rh_bt_fail_note(&fail_win, m0, m1, 0);
                    fail_give_up = false;
                }
            }
        }

        if (built == 1 || built == RENHDRUM_VALVE_GRIP_SKIP) {
            last_signal = now;
        }
        if (built >= 0 && built != RENHDRUM_VALVE_GRIP_SKIP &&
            last_signal != 0 && (now - last_signal) < RH_STEAM_TAIL_NS) {
            if (sdl.hid_write) {
                int64_t t0 = hos_now_ns();
                int w = sdl.hid_write(hid, report, sizeof(report));
                int64_t t1 = hos_now_ns();
                if (w < 0) {
                    write_stalled = true;
                    fail_give_up = (rh_bt_fail_note(&fail_win, t0, t1, 1) != 0);
                } else {
                    rh_bt_fail_note(&fail_win, t0, t1, 0);
                    fail_give_up = false;
                    if ((t1 - t0) > period) write_stalled = true;
                }
            }
        }
        if (fail_give_up) {
            hos_log("renhdrum: steam controller grip writes failing, using standard rumble");
            gave_up = 1;
            break;
        }

        int64_t after = hos_now_ns();
        if (next > after) {
            int64_t ns = next - after;
            if (timer) {
                LARGE_INTEGER due;
                due.QuadPart = -(ns / 100 > 0 ? ns / 100 : 1);
                if (SetWaitableTimerEx(timer, &due, 0, NULL, NULL, NULL, 0)) {
                    WaitForSingleObject(timer, INFINITE);
                    continue;
                }
            }
            if (ns >= 2000000LL) Sleep((DWORD)((ns - 1000000LL) / 1000000LL));
            while (hos_now_ns() < next) SwitchToThread();
        } else if (after - next > 100000000LL) {
            next = after;
            write_stalled = true;
        }
    }

    if (timer) CloseHandle(timer);
    for (int s = 0; toned && s < 2; s++) {
        uint8_t off[RENHDRUM_VALVE_TONE_MAX_SIZE];
        int n = 0;
        AcquireSRWLockExclusive(&rh_sv_lock);
        if (rh_sv_tone) n = rh.tone_stop(rh_sv_tone, s == 1, off);
        ReleaseSRWLockExclusive(&rh_sv_lock);
        if (n > 0 && sdl.hid_write) sdl.hid_write(hid, off, (size_t)n); /* never under the lock: a write may block */
    }
    rh_sv_send_mode_off(hid, format);
    InterlockedExchange(&rh_sv_run, 0);
    if (gave_up) rh_pads_set_claimed(pad, 0);
    return 0;
}

static void *rh_sv_stop(void *pad) {
    AcquireSRWLockExclusive(&rh_sv_lock);
    if (!rh_sv_pad || (pad && rh_sv_pad != pad)) {
        ReleaseSRWLockExclusive(&rh_sv_lock);
        return NULL;
    }
    void *had = rh_sv_pad;
    void *hid = rh_sv_hid;
    uint8_t format = rh_sv_format;
    HANDLE th = rh_sv_thread;
    RenHdcDualSenseDsp *dsp = rh_sv_dsp;
    rh_sv_pad = NULL;
    rh_sv_hid = NULL;
    rh_sv_thread = NULL;
    rh_sv_dsp = NULL;
    InterlockedExchange(&rh_sv_run, 0);
    ReleaseSRWLockExclusive(&rh_sv_lock);

    if (th) {
        DWORD w = WaitForSingleObject(th, 2000);
        CloseHandle(th);
        if (w != WAIT_OBJECT_0) {
            hos_log("renhdrum: Steam grips worker did not stop within 2000 ms (wait=0x%lx); skipping hid_close/dsp destroy",
                    (unsigned long)w);
            return had;
        }
    } else if (hid) {
        rh_sv_send_mode_off(hid, format);
    }
    if (hid && sdl.hid_close) sdl.hid_close(hid);
    if (dsp && rh.ds_destroy) rh.ds_destroy(dsp);
    AcquireSRWLockExclusive(&rh_sv_lock);
    RenHdcValveTone *tone = rh_sv_tone;
    rh_sv_tone = NULL;
    ReleaseSRWLockExclusive(&rh_sv_lock);
    if (tone) rh.tone_destroy(tone);
    return had;
}

/* ---- Xbox detach helper ---- */
static int rh_xb_detach(void *pad) {
    AcquireSRWLockExclusive(&rh_xb_lock);
    if (!rh_xb_pad || (pad && rh_xb_pad != pad)) {
        ReleaseSRWLockExclusive(&rh_xb_lock);
        return 0;
    }
    void *joy = rh_xb_joy ? rh_xb_joy : rh_xb_pad;
    RenHdcXboxRumble *x = rh_xb;
    RenHdcXboxDirect *xd = rh_xb_direct;
    RenHdcTriTrigger *tri[2] = {rh_xb_tri[0], rh_xb_tri[1]};
    rh_xb = NULL;
    rh_xb_direct = NULL;
    rh_xb_pad = NULL;
    rh_xb_joy = NULL;
    const int kind = rh_xb_kind;
    rh_xb_triggers = 0;
    rh_xb_kind = 0;
    rh_xb_tri[0] = rh_xb_tri[1] = NULL;
    rh_xb_tri_level[0] = rh_xb_tri_level[1] = 0;
    rh_xb_kart_level[0] = rh_xb_kart_level[1] = 0;
    rh_xb_tri_due = 0;
    rh_xb_trig_sent_us = 0;
    rh_xb_trigger_rumble = 1;
    rh_xb_reactive_triggers = 1;
    ReleaseSRWLockExclusive(&rh_xb_lock);
    rh_wait_worker_idle(RH_DETACH_WORKER_WAIT_MS);
    for (int s = 0; s < 2; s++)
        if (tri[s] && rh.tri_destroy) rh.tri_destroy(tri[s]);

    if (joy && sdl.rumble_joy) {
        sdl.rumble_joy(joy, 0, 0, 0);
        if (sdl.rumble_joy_trig) sdl.rumble_joy_trig(joy, 0, 0, 0);
    }
    if (kind == 3) rh_fly_close();
    if (xd && rh.xb_direct_destroy) rh.xb_direct_destroy(xd);
    if (x && rh.xb_destroy) rh.xb_destroy(x);
    return 1;
}

/* ---- Synthesized effects (renhdrum_fx_*) ----
   Off by default (rh_fx_want == 0): rh_vibration pushes the game sample straight to every target and nothing
   below runs, takes a lock or allocates. On: rh_vibration only records the latest game sample per side
   (rh_fx_note_game) and rh_worker (rh_fx_step, every 5 ms) mixes it with the synthesized effects through
   renhdrum_fx_mix and pushes the result to the target with that target's usual push call. One RenHdcFx per
   target (Pro, Pro 2, Xbox, each DualSense slot); a target without a live RenHdcFx keeps the direct path.
   Steam grips and Xbox Direct mode stay on the direct path (ponytail: no fx there, add when a profile needs it).
   Lock rank: rh_fx_lock is a leaf. Every renhdrum_fx_* call runs under it and nothing else is acquired while
   it is held; rh_vibration, rh_worker and the rh_fx_* exports each take it with no other bridge lock held, and
   the pushes / trigger-director calls that follow run after it is released. So no order can invert. */
#define RH_FX_PERIOD_MS 5
#define RH_FX_GAME_STALE_US 1000000LL /* a game sample older than this counts as silence (stuck-rumble guard) */
enum { RH_FX_PRO, RH_FX_PRO2, RH_FX_XBOX, RH_FX_DS0, RH_FX_N = RH_FX_DS0 + RH_MAX_PADS };

static volatile LONG rh_fx_want;
static SRWLOCK rh_fx_lock = SRWLOCK_INIT;
static RenHdcFx *rh_fx[RH_FX_N];
static uint32_t rh_fx_failed;          /* bit per target: create or mix failed, not retried until the next enable */
static uint32_t rh_fx_flags;           /* last RENHDRUM_FX_STATE_* from the host, applied to fx created later */
static uint32_t rh_fx_next_ms;         /* worker thread only */
static RenHdSideSample rh_fx_game[RH_FX_N][2];     /* shaped by rh_shape_amp: fed to Xbox and DualSense */
static RenHdSideSample rh_fx_game_raw[RH_FX_N][2]; /* same sample before rh_shape_amp: fed to Pro / Pro 2 */
static int64_t rh_fx_game_us[RH_FX_N][2];

/* True once per 5 ms on the caller's own schedule (not on Sleep granularity); a late caller resyncs, no burst. */
static int rh_fx_due(uint32_t *next_ms, uint32_t now_ms) {
    if ((int32_t)(now_ms - *next_ms) < 0) return 0;
    *next_ms += RH_FX_PERIOD_MS;
    if ((int32_t)(now_ms - *next_ms) >= 0) *next_ms = now_ms + RH_FX_PERIOD_MS;
    return 1;
}

/* The latest game sample for one target and side, or NULL (= silence for renhdrum_fx_mix) when none or older than 1 s. */
static const RenHdSideSample *rh_fx_game_ptr(const RenHdSideSample src[RH_FX_N][2], int target, int side, int64_t now_us) {
    if (rh_fx_game_us[target][side] <= 0 || now_us - rh_fx_game_us[target][side] > RH_FX_GAME_STALE_US) return NULL;
    return &src[target][side];
}

static void rh_fx_drop_all(void) {
    AcquireSRWLockExclusive(&rh_fx_lock);
    for (int i = 0; i < RH_FX_N; i++) {
        if (rh_fx[i]) rh.fx_destroy(rh_fx[i]);
        rh_fx[i] = NULL;
        rh_fx_game_us[i][0] = 0;
        rh_fx_game_us[i][1] = 0;
    }
    rh_fx_failed = 0;
    ReleaseSRWLockExclusive(&rh_fx_lock);
}

/* Bitmask of FX targets that match `pad` (all targets when pad == NULL). Called with no locks held. */
static uint32_t rh_fx_targets_for_pad(void *pad) {
    if (!pad) return (1u << RH_FX_N) - 1u;
    uint32_t mask = 0;
    AcquireSRWLockShared(&rh_lock);
    if (rh_engine && rh_active_pad == pad) mask |= 1u << RH_FX_PRO;
    ReleaseSRWLockShared(&rh_lock);
    AcquireSRWLockShared(&rh_pro2_lock);
    if (rh_pro2 && rh_pro2_pad == pad) mask |= 1u << RH_FX_PRO2;
    ReleaseSRWLockShared(&rh_pro2_lock);
    AcquireSRWLockShared(&rh_xb_lock);
    if (rh_xb && rh_xb_pad == pad) mask |= 1u << RH_FX_XBOX;
    ReleaseSRWLockShared(&rh_xb_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->lock);
        if (slot->active && slot->pad == pad) mask |= 1u << (RH_FX_DS0 + i);
        ReleaseSRWLockShared(&slot->lock);
    }
    return mask;
}

/* Records the game sample, shaped and raw, for the matching target(s) (or all targets when pad == NULL),
   and returns the bit set of targets that have a live RenHdcFx. The raw copy exists because Pro / Pro 2
   apply rh_shape_amp after mixing, so the core's strength bar scales the effects together with the game's
   rumble; the other targets scale after the mix on their own. */
static uint32_t rh_fx_note_game(void *pad, int side, int64_t now_us, float al, float fl, float ah, float fh, float raw_al, float raw_ah) {
    uint32_t mask = rh_fx_targets_for_pad(pad);
    uint32_t live = 0;
    AcquireSRWLockExclusive(&rh_fx_lock);
    for (int i = 0; i < RH_FX_N; i++) {
        if (mask & (1u << i)) {
            rh_fx_game_raw[i][side].amp_low = raw_al;
            rh_fx_game_raw[i][side].freq_low = fl;
            rh_fx_game_raw[i][side].amp_high = raw_ah;
            rh_fx_game_raw[i][side].freq_high = fh;
            rh_fx_game[i][side].amp_low = al;
            rh_fx_game[i][side].freq_low = fl;
            rh_fx_game[i][side].amp_high = ah;
            rh_fx_game[i][side].freq_high = fh;
            rh_fx_game_us[i][side] = now_us;
        }
        if (rh_fx[i]) live |= 1u << i;
    }
    ReleaseSRWLockExclusive(&rh_fx_lock);
    return live;
}

/* Which targets exist now (RENHDRUM_FAMILY_* or 0) and whether each DualSense slot has reactive triggers. */
static void rh_fx_scan(int family[RH_FX_N], int has_tri[RH_MAX_PADS]) {
    memset(family, 0, sizeof(int) * RH_FX_N);
    memset(has_tri, 0, sizeof(int) * RH_MAX_PADS);
    AcquireSRWLockShared(&rh_lock);
    if (rh_engine) family[RH_FX_PRO] = RENHDRUM_FAMILY_SWITCH1;
    ReleaseSRWLockShared(&rh_lock);
    AcquireSRWLockShared(&rh_pro2_lock);
    if (rh_pro2 && rh.pro2_push) family[RH_FX_PRO2] = RENHDRUM_FAMILY_SWITCH2;
    ReleaseSRWLockShared(&rh_pro2_lock);
    AcquireSRWLockShared(&rh_xb_lock);
    if (rh_xb && !(rh_xb_direct_mode && rh_xb_direct && rh.xb_direct_push)) family[RH_FX_XBOX] = RENHDRUM_FAMILY_XBOX;
    ReleaseSRWLockShared(&rh_xb_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->lock);
        if (slot->active && slot->dsp) {
            int ready = slot->is_bt
                ? (InterlockedCompareExchange(&slot->bt_run, 1, 1) == 1)
                : (slot->audio_stream != NULL || slot->dev2 != 0);
            if (ready) {
                family[RH_FX_DS0 + i] = slot->pid == 0x0DF2 ? RENHDRUM_FAMILY_DUALSENSE_EDGE : RENHDRUM_FAMILY_DUALSENSE;
                has_tri[i] = (slot->tri[0] != NULL || slot->tri[1] != NULL);
            }
        }
        ReleaseSRWLockShared(&slot->lock);
    }
}

/* One 5 ms tick on the worker: keep the RenHdcFx set in step with the targets, mix, push, fire trigger pulses. */
static void rh_fx_step(int64_t now_us) {
    if (InterlockedCompareExchange(&rh_fx_want, 0, 0) == 0) return;
    uint32_t now_ms = (uint32_t)(now_us / 1000);
    if (!rh_fx_due(&rh_fx_next_ms, now_ms)) return;

    int family[RH_FX_N];
    int has_tri[RH_MAX_PADS];
    rh_fx_scan(family, has_tri);

    RenHdSideSample out[RH_FX_N][2];
    int mixed[RH_FX_N] = {0};
    float pulse[2] = {0.0f, 0.0f};
    int dir_on = InterlockedCompareExchange(&rh_director_ready, 0, 0) != 0;
    const int fly_tri = rh_fly_has_triggers();
    int create_failed = 0;

    AcquireSRWLockExclusive(&rh_fx_lock);
    if (InterlockedCompareExchange(&rh_fx_want, 0, 0) == 0) {
        ReleaseSRWLockExclusive(&rh_fx_lock);
        return;
    }
    for (int i = 0; i < RH_FX_N; i++) {
        if (!family[i]) {
            if (rh_fx[i]) rh.fx_destroy(rh_fx[i]);
            rh_fx[i] = NULL;
            rh_fx_failed &= ~(1u << i);
            rh_fx_game_us[i][0] = 0;
            rh_fx_game_us[i][1] = 0;
            continue;
        }
        if (!rh_fx[i] && !(rh_fx_failed & (1u << i))) {
            rh_fx[i] = rh.fx_create(family[i]);
            if (rh_fx[i]) {
                rh.fx_state(rh_fx[i], rh_fx_flags, now_ms);
            } else {
                rh_fx_failed |= 1u << i;
                create_failed = 1;
            }
        }
        if (!rh_fx[i]) continue;
        const int raw = i == RH_FX_PRO || i == RH_FX_PRO2;
        const RenHdSideSample *sl = rh_fx_game_ptr(raw ? rh_fx_game_raw : rh_fx_game, i, 0, now_us);
        const RenHdSideSample *sr = rh_fx_game_ptr(raw ? rh_fx_game_raw : rh_fx_game, i, 1, now_us);
        if (rh.fx_mix(rh_fx[i], now_ms, sl, sr, &out[i][0], &out[i][1]) < 0) {
            /* A broken mix must not leave the target silent: drop its fx so rh_vibration pushes directly again. */
            rh.fx_destroy(rh_fx[i]);
            rh_fx[i] = NULL;
            rh_fx_failed |= 1u << i;
            create_failed = 1;
            continue;
        }
        mixed[i] = 1;
        if (dir_on && (i >= RH_FX_DS0 ? has_tri[i - RH_FX_DS0] : i == RH_FX_XBOX && fly_tri)) {
            for (int s = 0; s < 2; s++) {
                float lv = 0.0f;
                if (rh.fx_pulse(rh_fx[i], (uint8_t)s, now_ms, &lv) == 1 && lv > pulse[s]) pulse[s] = lv;
            }
        }
    }
    ReleaseSRWLockExclusive(&rh_fx_lock);

    if (create_failed) hos_log("renhdrum: effects unavailable on a controller, it keeps the game's rumble");

    /* Pro / Pro 2 mixed from the raw game sample: shape the mix now (rh_store_lock is taken here, rh_fx_lock is released). */
    for (int i = RH_FX_PRO; i <= RH_FX_PRO2; i++) {
        if (!mixed[i]) continue;
        for (int s = 0; s < 2; s++) {
            out[i][s].amp_low = rh_shape_amp(out[i][s].amp_low);
            out[i][s].amp_high = rh_shape_amp(out[i][s].amp_high);
        }
    }

    if (mixed[RH_FX_PRO]) {
        AcquireSRWLockExclusive(&rh_lock);
        if (rh_engine) {
            for (int s = 0; s < 2; s++) {
                const RenHdSideSample *o = &out[RH_FX_PRO][s];
                rh.push(rh_engine, now_us, s == 1, o->amp_low, o->freq_low, o->amp_high, o->freq_high);
                rh_at[s] = now_us;
                rh_muted[s] = 0;
            }
        }
        ReleaseSRWLockExclusive(&rh_lock);
    }
    if (mixed[RH_FX_PRO2]) {
        AcquireSRWLockExclusive(&rh_pro2_lock);
        if (rh_pro2 && rh.pro2_push) {
            for (int s = 0; s < 2; s++) {
                const RenHdSideSample *o = &out[RH_FX_PRO2][s];
                rh.pro2_push(rh_pro2, now_us, s == 1, o->amp_low, o->freq_low, o->amp_high, o->freq_high);
                rh_pro2_at[s] = now_us;
                rh_pro2_muted[s] = 0;
            }
        }
        ReleaseSRWLockExclusive(&rh_pro2_lock);
    }
    if (mixed[RH_FX_XBOX]) {
        AcquireSRWLockExclusive(&rh_xb_lock);
        if (rh_xb) {
            for (int s = 0; s < 2; s++) {
                const RenHdSideSample *o = &out[RH_FX_XBOX][s];
                rh.xb_push(rh_xb, now_us, s == 1, o->amp_low, o->freq_low, o->amp_high, o->freq_high);
                rh_xb_at[s] = now_us;
                rh_xb_muted[s] = 0;
            }
        }
        ReleaseSRWLockExclusive(&rh_xb_lock);
    }
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (!mixed[RH_FX_DS0 + i] || !rh.ds_set_half_target) continue;
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockExclusive(&slot->lock);
        if (slot->active && slot->dsp) {
            AcquireSRWLockExclusive(&slot->dsp_lock);
            if (slot->dsp) {
                for (int s = 0; s < 2; s++) {
                    const RenHdSideSample *o = &out[RH_FX_DS0 + i][s];
                    rh.ds_set_half_target(slot->dsp, s == 1, o->amp_low, o->freq_low, o->amp_high, o->freq_high);
                }
            }
            ReleaseSRWLockExclusive(&slot->dsp_lock);
            for (int s = 0; s < 2; s++) {
                slot->at[s] = now_us;
                slot->muted[s] = 0;
            }
        }
        ReleaseSRWLockExclusive(&slot->lock);
    }

    if (pulse[0] > 0.0f || pulse[1] > 0.0f) {
        AcquireSRWLockShared(&rh_store_lock);
        if (rh_dir && rh.dir_intent) {
            for (int s = 0; s < 2; s++) {
                if (pulse[s] > 0.0f) rh.dir_intent(rh_dir, (uint8_t)s, RENHDRUM_INTENT_IMPACT, pulse[s], now_ms);
            }
        }
        ReleaseSRWLockShared(&rh_store_lock);
    }
}

/* ---- Worker thread ---- */
/* Situation triggers need a 4-motor pad (kind 0 with trigger motors) and a core that has every call. */
static int rh_xb_tri_ok(int kind, int has_trig) {
    return !kind && has_trig && rh.tri_create && rh.tri_destroy && rh.tri_update_xbox;
}

/* Xbox situation triggers, each worker tick, caller holds rh_xb_lock (lock order: rh_xb_lock -> rh_store_lock):
   when the loaded core exports tick_xbox, query the director on every tick so both rh_trigger_item and
   rh_trigger_item_code drive and release kart trigger impulses (remembering the last non-zero level while
   tick_xbox reports unchanged). Otherwise, or when kart level is 0, the core's situation trigger state
   machine runs while Effects are on and not suspended. */
static void rh_xb_tri_step(int64_t now_us) {
    static const int action_buttons[12] = {0, 1, 2, 3, 7, 8, 9, 10, 11, 12, 13, 14};
    const uint32_t ms = (uint32_t)(now_us / 1000);
    const int muted = (rh_fx_flags & (RENHDRUM_FX_STATE_SUSPEND | RENHDRUM_FX_STATE_HARD_MUTE)) != 0;
    const int react_on = rh_xb_trigger_rumble && rh_xb_reactive_triggers;
    const int on = InterlockedCompareExchange(&rh_fx_want, 0, 0) && !muted && react_on;
    const int dir_ok = InterlockedCompareExchange(&rh_director_ready, 0, 0) != 0 && rh.dir_tick_xbox != NULL;
    int strength_synced = 0;
    int test_depth[2] = {0, 0};
    if (rh_xb_pad) {
        for (int s = 0; s < 2; s++) {
            int ax = rh_sdl_get_axis(rh_xb_pad, s ? 5 : 4);
            if (ax < 0) ax = 0;
            if (ax > 32767) ax = 32767;
            test_depth[s] = ax * 255 / 32767;
        }
    }
    if (trig_test_step_xbox(&rh_xb_trig_test, ms, test_depth)) {
        for (int s = 0; s < 2; s++) {
            if (rh_xb_trig_test.xbox_lvl[s] != rh_xb_tri_level[s]) {
                rh_xb_tri_level[s] = rh_xb_trig_test.xbox_lvl[s];
                rh_xb_tri_due = 1;
            }
        }
        return;
    }
    for (int s = 0; s < 2; s++) {
        if (!rh_xb_tri[s] && !(dir_ok && rh_xb_triggers)) {
            rh_xb_kart_level[s] = 0;
            continue;
        }
        uint16_t level = 0;
        int used_kart = 0;
        if (dir_ok && rh_xb_pad && rh_xb_triggers) {
            if (!react_on) {
                rh_xb_kart_level[s] = 0;
            } else if (!muted) {
                uint16_t klevel = 0;
                int32_t rc = 0;
                int queried = 0;
                AcquireSRWLockShared(&rh_store_lock);
                if (rh_dir && rh.dir_tick_xbox) {
                    if (!strength_synced) { /* Director stays at 100%; trigger_strength scales once before send. */
                        if (rh.dir_set_strength) rh.dir_set_strength(rh_dir, 100);
                        strength_synced = 1;
                    }
                    rc = rh.dir_tick_xbox(rh_dir, (uint8_t)s, ms, &klevel);
                    queried = 1;
                }
                ReleaseSRWLockShared(&rh_store_lock);
                if (queried) {
                    if (rc == 1) rh_xb_kart_level[s] = klevel;
                    else if (rc < 0) rh_xb_kart_level[s] = 0;
                    if (rh_xb_kart_level[s] > 0) {
                        level = rh_xb_kart_level[s];
                        used_kart = 1;
                    }
                } else {
                    rh_xb_kart_level[s] = 0;
                }
            }
        } else {
            rh_xb_kart_level[s] = 0;
        }
        if (!used_kart) {
            if (rh_xb_tri[s] && on && rh_xb_pad) {
                int axis = rh_sdl_get_axis(rh_xb_pad, s ? 5 : 4);
                if (axis < 0) axis = 0;
                if (axis > 32767) axis = 32767;
                int other_axis = rh_sdl_get_axis(rh_xb_pad, s ? 4 : 5);
                if (other_axis < 0) other_axis = 0;
                int other_action = (other_axis * 255 / 32767) > 12;
                for (size_t i = 0; !other_action && i < 12; i++) other_action = rh_sdl_get_button(rh_xb_pad, action_buttons[i]);
                if (other_action && rh.tri_note_action) rh.tri_note_action(rh_xb_tri[s], ms);
                const float *v = rh_xb_tri_sample[s];
                const int fresh = rh_xb_tri_fresh[s];
                rh_xb_tri_fresh[s] = 0;
                if (rh.tri_update_xbox(rh_xb_tri[s], ms, (uint8_t)(axis * 255 / 32767), v[0], v[1], v[2], v[3], fresh != 0,
                                       &level) < 0)
                    level = 0;
            }
        }
        if (level != rh_xb_tri_level[s]) {
            rh_xb_tri_level[s] = level;
            rh_xb_tri_due = 1;
        }
    }
    if ((rh_xb_tri_level[0] || rh_xb_tri_level[1]) &&
        rh_xb_trig_sent_us > 0 && (now_us - rh_xb_trig_sent_us) >= 100000) {
        rh_xb_tri_due = 1;
    }
}

/* Motor scale in percent: xbox_strength / ds4_strength for those families; Apex 5 passes 100 on top of its gain. */
static int rh_xb_grip_pct(int kind, int strength) {
    return kind == 3 ? strength * RENHDRUM_FLYDIGI_GRIP_GAIN : strength;
}

/* The trigger director answers each change once, so one worker loop asks it once and shares the answer between pads. */
typedef struct RhDirEval {
    int done;
    int use[2];
    int ticked[2];
    uint8_t out[2][11];
    int ds_on;
    int fly_mode;
    int fly_on;
} RhDirEval;

static void rh_dir_eval(RhDirEval *d, int64_t now_us) {
    if (d->done) return;
    d->done = 1;
    uint32_t now_ms = (uint32_t)(now_us / 1000);
    const int any_ds = rh_any_ds_triggers();
    AcquireSRWLockShared(&rh_store_lock);
    d->ds_on = rh_store_get_locked("dualsense_haptics", 1) != 0 &&
               rh_store_get_locked("dualsense_hd_haptics", 1) != 0 &&
               rh_store_get_locked("dualsense_hd_triggers", 1) != 0;
    d->fly_mode = rh_fly_trig_mode();
    d->fly_on = d->fly_mode >= 2;
    (void)any_ds;
    if (rh_dir && rh.dir_set_strength) {
        /* Director presets stay at 100%; trigger_strength scales once right before sending. */
        rh.dir_set_strength(rh_dir, 100);
    }
    if (rh_dir && rh.dir_tick && (d->ds_on || d->fly_on)) {
        for (int s = 0; s < 2; s++) {
            if (InterlockedCompareExchange(&rh_preset_manual[s], 0, 0) == 0) {
                d->use[s] = 1;
                d->ticked[s] = (rh.dir_tick(rh_dir, (uint8_t)s, now_ms, d->out[s]) == 1) ? 1 : 0;
            }
        }
    }
    ReleaseSRWLockShared(&rh_store_lock);
}

static DWORD WINAPI rh_worker(void *arg) {
    (void)arg;
    uint8_t pkt[10];
    InterlockedExchange(&rh_worker_tid, (LONG)GetCurrentThreadId());
    while (InterlockedCompareExchange(&rh_run, 1, 1) == 1) {
        AcquireSRWLockExclusive(&rh_worker_sync_lock);
        rh_worker_epoch++;
        ReleaseSRWLockExclusive(&rh_worker_sync_lock);

        int64_t now_us = hos_now_ns() / 1000;

        /* 0. Synthesized effects (no-op while rh_fx_want is 0) */
        rh_fx_step(now_us);

        /* 1. Pro Controller watchdog, tick, and wired-only 40 ms resend */
        int send_pkt = 0;
        void *target = NULL;
        AcquireSRWLockExclusive(&rh_lock);
        if (rh_engine) {
            for (int s = 0; s < 2; s++) {
                if (rh_at[s] && !rh_muted[s] && (now_us - rh_at[s] > RH_STALE_US)) {
                    rh.push(rh_engine, now_us, s == 1, 0.0f, 160.0f, 0.0f, 320.0f);
                    rh_muted[s] = 1;
                }
            }
            int r = rh.tick(rh_engine, now_us, pkt);
            if (r == 1) {
                memcpy(rh_last_pkt, pkt, sizeof(pkt));
                rh_has_last_pkt = !rh_pkt_is_silent(pkt);
                rh_last_send_us = now_us;
                send_pkt = 1;
            } else if (!rh_is_bt && !rh_usb_no_queue && rh_has_last_pkt && (now_us - rh_last_send_us) >= RH_RESEND_US) {
                memcpy(pkt, rh_last_pkt, sizeof(pkt));
                rh_last_send_us = now_us;
                send_pkt = 1;
            }
            target = rh_joy ? rh_joy : rh_active_pad;
        }
        ReleaseSRWLockExclusive(&rh_lock);

        if (send_pkt && target && sdl.send_effect) {
            sdl.send_effect(target, pkt, 10);
        }

        /* 1a. Joy-Con 2 halves and Steam Deck tones (experimental) */
        for (int i = 0; i < 2; i++) {
            uint8_t jp[RENHDRUM_JOYCON2_REPORT_SIZE];
            void *jt = NULL;
            RhJc2 lost;
            memset(&lost, 0, sizeof(lost));
            AcquireSRWLockExclusive(&rh_jc2_lock);
            RhJc2 *j = &rh_jc2[i];
            if (j->h) {
                for (int s = 0; s < 2; s++) {
                    if (j->at[s] && !j->muted[s] && now_us - j->at[s] > RH_STALE_US) {
                        rh.jc2_push(j->h, now_us, s == 1, 0.0f, 80.0f, 0.0f, 160.0f);
                        j->muted[s] = 1;
                    }
                }
                /* The left half sends at once, the right one waits. A waiting packet goes out before the next build,
                   so none is lost when the timer is coarse. */
                const int turn = i == 0 || !rh_jc2[0].h || now_us - rh_jc2_left_us >= RH_JC2_GAP_US;
                if (j->held_us && (turn || now_us - j->held_us >= RH_JC2_GAP_US)) {
                    memcpy(jp, j->pkt, sizeof(jp));
                    j->held_us = 0;
                    jt = j->joy;
                }
                if (rh.jc2_build(j->h, now_us, j->pkt) == 1) j->held_us = now_us;
                if (!jt && j->held_us && turn) {
                    memcpy(jp, j->pkt, sizeof(jp));
                    j->held_us = 0;
                    jt = j->joy;
                }
                if (jt && i == 0) rh_jc2_left_us = now_us;
            }
            ReleaseSRWLockExclusive(&rh_jc2_lock);
            if (!jt) continue;
            int ok = sdl_ok(sdl.send_effect(jt, jp, sizeof(jp)));
            AcquireSRWLockExclusive(&rh_jc2_lock);
            if (j->h && j->joy == jt) {
                j->fails = ok ? 0 : j->fails + 1;
                if (j->fails >= RH_PRO2_FAILS_MAX) {
                    lost = *j;
                    memset(j, 0, sizeof(*j));
                }
            }
            ReleaseSRWLockExclusive(&rh_jc2_lock);
            if (lost.h) {
                rh_jc2_free(&lost, 0);
                rh_pads_set_claimed(lost.pad, 0);
                hos_log("renhdrum: Joy-Con 2 writes failing, using normal rumble");
            }
        }
        rh_deck_step(now_us);

        /* 1b. Switch 2 Pro Controller (experimental) */
        int send_pro2 = 0;
        uint8_t pro2_pkt[RENHDRUM_PRO2_REPORT_SIZE];
        void *pro2_target = NULL;
        void *pro2_pad_cur = NULL;
        AcquireSRWLockExclusive(&rh_pro2_lock);
        if (rh_pro2 && rh.pro2_push && rh.pro2_build) {
            for (int s = 0; s < 2; s++) {
                if (rh_pro2_at[s] && !rh_pro2_muted[s] && (now_us - rh_pro2_at[s] > RH_STALE_US)) {
                    rh.pro2_push(rh_pro2, now_us, s == 1, 0.0f, 80.0f, 0.0f, 160.0f);
                    rh_pro2_muted[s] = 1;
                }
            }
            if (rh.pro2_build(rh_pro2, now_us, pro2_pkt) == 1) {
                pro2_target = rh_pro2_joy ? rh_pro2_joy : rh_pro2_pad;
                pro2_pad_cur = rh_pro2_pad;
                send_pro2 = 1;
            }
        }
        ReleaseSRWLockExclusive(&rh_pro2_lock);

        if (send_pro2 && pro2_target && sdl.send_effect) {
            int ok = sdl_ok(sdl.send_effect(pro2_target, pro2_pkt, RENHDRUM_PRO2_REPORT_SIZE));
            RenHdcPro2 *drop = NULL;
            void *drop_pad = NULL;
            AcquireSRWLockExclusive(&rh_pro2_lock);
            if (rh_pro2 && rh_pro2_pad == pro2_pad_cur) {
                if (ok) {
                    rh_pro2_fails = 0;
                } else if (++rh_pro2_fails >= RH_PRO2_FAILS_MAX) {
                    drop = rh_pro2;
                    drop_pad = rh_pro2_pad;
                    rh_pro2 = NULL;
                    rh_pro2_pad = NULL;
                    rh_pro2_joy = NULL;
                    rh_pro2_at[0] = rh_pro2_at[1] = 0;
                    rh_pro2_muted[0] = rh_pro2_muted[1] = 0;
                    rh_pro2_fails = 0;
                }
            }
            ReleaseSRWLockExclusive(&rh_pro2_lock);
            if (drop) {
                if (drop_pad) rh_pads_set_claimed(drop_pad, 0);
                if (rh.pro2_destroy) rh.pro2_destroy(drop);
                hos_log("renhdrum: Switch 2 Pro Controller refused %d packets, falling back to normal rumble",
                        RH_PRO2_FAILS_MAX);
            }
        }

        /* 2. Xbox One S: stale watchdog & tick (RenHDrum and Direct modes) */
        uint16_t motors[4] = {0, 0, 0, 0};
        int send_xb = 0;
        int xb_direct_mask = 0;
        void *xb_target = NULL;
        int xb_trig = 0;
        int xb_trig_on = 1;
        int xb_strength = 100;

        AcquireSRWLockExclusive(&rh_xb_lock);
        if (rh_xb) {
            xb_target = rh_xb_joy;
            xb_trig = rh_xb_triggers;
            xb_trig_on = rh_xb_trigger_rumble;
            xb_strength = rh_xb_grip_pct(rh_xb_kind, rh_xb_strength);
            if (rh_xb_direct_mode && rh_xb_direct && rh.xb_direct_push && rh.xb_direct_tick) {
                for (int s = 0; s < 2; s++) {
                    if (rh_xb_at[s] && !rh_xb_muted[s] && (now_us - rh_xb_at[s] > RH_STALE_US)) {
                        uint16_t sm[4] = {0, 0, 0, 0};
                        AcquireSRWLockShared(&rh_store_lock);
                        int smask = rh_store ? rh.xb_direct_push(rh_xb_direct, rh_store, now_us, s == 1,
                                                                 0.0f, 0.0f, xb_trig != 0, sm) : 0;
                        ReleaseSRWLockShared(&rh_store_lock);
                        if (smask > 0) {
                            xb_direct_mask |= smask;
                            if (smask & 1) { motors[0] = sm[0]; motors[1] = sm[1]; }
                            if (smask & 2) { motors[2] = sm[2]; motors[3] = sm[3]; }
                        }
                        rh_xb_muted[s] = 1;
                    }
                }
                uint16_t tm[4] = {0, 0, 0, 0};
                int tmask = rh.xb_direct_tick(rh_xb_direct, now_us, xb_trig != 0, tm);
                if (tmask > 0) {
                    xb_direct_mask |= tmask;
                    if (tmask & 1) { motors[0] = tm[0]; motors[1] = tm[1]; }
                    if (tmask & 2) { motors[2] = tm[2]; motors[3] = tm[3]; }
                }
            } else {
                for (int s = 0; s < 2; s++) {
                    if (rh_xb_at[s] && !rh_xb_muted[s] && (now_us - rh_xb_at[s] > RH_STALE_US)) {
                        rh.xb_push(rh_xb, now_us, s == 1, 0.0f, 160.0f, 0.0f, 320.0f);
                        rh_xb_muted[s] = 1;
                    }
                }
                send_xb = rh.xb_tick(rh_xb, now_us, motors) == 1;
                int dir_xb_ok = xb_trig && InterlockedCompareExchange(&rh_director_ready, 0, 0) != 0 &&
                                rh.dir_tick_xbox != NULL;
                if (rh_xb_tri[0] || rh_xb_tri[1] || dir_xb_ok) {
                    if (send_xb) memcpy(rh_xb_made, motors, sizeof motors);
                    rh_xb_tri_step(now_us);
                    if (rh_xb_tri_due && !send_xb) {   /* only the trigger level changed: replay the last motors */
                        memcpy(motors, rh_xb_made, sizeof motors);
                        send_xb = 1;
                    }
                    rh_xb_tri_due = 0;
                    if (send_xb) {
                        for (int s = 0; s < 2; s++)
                            if (rh_xb_tri_level[s]) motors[2 + s] = rh_xb_tri_level[s];
                    }
                }
                if (send_xb && xb_trig && xb_target) rh_xb_trig_sent_us = now_us;
            }
        }
        ReleaseSRWLockExclusive(&rh_xb_lock);

#ifdef RENHDRUM_LAB_BENCH
        if (rh_lab_xbox_held()) {
            xb_direct_mask = 0;
            send_xb = 0;
        }
#endif

        if (xb_direct_mask > 0 && xb_target) {
            if ((xb_direct_mask & 1) && sdl.rumble_joy) {
                sdl.rumble_joy(xb_target, motors[0], motors[1], 2000);
            }
            if ((xb_direct_mask & 2) && xb_trig && sdl.rumble_joy_trig) {
                sdl.rumble_joy_trig(xb_target, motors[2], motors[3], 2000);
            }
        } else if (send_xb && xb_target) {
            if (xb_strength != 100) {
                for (int k = 0; k < 4; k++) {
                    uint32_t scaled = (uint32_t)motors[k] * (uint32_t)xb_strength / 100u;
                    motors[k] = (uint16_t)(scaled > 65535u ? 65535u : scaled);
                }
            }
            int ok = sdl.rumble_joy ? sdl_ok(sdl.rumble_joy(xb_target, motors[0], motors[1], 2000)) : 0;
            if (xb_trig && sdl.rumble_joy_trig) {
                const int trig_pct = (int)InterlockedCompareExchange(&rh_trig_strength_pct, 100, 100);
                if (!xb_trig_on || trig_pct <= 0) {
                    motors[2] = 0;
                    motors[3] = 0;
                } else {
                    for (int s = 0; s < 2; s++)
                        motors[2 + s] = scale_xbox_trigger(motors[2 + s], trig_pct);
                }
                if (motors[2] != rh_xb_trig_sent[0] || motors[3] != rh_xb_trig_sent[1] || motors[2] || motors[3]) {
                    rh_xb_trig_sent[0] = motors[2];
                    rh_xb_trig_sent[1] = motors[3];
                    sdl.rumble_joy_trig(xb_target, motors[2], motors[3], 200);
                }
            }
            if (!ok && rh.xb_resend) {
                AcquireSRWLockExclusive(&rh_xb_lock);
                if (rh_xb) rh.xb_resend(rh_xb);
                ReleaseSRWLockExclusive(&rh_xb_lock);
            }
        }

        /* 3. Steam grips watchdog */
        AcquireSRWLockExclusive(&rh_sv_lock);
        if (rh_sv_dsp && rh.ds_set_half_target) {
            for (int s = 0; s < 2; s++) {
                if (rh_sv_at[s] && !rh_sv_muted[s] && (now_us - rh_sv_at[s] > RH_STALE_US)) {
                    rh.ds_set_half_target(rh_sv_dsp, s == 1, 0.0f, 160.0f, 0.0f, 320.0f);
                    if (rh_sv_tone) rh.tone_push(rh_sv_tone, now_us, s == 1, 0.0f, 160.0f, 0.0f, 320.0f);
                    rh_sv_muted[s] = 1;
                }
            }
        }
        ReleaseSRWLockExclusive(&rh_sv_lock);

        /* 4. DualSense slots: watchdog, audio open/loss recovery, BT restart, trigger kick */
        RhDirEval dir = {0};
        dir.ds_on = 1;
        dir.fly_on = 1;
        for (int i = 0; i < RH_MAX_PADS; i++) {
            RhDsSlot *slot = &rh_ds_slots[i];
            int need_audio_retry = 0;
            int need_bt_restart = 0;
            void *check_stream = NULL;
            uint32_t check_audio_dev = 0;
            int has_tri = 0;

            AcquireSRWLockExclusive(&slot->lock);
            if (slot->active && slot->dsp) {
                for (int s = 0; s < 2; s++) {
                    if (slot->at[s] && !slot->muted[s] && (now_us - slot->at[s] > RH_STALE_US)) {
                        if (rh.ds_set_half_target) {
                            AcquireSRWLockExclusive(&slot->dsp_lock);
                            if (slot->dsp) {
                                rh.ds_set_half_target(slot->dsp, s == 1, 0.0f, 160.0f, 0.0f, 320.0f);
                            }
                            ReleaseSRWLockExclusive(&slot->dsp_lock);
                        }
                        slot->muted[s] = 1;
                    }
                }
                if (!slot->is_bt) {
                    if (!slot->audio_stream && !slot->dev2 && !slot->audio_opening && now_us >= slot->next_audio_retry_us) {
                        slot->next_audio_retry_us = now_us +
                            (slot->audio_attempts < RH_DS_AUDIO_MAX_ATTEMPTS ? 2000000LL : 5000000LL);
                        need_audio_retry = 1;
                    } else if (sdl.is_sdl3 && slot->audio_stream && slot->audio_device != 0 &&
                               now_us >= slot->next_audio_check_us) {
                        slot->next_audio_check_us = now_us + 5000000LL;
                        check_stream = slot->audio_stream;
                        check_audio_dev = slot->audio_device;
                    }
                } else if (InterlockedCompareExchange(&slot->bt_run, 1, 1) == 0 &&
                           !slot->bt_unsupported && !slot->bt_starting &&
                           now_us >= slot->bt_next_retry_us) {
                    slot->bt_next_retry_us = now_us + 10000000LL;
                    slot->bt_starting = 1;
                    need_bt_restart = 1;
                }
                has_tri = (slot->tri[0] != NULL || slot->tri[1] != NULL);
            }
            ReleaseSRWLockExclusive(&slot->lock);

            if (need_audio_retry) {
                rh_ds_try_open_audio(i);
            }
            if (check_stream && check_audio_dev != 0 && sdl.get_playback_devs) {
                int count = 0;
                uint32_t *devs = sdl.get_playback_devs(&count);
                if (devs != NULL) {
                    int present = 0;
                    for (int k = 0; k < count; k++) {
                        if (devs[k] == check_audio_dev) {
                            present = 1;
                            break;
                        }
                    }
                    if (sdl.free_mem) sdl.free_mem(devs);
                    if (!present) {
                        int lost = 0;
                        int lost_speaker = 0;
                        void *lost_pad = NULL;
                        void *lost_joy = NULL;
                        AcquireSRWLockExclusive(&slot->lock);
                        if (slot->active && slot->audio_stream == check_stream) {
                            if (sdl.pause_audio_stream) sdl.pause_audio_stream(slot->audio_stream);
                            if (sdl.clear_audio_stream) sdl.clear_audio_stream(slot->audio_stream);
                            if (sdl.destroy_audio_stream) sdl.destroy_audio_stream(slot->audio_stream);
                            slot->audio_stream = NULL;
                            rh_ds_release_audio_dev(slot->audio_device);
                            slot->audio_device = 0;
                            slot->audio_attempts = RH_DS_AUDIO_MAX_ATTEMPTS;
                            slot->next_audio_retry_us = now_us + 2000000LL;
                            lost = 1;
                            lost_pad = slot->pad;
                            lost_joy = slot->joy;
                            lost_speaker = slot->speaker_on;
                            slot->speaker_on = 0;
                            if (lost_speaker) {
                                AcquireSRWLockExclusive(&slot->dsp_lock);
                                if (slot->dsp) rh_ds_apply_speaker_locked(slot->dsp, 0);
                                ReleaseSRWLockExclusive(&slot->dsp_lock);
                            }
                        }
                        ReleaseSRWLockExclusive(&slot->lock);

                        if (lost_speaker && lost_joy && rh.hd_speaker_block && sdl.send_effect) {
                            uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
                            if (rh.hd_speaker_block(0, blk) == RENHDRUM_OK) {
                                sdl.send_effect(lost_joy, blk, RENHDRUM_DS5_EFFECTS_SIZE);
                            }
                        }
                        if (lost) {
                            if (lost_pad) rh_pads_set_claimed(lost_pad, 0);
                            hos_log("renhdrum: dualsense speaker went away, standard rumble until it returns");
                        }
                    }
                }
            }
            if (need_bt_restart) {
                rh_ds_restart_bt(i);
            }
            if (has_tri) {
                rh_dir_eval(&dir, now_us);
                for (int s = 0; s < 2; s++)
                    rh_ds_trigger_step(slot, now_us, s,
                                       dir.ds_on && dir.use[s], dir.ds_on && dir.ticked[s], dir.out[s], dir.ds_on);
            }
        }

        /* 5. Flydigi Apex 5 force triggers */
        if (rh_fly_has_triggers()) {
            rh_dir_eval(&dir, now_us);
            for (int s = 0; s < 2; s++)
                rh_ds_trigger_step(&rh_fly_slot, now_us, s,
                                   dir.fly_on && dir.use[s], dir.fly_on && dir.ticked[s], dir.out[s], dir.fly_on);
            rh_fly_flush(now_us);
        }

        /* Stop Test rumble pulse crisply once its duration elapses. */
        {
            const LONG64 until_us = InterlockedCompareExchange64(&rh_test_until_us, 0, 0);
            if (until_us > 0 && now_us >= until_us) {
                if (InterlockedCompareExchange64(&rh_test_until_us, 0, until_us) == until_us) {
                    rh_vibration(0, 0.0f, 160.0f, 0.0f, 320.0f);
                    rh_vibration(1, 0.0f, 160.0f, 0.0f, 320.0f);
                }
            }
        }

        AcquireSRWLockExclusive(&rh_worker_sync_lock);
        rh_worker_epoch++;
        ReleaseSRWLockExclusive(&rh_worker_sync_lock);
        WakeAllConditionVariable(&rh_worker_sync_cv);

        Sleep(1);
    }
    InterlockedExchange(&rh_worker_tid, 0);
    return 0;
}

static void rh_ensure_worker(void) {
    if (InterlockedCompareExchange(&rh_run, 1, 0) == 0) {
        rh_thread = CreateThread(NULL, 0, rh_worker, NULL, 0, NULL);
        if (!rh_thread) {
            InterlockedExchange(&rh_run, 0);
            hos_log("renhdrum: off (cannot create worker thread)");
        }
    }
}

static int rh_detach_engines(void *pad, int untrack) {
    if (untrack) {
        rh_pads_untrack(pad);
    } else {
        rh_pads_clear_claimed();
    }

    /* Pro Controller detach */
    AcquireSRWLockExclusive(&rh_lock);
    if (rh_active_pad && (!pad || rh_active_pad == pad)) {
        void *joy = rh_joy;
        void *target = joy ? joy : rh_active_pad;
        RenHdcEngine *e = rh_engine;
        rh_engine = NULL;
        rh_active_pad = NULL;
        rh_joy = NULL;
        rh_is_bt = 0;
        rh_usb_no_queue = 0;
        memset(rh_last_pkt, 0, sizeof(rh_last_pkt));
        rh_has_last_pkt = 0;
        rh_last_send_us = 0;
        ReleaseSRWLockExclusive(&rh_lock);

        rh_wait_worker_idle(RH_DETACH_WORKER_WAIT_MS);
        rh_clear_pro_transport(joy);
        static const uint8_t stop_pkt[10] = {0x10, 0, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40};
        if (target && sdl.send_effect) sdl.send_effect(target, stop_pkt, sizeof(stop_pkt));
        if (e && rh.destroy) rh.destroy(e);
    } else {
        ReleaseSRWLockExclusive(&rh_lock);
    }

    /* DualSense slots detach */
    for (int i = 0; i < RH_MAX_PADS; i++) {
        void *slot_pad = NULL;
        AcquireSRWLockShared(&rh_ds_slots[i].lock);
        if (rh_ds_slots[i].active) slot_pad = rh_ds_slots[i].pad;
        ReleaseSRWLockShared(&rh_ds_slots[i].lock);
        if (slot_pad && (!pad || slot_pad == pad)) {
            rh_ds_detach_slot(i, untrack);
        }
    }

    /* Switch 2 Pro Controller, Joy-Con 2 and Steam Deck detach */
    rh_pro2_detach(pad);
    rh_jc2_detach(pad);
    rh_deck_detach(pad);

    /* Xbox detach */
    rh_xb_detach(pad);

    /* Steam grips detach */
    rh_sv_stop(pad);

    /* Stop worker if no pad it serves is active */
    AcquireSRWLockShared(&rh_lock);
    int pro_active = (rh_engine != NULL);
    ReleaseSRWLockShared(&rh_lock);

    AcquireSRWLockShared(&rh_pro2_lock);
    int pro2_active = (rh_pro2 != NULL);
    ReleaseSRWLockShared(&rh_pro2_lock);

    int ds_active = 0;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        AcquireSRWLockShared(&rh_ds_slots[i].lock);
        if (rh_ds_slots[i].active) ds_active = 1;
        ReleaseSRWLockShared(&rh_ds_slots[i].lock);
    }

    AcquireSRWLockShared(&rh_xb_lock);
    int xb_active = (rh_xb != NULL);
    ReleaseSRWLockShared(&rh_xb_lock);

    AcquireSRWLockShared(&rh_sv_lock);
    int sv_active = (rh_sv_dsp != NULL);
    ReleaseSRWLockShared(&rh_sv_lock);

    if (!pro_active && !pro2_active && !ds_active && !xb_active && !sv_active &&
        !rh_jc2_active(NULL) && !rh_deck_active()) {
        HANDLE t = rh_thread;
        rh_thread = NULL;
        InterlockedExchange(&rh_run, 0);
        if (t) {
            if (InterlockedCompareExchange(&rh_worker_tid, 0, 0) != (LONG)GetCurrentThreadId()) {
                WaitForSingleObject(t, 2000);
            }
            CloseHandle(t);
        }
    }
    return 1;
}

static void rh_apply_settings_live(void) {
    RhUserOpts u = rh_read_opts();

    /* 1. Pro Controller live reconfigure */
    void *pro_joy = NULL;
    int pro_bt = 0;
    int pro_have = 0;
    AcquireSRWLockShared(&rh_lock);
    if (rh_engine && rh.apply) {
        pro_joy = rh_joy;
        pro_bt = rh_is_bt;
        pro_have = 1;
    }
    ReleaseSRWLockShared(&rh_lock);
    if (pro_have) {
        RenHdcSettings s;
        if (rh_resolve_pro_settings(&s, pro_bt)) {
            rh_apply_pro_transport(pro_joy, &s, pro_bt);
            AcquireSRWLockExclusive(&rh_lock);
            if (rh_engine && rh.apply) {
                rh.apply(rh_engine, &s);
                rh_usb_no_queue = (!rh_is_bt && s.usb_no_queue) ? 1 : 0;
            }
            ReleaseSRWLockExclusive(&rh_lock);
        }
    }

    /* 2. DualSense slots live reconfigure */
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->lock);
        int active = slot->active;
        int vol = slot->dsp_vol;
        int crisp = slot->dsp_crisp;
        int is_bt = slot->is_bt;
        ReleaseSRWLockShared(&slot->lock);
        if (!active) continue;

        if (!u.dualsense_haptics) {
            rh_ds_detach_slot(i, 0);
            continue;
        }

        /* Bluetooth follows the core default dualsense_bt_crisp_notes=false. */
        int want = is_bt ? 0 : u.dualsense_crisp_notes;
        if ((vol != u.dualsense_volume || crisp != want) && rh.ds_create && rh.ds_destroy) {
            RenHdcDualSenseDsp *new_dsp = rh.ds_create(u.dualsense_volume, want != 0);
            if (new_dsp) {
                RenHdcDualSenseDsp *old_dsp = new_dsp;
                rh_ds_sync_game_audio_dsp(new_dsp);
                int replaced_dsp = 0;
                AcquireSRWLockExclusive(&slot->lock);
                if (slot->active && slot->dsp) {
                    rh_ds_apply_speaker_locked(new_dsp, (slot->speaker_on || (slot->is_bt && slot->bt_report36)));
                    AcquireSRWLockExclusive(&slot->dsp_lock);
                    old_dsp = slot->dsp;
                    slot->dsp = new_dsp;
                    ReleaseSRWLockExclusive(&slot->dsp_lock);
                    slot->dsp_vol = u.dualsense_volume;
                    slot->dsp_crisp = want;
                    replaced_dsp = 1;
                }
                ReleaseSRWLockExclusive(&slot->lock);
                if (old_dsp) rh.ds_destroy(old_dsp);
                if (replaced_dsp) rh_touch_reset();
            }
        }
        rh_ds_sync_hd_haptics_slot(i);
        rh_ds_sync_game_audio_slot(i);
    }

    /* 3. Xbox / DualShock 4 / Flydigi Apex 5 live reconfigure */
    AcquireSRWLockShared(&rh_xb_lock);
    const int xb_has = rh_xb != NULL;
    const int xb_kind = rh_xb_kind;
    ReleaseSRWLockShared(&rh_xb_lock);
    const int xb_want = !xb_has ? 0 : (xb_kind == 3) ? 1 : (xb_kind == 2) ? u.ds4_enabled : u.xbox_enabled;
    if (xb_has && !xb_want) {
        if (rh_xb_detach(NULL)) {
            /* Clear claim bit only on the detached pad if other pads exist */
            void *pads[RH_MAX_PADS];
            int n = 0;
            AcquireSRWLockShared(&rh_pads_lock);
            for (int i = 0; i < RH_MAX_PADS; i++) {
                if (rh_conn_pads[i] && rh_slot_claimed[i]) pads[n++] = rh_conn_pads[i];
            }
            ReleaseSRWLockShared(&rh_pads_lock);
            for (int i = 0; i < n; i++) {
                if (!rh_is_active(pads[i])) rh_pads_set_claimed(pads[i], 0);
            }
        }
    } else if (xb_has) {
        AcquireSRWLockExclusive(&rh_xb_lock);
        if (rh_xb) {
            const int react_on = u.xbox_trigger_rumble && u.xbox_reactive_triggers;
            rh_xb_strength = rh_xb_kind == 3 ? 100 : rh_xb_kind == 2 ? u.ds4_strength : u.xbox_strength;
            rh_xb_direct_mode = u.xbox_direct && rh_xb_kind == 0;
            rh_xb_trigger_rumble = u.xbox_trigger_rumble;
            rh_xb_reactive_triggers = react_on;
            if (rh_xb_direct_mode && !rh_xb_direct && rh.xb_direct_create) {
                rh_xb_direct = rh.xb_direct_create();
            }
            if (rh_xb_kind == 0 && rh.xb_set_trigger_rumble) {
                rh.xb_set_trigger_rumble(rh_xb, u.xbox_trigger_rumble != 0);
            }
            if (rh.tri_set_xbox_enabled) {
                if (rh_xb_tri[0]) rh.tri_set_xbox_enabled(rh_xb_tri[0], react_on != 0);
                if (rh_xb_tri[1]) rh.tri_set_xbox_enabled(rh_xb_tri[1], react_on != 0);
            }
        }
        ReleaseSRWLockExclusive(&rh_xb_lock);
    }

    rh_fly_sync();

    /* 4. Steam live reconfigure */
    int recreate_sv = 0;
    AcquireSRWLockShared(&rh_sv_lock);
    if (rh_sv_dsp && (rh_sv_vol != u.dualsense_volume || rh_sv_crisp != u.dualsense_crisp_notes)) {
        recreate_sv = 1;
    }
    ReleaseSRWLockShared(&rh_sv_lock);
    if (recreate_sv && (rh.sv_create_ex || rh.sv_create) && rh.ds_destroy) {
        RenHdcDualSenseDsp *new_sv = rh.sv_create_ex
            ? rh.sv_create_ex(u.dualsense_volume, u.dualsense_crisp_notes != 0, true)
            : rh.sv_create(u.dualsense_volume, u.dualsense_crisp_notes != 0);
        if (new_sv) {
            RenHdcDualSenseDsp *old_sv = NULL;
            AcquireSRWLockExclusive(&rh_sv_lock);
            if (rh_sv_dsp) {
                old_sv = rh_sv_dsp;
                rh_sv_dsp = new_sv;
                rh_sv_vol = u.dualsense_volume;
                rh_sv_crisp = u.dualsense_crisp_notes;
            } else {
                old_sv = new_sv;
            }
            ReleaseSRWLockExclusive(&rh_sv_lock);
            rh.ds_destroy(old_sv);
        }
    }

    /* 5. Re-attach any tracked unclaimed pads whose family switch was turned back on */
    if (u.enable_hd_rumble && InterlockedCompareExchange(&rh_enabled, 1, 1) == 1) {
        void *pads[RH_MAX_PADS];
        int n = 0;
        AcquireSRWLockShared(&rh_pads_lock);
        for (int i = 0; i < RH_MAX_PADS; i++) {
            if (rh_conn_pads[i] && !rh_slot_claimed[i] && !rh_slot_stand_in[i]) {
                pads[n++] = rh_conn_pads[i];
            }
        }
        ReleaseSRWLockShared(&rh_pads_lock);
        for (int i = 0; i < n; i++) {
            if (!rh_is_active(pads[i])) rh_attach(pads[i]);
        }
    }
}

/* ---- Public API ---- */
void rh_set_switch_gen(int gen) {
    LONG g = (gen == 1) ? 1 : 2;
    InterlockedExchange(&rh_switch_gen, g);
    if (rh.set_nx2_mode) {
        rh.set_nx2_mode(g == 1 ? 0 : 2);
    }
}

static void rh_save_rules_locked(char **dst, const char *rules) {
    if (!dst || !rules) return;
    size_t len = strlen(rules) + 1;
    char *copy = (char *)malloc(len);
    if (!copy) return;
    memcpy(copy, rules, len);
    free(*dst);
    *dst = copy;
}

static void rh_ensure_director_and_sound_table(void) {
    int want_dir = rh_has_trigger_director_api() && InterlockedCompareExchange(&rh_director_ready, 0, 0) == 0;
    int want_snd = rh_has_sound_table_api() && InterlockedCompareExchange(&rh_snd_tbl_ready, 0, 0) == 0;
    if (!want_dir && !want_snd) return;

    int dir_created = 0;
    int snd_created = 0;
    AcquireSRWLockExclusive(&rh_store_lock);
    if (rh_has_trigger_director_api() && !rh_dir) {
        rh_dir = rh.dir_create();
        dir_created = (rh_dir != NULL);
        if (rh_dir) {
            if (rh.dir_owner_set) {
                for (int s = 0; s < 2; s++) {
                    if (InterlockedCompareExchange(&rh_trig_external[s], 0, 0)) {
                        rh.dir_owner_set(rh_dir, (uint8_t)s, RENHDRUM_TRIGGER_OWNER_EXTERNAL);
                    }
                }
            }
            if (rh_saved_item_rules && rh.dir_set_item_rules) {
                rh.dir_set_item_rules(rh_dir, rh_saved_item_rules);
            }
        }
    }
    if (rh_has_sound_table_api() && !rh_snd_tbl) {
        rh_snd_tbl = rh.snd_create();
        snd_created = (rh_snd_tbl != NULL);
        if (rh_snd_tbl && rh_saved_snd_rules && rh.snd_set_rules) {
            rh.snd_set_rules(rh_snd_tbl, rh_saved_snd_rules);
        }
    }
    ReleaseSRWLockExclusive(&rh_store_lock);

    if (dir_created) {
        InterlockedExchange(&rh_director_ready, 1);
        hos_log("renhdrum: trigger director on");
    }
    if (snd_created) {
        InterlockedExchange(&rh_snd_tbl_ready, 1);
    }
}

int rh_load(void) {
    AcquireSRWLockExclusive(&rh_init_lock);
    if (rh.tried) {
        int ok = (rh.create != NULL);
        if (ok) rh_ensure_director_and_sound_table();
        ReleaseSRWLockExclusive(&rh_init_lock);
        return ok;
    }
    rh.tried = 1;
    rh_load_err[0] = '\0';

    if (rh_env_disabled()) {
        hos_log("renhdrum: off (env)");
        InterlockedExchange(&rh_load_tried_fast, 1);
        ReleaseSRWLockExclusive(&rh_init_lock);
        return 0;
    }

    rh_path_char exe_path[MAX_PATH];
#ifdef _WIN32
    DWORD exe_len = GetModuleFileNameW(NULL, exe_path, MAX_PATH);
#else
    ssize_t link_len = readlink("/proc/self/exe", exe_path, MAX_PATH);
    DWORD exe_len = link_len > 0 ? (DWORD)link_len : 0;
#endif
    if (exe_len == 0 || exe_len >= MAX_PATH) {
        hos_log("renhdrum: off (cannot resolve exe path)");
        snprintf(rh_load_err, sizeof(rh_load_err), "Cannot locate " RH_LIB_NAME ": normal rumble");
        InterlockedExchange(&rh_load_tried_fast, 1);
        ReleaseSRWLockExclusive(&rh_init_lock);
        return 0;
    }
    const rh_path_char *slash = NULL;
    for (DWORD i = 0; i < exe_len; i++) {
        if (exe_path[i] == RH_PATH('\\') || exe_path[i] == RH_PATH('/')) slash = &exe_path[i];
    }
    if (!slash) {
        hos_log("renhdrum: off (cannot resolve exe directory)");
        snprintf(rh_load_err, sizeof(rh_load_err), "Cannot locate " RH_LIB_NAME ": normal rumble");
        InterlockedExchange(&rh_load_tried_fast, 1);
        ReleaseSRWLockExclusive(&rh_init_lock);
        return 0;
    }
    size_t dir_len = (size_t)(slash - exe_path) + 1;
    if (dir_len + sizeof(RH_LIB_NAME) + 3 > MAX_PATH) {
        hos_log("renhdrum: off (dll path too long)");
        snprintf(rh_load_err, sizeof(rh_load_err), RH_LIB_NAME " path too long: normal rumble");
        InterlockedExchange(&rh_load_tried_fast, 1);
        ReleaseSRWLockExclusive(&rh_init_lock);
        return 0;
    }
    memcpy(rh_exe_dir, exe_path, dir_len * sizeof(rh_path_char));
    rh_exe_dir[dir_len] = RH_PATH('\0');
    rh_has_exe_dir = 1;

    rh_path_char dll_path[MAX_PATH];
    rh_build_exe_sibling_path(RH_PATH(RH_LIB_NAME), dll_path, MAX_PATH);

#ifdef _WIN32
#ifndef LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR
#define LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR 0x00000100
#endif
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif
    rh.dll = LoadLibraryExW(dll_path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
#else
    rh.dll = dlopen(dll_path, RTLD_NOW | RTLD_LOCAL);
#endif
    if (!rh.dll) {
        hos_log("renhdrum: off (" RH_LIB_NAME " not found beside exe)");
        snprintf(rh_load_err, sizeof(rh_load_err), RH_LIB_NAME " not found beside exe: normal rumble");
        InterlockedExchange(&rh_load_tried_fast, 1);
        ReleaseSRWLockExclusive(&rh_init_lock);
        return 0;
    }

    const char *why = NULL;
#define RH_REQ(field, name) do { rh_load_proc(&rh.field, rh.dll, name); if (!rh.field && !why) why = name; } while (0)
    RH_REQ(version, "renhdrum_version");
    RH_REQ(create, "renhdrum_engine_create");
    RH_REQ(destroy, "renhdrum_engine_destroy");
    RH_REQ(defaults, "renhdrum_settings_default");
    RH_REQ(apply, "renhdrum_engine_apply_settings");
    RH_REQ(push, "renhdrum_engine_push_half_sample");
    RH_REQ(tick, "renhdrum_engine_tick");
    RH_REQ(set_nx2_mode, "renhdrum_set_nx2_mode");
#undef RH_REQ

    if (why) {
        hos_log("renhdrum: off (%s missing)", why);
        snprintf(rh_load_err, sizeof(rh_load_err), RH_LIB_NAME " missing %s: normal rumble", why);
        FreeLibrary(rh.dll);
        memset(&rh, 0, sizeof(rh));
        rh.tried = 1;
        InterlockedExchange(&rh_load_tried_fast, 1);
        ReleaseSRWLockExclusive(&rh_init_lock);
        return 0;
    }

    uint32_t ver = rh.version();
    if (!RENHDRUM_ABI_COMPATIBLE(ver)) {
        hos_log("renhdrum: off (incompatible " RH_LIB_NAME " version 0x%06x, expected >= 0x%06x)",
                (unsigned)ver, (unsigned)RENHDRUM_VERSION);
        snprintf(rh_load_err, sizeof(rh_load_err),
                 "Incompatible " RH_LIB_NAME " (0x%06x, need >= 0x%06x): normal rumble",
                 (unsigned)ver, (unsigned)RENHDRUM_VERSION);
        FreeLibrary(rh.dll);
        memset(&rh, 0, sizeof(rh));
        rh.tried = 1;
        InterlockedExchange(&rh_load_tried_fast, 1);
        ReleaseSRWLockExclusive(&rh_init_lock);
        return 0;
    }

    rh_load_proc(&rh.check_abi, rh.dll, "renhdrum_check_abi");
    if (rh.check_abi && RENHDRUM_CHECK_ABI_WITH(rh.check_abi) != RENHDRUM_OK) {
        hos_log("renhdrum: off (" RH_LIB_NAME " struct layout differs from the header this bridge was built with)");
        snprintf(rh_load_err, sizeof(rh_load_err),
                 RH_LIB_NAME " ABI mismatch (struct sizes differ): normal rumble");
        FreeLibrary(rh.dll);
        memset(&rh, 0, sizeof(rh));
        rh.tried = 1;
        InterlockedExchange(&rh_load_tried_fast, 1);
        ReleaseSRWLockExclusive(&rh_init_lock);
        return 0;
    }

    rh.set_nx2_mode(InterlockedCompareExchange(&rh_switch_gen, 0, 0) == 1 ? 0 : 2);

    /* Optional settings / store exports */
    rh_load_proc(&rh.resolve_pure, rh.dll, "renhdrum_settings_resolve_pure");
    rh_load_proc(&rh.resolve, rh.dll, "renhdrum_settings_resolve");
    rh_load_proc(&rh.options, rh.dll, "renhdrum_options");
    rh_load_proc(&rh.store_create, rh.dll, "renhdrum_store_create");
    rh_load_proc(&rh.store_destroy, rh.dll, "renhdrum_store_destroy");
    rh_load_proc(&rh.store_get, rh.dll, "renhdrum_store_get");
    rh_load_proc(&rh.store_set, rh.dll, "renhdrum_store_set");
    rh_load_proc(&rh.store_reset, rh.dll, "renhdrum_store_reset");
    rh_load_proc(&rh.store_is_rec, rh.dll, "renhdrum_store_is_recommended");
    rh_load_proc(&rh.store_to_config, rh.dll, "renhdrum_store_to_config");
    rh_load_proc(&rh.store_shape, rh.dll, "renhdrum_store_shape_amplitude");

    /* Optional DualSense & HD Haptics exports */
    rh_load_proc(&rh.ds_create, rh.dll, "renhdrum_dualsense_dsp_create");
    rh_load_proc(&rh.ds_destroy, rh.dll, "renhdrum_dualsense_dsp_destroy");
    rh_load_proc(&rh.ds_set_half_target, rh.dll, "renhdrum_dualsense_dsp_set_half_target");
    rh_load_proc(&rh.ds_set_speaker, rh.dll, "renhdrum_dualsense_dsp_set_speaker");
    rh_load_proc(&rh.ds_set_game_speaker, rh.dll, "renhdrum_dualsense_dsp_set_game_speaker");
    rh_load_proc(&rh.ds_fill_f32, rh.dll, "renhdrum_dualsense_dsp_fill_f32");
    rh_load_proc(&rh.ds_build_bt_report, rh.dll, "renhdrum_dualsense_dsp_build_bt_report");
    rh_load_proc(&rh.ds_build_bt36_report, rh.dll, "renhdrum_dualsense_dsp_build_bt36_report");
    rh_load_proc(&rh.ds_touch_hit, rh.dll, "renhdrum_dualsense_dsp_touch_hit");
    rh_load_proc(&rh.ds_touch_push, rh.dll, "renhdrum_dualsense_dsp_touch_push");
    rh_load_proc(&rh.ds_touch_reset, rh.dll, "renhdrum_dualsense_dsp_touch_reset");
    rh_load_proc(&rh.tri_create, rh.dll, "renhdrum_tri_trigger_create");
    rh_load_proc(&rh.tri_destroy, rh.dll, "renhdrum_tri_trigger_destroy");
    rh_load_proc(&rh.tri_update, rh.dll, "renhdrum_tri_trigger_update");
    rh_load_proc(&rh.tri_note_action, rh.dll, "renhdrum_tri_trigger_note_action");
    rh_load_proc(&rh.tri_update_xbox, rh.dll, "renhdrum_tri_trigger_update_xbox");
    rh_load_proc(&rh.tri_set_xbox_enabled, rh.dll, "renhdrum_tri_trigger_set_xbox_enabled");
    rh_load_proc(&rh.trigger_scale_force, rh.dll, "renhdrum_trigger_scale_force");
    rh_load_proc(&rh.trigger_scale_xbox, rh.dll, "renhdrum_trigger_scale_xbox");
    rh_load_proc(&rh.tri_set_force_set, rh.dll, "renhdrum_tri_trigger_set_force_set");
    rh_load_proc(&rh.tri_set_sensitivity, rh.dll, "renhdrum_tri_trigger_set_sensitivity");
    rh_load_proc(&rh.preset_create, rh.dll, "renhdrum_trigger_preset_create");
    rh_load_proc(&rh.preset_destroy, rh.dll, "renhdrum_trigger_preset_destroy");
    rh_load_proc(&rh.preset_set, rh.dll, "renhdrum_trigger_preset_set");
    rh_load_proc(&rh.preset_tick, rh.dll, "renhdrum_trigger_preset_tick");
    rh_load_proc(&rh.preset_set_strength, rh.dll, "renhdrum_trigger_preset_set_strength");
    if (rh_has_trigger_preset_api()) {
        InterlockedExchange(&rh_presets_ready, 1);
        hos_log("renhdrum: trigger presets on");
    }
    rh_load_proc(&rh.hd_speaker_block, rh.dll, "renhdrum_hd_haptics_speaker_block");
    rh_load_proc(&rh.hd_trigger_block, rh.dll, "renhdrum_hd_haptics_trigger_block");
    rh_load_proc(&rh.fly_trigger_report, rh.dll, "renhdrum_flydigi_trigger_report");

    /* Optional HD Haptics+ exports (TriggerDirector, Game Audio, SoundTable) */
    rh_load_proc(&rh.dir_create, rh.dll, "renhdrum_trigger_director_create");
    rh_load_proc(&rh.dir_destroy, rh.dll, "renhdrum_trigger_director_destroy");
    rh_load_proc(&rh.dir_intent, rh.dll, "renhdrum_trigger_director_intent");
    rh_load_proc(&rh.dir_item, rh.dll, "renhdrum_trigger_director_item");
    rh_load_proc(&rh.dir_item_by_code, rh.dll, "renhdrum_trigger_director_item_by_code");
    rh_load_proc(&rh.dir_set_item_rules, rh.dll, "renhdrum_trigger_director_set_item_rules");
    rh_load_proc(&rh.dir_pull, rh.dll, "renhdrum_trigger_director_pull");
    rh_load_proc(&rh.dir_racing, rh.dll, "renhdrum_trigger_director_racing");
    rh_load_proc(&rh.dir_racing_charge, rh.dll, "renhdrum_trigger_director_racing_charge");
    rh_load_proc(&rh.dir_racing_impact, rh.dll, "renhdrum_trigger_director_racing_impact");
    rh_load_proc(&rh.dir_ammo, rh.dll, "renhdrum_trigger_director_ammo");
    rh_load_proc(&rh.dir_game_rumble, rh.dll, "renhdrum_trigger_director_game_rumble");
    rh_load_proc(&rh.dir_tick, rh.dll, "renhdrum_trigger_director_tick");
    rh_load_proc(&rh.dir_tick_xbox, rh.dll, "renhdrum_trigger_director_tick_xbox");
    rh_load_proc(&rh.dir_set_strength, rh.dll, "renhdrum_trigger_director_set_strength");
    rh_load_proc(&rh.dir_owner_set, rh.dll, "renhdrum_trigger_owner_set");

    rh_load_proc(&rh.game_audio_sync_store, rh.dll, "renhdrum_game_audio_sync_store");
    rh_load_proc(&rh.game_audio_route, rh.dll, "renhdrum_game_audio_route");
    rh_load_proc(&rh.game_audio_push, rh.dll, "renhdrum_game_audio_push");
    rh_load_proc(&rh.game_audio_headphones, rh.dll, "renhdrum_game_audio_headphones");
    rh_load_proc(&rh.ds_play_material, rh.dll, "renhdrum_dualsense_dsp_play_material");

    rh_load_proc(&rh.snd_create, rh.dll, "renhdrum_sound_table_create");
    rh_load_proc(&rh.snd_destroy, rh.dll, "renhdrum_sound_table_destroy");
    rh_load_proc(&rh.snd_add_bars, rh.dll, "renhdrum_sound_table_add_bars");
    rh_load_proc(&rh.snd_set_rules, rh.dll, "renhdrum_sound_table_set_rules");
    rh_load_proc(&rh.snd_classify_wave, rh.dll, "renhdrum_sound_table_classify_wave");
    rh_load_proc(&rh.snd_name_of, rh.dll, "renhdrum_sound_table_name_of");

    /* Optional Xbox One S & Direct exports */
    rh_load_proc(&rh.xb_create, rh.dll, "renhdrum_xbox_rumble_create");
    rh_load_proc(&rh.xb_create_motors, rh.dll, "renhdrum_xbox_rumble_create_motors");
    rh_load_proc(&rh.xb_destroy, rh.dll, "renhdrum_xbox_rumble_destroy");
    rh_load_proc(&rh.xb_push, rh.dll, "renhdrum_xbox_rumble_push_half_sample");
    rh_load_proc(&rh.xb_tick, rh.dll, "renhdrum_xbox_rumble_tick");
    rh_load_proc(&rh.xb_resend, rh.dll, "renhdrum_xbox_rumble_resend");
    rh_load_proc(&rh.xb_set_trigger_rumble, rh.dll, "renhdrum_xbox_rumble_set_trigger_rumble");
    rh_load_proc(&rh.xb_direct_create, rh.dll, "renhdrum_xbox_direct_create");
    rh_load_proc(&rh.xb_direct_destroy, rh.dll, "renhdrum_xbox_direct_destroy");
    rh_load_proc(&rh.xb_direct_push, rh.dll, "renhdrum_xbox_direct_push");
    rh_load_proc(&rh.xb_direct_tick, rh.dll, "renhdrum_xbox_direct_tick");

    /* Optional Steam Controller 2026 exports */
    rh_load_proc(&rh.sv_create, rh.dll, "renhdrum_valve_grip_dsp_create");
    rh_load_proc(&rh.sv_create_ex, rh.dll, "renhdrum_valve_grip_dsp_create_ex");
    rh_load_proc(&rh.sv_build, rh.dll, "renhdrum_valve_grip_build_report");
    rh_load_proc(&rh.sv_mode_tick, rh.dll, "renhdrum_valve_grip_mode_tick");
    rh_load_proc(&rh.sv_mode_off, rh.dll, "renhdrum_valve_grip_mode_off");

    /* Optional Switch 2 Pro Controller exports */
    rh_load_proc(&rh.pro2_create, rh.dll, "renhdrum_pro2_create");
    rh_load_proc(&rh.pro2_destroy, rh.dll, "renhdrum_pro2_destroy");
    rh_load_proc(&rh.pro2_push, rh.dll, "renhdrum_pro2_push_half_sample");
    rh_load_proc(&rh.pro2_build, rh.dll, "renhdrum_pro2_build_report");
    rh_load_proc(&rh.pro2_silent, rh.dll, "renhdrum_pro2_silent_report");
    rh_load_proc(&rh.jc2_create, rh.dll, "renhdrum_joycon2_create");
    rh_load_proc(&rh.jc2_destroy, rh.dll, "renhdrum_joycon2_destroy");
    rh_load_proc(&rh.jc2_push, rh.dll, "renhdrum_joycon2_push_half_sample");
    rh_load_proc(&rh.jc2_solo, rh.dll, "renhdrum_joycon2_set_solo");
    rh_load_proc(&rh.jc2_build, rh.dll, "renhdrum_joycon2_build_report");
    rh_load_proc(&rh.jc2_silent, rh.dll, "renhdrum_joycon2_silent_report");
    rh_load_proc(&rh.tone_create, rh.dll, "renhdrum_valve_tone_create");
    rh_load_proc(&rh.tone_destroy, rh.dll, "renhdrum_valve_tone_destroy");
    rh_load_proc(&rh.tone_push, rh.dll, "renhdrum_valve_tone_push_half_sample");
    rh_load_proc(&rh.tone_build, rh.dll, "renhdrum_valve_tone_build_report");
    rh_load_proc(&rh.tone_stop, rh.dll, "renhdrum_valve_tone_stop_report");

    /* Synthesized effects (optional) */
    rh_load_proc(&rh.fx_create, rh.dll, "renhdrum_fx_create");
    rh_load_proc(&rh.fx_destroy, rh.dll, "renhdrum_fx_destroy");
    rh_load_proc(&rh.fx_play, rh.dll, "renhdrum_fx_play");
    rh_load_proc(&rh.fx_loop, rh.dll, "renhdrum_fx_loop");
    rh_load_proc(&rh.fx_state, rh.dll, "renhdrum_fx_state");
    rh_load_proc(&rh.fx_mix, rh.dll, "renhdrum_fx_mix");
    rh_load_proc(&rh.fx_pulse, rh.dll, "renhdrum_fx_take_trigger_pulse");
    rh_load_proc(&rh.fx_gate, rh.dll, "renhdrum_fx_gate");
    rh.fx_ok = rh.fx_create && rh.fx_destroy && rh.fx_play && rh.fx_loop && rh.fx_state &&
               rh.fx_mix && rh.fx_pulse && rh.fx_gate;

    int ini_enable = 1;
    AcquireSRWLockExclusive(&rh_store_lock);
    if (rh.options) {
        rh_opts = rh.options(&rh_opt_count, &rh_opt_stride);
    }
    if (rh.store_create && !rh_store) {
        rh_store = rh.store_create();
        rh_ini_load_locked();
        ini_enable = rh_store_get_locked("enable_hd_rumble", 1);
        int ts = rh_store_get_locked("trigger_strength", 100);
        if (ts < 0) ts = 0;
        if (ts > 125) ts = 125;
        int sens = rh_store_get_locked("trigger_sensitivity", 1);
        if (sens < 0) sens = 0;
        if (sens > 2) sens = 2;
        InterlockedExchange(&rh_trig_strength_pct, (LONG)ts);
        InterlockedExchange(&rh_fly_trig_strength_pct, (LONG)ts);
        InterlockedExchange(&rh_trig_sens, (LONG)sens);
    }
    ReleaseSRWLockExclusive(&rh_store_lock);

    rh_ensure_director_and_sound_table();

    if (InterlockedCompareExchange(&rh_enabled_host_set, 0, 0) == 0) {
        InterlockedExchange(&rh_enabled, ini_enable ? 1 : 0);
    }

    InterlockedExchange(&rh_load_tried_fast, 1);
    ReleaseSRWLockExclusive(&rh_init_lock);
    rh_game_audio_sync_all();
    return 1;
}

static int rh_is_sdl_34(void) {
    if (!sdl.is_sdl3 || !sdl.get_version) return 0;
    int v = sdl.get_version();
    return v >= 3004000 && v <= 3004999;
}

int rh_sdl_hints(void) {
    init_sdl();
    if (!rh_is_sdl_34() || !sdl.get_hint || !sdl.set_hint) return 0;
    if (sdl.get_hint("SDL_JOYSTICK_RAWINPUT") != NULL) return 0;
    if (!rh_load()) return 0;
    if (!rh_read_opts().xbox_enabled) return 0;
    if (!sdl.set_hint("SDL_JOYSTICK_RAWINPUT", "1")) return 0;
    hos_log("renhdrum: sdl 3.4 detected, set SDL_JOYSTICK_RAWINPUT=1 for xbox trigger rumble");
    return 1;
}

static void rh_deck_attach(void *pad, int direct_only) {
    if (direct_only && !rh_deck_has_hid()) return;
    if (!direct_only && !sdl.send_effect && !rh_deck_has_hid()) return;
    if (!rh_load() || !rh.tone_create || !rh.tone_destroy ||
        !rh.tone_push || !rh.tone_build || !rh.tone_stop || rh_deck_active()) return;
    RenHdcValveTone *t = rh.tone_create(RENHDRUM_VALVE_TONE_DECK);
    if (!t) return;
    void *joy = sdl.get_joy ? sdl.get_joy(pad) : pad;
    int hid_ok = rh_deck_hid_is_allowed(joy, direct_only);
    AcquireSRWLockExclusive(&rh_deck_lock);
    if (rh_deck) {
        ReleaseSRWLockExclusive(&rh_deck_lock);
        rh.tone_destroy(t);
        return;
    }
    rh_deck = t;
    rh_deck_pad = pad;
    rh_deck_joy = joy;
    rh_deck_direct_only = direct_only ? 1 : 0;
    rh_deck_hid_allowed = hid_ok ? 1 : 0;
    rh_deck_probed = 0;
    rh_deck_owns = 0;
    rh_deck_fails = 0;
    InterlockedIncrement(&rh_deck_gen);
    ReleaseSRWLockExclusive(&rh_deck_lock);
    rh_ensure_worker();
}

void rh_attach(void *pad) {
    if (!pad) return;
    init_sdl();
    uint16_t vid = sdl.get_vid ? sdl.get_vid(pad) : 0;
    uint16_t pid = sdl.get_pid ? sdl.get_pid(pad) : 0;
    void *early_joy = sdl.get_joy ? sdl.get_joy(pad) : pad;
    int is_virtual = 0;
    if (sdl.is_sdl3 && sdl.is_joy_virtual && sdl.get_joy_id && early_joy) {
        uint32_t jid = sdl.get_joy_id(early_joy);
        if (jid != 0) is_virtual = sdl.is_joy_virtual(jid) ? 1 : 0;
    }
    /* Ignore SDL virtual joysticks except Switch 2 pads the host connects itself (Pro 057E:2069, Joy-Con 2). */
    if (is_virtual && !(vid == 0x057E && (pid == 0x2069 || pid == 0x2066 || pid == 0x2067))) {
        return;
    }
    rh_pads_track(pad);
    if (rh_env_disabled()) return;
    if (InterlockedCompareExchange(&rh_enabled, 1, 1) == 0) return;
    if (!sdl.get_vid || !sdl.get_pid) return;

    /* Steam Input stand-in pad: never claimed; stops direct HID grips so Steam Input takes over */
    if (sdl.get_steam_handle && sdl.get_steam_handle(pad) != 0) {
        rh_pads_mark_stand_in(pad);
        void *old = rh_sv_stop(NULL);
        if (old) {
            rh_pads_set_claimed(old, 0);
            hos_log("renhdrum: steam stand-in pad opened, Steam controller grips go back to Steam Input");
        }
        if (vid == 0x28DE && (pid == 0x1205 || (pid == 0x11FF && rh_pads_count() == 1))) {
            rh_deck_attach(pad, 1);
        }
        return;
    }

    int bt = 0;
    if (sdl.is_sdl3 && sdl.get_conn) {
        bt = (sdl.get_conn(pad) == 2 /* SDL_JOYSTICK_CONNECTION_WIRELESS */);
    } else if (!sdl.is_sdl3) {
        void *joy = sdl.get_joy ? sdl.get_joy(pad) : pad;
        if (joy && sdl.get_power) {
            int p = sdl.get_power(joy);
            if (p >= 0 && p != 4 /* SDL_JOYSTICK_POWER_WIRED */) bt = 1;
        }
    }

    /* 1. Nintendo Switch Pro Controller (VID 0x057E, PID 0x2009) */
    if (vid == 0x057E && pid == 0x2009) {
        if (!rh_load()) return;

        AcquireSRWLockShared(&rh_lock);
        int pro_busy = (rh_engine != NULL);
        ReleaseSRWLockShared(&rh_lock);
        if (pro_busy) return;

        RenHdcEngine *e = rh.create(bt != 0, true);
        if (!e) {
            hos_log("renhdrum: off (engine create failed)");
            return;
        }
        RenHdcSettings s;
        if (!rh_resolve_pro_settings(&s, bt)) {
            rh.destroy(e);
            hos_log("renhdrum: off (defaults failed)");
            return;
        }
        void *joy = sdl.get_joy ? sdl.get_joy(pad) : pad;
        static const uint8_t stop_pkt[10] = {0x10, 0, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40};
        if (joy && sdl.send_effect) sdl.send_effect(joy, stop_pkt, sizeof(stop_pkt));
        rh_apply_pro_transport(joy, &s, bt);
        rh.apply(e, &s);

        AcquireSRWLockExclusive(&rh_lock);
        if (rh_engine) {
            ReleaseSRWLockExclusive(&rh_lock);
            rh_clear_pro_transport(joy);
            rh.destroy(e);
            return;
        }
        rh_engine = e;
        rh_active_pad = pad;
        rh_joy = joy;
        rh_is_bt = bt ? 1 : 0;
        rh_usb_no_queue = (!bt && s.usb_no_queue) ? 1 : 0;
        memset(rh_last_pkt, 0, sizeof(rh_last_pkt));
        rh_has_last_pkt = 0;
        rh_last_send_us = 0;
        rh_at[0] = rh_at[1] = 0;
        rh_muted[0] = rh_muted[1] = 0;
        ReleaseSRWLockExclusive(&rh_lock);

        rh_pads_set_claimed(pad, 1);
        rh_ensure_worker();
        if (bt) {
            if (s.bt_fast) hos_log("renhdrum: on (bluetooth detailed 5ms)");
            else if (s.bt_after_input) hos_log("renhdrum: on (bluetooth compatible, after-input)");
            else hos_log("renhdrum: on (bluetooth level %d)", s.bluetooth_level);
        } else {
            if (s.usb_no_queue && s.envelope_5ms) hos_log("renhdrum: on (usb no-queue 5ms)");
            else if (s.usb_no_queue) hos_log("renhdrum: on (usb no-queue)");
            else hos_log("renhdrum: on (usb)");
        }
        return;
    }

    /* 1b. Nintendo Switch 2 Pro Controller (VID 0x057E, PID 0x2069, experimental) */
    if (vid == 0x057E && pid == 0x2069) {
        if (!rh_load()) return;
        if (!rh.pro2_create || !rh.pro2_destroy || !rh.pro2_push || !rh.pro2_build || !rh.pro2_silent) {
            hos_log("renhdrum: Switch 2 Pro Controller functions missing in " RH_LIB_NAME ", using normal rumble");
            return;
        }
        if (!sdl.send_effect) {
            hos_log("renhdrum: Switch 2 Pro Controller: SDL_SendJoystickEffect missing, using normal rumble");
            return;
        }

        AcquireSRWLockShared(&rh_pro2_lock);
        int pro2_busy = (rh_pro2 != NULL);
        ReleaseSRWLockShared(&rh_pro2_lock);
        if (pro2_busy) return;

        RenHdcPro2 *h = rh.pro2_create(0);
        if (!h) {
            hos_log("renhdrum: off (switch2 pro2 create failed)");
            return;
        }
        void *joy = sdl.get_joy ? sdl.get_joy(pad) : pad;
        uint8_t probe[RENHDRUM_PRO2_REPORT_SIZE];
        if (!joy || rh.pro2_silent(h, probe) != RENHDRUM_OK ||
            !sdl_ok(sdl.send_effect(joy, probe, RENHDRUM_PRO2_REPORT_SIZE))) {
            rh.pro2_destroy(h);
            hos_log("renhdrum: Switch 2 Pro Controller refused raw HD Rumble 2 report, using normal rumble");
            return;
        }

        AcquireSRWLockExclusive(&rh_pro2_lock);
        if (rh_pro2) {
            ReleaseSRWLockExclusive(&rh_pro2_lock);
            rh.pro2_destroy(h);
            return;
        }
        rh_pro2 = h;
        rh_pro2_pad = pad;
        rh_pro2_joy = joy;
        rh_pro2_at[0] = rh_pro2_at[1] = 0;
        rh_pro2_muted[0] = rh_pro2_muted[1] = 0;
        rh_pro2_fails = 0;
        ReleaseSRWLockExclusive(&rh_pro2_lock);

        rh_pads_set_claimed(pad, 1);
        rh_ensure_worker();
        hos_log("renhdrum: Switch 2 Pro Controller (USB, experimental)");
        return;
    }

    /* 1c. Joy-Con 2 half (2066 right, 2067 left, experimental): Bluetooth packet through the host's link */
    if (vid == 0x057E && (pid == 0x2066 || pid == 0x2067)) {
        const int right = pid == 0x2066;
        if (!rh_load()) return;
        if (!sdl.send_effect || !rh.jc2_create || !rh.jc2_destroy || !rh.jc2_push || !rh.jc2_solo ||
            !rh.jc2_build || !rh.jc2_silent) {
            hos_log("renhdrum: Joy-Con 2: functions missing, using normal rumble");
            return;
        }
        if (rh_jc2_active(pad)) return;
        RhJc2 j;
        memset(&j, 0, sizeof(j));
        j.h = rh.jc2_create(right != 0, 0);
        if (!j.h) return;
        j.pad = pad;
        j.joy = sdl.get_joy ? sdl.get_joy(pad) : pad;
        uint8_t probe[RENHDRUM_JOYCON2_REPORT_SIZE];
        if (!j.joy || rh.jc2_silent(j.h, probe) != RENHDRUM_OK || !sdl_ok(sdl.send_effect(j.joy, probe, sizeof(probe)))) {
            rh.jc2_destroy(j.h);
            hos_log("renhdrum: Joy-Con 2 refused the raw packet, using normal rumble");
            return;
        }
        AcquireSRWLockExclusive(&rh_jc2_lock);
        const int busy = rh_jc2[right].h != NULL;
        if (!busy) rh_jc2[right] = j;
        ReleaseSRWLockExclusive(&rh_jc2_lock);
        if (busy) {
            rh.jc2_destroy(j.h);
            return;
        }
        rh_pads_set_claimed(pad, 1);
        rh_ensure_worker();
        hos_log("renhdrum: on (Joy-Con 2 %s, experimental)", right ? "right" : "left");
        return;
    }

    /* 1d. Steam Deck (experimental): trackpad tones, claimed only while they replace SDL's normal rumble */
    if (vid == 0x28DE && pid == 0x11FF) {
        if (!rh_stand_in_tracked() && rh_pads_count() == 1) {
            rh_deck_attach(pad, 1);
        }
        return;
    }
    if (vid == 0x28DE && pid == 0x1205) {
        if (!rh_stand_in_tracked()) {
            rh_deck_attach(pad, 0);
        }
        return;
    }

    /* 2. Sony DualSense / DualSense Edge (VID 0x054C, PID 0x0CE6 or 0x0DF2) */
    if (vid == 0x054C && (pid == 0x0CE6 || pid == 0x0DF2)) {
        if (!rh_load()) return;
        RhUserOpts u = rh_read_opts();
        if (!u.dualsense_haptics) return;
        if (!rh.ds_create || !rh.ds_fill_f32) {
            hos_log("renhdrum: off (dualsense dsp functions missing in " RH_LIB_NAME ")");
            return;
        }

        int free_slot = -1;
        for (int i = 0; i < RH_MAX_PADS; i++) {
            AcquireSRWLockShared(&rh_ds_slots[i].lock);
            if (rh_ds_slots[i].active && rh_ds_slots[i].pad == pad) {
                ReleaseSRWLockShared(&rh_ds_slots[i].lock);
                return;
            }
            if (!rh_ds_slots[i].active && free_slot < 0) free_slot = i;
            ReleaseSRWLockShared(&rh_ds_slots[i].lock);
        }
        if (free_slot < 0) return;

        RhDsSlot *slot = &rh_ds_slots[free_slot];
        void *joy = sdl.get_joy ? sdl.get_joy(pad) : pad;

        if (bt) {
            if (!rh.ds_build_bt_report && !rh.ds_build_bt36_report) {
                hos_log("renhdrum: off (dualsense bt report function missing in " RH_LIB_NAME ")");
                return;
            }
            const char *path = rh_pad_hid_path(pad);
            char hid_copy[512];
            hid_copy[0] = '\0';
            if (path && *path) {
                snprintf(hid_copy, sizeof(hid_copy), "%s", path);
            }
            int open_reason = 0;
            void *hid_dev = rh_open_bt_hid_strict(hid_copy, free_slot, &open_reason);
            if (!hid_dev) {
                const char *why = open_reason == 1 ? "no HID path"
                                : open_reason == 2 ? "HID path already in use by another slot"
                                                   : "hid_open_path failed";
                hos_log("renhdrum: dualsense bt slot %d: %s (\"%s\"), using standard rumble",
                        free_slot, why, hid_copy);
                return;
            }

            /* Bluetooth follows the core default dualsense_bt_crisp_notes=false. */
            RenHdcDualSenseDsp *dsp = rh.ds_create(u.dualsense_volume, false);
            if (!dsp) {
                if (sdl.hid_close) sdl.hid_close(hid_dev);
                hos_log("renhdrum: off (dualsense dsp create failed)");
                return;
            }
            rh_ds_sync_game_audio_dsp(dsp);

            int64_t now_us = hos_now_ns() / 1000;
            AcquireSRWLockExclusive(&slot->lock);
            if (slot->active) {
                ReleaseSRWLockExclusive(&slot->lock);
                if (sdl.hid_close) sdl.hid_close(hid_dev);
                if (rh.ds_destroy) rh.ds_destroy(dsp);
                return;
            }
            slot->active = 1;
            slot->pad = pad;
            slot->joy = joy;
            slot->vid = vid;
            slot->pid = pid;
            slot->is_bt = 1;
            slot->hid_path[0] = '\0';
            slot->sdl_container_id[0] = '\0';
            memcpy(slot->hid_path, hid_copy, sizeof(slot->hid_path));
            slot->dsp = dsp;
            slot->dsp_vol = u.dualsense_volume;
            slot->dsp_crisp = 0;
            slot->bt_hid = hid_dev;
            slot->bt_unsupported = 0;
            slot->bt_starting = 0;
            slot->bt_next_retry_us = now_us + 10000000LL;
            slot->bt_last_reopen_us = 0;
            slot->speaker_on = 0;
            slot->speaker_logged = 0;
            slot->trigger_logged = 0;
            slot->bt_report36 = 0;
            slot->preset[0] = slot->preset[1] = NULL;
            slot->preset_gen[0] = slot->preset_gen[1] = 0;
            slot->preset_active[0] = slot->preset_active[1] = 0;
            slot->pulse_until_ms[0] = slot->pulse_until_ms[1] = 0;
            slot->tri_last_valid[0] = slot->tri_last_valid[1] = 0;
            slot->dir_active[0] = slot->dir_active[1] = 0;
            slot->trig_held[0] = slot->trig_held[1] = 0;
            slot->trig_off = 0;
            slot->last_trig_pct = -1;
            trig_test_init(&slot->trig_test);
            memset(slot->tri_last, 0, sizeof(slot->tri_last));
            slot->tri_last[0][0] = 0x05;
            slot->tri_last[1][0] = 0x05;
            memcpy(slot->raw_trig[0], RH_TRIG_OFF, 11);
            memcpy(slot->raw_trig[1], RH_TRIG_OFF, 11);
            memcpy(slot->sent_trig[0], RH_TRIG_OFF, 11);
            memcpy(slot->sent_trig[1], RH_TRIG_OFF, 11);
            slot->at[0] = slot->at[1] = 0;
            slot->muted[0] = slot->muted[1] = 0;
            memset(slot->bt_effect_set, 0, sizeof(slot->bt_effect_set));
            memset(slot->bt_release_once, 0, sizeof(slot->bt_release_once));
            InterlockedExchange(&slot->bt_warned, 0);
            ReleaseSRWLockExclusive(&slot->lock);

            if (sdl.rumble_pad) sdl.rumble_pad(pad, 0, 0, 0);
            rh_ds_reset_power_reduction(joy);
            rh_ds_sync_hd_haptics_slot(free_slot);

            AcquireSRWLockExclusive(&slot->lock);
            InterlockedExchange(&slot->bt_run, 1);
            slot->bt_thread = CreateThread(NULL, 0, rh_ds_bt_worker, (void *)(intptr_t)free_slot, 0, NULL);
            int started = (slot->bt_thread != NULL);
            ReleaseSRWLockExclusive(&slot->lock);

            if (!started) {
                InterlockedExchange(&slot->bt_run, 0);
                hos_log("renhdrum: off (cannot create dualsense bt worker thread)");
                rh_ds_detach_slot(free_slot, 0);
                return;
            }

            rh_pads_set_claimed(pad, 1);
            rh_ensure_worker();
            hos_log("renhdrum: dualsense bt slot %d opened HID \"%s\"", free_slot, hid_copy);
            return;
        }

        const char *usb_path = rh_pad_hid_path(pad);
        char usb_hid_copy[512];
        usb_hid_copy[0] = '\0';
        if (usb_path && *usb_path) {
            snprintf(usb_hid_copy, sizeof(usb_hid_copy), "%s", usb_path);
        }
        char usb_cid_copy[128];
        usb_cid_copy[0] = '\0';
        if (sdl.is_sdl3 && sdl.get_string_prop) {
            uint32_t props = 0;
            if (sdl.get_gamepad_props) props = sdl.get_gamepad_props(pad);
            if (!props && sdl.get_joy_props && joy) props = sdl.get_joy_props(joy);
            if (props) {
                const char *cid = sdl.get_string_prop(props, "SDL.joystick.container_id", NULL);
                if (!rh_is_null_guid_str(cid)) {
                    snprintf(usb_cid_copy, sizeof(usb_cid_copy), "%s", cid);
                }
            }
        }

        RenHdcDualSenseDsp *dsp = rh.ds_create(u.dualsense_volume, u.dualsense_crisp_notes != 0);
        if (!dsp) {
            hos_log("renhdrum: off (dualsense dsp create failed)");
            return;
        }
        rh_ds_sync_game_audio_dsp(dsp);

        AcquireSRWLockExclusive(&slot->lock);
        if (slot->active) {
            ReleaseSRWLockExclusive(&slot->lock);
            if (rh.ds_destroy) rh.ds_destroy(dsp);
            return;
        }
        slot->active = 1;
        slot->pad = pad;
        slot->joy = joy;
        slot->vid = vid;
        slot->pid = pid;
        slot->is_bt = 0;
        memcpy(slot->hid_path, usb_hid_copy, sizeof(slot->hid_path));
        memcpy(slot->sdl_container_id, usb_cid_copy, sizeof(slot->sdl_container_id));
        slot->audio_name[0] = '\0';
        slot->dsp = dsp;
        slot->dsp_vol = u.dualsense_volume;
        slot->dsp_crisp = u.dualsense_crisp_notes;
        slot->audio_stream = NULL;
        slot->audio_device = 0;
        slot->dev2 = 0;
        slot->audio_attempts = 0;
        slot->audio_opening = 0;
        slot->audio_open_gen++;
        slot->next_audio_retry_us = hos_now_ns() / 1000 + 2000000LL;
        slot->next_audio_check_us = 0;
        slot->speaker_on = 0;
        slot->speaker_logged = 0;
        slot->trigger_logged = 0;
        slot->bt_report36 = 0;
        slot->preset[0] = slot->preset[1] = NULL;
        slot->preset_gen[0] = slot->preset_gen[1] = 0;
        slot->preset_active[0] = slot->preset_active[1] = 0;
        slot->pulse_until_ms[0] = slot->pulse_until_ms[1] = 0;
        slot->tri_last_valid[0] = slot->tri_last_valid[1] = 0;
        slot->dir_active[0] = slot->dir_active[1] = 0;
        slot->trig_held[0] = slot->trig_held[1] = 0;
        slot->trig_off = 0;
        slot->last_trig_pct = -1;
        trig_test_init(&slot->trig_test);
        memset(slot->tri_last, 0, sizeof(slot->tri_last));
        slot->tri_last[0][0] = 0x05;
        slot->tri_last[1][0] = 0x05;
        memcpy(slot->raw_trig[0], RH_TRIG_OFF, 11);
        memcpy(slot->raw_trig[1], RH_TRIG_OFF, 11);
        memcpy(slot->sent_trig[0], RH_TRIG_OFF, 11);
        memcpy(slot->sent_trig[1], RH_TRIG_OFF, 11);
        slot->at[0] = slot->at[1] = 0;
        slot->muted[0] = slot->muted[1] = 0;
        memset(slot->bt_effect_set, 0, sizeof(slot->bt_effect_set));
        memset(slot->bt_release_once, 0, sizeof(slot->bt_release_once));
        ReleaseSRWLockExclusive(&slot->lock);

        hos_log("renhdrum: on (dualsense usb)");
        rh_ds_reset_power_reduction(joy);
        rh_ds_try_open_audio(free_slot);
        rh_ensure_worker();
        return;
    }

    /* 3. Steam Controller 2026 (VID 0x28DE, PID 1302 wired / 1303 BT / 1304 dongle) */
    if (vid == 0x28DE && (pid == 0x1302 || pid == 0x1303 || pid == 0x1304)) {
        if (rh_stand_in_tracked()) {
            hos_log("renhdrum: steam controller: Steam Input's pad is open, its rumble stays with Steam");
            return;
        }
        if (!rh_load()) return;
        if ((!rh.sv_create_ex && !rh.sv_create) || !rh.sv_build || !rh.ds_set_half_target || !rh.ds_destroy) {
            hos_log("renhdrum: steam controller: valve grip functions missing in " RH_LIB_NAME ", using standard rumble");
            return;
        }
        if (!sdl.hid_open_path || !sdl.hid_write) return;

        AcquireSRWLockShared(&rh_sv_lock);
        int sv_busy = (rh_sv_dsp != NULL);
        ReleaseSRWLockShared(&rh_sv_lock);
        if (sv_busy) return;

        const char *path = rh_pad_hid_path(pad);
        void *hid = (path && *path) ? sdl.hid_open_path(path) : NULL;
        if (!hid) {
            hos_log("renhdrum: steam controller: no HID path or open failed, using standard rumble");
            return;
        }

        RhUserOpts u = rh_read_opts();
        RenHdcDualSenseDsp *dsp = rh.sv_create_ex
            ? rh.sv_create_ex(u.dualsense_volume, u.dualsense_crisp_notes != 0, true)
            : rh.sv_create(u.dualsense_volume, u.dualsense_crisp_notes != 0);
        if (!dsp) {
            if (sdl.hid_close) sdl.hid_close(hid);
            hos_log("renhdrum: off (steam grip dsp create failed)");
            return;
        }

        uint8_t fmt = pid == 0x1302 ? RENHDRUM_VALVE_GRIP_FORMAT_MULAW_8K : RENHDRUM_VALVE_GRIP_FORMAT_MULAW_4K;
        if (rh.sv_mode_tick && rh.sv_mode_off) {
            rh_sv_send_mode_off(hid, fmt);
        }

        AcquireSRWLockExclusive(&rh_sv_lock);
        if (rh_sv_dsp) {
            ReleaseSRWLockExclusive(&rh_sv_lock);
            if (sdl.hid_close) sdl.hid_close(hid);
            rh.ds_destroy(dsp);
            return;
        }
        rh_sv_dsp = dsp;
        /* The dongle carries one packet per radio period: tones would push out grip audio. */
        rh_sv_tone = rh.tone_create && pid != 0x1304 ? rh.tone_create(RENHDRUM_VALVE_TONE_TRACKPAD) : NULL;
        rh_sv_pad = pad;
        rh_sv_hid = hid;
        rh_sv_format = fmt;
        rh_sv_vol = u.dualsense_volume;
        rh_sv_crisp = u.dualsense_crisp_notes;
        rh_sv_at[0] = rh_sv_at[1] = 0;
        rh_sv_muted[0] = rh_sv_muted[1] = 0;
        InterlockedExchange(&rh_sv_run, 1);
        rh_sv_thread = CreateThread(NULL, 0, rh_sv_worker, NULL, 0, NULL);
        int started = (rh_sv_thread != NULL);
        ReleaseSRWLockExclusive(&rh_sv_lock);

        if (!started) {
            hos_log("renhdrum: off (cannot create steam grips thread)");
            rh_sv_stop(pad);
            return;
        }
        if (sdl.rumble_pad) sdl.rumble_pad(pad, 0, 0, 0);
        rh_pads_set_claimed(pad, 1);
        rh_ensure_worker();
        hos_log("renhdrum: on (steam controller grips, experimental, %s kHz)", pid == 0x1302 ? "8" : "4");
        return;
    }

    /* 4. Xbox One S: SDL type XBOXONE or Microsoft VID 0x045E */
    const int xb_type = sdl.get_type ? sdl.get_type(pad) : 0;
    /* 4b. Two-motor pads (SDL gamepad type Xbox 360 and DualShock 4) are taken only when the core has
       renhdrum_xbox_rumble_create_motors; with an older core they keep the standard rumble as before. */
    const int xb_is_one = xb_type == (sdl.is_sdl3 ? 3 : 2) || vid == 0x045E;
    const int xb_is_360 = xb_type == (sdl.is_sdl3 ? 2 : 1);
    const int xb_is_ds4 = xb_type == (sdl.is_sdl3 ? 5 : 4);
    /* A Flydigi Apex 5 is found by id: its SDL type depends on which SDL driver opened it. */
    const int xb_is_apex5 = vid == 0x37D7 && pid == 0x2501;
    if (xb_is_one || ((xb_is_360 || xb_is_ds4 || xb_is_apex5) && rh_load() && rh.xb_create_motors)) {
        if (!rh_load()) return;
        RhUserOpts u = rh_read_opts();
        if (xb_is_apex5) {
            /* Apex 5 follows only the master switch, not xbox_enabled or ds4_enabled. */
        } else if (xb_is_ds4) {
            if (!u.ds4_enabled) return;
        } else {
            if (!u.xbox_enabled) return;
        }
        if (!rh.xb_create || !rh.xb_destroy || !rh.xb_push || !rh.xb_tick) {
            hos_log("renhdrum: xbox: rumble functions missing in " RH_LIB_NAME ", using standard rumble");
            return;
        }
        if (!sdl.rumble_joy) {
            hos_log("renhdrum: xbox: this SDL has no joystick rumble call, using standard rumble");
            return;
        }
        AcquireSRWLockShared(&rh_xb_lock);
        int xb_busy = (rh_xb != NULL);
        ReleaseSRWLockShared(&rh_xb_lock);
        if (xb_busy) return;

        /* Apex 5: always the 20 ms (Bluetooth) pacing, every rumble write delays its input reports. */
        const int xb_bt = xb_is_apex5 || ((sdl.is_sdl3 && sdl.get_conn) ? (sdl.get_conn(pad) != 1) : bt);
        void *joy = sdl.get_joy ? sdl.get_joy(pad) : pad;
        int has_trig = (sdl.rumble_joy_trig != NULL);
        if (has_trig && sdl.is_sdl3 && sdl.get_joy_props && sdl.get_bool_prop && joy) {
            has_trig = sdl.get_bool_prop(sdl.get_joy_props(joy), "SDL.joystick.cap.trigger_rumble", 0) != 0;
        }
        if (xb_is_ds4 || xb_is_apex5) has_trig = 0; /* these have no trigger motors */
        /* kind 0 keeps the 4-motor create exactly as before; a pad without trigger motors asks the core for 2 motors. */
        const int kind = xb_is_apex5 ? 3 : xb_is_ds4 ? 2 : (!xb_is_one || (!has_trig && rh.xb_create_motors)) ? 1 : 0;
        RenHdcXboxRumble *x = kind ? rh.xb_create_motors(xb_bt != 0, 2) : rh.xb_create(xb_bt != 0);
        if (!x) {
            hos_log("renhdrum: off (xbox rumble create failed)");
            return;
        }
        if (!kind && rh.xb_set_trigger_rumble) {
            rh.xb_set_trigger_rumble(x, u.xbox_trigger_rumble != 0);
        }
        RenHdcXboxDirect *xd = (u.xbox_direct && !kind && rh.xb_direct_create) ? rh.xb_direct_create() : NULL;

        AcquireSRWLockExclusive(&rh_xb_lock);
        if (rh_xb) {
            ReleaseSRWLockExclusive(&rh_xb_lock);
            if (xd && rh.xb_direct_destroy) rh.xb_direct_destroy(xd);
            rh.xb_destroy(x);
            return;
        }
        const int react_on = u.xbox_trigger_rumble && u.xbox_reactive_triggers;
        rh_xb = x;
        rh_xb_direct = xd;
        rh_xb_pad = pad;
        rh_xb_joy = joy;
        rh_xb_triggers = has_trig;
        rh_xb_kind = kind;
        rh_xb_strength = kind == 3 ? 100 : kind == 2 ? u.ds4_strength : u.xbox_strength;
        rh_xb_direct_mode = u.xbox_direct && !kind;
        rh_xb_trigger_rumble = u.xbox_trigger_rumble;
        rh_xb_reactive_triggers = react_on;
        rh_xb_at[0] = rh_xb_at[1] = 0;
        rh_xb_muted[0] = rh_xb_muted[1] = 0;
        rh_xb_tri_level[0] = rh_xb_tri_level[1] = 0;
        rh_xb_kart_level[0] = rh_xb_kart_level[1] = 0;
        rh_xb_tri_due = 0;
        rh_xb_trig_sent_us = 0;
        rh_xb_trig_sent[0] = rh_xb_trig_sent[1] = 0;
        trig_test_init(&rh_xb_trig_test);
        /* Situation triggers only on a 4-motor pad, and only when the core has every call (else as before). */
        if (rh_xb_tri_ok(kind, has_trig)) {
            rh_xb_tri[0] = make_tri_trigger();
            rh_xb_tri[1] = make_tri_trigger();
            if (rh.tri_set_xbox_enabled) {
                if (rh_xb_tri[0]) rh.tri_set_xbox_enabled(rh_xb_tri[0], react_on != 0);
                if (rh_xb_tri[1]) rh.tri_set_xbox_enabled(rh_xb_tri[1], react_on != 0);
            }
        }
        ReleaseSRWLockExclusive(&rh_xb_lock);

        if (xb_is_apex5) rh_fly_open(pad, joy);
        rh_pads_set_claimed(pad, 1);
        rh_ensure_worker();
        hos_log("renhdrum: on (%s %s%s)", xb_is_apex5 ? "flydigi apex 5" : xb_is_ds4 ? "dualshock 4" : "xbox",
                xb_is_apex5 ? "20 ms" : xb_bt ? "bluetooth" : "usb", kind ? ", 2 motors" : "");
        if (!kind && has_trig && rh_is_sdl_34()) {
            hos_log("renhdrum: xbox trigger rumble on SDL 3.4 works only while the game window is focused");
        }
    }
}

static void rh_reattach_unclaimed(void) {
    if (InterlockedCompareExchange(&rh_shutting_down, 0, 0) != 0) return;
    if (InterlockedCompareExchange(&rh_enabled, 1, 1) == 0) return;
    if (rh_env_disabled()) return;
    void *pads[RH_MAX_PADS];
    int n = 0;
    AcquireSRWLockShared(&rh_pads_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (rh_conn_pads[i] && !rh_slot_claimed[i] && !rh_slot_stand_in[i]) {
            pads[n++] = rh_conn_pads[i];
        }
    }
    ReleaseSRWLockShared(&rh_pads_lock);
    for (int i = 0; i < n; i++) {
        if (!rh_is_active(pads[i])) rh_attach(pads[i]);
    }
}

int rh_detach(void *pad) {
    int r = rh_detach_engines(pad, 1);
    if (pad) rh_reattach_unclaimed();
    return r;
}

void rh_shutdown(void) {
    InterlockedExchange(&rh_shutting_down, 1);
    rh_touch_reset();
    rh_detach_engines(NULL, 1);
    InterlockedExchange(&rh_fx_want, 0);
    if (rh.fx_ok) rh_fx_drop_all();

    InterlockedExchange(&rh_director_ready, 0);
    InterlockedExchange(&rh_snd_tbl_ready, 0);
    InterlockedExchange(&rh_preset_manual[0], 0);
    InterlockedExchange(&rh_preset_manual[1], 0);

    RenHdcTriggerDirector *dir = NULL;
    RenHdcSoundTable *tbl = NULL;
    AcquireSRWLockExclusive(&rh_store_lock);
    dir = rh_dir;
    rh_dir = NULL;
    tbl = rh_snd_tbl;
    rh_snd_tbl = NULL;
    ReleaseSRWLockExclusive(&rh_store_lock);

    if (dir && rh.dir_destroy) rh.dir_destroy(dir);
    if (tbl && rh.snd_destroy) rh.snd_destroy(tbl);
    InterlockedExchange(&rh_shutting_down, 0);
}

void rh_cleanup(void) {
    rh_shutdown();
}

void rh_set_enabled(int on) {
    InterlockedExchange(&rh_enabled_host_set, 1);
    LONG next = on ? 1 : 0;
    LONG prev = InterlockedExchange(&rh_enabled, next);
    if (prev == next) return;

    AcquireSRWLockExclusive(&rh_store_lock);
    if (rh_store && rh.store_set) {
        rh.store_set(rh_store, "enable_hd_rumble", next ? 1 : 0);
    }
    ReleaseSRWLockExclusive(&rh_store_lock);

    if (!next) {
        rh_detach_engines(NULL, 0);
        return;
    }
    void *pads[RH_MAX_PADS];
    int n = 0;
    AcquireSRWLockShared(&rh_pads_lock);
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (rh_conn_pads[i]) pads[n++] = rh_conn_pads[i];
    }
    ReleaseSRWLockShared(&rh_pads_lock);
    for (int i = 0; i < n; i++) rh_attach(pads[i]);
}

const char *rh_status_line(void) {
    if (InterlockedCompareExchange(&rh_enabled, 1, 1) == 0) {
        return "HD Rumble is off: using normal rumble";
    }
    if (rh_load_err[0] != '\0') {
        return rh_load_err;
    }

    AcquireSRWLockShared(&rh_lock);
    if (rh_engine) {
        int bt = rh_is_bt;
        ReleaseSRWLockShared(&rh_lock);
        return bt ? "Connected: Pro Controller (Bluetooth), HD Rumble"
                  : "Connected: Pro Controller (USB), HD Rumble";
    }
    ReleaseSRWLockShared(&rh_lock);

    AcquireSRWLockShared(&rh_pro2_lock);
    if (rh_pro2) {
        ReleaseSRWLockShared(&rh_pro2_lock);
        return "Connected: Switch 2 Pro Controller (USB, experimental), HD Rumble";
    }
    ReleaseSRWLockShared(&rh_pro2_lock);
    if (rh_jc2_active(NULL)) return "Connected: Joy-Con 2 (experimental), HD Rumble";

    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->lock);
        if (slot->active && slot->dsp) {
            int bt = slot->is_bt;
            int ready = bt ? (InterlockedCompareExchange(&slot->bt_run, 1, 1) == 1)
                           : (slot->audio_stream != NULL || slot->dev2 != 0);
            ReleaseSRWLockShared(&slot->lock);
            if (ready) {
                return bt ? "Connected: DualSense (Bluetooth), HD Rumble"
                          : "Connected: DualSense (USB), HD Rumble";
            }
        } else {
            ReleaseSRWLockShared(&slot->lock);
        }
    }

    AcquireSRWLockShared(&rh_xb_lock);
    if (rh_xb) {
        int kind = rh_xb_kind;
        ReleaseSRWLockShared(&rh_xb_lock);
        return kind == 3 ? "Connected: Flydigi Apex 5, HD Rumble (2 motors)"
             : kind == 2 ? "Connected: DualShock 4, HD Rumble (2 motors)"
             : kind == 1 ? "Connected: Xbox controller, HD Rumble (2 motors)"
                         : "Connected: Xbox One S, HD Rumble (4 motors)";
    }
    ReleaseSRWLockShared(&rh_xb_lock);

    AcquireSRWLockShared(&rh_sv_lock);
    if (rh_sv_dsp && InterlockedCompareExchange(&rh_sv_run, 1, 1) == 1) {
        ReleaseSRWLockShared(&rh_sv_lock);
        return "Steam Controller: HD Rumble (experimental)";
    }
    ReleaseSRWLockShared(&rh_sv_lock);

    return "No controller HD Rumble supports: normal rumble";
}

/* The game's last rumble amplitude per side (x1000) and when (hos_now_ns() / 1000), for rh_game_rumble_amp (no lock). */
static volatile LONG rh_game_amp_milli[2];
static volatile LONG64 rh_game_amp_us[2];

/* The game's rumble for the rumble-following trigger of one slot, caller holds slot->lock. 0 = it has none. */
static int rh_slot_note_game(RhDsSlot *slot, int side, float al, float fl, float ah, float fh, int64_t now_us) {
    if (!slot->tri[side]) return 0;
    slot->tri_sample[side][0] = al;
    slot->tri_sample[side][1] = fl;
    slot->tri_sample[side][2] = ah;
    slot->tri_sample[side][3] = fh;
    slot->tri_fresh[side] = 1;
    float m = al > ah ? al : ah;
    m = m < 0.0f ? 0.0f : (m > 1.0f ? 1.0f : m);
    InterlockedExchange(&rh_game_amp_milli[side], (LONG)(m * 1000.0f + 0.5f));
    InterlockedExchange64(&rh_game_amp_us[side], now_us);
    return 1;
}

float rh_game_rumble_amp(void) {
    const int64_t now_us = hos_now_ns() / 1000;
    LONG best = 0;
    for (int s = 0; s < 2; s++) {
        const LONG64 at = InterlockedCompareExchange64(&rh_game_amp_us[s], 0, 0);
        if (at <= 0 || now_us - at > 60000) continue;
        const LONG a = InterlockedCompareExchange(&rh_game_amp_milli[s], 0, 0);
        if (a > best) best = a;
    }
    return (float)best / 1000.0f;
}

int rh_vibration_for(void *pad, int side, float al, float fl, float ah, float fh) {
    if (side < 0 || side > 1) return 0;
    if (InterlockedCompareExchange(&rh_enabled, 1, 1) == 0) return 0;
    int handled = 0;
    int64_t now_us = hos_now_ns() / 1000;
    /* Keep an active Test rumble pulse from being wiped out by idle 0.0 game frames. */
    if (al <= 0.001f && ah <= 0.001f) {
        const LONG64 test_until = InterlockedCompareExchange64(&rh_test_until_us, 0, 0);
        if (test_until > 0 && now_us < test_until) return 1;
    }
    float s_al = rh_shape_amp(al);
    float s_ah = rh_shape_amp(ah);

    /* Effects on: remember the sample for rh_fx_step; targets with a live RenHdcFx are fed from the worker. */
    uint32_t fxm = InterlockedCompareExchange(&rh_fx_want, 0, 0) ? rh_fx_note_game(pad, side, now_us, s_al, fl, s_ah, fh, al, ah) : 0;

    /* Pro Controller */
    AcquireSRWLockExclusive(&rh_lock);
    if (rh_engine && (!pad || rh_active_pad == pad)) {
        if (!(fxm & (1u << RH_FX_PRO))) rh.push(rh_engine, now_us, side == 1, s_al, fl, s_ah, fh);
        rh_at[side] = now_us;
        rh_muted[side] = 0;
        handled = 1;
    }
    ReleaseSRWLockExclusive(&rh_lock);

    /* Switch 2 Pro Controller (experimental) */
    AcquireSRWLockExclusive(&rh_pro2_lock);
    if (rh_pro2 && rh.pro2_push && (!pad || rh_pro2_pad == pad)) {
        if (!(fxm & (1u << RH_FX_PRO2))) rh.pro2_push(rh_pro2, now_us, side == 1, s_al, fl, s_ah, fh);
        rh_pro2_at[side] = now_us;
        rh_pro2_muted[side] = 0;
        handled = 1;
    }
    ReleaseSRWLockExclusive(&rh_pro2_lock);

    /* DualSense slots (DSP + reactive trigger sample; trigger packets go out from rh_worker only) */
    int game_amp_updated = 0;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockExclusive(&slot->lock);
        if (slot->active && slot->dsp && (!pad || slot->pad == pad)) {
            int ready = slot->is_bt
                ? (InterlockedCompareExchange(&slot->bt_run, 1, 1) == 1)
                : (slot->audio_stream != NULL || slot->dev2 != 0);
            if (ready) {
                if (rh.ds_set_half_target && !(fxm & (1u << (RH_FX_DS0 + i)))) {
                    AcquireSRWLockExclusive(&slot->dsp_lock);
                    if (slot->dsp) {
                        rh.ds_set_half_target(slot->dsp, side == 1, s_al, fl, s_ah, fh);
                    }
                    ReleaseSRWLockExclusive(&slot->dsp_lock);
                }
                if (rh_slot_note_game(slot, side, al, fl, ah, fh, now_us)) game_amp_updated = 1;
                slot->at[side] = now_us;
                slot->muted[side] = 0;
                handled = 1;
            }
        }
        ReleaseSRWLockExclusive(&slot->lock);
    }
    AcquireSRWLockExclusive(&rh_fly_slot.lock);
    if (rh_fly_slot.active && (!pad || rh_fly_slot.pad == pad) &&
        rh_slot_note_game(&rh_fly_slot, side, al, fl, ah, fh, now_us)) {
        game_amp_updated = 1;
    }
    ReleaseSRWLockExclusive(&rh_fly_slot.lock);
    if (game_amp_updated && InterlockedCompareExchange(&rh_director_ready, 0, 0) != 0) {
        float amp = rh_game_rumble_amp();
        uint32_t now_ms = (uint32_t)(now_us / 1000);
        AcquireSRWLockShared(&rh_store_lock);
        if (rh_dir && rh.dir_game_rumble) {
            rh.dir_game_rumble(rh_dir, amp, now_ms);
        }
        ReleaseSRWLockShared(&rh_store_lock);
    }

    /* Xbox One S */
    uint16_t xb_motors[4] = {0, 0, 0, 0};
    int xb_direct_mask = 0;
    int xb_game_amp_updated = 0;
    void *xb_target = NULL;
    int xb_trig = 0;
    AcquireSRWLockExclusive(&rh_xb_lock);
    if (rh_xb && (!pad || rh_xb_pad == pad)) {
        if (rh_xb_direct_mode && rh_xb_direct && rh.xb_direct_push) {
            AcquireSRWLockShared(&rh_store_lock);
            if (rh_store) {
                xb_direct_mask = rh.xb_direct_push(rh_xb_direct, rh_store, now_us, side == 1,
                                                   al, ah, rh_xb_triggers != 0, xb_motors);
            }
            ReleaseSRWLockShared(&rh_store_lock);
            xb_target = rh_xb_joy;
            xb_trig = rh_xb_triggers;
            rh_xb_at[side] = now_us;
            rh_xb_muted[side] = 0;
            handled = 1;
        } else {
            if (!(fxm & (1u << RH_FX_XBOX))) rh.xb_push(rh_xb, now_us, side == 1, s_al, fl, s_ah, fh);
            if (rh_xb_tri[side]) {
                rh_xb_tri_sample[side][0] = al;
                rh_xb_tri_sample[side][1] = fl;
                rh_xb_tri_sample[side][2] = ah;
                rh_xb_tri_sample[side][3] = fh;
                rh_xb_tri_fresh[side] = 1;
            }
            if (!game_amp_updated && (rh_xb_tri[side] || rh_xb_triggers)) {
                float m = al > ah ? al : ah;
                m = m < 0.0f ? 0.0f : (m > 1.0f ? 1.0f : m);
                InterlockedExchange(&rh_game_amp_milli[side], (LONG)(m * 1000.0f + 0.5f));
                InterlockedExchange64(&rh_game_amp_us[side], now_us);
                xb_game_amp_updated = 1;
            }
            rh_xb_at[side] = now_us;
            rh_xb_muted[side] = 0;
            handled = 1;
        }
    }
    ReleaseSRWLockExclusive(&rh_xb_lock);
    if (xb_game_amp_updated && InterlockedCompareExchange(&rh_director_ready, 0, 0) != 0) {
        float amp = rh_game_rumble_amp();
        uint32_t now_ms = (uint32_t)(now_us / 1000);
        AcquireSRWLockShared(&rh_store_lock);
        if (rh_dir && rh.dir_game_rumble) {
            rh.dir_game_rumble(rh_dir, amp, now_ms);
        }
        ReleaseSRWLockShared(&rh_store_lock);
    }
#ifdef RENHDRUM_LAB_BENCH
    if (rh_lab_xbox_held()) xb_direct_mask = 0;
#endif
    if (xb_direct_mask > 0 && xb_target) {
        if ((xb_direct_mask & 1) && sdl.rumble_joy) {
            sdl.rumble_joy(xb_target, xb_motors[0], xb_motors[1], 2000);
        }
        if ((xb_direct_mask & 2) && xb_trig && sdl.rumble_joy_trig) {
            sdl.rumble_joy_trig(xb_target, xb_motors[2], xb_motors[3], 2000);
        }
    }

    if (rh_jc2_push(pad, side, now_us, s_al, fl, s_ah, fh)) handled = 1;

    const int tones = rh_tones_on();
    AcquireSRWLockExclusive(&rh_deck_lock);
    if (rh_deck && (!pad || rh_deck_pad == pad)) {
        rh.tone_push(rh_deck, now_us, side == 1, tones ? s_al : 0.0f, fl, tones ? s_ah : 0.0f, fh);
        if (rh_deck_owns && tones) handled = 1;
    }
    ReleaseSRWLockExclusive(&rh_deck_lock);

    /* Steam Controller 2026 grips */
    AcquireSRWLockExclusive(&rh_sv_lock);
    if (rh_sv_dsp && (!pad || rh_sv_pad == pad) &&
        InterlockedCompareExchange(&rh_sv_run, 1, 1) == 1 && rh.ds_set_half_target) {
        rh.ds_set_half_target(rh_sv_dsp, side == 1, s_al, fl, s_ah, fh);
        if (rh_sv_tone) rh.tone_push(rh_sv_tone, now_us, side == 1, s_al, fl, tones ? s_ah : 0.0f, fh);
        rh_sv_at[side] = now_us;
        rh_sv_muted[side] = 0;
        handled = 1;
    }
    ReleaseSRWLockExclusive(&rh_sv_lock);

    return handled ? 1 : 0;
}

int rh_vibration(int side, float al, float fl, float ah, float fh) {
    return rh_vibration_for(NULL, side, al, fl, ah, fh);
}

/* ---- Synthesized effects: host API (see the lock rank note above rh_fx_step) ---- */
void rh_fx_enable(int on) {
    if (!on) {
        if (InterlockedExchange(&rh_fx_want, 0)) {
            rh_fx_drop_all();
            hos_log("renhdrum: effects off");
        }
        return;
    }
    if (InterlockedCompareExchange(&rh_fx_want, 0, 0)) return;
    rh_load();
    if (!rh.fx_ok) {
        static LONG warned;
        if (InterlockedExchange(&warned, 1) == 0) hos_log("renhdrum: effects off (core has no renhdrum_fx_*)");
        return;
    }
    rh_fx_drop_all();
    InterlockedExchange(&rh_fx_want, 1);
    hos_log("renhdrum: effects on");
}

int rh_material_play(int material, float level) {
    if (!rh.ds_play_material) return 0;
    int n = 0;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->dsp_lock);
        if (slot->dsp && rh.ds_play_material(slot->dsp, (int32_t)material, level) == 1) n++;
        ReleaseSRWLockShared(&slot->dsp_lock);
    }
    return n;
}

/* The speaker sound that goes with a footstep effect, or -1 (ice and mud have none). */
static int rh_step_material(uint32_t kind) {
    switch (kind) {
        case RENHDRUM_FX_STEP_GRASS: return RENHDRUM_MATERIAL_GRASS;
        case RENHDRUM_FX_STEP_SAND: return RENHDRUM_MATERIAL_SAND;
        case RENHDRUM_FX_STEP_WATER: return RENHDRUM_MATERIAL_WATER;
        case RENHDRUM_FX_STEP_METAL: return RENHDRUM_MATERIAL_METAL;
        case RENHDRUM_FX_STEP_WOOD: return RENHDRUM_MATERIAL_WOOD;
        case RENHDRUM_FX_STEP_SNOW: return RENHDRUM_MATERIAL_SNOW;
        case RENHDRUM_FX_STEP_STONE: return RENHDRUM_MATERIAL_STONE;
        default: return -1;
    }
}

static int rh_fx_play_masked(uint32_t kind, float strength, float pan, uint32_t skip_mask) {
    if (InterlockedCompareExchange(&rh_fx_want, 0, 0) == 0) return 0;
    uint32_t now_ms = rh_now_ms();
    int n = 0;
    AcquireSRWLockExclusive(&rh_fx_lock);
    for (int i = 0; i < RH_FX_N; i++) {
        if ((skip_mask & (1u << i)) || !rh_fx[i]) continue;
        int32_t r = rh.fx_play(rh_fx[i], kind, strength, pan, 0.0f, now_ms);
        if (r >= 0 && r != RENHDRUM_FX_DROPPED) n++;
    }
    ReleaseSRWLockExclusive(&rh_fx_lock);
    if (skip_mask == 0) {
        int material = n > 0 && strength > 0.0f ? rh_step_material(kind) : -1;
        if (material >= 0) rh_material_play(material, sqrtf(strength > 1.0f ? 1.0f : strength)); /* steps are weak on purpose: keep the sound audible */
    }
    return n;
}

int rh_fx_play(uint32_t kind, float strength, float pan) {
    return rh_fx_play_masked(kind, strength, pan, 0u);
}

int rh_fx_play_others(uint32_t kind, float strength, float pan) {
    if (InterlockedCompareExchange(&rh_fx_want, 0, 0) == 0) return 0;
    uint32_t skip_mask = 0;
    if (rh_has_touch_api() && InterlockedCompareExchange(&rh_enabled, 1, 1) != 0) {
        for (int i = 0; i < RH_MAX_PADS; i++) {
            RhDsSlot *slot = &rh_ds_slots[i];
            AcquireSRWLockShared(&slot->dsp_lock);
            if (slot->dsp) skip_mask |= 1u << (RH_FX_DS0 + i);
            ReleaseSRWLockShared(&slot->dsp_lock);
        }
    }
    return rh_fx_play_masked(kind, strength, pan, skip_mask);
}

int rh_touch_hit(const RenHdcTouchInfo *info, int wait_ms, float fixed) {
    if (!rh_has_touch_api() || !info) return 0;
    if (InterlockedCompareExchange(&rh_enabled, 1, 1) == 0) return 0;
    if (InterlockedCompareExchange(&rh_fx_want, 0, 0) == 0) return 0;
    int32_t pid[RH_MAX_PADS];
    memset(pid, 0, sizeof(pid));
    int any = 0;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->dsp_lock);
        if (slot->dsp) {
            int32_t r = rh.ds_touch_hit(slot->dsp, info, (int32_t)wait_ms, fixed);
            if (r > 0) {
                pid[i] = r;
                any = 1;
            }
        }
        ReleaseSRWLockShared(&slot->dsp_lock);
    }
    if (!any) return 0;

    AcquireSRWLockExclusive(&rh_touch_lock);
    int target = -1;
    int oldest = 0;
    for (int k = 0; k < RH_TOUCH_MAP_CAP; k++) {
        if (rh_touch_map[k].host_id == 0) {
            target = k;
            break;
        }
        if ((int32_t)(rh_touch_map[k].seq - rh_touch_map[oldest].seq) < 0) {
            oldest = k;
        }
    }
    if (target < 0) target = oldest;
    int host_id = rh_touch_next_id++;
    if (rh_touch_next_id <= 0) rh_touch_next_id = 1;
    rh_touch_map[target].host_id = host_id;
    memcpy(rh_touch_map[target].pad_id, pid, sizeof(pid));
    rh_touch_map[target].seq = rh_touch_next_seq++;
    ReleaseSRWLockExclusive(&rh_touch_lock);
    return host_id;
}

int rh_touch_push(int id, const float *x, size_t n) {
    if (!rh_has_touch_api() || id <= 0 || !x || n == 0) return 0;
    if (InterlockedCompareExchange(&rh_enabled, 1, 1) == 0) return 0;
    if (InterlockedCompareExchange(&rh_fx_want, 0, 0) == 0) return 0;
    int32_t pid[RH_MAX_PADS];
    int found = 0;
    AcquireSRWLockShared(&rh_touch_lock);
    for (int k = 0; k < RH_TOUCH_MAP_CAP; k++) {
        if (rh_touch_map[k].host_id == id) {
            memcpy(pid, rh_touch_map[k].pad_id, sizeof(pid));
            found = 1;
            break;
        }
    }
    ReleaseSRWLockShared(&rh_touch_lock);
    if (!found) return 0;

    int32_t min_pushed = -1;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        if (pid[i] <= 0) continue;
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->dsp_lock);
        if (slot->dsp) {
            int32_t r = rh.ds_touch_push(slot->dsp, pid[i], x, n);
            if (r >= 0 && (min_pushed < 0 || r < min_pushed)) {
                min_pushed = r;
            }
        }
        ReleaseSRWLockShared(&slot->dsp_lock);
    }
    return min_pushed > 0 ? (int)min_pushed : 0;
}

void rh_touch_reset(void) {
    AcquireSRWLockExclusive(&rh_touch_lock);
    memset(rh_touch_map, 0, sizeof(rh_touch_map));
    ReleaseSRWLockExclusive(&rh_touch_lock);
    if (!rh.ds_touch_reset) return;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->dsp_lock);
        if (slot->dsp) rh.ds_touch_reset(slot->dsp);
        ReleaseSRWLockShared(&slot->dsp_lock);
    }
}

void rh_touch_use(int on) {
    LONG next = on ? 1 : 0;
    if (next) InterlockedExchange(&rh_touch_used_ever, 1);
    if (InterlockedExchange(&rh_touch_used, next) == next) return;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->lock);
        int active = slot->active;
        int spk = slot->speaker_on || (slot->is_bt && slot->bt_report36);
        ReleaseSRWLockShared(&slot->lock);
        if (!active) continue;
        AcquireSRWLockExclusive(&slot->dsp_lock);
        if (slot->dsp) rh_ds_apply_speaker_locked(slot->dsp, spk);
        ReleaseSRWLockExclusive(&slot->dsp_lock);
    }
}

int rh_fx_loop(uint32_t loop_kind, float level, float pan) {
    if (InterlockedCompareExchange(&rh_fx_want, 0, 0) == 0) return 0;
    uint32_t now_ms = rh_now_ms();
    int n = 0;
    AcquireSRWLockExclusive(&rh_fx_lock);
    for (int i = 0; i < RH_FX_N; i++) {
        if (rh_fx[i] && rh.fx_loop(rh_fx[i], loop_kind, level, pan, now_ms) == 0) n++;
    }
    ReleaseSRWLockExclusive(&rh_fx_lock);
    return n;
}

void rh_fx_state(uint32_t flags) {
    if (InterlockedCompareExchange(&rh_fx_want, 0, 0) == 0) return;
    uint32_t now_ms = rh_now_ms();
    AcquireSRWLockExclusive(&rh_fx_lock);
    rh_fx_flags = flags;
    for (int i = 0; i < RH_FX_N; i++) {
        if (rh_fx[i]) rh.fx_state(rh_fx[i], flags, now_ms);
    }
    ReleaseSRWLockExclusive(&rh_fx_lock);
}

/* 1 while at least one controller has a live effect block (the menu's "this controller" label). */
int rh_fx_active_for_current(void) {
    if (InterlockedCompareExchange(&rh_fx_want, 0, 0) == 0) return 0;
    int live = 0;
    AcquireSRWLockExclusive(&rh_fx_lock);
    for (int i = 0; i < RH_FX_N; i++) live |= rh_fx[i] != NULL;
    ReleaseSRWLockExclusive(&rh_fx_lock);
    return live;
}

/* One gate table for the host: the first live RenHdcFx owns it. No fx = 0 (nothing would play anyway). */
int rh_fx_gate(uint32_t key, uint32_t cooldown_ms) {
    if (InterlockedCompareExchange(&rh_fx_want, 0, 0) == 0) return 0;
    uint32_t now_ms = rh_now_ms();
    int ok = 0;
    AcquireSRWLockExclusive(&rh_fx_lock);
    for (int i = 0; i < RH_FX_N; i++) {
        if (rh_fx[i]) {
            ok = rh.fx_gate(rh_fx[i], key, cooldown_ms, now_ms) == 1;
            break;
        }
    }
    ReleaseSRWLockExclusive(&rh_fx_lock);
    return ok;
}

void rh_permit(int on) {
    if (!on) {
        rh_vibration(0, 0.0f, 160.0f, 0.0f, 320.0f);
        rh_vibration(1, 0.0f, 160.0f, 0.0f, 320.0f);
    }
}

int rh_is_active(void *pad) {
    if (!pad) return 0;

    AcquireSRWLockShared(&rh_lock);
    if (rh_engine && rh_active_pad == pad) {
        ReleaseSRWLockShared(&rh_lock);
        return 1;
    }
    ReleaseSRWLockShared(&rh_lock);

    AcquireSRWLockShared(&rh_pro2_lock);
    if (rh_pro2 && rh_pro2_pad == pad) {
        ReleaseSRWLockShared(&rh_pro2_lock);
        return 1;
    }
    ReleaseSRWLockShared(&rh_pro2_lock);
    if (rh_jc2_active(pad) || rh_deck_owned(pad)) return 1;

    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->lock);
        if (slot->active && slot->dsp && slot->pad == pad) {
            int ok = slot->is_bt
                ? (InterlockedCompareExchange(&slot->bt_run, 1, 1) == 1)
                : (slot->audio_stream != NULL || slot->dev2 != 0);
            ReleaseSRWLockShared(&slot->lock);
            if (ok) return 1;
        } else {
            ReleaseSRWLockShared(&slot->lock);
        }
    }

    AcquireSRWLockShared(&rh_xb_lock);
    if (rh_xb && rh_xb_pad == pad) {
        ReleaseSRWLockShared(&rh_xb_lock);
        return 1;
    }
    ReleaseSRWLockShared(&rh_xb_lock);

    AcquireSRWLockShared(&rh_sv_lock);
    if (rh_sv_dsp && rh_sv_pad == pad && InterlockedCompareExchange(&rh_sv_run, 1, 1) == 1) {
        ReleaseSRWLockShared(&rh_sv_lock);
        return 1;
    }
    ReleaseSRWLockShared(&rh_sv_lock);

    return 0;
}

/* ---- Core settings table & INI persistence API ---- */
int rh_option_count(void) {
    rh_load();
    AcquireSRWLockShared(&rh_store_lock);
    int c = (rh_opts && rh_opt_count > 0 && rh_opt_stride >= (int32_t)sizeof(RenHdcOption))
        ? (int)rh_opt_count
        : 0;
    ReleaseSRWLockShared(&rh_store_lock);
    return c;
}

const RenHdcOption *rh_option_at(int i) {
    rh_load();
    AcquireSRWLockShared(&rh_store_lock);
    const RenHdcOption *opt = NULL;
    if (i >= 0 && i < rh_opt_count && rh_opts && rh_opt_stride >= (int32_t)sizeof(RenHdcOption)) {
        opt = (const RenHdcOption *)((const uint8_t *)rh_opts + (size_t)i * (size_t)rh_opt_stride);
    }
    ReleaseSRWLockShared(&rh_store_lock);
    return opt;
}

int rh_option_get(const char *key, int *out) {
    if (!key || !out) return RENHDRUM_ERR_NULL_PTR;
    rh_load();
    int32_t v = 0;
    int32_t res = RENHDRUM_ERR_INVALID_ARG;
    AcquireSRWLockShared(&rh_store_lock);
    if (rh_store && rh.store_get) {
        res = rh.store_get(rh_store, key, &v);
    }
    ReleaseSRWLockShared(&rh_store_lock);
    if (res == RENHDRUM_OK) *out = (int)v;
    return (int)res;
}

int rh_option_set(const char *key, int value) {
    if (!key) return RENHDRUM_ERR_NULL_PTR;
    rh_load();
    int32_t res = RENHDRUM_ERR_INVALID_ARG;
    int is_hd_triggers = strcmp(key, "dualsense_hd_triggers") == 0;
    int is_fly_triggers = strcmp(key, "flydigi_triggers") == 0;
    int prev_triggers = 1;
    int prev_fly = 4;
    AcquireSRWLockExclusive(&rh_store_lock);
    if (is_hd_triggers) {
        prev_triggers = rh_store_get_locked("dualsense_hd_triggers", 1) != 0 ? 1 : 0;
    }
    if (is_fly_triggers) {
        prev_fly = rh_fly_trig_mode();
    }
    if (rh_store && rh.store_set) {
        res = rh.store_set(rh_store, key, (int32_t)value);
    }
    ReleaseSRWLockExclusive(&rh_store_lock);
    if (res != RENHDRUM_OK) return (int)res;

    if (strcmp(key, "enable_hd_rumble") == 0) {
        rh_set_enabled(value != 0);
    }
    if (strcmp(key, "trigger_strength") == 0) {
        int clamped = value < 0 ? 0 : (value > 125 ? 125 : value);
        InterlockedExchange(&rh_trig_strength_pct, (LONG)clamped);
        InterlockedExchange(&rh_fly_trig_strength_pct, (LONG)clamped);
    }
    if (strcmp(key, "trigger_sensitivity") == 0) {
        int clamped = value < 0 ? 0 : (value > 2 ? 2 : value);
        if (InterlockedExchange(&rh_trig_sens, (LONG)clamped) != (LONG)clamped && rh.tri_set_sensitivity) {
            for (int i = 0; i < RH_MAX_PADS; i++) {
                RhDsSlot *slot = &rh_ds_slots[i];
                AcquireSRWLockShared(&slot->lock);
                for (int s = 0; s < 2; s++) {
                    if (slot->tri[s]) rh.tri_set_sensitivity(slot->tri[s], clamped);
                    if (slot->trig_test.tri[s]) rh.tri_set_sensitivity(slot->trig_test.tri[s], clamped);
                }
                ReleaseSRWLockShared(&slot->lock);
            }
            AcquireSRWLockShared(&rh_fly_slot.lock);
            for (int s = 0; s < 2; s++) {
                if (rh_fly_slot.tri[s]) rh.tri_set_sensitivity(rh_fly_slot.tri[s], clamped);
                if (rh_fly_slot.trig_test.tri[s]) rh.tri_set_sensitivity(rh_fly_slot.trig_test.tri[s], clamped);
            }
            ReleaseSRWLockShared(&rh_fly_slot.lock);
            AcquireSRWLockShared(&rh_xb_lock);
            for (int s = 0; s < 2; s++) {
                if (rh_xb_tri[s]) rh.tri_set_sensitivity(rh_xb_tri[s], clamped);
                if (rh_xb_trig_test.tri[s]) rh.tri_set_sensitivity(rh_xb_trig_test.tri[s], clamped);
            }
            ReleaseSRWLockShared(&rh_xb_lock);
        }
    }
    if (is_hd_triggers) {
        int on = value != 0 ? 1 : 0;
        if (prev_triggers != on) {
            hos_log("renhdrum: hd triggers %s", on ? "on" : "off");
            if (!rh_fly_has_triggers()) {
                if (!on) {
                    for (int s = 0; s < 2; s++) {
                        if (InterlockedCompareExchange(&rh_trig_external[s], 0, 0) == 0) {
                            rh_trigger_preset(s, RENHDRUM_TRIG_OFF, 0.0f);
                            rh_trigger_intent(s, RENHDRUM_INTENT_NONE, 0.0f);
                        }
                    }
                }
                rh_dir_resync_side(0);
                rh_dir_resync_side(1);
            } else if (rh_any_ds_triggers()) {
                /* Apex 5 shares the global preset/intent state, so only drop DualSense's own held presets. */
                if (!on) {
                    for (int i = 0; i < RH_MAX_PADS; i++) {
                        RhDsSlot *slot = &rh_ds_slots[i];
                        AcquireSRWLockExclusive(&slot->lock);
                        if (slot->active) {
                            for (int s = 0; s < 2; s++) {
                                if (InterlockedCompareExchange(&rh_trig_external[s], 0, 0) == 0 &&
                                    (slot->preset_active[s] || slot->pulse_until_ms[s])) {
                                    slot->preset_active[s] = 0;
                                    slot->pulse_until_ms[s] = 0;
                                    if (slot->preset[s] && rh.preset_set) {
                                        rh.preset_set(slot->preset[s], RENHDRUM_TRIG_OFF, 0.0f, rh_now_ms());
                                    }
                                }
                            }
                        }
                        ReleaseSRWLockExclusive(&slot->lock);
                    }
                }
                rh_dir_resync_side(0);
                rh_dir_resync_side(1);
            }
        }
    }
    if (is_fly_triggers) {
        int new_fly = value < 0 ? 0 : value > 4 ? 4 : value;
        if (prev_fly != new_fly) {
            hos_log("renhdrum: flydigi triggers %d", new_fly);
            InterlockedExchange(&rh_fly_trig_strength_pct, (LONG)rh_fly_trig_strength(new_fly));
            int resync = (prev_fly == 1 && new_fly >= 2);
            if (!resync && prev_fly >= 2 && new_fly >= 2) {
                AcquireSRWLockShared(&rh_store_lock);
                int ds_on = rh_store_get_locked("dualsense_haptics", 1) != 0 &&
                            rh_store_get_locked("dualsense_hd_haptics", 1) != 0 &&
                            rh_store_get_locked("dualsense_hd_triggers", 1) != 0;
                ReleaseSRWLockShared(&rh_store_lock);
                resync = !(ds_on && rh_any_ds_triggers());
            }
            if (resync) {
                rh_dir_resync_side(0);
                rh_dir_resync_side(1);
            }
        }
    }
    rh_apply_settings_live();
    rh_ini_save();
    return RENHDRUM_OK;
}

void rh_trigger_preset(int side, uint8_t id, float level) {
    if (side != 0 && side != 1) return;
    int lvl_milli = 0;
    if (level > 0.0f) {
        lvl_milli = (level >= 1.0f) ? 1000 : (int)(level * 1000.0f + 0.5f);
    }
    LONG packed = ((LONG)id << 16) | (LONG)lvl_milli;
    if (id == RENHDRUM_TRIG_OFF) {
        if (InterlockedCompareExchange(&rh_preset_manual[side], 0, 0) != 0) {
            rh_dir_resync_side(side);
        }
        if (InterlockedCompareExchange(&rh_presets_ready, 0, 0) != 0) {
            InterlockedExchange(&rh_preset_packed[side], packed);
            InterlockedIncrement(&rh_preset_gen[side]);
        }
        InterlockedExchange(&rh_preset_manual[side], 0);
    } else {
        if (InterlockedCompareExchange(&rh_presets_ready, 0, 0) != 0) {
            InterlockedExchange(&rh_preset_packed[side], packed);
            InterlockedExchange(&rh_preset_manual[side], 1);
            InterlockedIncrement(&rh_preset_gen[side]);
        } else {
            InterlockedExchange(&rh_preset_manual[side], 1);
        }
    }
}

int rh_hd_triggers_on(void) {
    rh_load();
    AcquireSRWLockShared(&rh_store_lock);
    int on = rh_store_get_locked("dualsense_haptics", 1) != 0 &&
             rh_store_get_locked("dualsense_hd_haptics", 1) != 0 &&
             rh_store_get_locked("dualsense_hd_triggers", 1) != 0;
    ReleaseSRWLockShared(&rh_store_lock);
    return on ? 1 : 0;
}

void rh_option_reset(void) {
    rh_load();
    int32_t res = RENHDRUM_ERR_INVALID_ARG;
    int prev_triggers = 1;
    int prev_fly = 4;
    AcquireSRWLockExclusive(&rh_store_lock);
    prev_triggers = rh_store_get_locked("dualsense_hd_triggers", 1) != 0 ? 1 : 0;
    prev_fly = rh_fly_trig_mode();
    if (rh_store && rh.store_reset) {
        res = rh.store_reset(rh_store);
    }
    ReleaseSRWLockExclusive(&rh_store_lock);
    if (res != RENHDRUM_OK) return;

    InterlockedExchange(&rh_trig_strength_pct, 100);
    InterlockedExchange(&rh_fly_trig_strength_pct, 100);
    InterlockedExchange(&rh_trig_sens, 1);
    if (rh.tri_set_sensitivity) {
        for (int i = 0; i < RH_MAX_PADS; i++) {
            RhDsSlot *slot = &rh_ds_slots[i];
            AcquireSRWLockShared(&slot->lock);
            for (int s = 0; s < 2; s++) {
                if (slot->tri[s]) rh.tri_set_sensitivity(slot->tri[s], 1);
                if (slot->trig_test.tri[s]) rh.tri_set_sensitivity(slot->trig_test.tri[s], 1);
            }
            ReleaseSRWLockShared(&slot->lock);
        }
        AcquireSRWLockShared(&rh_fly_slot.lock);
        for (int s = 0; s < 2; s++) {
            if (rh_fly_slot.tri[s]) rh.tri_set_sensitivity(rh_fly_slot.tri[s], 1);
            if (rh_fly_slot.trig_test.tri[s]) rh.tri_set_sensitivity(rh_fly_slot.trig_test.tri[s], 1);
        }
        ReleaseSRWLockShared(&rh_fly_slot.lock);
        AcquireSRWLockShared(&rh_xb_lock);
        for (int s = 0; s < 2; s++) {
            if (rh_xb_tri[s]) rh.tri_set_sensitivity(rh_xb_tri[s], 1);
            if (rh_xb_trig_test.tri[s]) rh.tri_set_sensitivity(rh_xb_trig_test.tri[s], 1);
        }
        ReleaseSRWLockShared(&rh_xb_lock);
    }
    rh_set_enabled(1);
    if (!prev_triggers || prev_fly != 4) {
        if (!prev_triggers) hos_log("renhdrum: hd triggers on");
        if (prev_fly != 4) hos_log("renhdrum: flydigi triggers 4");
        rh_dir_resync_side(0);
        rh_dir_resync_side(1);
    }
    rh_apply_settings_live();
    rh_ini_save();
}

/* ---- HD Haptics+ thin wrappers (TriggerDirector, Game Audio, SoundTable) ---- */
int rh_trigger_director_ok(void) {
    if (InterlockedCompareExchange(&rh_load_tried_fast, 0, 0) == 0) rh_load();
    return InterlockedCompareExchange(&rh_director_ready, 0, 0) != 0 ? 1 : 0;
}

int rh_trigger_item_rules(const char *rules) {
    if (!rules) return RENHDRUM_ERR_NULL_PTR;
    rh_load();
    int res = 0;
    AcquireSRWLockExclusive(&rh_store_lock);
    if (rh_dir && rh.dir_set_item_rules) {
        res = (int)rh.dir_set_item_rules(rh_dir, rules);
        if (res >= 0) rh_save_rules_locked(&rh_saved_item_rules, rules);
    }
    ReleaseSRWLockExclusive(&rh_store_lock);
    return res;
}

void rh_trigger_item_code(int side, int32_t code) {
    if ((side != 0 && side != 1) || InterlockedCompareExchange(&rh_director_ready, 0, 0) == 0) return;
    AcquireSRWLockShared(&rh_store_lock);
    if (rh_dir && rh.dir_item_by_code) {
        rh.dir_item_by_code(rh_dir, (uint8_t)side, code);
    }
    ReleaseSRWLockShared(&rh_store_lock);
}

void rh_trigger_item(int side, int kind) {
    if ((side != 0 && side != 1) || kind < 0 || kind > 255) return;
    if (InterlockedCompareExchange(&rh_director_ready, 0, 0) == 0) return;
    AcquireSRWLockShared(&rh_store_lock);
    if (rh_dir && rh.dir_item) {
        rh.dir_item(rh_dir, (uint8_t)side, (uint8_t)kind);
    }
    ReleaseSRWLockShared(&rh_store_lock);
}

void rh_trigger_pull(int side, float depth01) {
    if ((side != 0 && side != 1) || InterlockedCompareExchange(&rh_director_ready, 0, 0) == 0) return;
    uint32_t now_ms = rh_now_ms();
    AcquireSRWLockShared(&rh_store_lock);
    if (rh_dir && rh.dir_pull) {
        rh.dir_pull(rh_dir, (uint8_t)side, depth01, now_ms);
    }
    ReleaseSRWLockShared(&rh_store_lock);
}

void rh_trigger_racing(float steer, int accel, int in_race) {
    if (InterlockedCompareExchange(&rh_director_ready, 0, 0) == 0) return;
    if (accel < -1) accel = -1;
    if (accel > 1) accel = 1;
    uint32_t now_ms = rh_now_ms();
    AcquireSRWLockShared(&rh_store_lock);
    if (rh_dir && rh.dir_racing) {
        rh.dir_racing(rh_dir, steer, (int8_t)accel, in_race != 0, now_ms);
    }
    ReleaseSRWLockShared(&rh_store_lock);
}

void rh_trigger_racing_charge(int level) {
    if (InterlockedCompareExchange(&rh_director_ready, 0, 0) == 0) return;
    AcquireSRWLockShared(&rh_store_lock);
    if (rh_dir && rh.dir_racing_charge) {
        rh.dir_racing_charge(rh_dir, (int32_t)level);
    }
    ReleaseSRWLockShared(&rh_store_lock);
}

void rh_trigger_racing_impact(int level) {
    if (InterlockedCompareExchange(&rh_director_ready, 0, 0) == 0) return;
    AcquireSRWLockShared(&rh_store_lock);
    if (rh_dir && rh.dir_racing_impact) {
        rh.dir_racing_impact(rh_dir, (int32_t)level);
    }
    ReleaseSRWLockShared(&rh_store_lock);
}

#define RH_BRIDGE_VERSION_STRING "0.9.1"
const char *rh_bridge_version(void) { return RH_BRIDGE_VERSION_STRING; }
uint32_t rh_bridge_abi_major(void) { return (uint32_t)RENHDRUM_VERSION >> 16; }

void rh_trigger_external(int side, int on) {
    if (side != 0 && side != 1) return;
    InterlockedExchange(&rh_trig_external[side], on ? 1 : 0);
    if (InterlockedCompareExchange(&rh_director_ready, 0, 0) != 0) {
        AcquireSRWLockShared(&rh_store_lock);
        if (rh_dir && rh.dir_owner_set) {
            rh.dir_owner_set(rh_dir, (uint8_t)side,
                             on ? RENHDRUM_TRIGGER_OWNER_EXTERNAL : RENHDRUM_TRIGGER_OWNER_RENHDRUM);
        }
        ReleaseSRWLockShared(&rh_store_lock);
    }
    if (!on) return;

    /* Hand-over to the game: if RenHDrum is currently holding force on this side, send one Off release
       (USB via send_effect, BT 0x36 via one-shot bt_release_once). If free, send nothing so we do not
       overwrite an effect the game just wrote. */
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        void *joy = NULL;
        int send_usb_off = 0;

        AcquireSRWLockExclusive(&slot->tri_lock);
        AcquireSRWLockExclusive(&slot->lock);
        if (slot->active && slot->trig_held[side]) {
            slot->trig_held[side] = 0;
            slot->dir_active[side] = 0;
            slot->preset_active[side] = 0;
            slot->pulse_until_ms[side] = 0;
            slot->tri_last_valid[side] = 0;
            int bt36 = slot->bt_report36;
            joy = slot->joy;
            AcquireSRWLockExclusive(&slot->dsp_lock);
            slot->bt_effect_set[side] = 0;
            if (bt36) slot->bt_release_once[side] = 1;
            ReleaseSRWLockExclusive(&slot->dsp_lock);
            send_usb_off = (!bt36 && joy != NULL);
        }
        ReleaseSRWLockExclusive(&slot->lock);

        if (send_usb_off && rh.hd_trigger_block && sdl.send_effect) {
            uint8_t blk[RENHDRUM_DS5_EFFECTS_SIZE];
            if (rh.hd_trigger_block(side, NULL, blk) == RENHDRUM_OK) {
                sdl.send_effect(joy, blk, RENHDRUM_DS5_EFFECTS_SIZE);
            }
        }
        ReleaseSRWLockExclusive(&slot->tri_lock);
    }
}

void rh_trigger_ammo(int side, int32_t n) {
    if ((side != 0 && side != 1) || InterlockedCompareExchange(&rh_director_ready, 0, 0) == 0) return;
    AcquireSRWLockShared(&rh_store_lock);
    if (rh_dir && rh.dir_ammo) {
        rh.dir_ammo(rh_dir, (uint8_t)side, n);
    }
    ReleaseSRWLockShared(&rh_store_lock);
}

void rh_trigger_intent(int side, int intent, float level) {
    if ((side != 0 && side != 1) || intent < 0 || intent > 255) return;
    if (InterlockedCompareExchange(&rh_director_ready, 0, 0) == 0) return;
    uint32_t now_ms = rh_now_ms();
    AcquireSRWLockShared(&rh_store_lock);
    if (rh_dir && rh.dir_intent) {
        rh.dir_intent(rh_dir, (uint8_t)side, (uint8_t)intent, level, now_ms);
    }
    ReleaseSRWLockShared(&rh_store_lock);
}

int rh_game_audio_route(int cls) {
    if (InterlockedCompareExchange(&rh_load_tried_fast, 0, 0) == 0) rh_load();
    if (!rh.game_audio_route) return RENHDRUM_ROUTE_MAIN;
    int mask = 0;
    int any = 0;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->dsp_lock);
        if (slot->dsp) {
            AcquireSRWLockShared(&rh_store_lock);
            int32_t r = rh.game_audio_route(slot->dsp, rh_store, (int32_t)cls);
            ReleaseSRWLockShared(&rh_store_lock);
            if (r > 0) mask |= (int)r;
            any = 1;
        }
        ReleaseSRWLockShared(&slot->dsp_lock);
    }
    if (!any) {
        AcquireSRWLockShared(&rh_store_lock);
        int32_t r = rh.game_audio_route(NULL, rh_store, (int32_t)cls);
        ReleaseSRWLockShared(&rh_store_lock);
        if (r > 0) mask = (int)r;
    }
    return mask > 0 ? mask : RENHDRUM_ROUTE_MAIN;
}

int rh_game_audio_push(uint32_t voice_id, int cls, const float *pcm, size_t frames, int channels, int rate) {
    if (!rh.game_audio_push || !pcm || frames == 0) return 0;
    if (InterlockedCompareExchange(&rh_enabled, 1, 1) == 0) return 0;
    int pushed = 0;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->dsp_lock);
        if (slot->dsp) {
            if (rh.game_audio_push(slot->dsp, voice_id, (int32_t)cls, pcm, frames, (int32_t)channels, (int32_t)rate) == RENHDRUM_OK) {
                pushed++;
            }
        }
        ReleaseSRWLockShared(&slot->dsp_lock);
    }
    return pushed;
}

void rh_game_audio_headphones(int plugged) {
    if (!rh.game_audio_headphones) return;
    int32_t p = plugged ? 1 : 0;
    for (int i = 0; i < RH_MAX_PADS; i++) {
        RhDsSlot *slot = &rh_ds_slots[i];
        AcquireSRWLockShared(&slot->dsp_lock);
        if (slot->dsp) {
            rh.game_audio_headphones(slot->dsp, p);
        }
        ReleaseSRWLockShared(&slot->dsp_lock);
    }
}

int rh_sound_table_add_bars(const uint8_t *bytes, size_t len) {
    if (!bytes) return RENHDRUM_ERR_NULL_PTR;
    rh_load();
    int res = 0;
    AcquireSRWLockShared(&rh_store_lock);
    if (rh_snd_tbl && rh.snd_add_bars) {
        res = (int)rh.snd_add_bars(rh_snd_tbl, bytes, len);
    }
    ReleaseSRWLockShared(&rh_store_lock);
    return res;
}

int rh_sound_table_rules(const char *rules) {
    if (!rules) return RENHDRUM_ERR_NULL_PTR;
    rh_load();
    int res = 0;
    AcquireSRWLockExclusive(&rh_store_lock);
    if (rh_snd_tbl && rh.snd_set_rules) {
        res = (int)rh.snd_set_rules(rh_snd_tbl, rules);
        if (res >= 0) rh_save_rules_locked(&rh_saved_snd_rules, rules);
    }
    ReleaseSRWLockExclusive(&rh_store_lock);
    return res;
}

int rh_sound_classify(const uint8_t *wave_head, size_t len) {
    if (!wave_head || InterlockedCompareExchange(&rh_snd_tbl_ready, 0, 0) == 0) {
        return RENHDRUM_SND_NONE;
    }
    int cls = RENHDRUM_SND_NONE;
    AcquireSRWLockShared(&rh_store_lock);
    if (rh_snd_tbl && rh.snd_classify_wave) {
        cls = (int)rh.snd_classify_wave(rh_snd_tbl, wave_head, len);
    }
    ReleaseSRWLockShared(&rh_store_lock);
    return cls;
}

int rh_sound_name_of(uint32_t crc, char *buf, size_t n) {
    if (buf && n > 0) buf[0] = '\0';
    if (!buf || n == 0 || InterlockedCompareExchange(&rh_snd_tbl_ready, 0, 0) == 0) {
        return 0;
    }
    int len = 0;
    AcquireSRWLockShared(&rh_store_lock);
    if (rh_snd_tbl && rh.snd_name_of) {
        len = (int)rh.snd_name_of(rh_snd_tbl, crc, buf, n);
    }
    ReleaseSRWLockShared(&rh_store_lock);
    return len;
}

int rh_test_rumble(uint32_t duration_ms) {
    if (InterlockedCompareExchange(&rh_enabled, 1, 1) == 0) return 0;
    if (!rh_load()) return 0;
    if (duration_ms < 80u) duration_ms = 180u;
    if (duration_ms > 400u) duration_ms = 400u;
    const int64_t now_us = hos_now_ns() / 1000;
    const LONG64 prev_until = InterlockedExchange64(&rh_test_until_us, 0);
    if (prev_until > now_us) {
        /* Rapid re-press: briefly zero both sides so DSP gets a crisp rising edge. */
        rh_vibration(0, 0.0f, 160.0f, 0.0f, 320.0f);
        rh_vibration(1, 0.0f, 160.0f, 0.0f, 320.0f);
    }
    const LONG alt = InterlockedIncrement(&rh_test_pulse_toggle) & 1;
    const float fl = alt ? 185.0f : 160.0f;
    const float fh = alt ? 350.0f : 320.0f;
    InterlockedExchange64(&rh_test_until_us, now_us + (LONG64)duration_ms * 1000LL);
    int l = rh_vibration(0, 0.85f, fl, 0.70f, fh);
    int r = rh_vibration(1, 0.85f, fl, 0.70f, fh);
    if (l || r) {
        rh_trigger_test_start();
        return 1;
    }
    InterlockedExchange64(&rh_test_until_us, 0);
    return 0;
}
