#ifndef RENHDRUM_H
#define RENHDRUM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RENHDRUM_VERSION 0x000901

#define RENHDRUM_OK 0
#define RENHDRUM_ERR_NULL_PTR -1
#define RENHDRUM_ERR_INVALID_ARG -2
#define RENHDRUM_ERR_DECODE_FAILED -3
#define RENHDRUM_ERR_ABI_MISMATCH -4
#define RENHDRUM_ERR_INTERNAL -5

typedef struct RenHdcSettings {
    bool enabled;
    int32_t usb_interval_ms;
    int32_t bluetooth_level; /* 1-4 (1 = NULL config default; Standard preset / options sets 4) */
    bool usb_auto_slow;
    bool sync_to_input;
    bool click_pulse;
    bool sync_bluetooth;
    bool usb_no_queue;
    int32_t usb_pause_ms;
    bool envelope_5ms;
    bool frequency_in_packet;
    bool frequency_both_bands;
    bool bt_after_input;
    bool crisp_notes;
    bool bt_crisp_notes;
    bool bt_fast;
} RenHdcSettings;

typedef struct RenHdcConfig {
    bool enable_hd_rumble;
    int32_t hd_rumble_usb_interval_ms;
    int32_t hd_rumble_bluetooth_level;
    bool hd_rumble_usb_auto_slow;
    bool hd_rumble_experimental_usb_no_queue;
    bool hd_rumble_experimental_envelope_5ms;
    bool hd_rumble_experimental_frequency_in_packet;
    bool hd_rumble_experimental_frequency_both_bands;
    bool hd_rumble_experimental_bt_after_input;
    bool hd_rumble_experimental_bt_fast;
    bool hd_rumble_experimental_crisp_notes;
    bool hd_rumble_experimental_bt_crisp_notes;
    bool hd_rumble_experimental_sync_to_input;
    bool hd_rumble_experimental_click_pulse;
    bool hd_rumble_experimental_sync_bluetooth;
    bool hd_rumble_sync_auto_slow;
    float strong_rumble;
    float weak_rumble;
    bool enable_rumble;
    bool enable_adaptive_triggers;
    bool enable_dualsense_haptics;
    int32_t dualsense_haptics_volume;
    bool dualsense_crisp_notes;
    bool dualsense_bt_crisp_notes;
    bool dualsense_hd_haptics_off; /* false = HD Haptics+ on (default): DualSense speaker + triggers (USB and Bluetooth 0x36) */
    bool xbox_trigger_rumble_off;  /* false = Xbox trigger rumble on (default) */
} RenHdcConfig;

typedef struct RenHdSideSample {
    float amp_low;
    float freq_low;
    float amp_high;
    float freq_high;
} RenHdSideSample;

typedef struct RenHdClickSide {
    int32_t kind; /* 0 = DualResonance3Pulse, 1 = SingleWaveResonance */
    int32_t res_high_code;
    int32_t res_low_code;
    int32_t pulse1_code;
    int32_t pulse2_code;
    bool res_high_off;
    bool res_low_off;
    bool pulse1_off;
    bool pulse2_off;
    int32_t amp7;
    int32_t freq7;
    bool freq_is_high;
} RenHdClickSide;

uint32_t renhdrum_version(void);

/* Built-in defaults, overridden by the flag files next to the executable when present. */
int32_t renhdrum_settings_default(RenHdcSettings *out_settings);
int32_t renhdrum_settings_resolve(const RenHdcConfig *config, RenHdcSettings *out_settings);
/* Use this when the host is not Brontide: reads no IPC and no flag files, only `config`. */
/* NULL config gives the built-in defaults; this never reads flag files. */
int32_t renhdrum_settings_resolve_pure(const RenHdcConfig *config, RenHdcSettings *out_settings);

int32_t renhdrum_preset_apply(int32_t kind, RenHdcConfig *config);
int32_t renhdrum_preset_detect(const RenHdcConfig *config, int32_t *out_kind);

/* Settings table + value store (see docs/integration/c-abi-reference.md "Settings table"). */
/* Only meaningful when the host has a game-state layer (it knows what the player is doing).
   Hosts without one hide the row. */
#define RENHDRUM_OPT_NEEDS_GAME_LAYER 1u
/* Only meaningful when the host can feed per-sound game audio to the controller speaker.
   Hosts without that hook hide the row. */
#define RENHDRUM_OPT_NEEDS_GAME_AUDIO 2u
/* Legacy option kept in the table for older hosts and saved files; new hosts hide it. */
#define RENHDRUM_OPT_LEGACY 4u
typedef struct RenHdcOption {
    const char *key;      /* never changes after release */
    const char *label;    /* EN */
    const char *help;     /* EN, may be empty */
    const char *choices;  /* CHOICE kind: "Detailed (5 ms)|Compatible"; else empty */
    int32_t kind;         /* 0 BOOL, 1 PERCENT/INT, 2 CHOICE (value = index) */
    int32_t min, max, step, def;
    uint32_t devices;     /* bit: 1 Switch, 2 DualSense, 4 Xbox, 8 Steam, 16 DualShock 4, 32 Flydigi */
    int32_t tier;         /* 0 Basic, 1 Advanced */
    int32_t link;         /* 0 any, 1 USB only, 2 Bluetooth only */
    int32_t requires_row; /* (not "requires": C++20 keyword) row index that must be non-zero for this row to matter, -1 = none */
    uint32_t flags;       /* RENHDRUM_OPT_* bits */
} RenHdcOption;
const RenHdcOption *renhdrum_options(int32_t *out_count, int32_t *out_stride);

typedef struct RenHdcStore RenHdcStore; /* values; host-owned, not thread-safe */
RenHdcStore *renhdrum_store_create(void); /* recommended defaults */
void renhdrum_store_destroy(RenHdcStore *s);
int32_t renhdrum_store_get(const RenHdcStore *s, const char *key, int32_t *out);
int32_t renhdrum_store_set(RenHdcStore *s, const char *key, int32_t value); /* clamped to [min,max]; unknown key = RENHDRUM_ERR_INVALID_ARG */
int32_t renhdrum_store_reset(RenHdcStore *s);
int32_t renhdrum_store_is_recommended(const RenHdcStore *s, bool *out);
int32_t renhdrum_store_to_config(const RenHdcStore *s, RenHdcConfig *out);
/* Intensity (`gain`) + weak-rumble lift (`low_boost`) of the store applied to one amplitude 0..1. */
float renhdrum_store_shape_amplitude(const RenHdcStore *s, float amplitude);

/* Xbox "Direct" mode (store key xbox_mode = 1). Returns a mask: bit 0 = send grips out_motors4[0..2]
   (SDL_RumbleJoystick, 2000 ms), bit 1 = send triggers out_motors4[2..4] (SDL_RumbleJoystickTriggers,
   2000 ms), 0 = nothing to send, <0 = error. Pass raw game amplitudes; gain / low_boost / xbox_* come
   from the store. `triggers`: the pad has trigger motors the host drives.
   One handle per pad; push and tick may run on different threads. */
typedef struct RenHdcXboxDirect RenHdcXboxDirect;
RenHdcXboxDirect *renhdrum_xbox_direct_create(void);
void renhdrum_xbox_direct_destroy(RenHdcXboxDirect *d);
int32_t renhdrum_xbox_direct_push(
    RenHdcXboxDirect *d,
    const RenHdcStore *s,
    int64_t now_us,
    bool is_right,
    float low_amp,
    float high_amp,
    bool triggers,
    uint16_t *out_motors4
);
/* Host timer: when a burst ends, returns the settled motor values (same mask). */
int32_t renhdrum_xbox_direct_tick(RenHdcXboxDirect *d, int64_t now_us, bool triggers, uint16_t *out_motors4);

int32_t renhdrum_encode_standard_side(
    float low_freq,
    float low_amp,
    float high_freq,
    float high_amp,
    uint8_t *out_bytes4
);

int32_t renhdrum_encode_standard_packet(
    float left_lf,
    float left_la,
    float left_hf,
    float left_ha,
    float right_lf,
    float right_la,
    float right_hf,
    float right_ha,
    uint8_t *out_bytes8
);

int32_t renhdrum_amfm_game_amplitude(int32_t code, float *out_amp);
int32_t renhdrum_amfm_code(float game_amp);
int32_t renhdrum_amfm_freq7(int32_t high, float freq);
int32_t renhdrum_amfm_amp7(float game_amplitude);
int32_t renhdrum_amfm_preset_code(int32_t high, int32_t freq7);

int32_t renhdrum_amfm_pack_three(
    int32_t lo0,
    int32_t hi0,
    int32_t lo1,
    int32_t hi1,
    int32_t lo2,
    int32_t hi2,
    uint32_t *out_val
);

int32_t renhdrum_amfm_pack_three_7bit(
    int32_t high,
    int32_t is_fm,
    int32_t value7,
    int32_t lo1,
    int32_t hi1,
    int32_t lo2,
    int32_t hi2,
    uint32_t *out_val
);

int32_t renhdrum_amfm_pack_two_14bit(
    int32_t high,
    int32_t freq7,
    int32_t amp7,
    int32_t other0,
    int32_t lo1,
    int32_t hi1,
    uint32_t *out_val
);

int32_t renhdrum_amfm_pack_two_14bit_level(
    int32_t high,
    int32_t freq7,
    float game_amplitude,
    int32_t other0,
    int32_t lo1,
    int32_t hi1,
    uint32_t *out_val
);

int32_t renhdrum_amfm_pack_two_14bit_reach(
    int32_t high,
    int32_t freq7,
    float game_amplitude,
    int32_t reach_code,
    float other_amplitude,
    int32_t lo1,
    int32_t hi1,
    uint32_t *out_val
);

int32_t renhdrum_amfm_is_three_sample_side(const uint8_t *in_bytes4);

int32_t renhdrum_click_amp4(float amplitude);
int32_t renhdrum_click_amp7(float amplitude);
int32_t renhdrum_click_build_packet(float amp_l, float amp_r, uint8_t *out_packet10);

int32_t renhdrum_click_encode_side(const RenHdClickSide *side, uint8_t *out_bytes4);
int32_t renhdrum_click_decode_side(const uint8_t *in_bytes4, RenHdClickSide *out_side);
int32_t renhdrum_click_is_dual_wave_side(const uint8_t *in_bytes4);
int32_t renhdrum_click_is_click_packet(const uint8_t *in_bytes10);

float renhdrum_crisp_slot_gain(int32_t slots_since_onset);
int32_t renhdrum_crisp_apply(
    const RenHdSideSample *s,
    float gain,
    RenHdSideSample *out_sample,
    int32_t *out_capped
);
int32_t renhdrum_crisp_shape_slot(
    int32_t *slots_since_onset,
    const RenHdSideSample *s,
    RenHdSideSample *out_sample,
    int32_t *out_onset,
    int32_t *out_capped
);

/* Opaque pointer types for stateful engines */
typedef struct RenHdcEngine RenHdcEngine;
typedef struct RenHdcDualSenseDsp RenHdcDualSenseDsp;
typedef struct RenHdcXboxRumble RenHdcXboxRumble;

/* Thread safety: never call a handle's destroy in parallel with any other call on the same handle. */
RenHdcEngine *renhdrum_engine_create(bool is_bluetooth, bool is_pro_controller);
void renhdrum_engine_destroy(RenHdcEngine *engine);
int32_t renhdrum_engine_apply_settings(RenHdcEngine *engine, const RenHdcSettings *settings);
int32_t renhdrum_engine_push_sample(
    RenHdcEngine *engine,
    int64_t now_us,
    float left_al,
    float left_fl,
    float left_ah,
    float left_fh,
    float right_al,
    float right_fl,
    float right_ah,
    float right_fh
);
int32_t renhdrum_engine_push_half_sample(
    RenHdcEngine *engine,
    int64_t now_us,
    bool is_right,
    float al,
    float fl,
    float ah,
    float fh
);
int32_t renhdrum_engine_tick(RenHdcEngine *engine, int64_t now_us, uint8_t *out_packet10);

// volume_percent (clamped 10..100) is the final output gain; the core already applies it.
// The host must NOT scale samples again before pushing them. The core exports no volume
// setter yet: to change it, destroy and re-create the DSP object (no need to reopen the
// audio stream). If the Brontide-App config is present in shared memory, it overrides both arguments.
RenHdcDualSenseDsp *renhdrum_dualsense_dsp_create(int32_t volume_percent, bool crisp_notes);
void renhdrum_dualsense_dsp_destroy(RenHdcDualSenseDsp *dsp);
int32_t renhdrum_dualsense_dsp_set_target(
    RenHdcDualSenseDsp *dsp,
    float left_al,
    float left_fl,
    float left_ah,
    float left_fh,
    float right_al,
    float right_fl,
    float right_ah,
    float right_fh
);
int32_t renhdrum_dualsense_dsp_set_half_target(
    RenHdcDualSenseDsp *dsp,
    bool is_right,
    float al,
    float fl,
    float ah,
    float fh
);
/* Speaker channel (USB channel 1 and Bluetooth 0x36 Opus) level 0..100 percent; 0 = off (default). */
#define RENHDRUM_HD_HAPTICS_SPEAKER_PERCENT 60
int32_t renhdrum_dualsense_dsp_set_speaker(RenHdcDualSenseDsp *dsp, int32_t percent);
/* Allow real game audio (renhdrum_game_audio_*) when speaker level is 0; taps and material sounds stay off. 0 = off (default). */
int32_t renhdrum_dualsense_dsp_set_game_speaker(RenHdcDualSenseDsp *dsp, int32_t on);
/* out_interleaved_4ch must hold frame_count * 4 floats. */
int32_t renhdrum_dualsense_dsp_fill_f32(
    RenHdcDualSenseDsp *dsp,
    float *out_interleaved_4ch,
    size_t frame_count
);
/* DualSense over Bluetooth: one HID output report 0x32 every RENHDRUM_DS5_BT_PERIOD_NS.
   Report layout from SAxense by egormanga (https://apps.sdore.me/SAxense). */
#define RENHDRUM_DS5_BT_REPORT_SIZE 142
#define RENHDRUM_DS5_BT_PERIOD_NS 10666666ULL
#define RENHDRUM_DS5_BT_BUFFER_LENGTH_DEFAULT 64 /* was 0xFF up to 0.8.x (longer delay) */
/* out_report142 must be a buffer of at least 142 bytes (RENHDRUM_DS5_BT_REPORT_SIZE).
   buffer_length fills packet 0x11 byte 5 (report byte 9): how much the controller buffers before
   playing. The default matches report 0x36; pass 0xFF to get the 0.8.x behaviour back. */
int32_t renhdrum_dualsense_dsp_build_bt_report(
    RenHdcDualSenseDsp *dsp,
    uint8_t buffer_length,
    uint8_t *out_report142
);
/* DualSense over Bluetooth, combined report 0x36 (rumble + adaptive triggers + speaker), one per
   RENHDRUM_DS5_BT_PERIOD_NS. The speaker is one Opus frame (200 bytes) per report, on while HD Haptics+ is on
   (the core turns it on by itself if the host never called renhdrum_dualsense_dsp_set_speaker; hosts should
   call it on Bluetooth too). Layout after Enhanced-PS5-DualSense-Haptics-Bridge (MIT, ragnarok179).
   state47_or_null: 47-byte block (byte 0 bits 0x04 R2 / 0x08 L2, R2 effect [10..21], L2 [21..32]);
   NULL = triggers untouched. seq is reserved/unused. out_report398 needs 398 bytes.
   Returns 1 = send out_report398, 0 = nothing to send (rumble + triggers idle over 2 s), < 0 on error. */
#define RENHDRUM_DS5_BT36_REPORT_SIZE 398
int32_t renhdrum_dualsense_dsp_build_bt36_report(
    RenHdcDualSenseDsp *dsp,
    const uint8_t *state47_or_null,
    uint8_t seq,
    uint8_t *out_report398
);
/* Controller speaker game audio (USB channel 1 and Bluetooth 0x36 Opus).
   Host feeds per-sound PCM tagged with a class; core resamples to 48 kHz, high-passes (~250 Hz),
   ducks by priority, anti-spams rapid pickups/UI, mixes with tap audio, and soft-limits.
   Thread safety and locking:
   - renhdrum_game_audio_push: call from the game or audio-decode thread. Takes a short internal
     mutex on `dsp`; zero heap allocations after the first push.
   - renhdrum_dualsense_dsp_fill_f32 / build_bt36_report: call from the host audio or BT thread.
     Takes the same short internal mutex on `dsp`.
   - renhdrum_game_audio_headphones: lock-free (atomic bool); safe from any thread (e.g. HID thread).
   - renhdrum_game_audio_route: reads atomic flags on `dsp` (lock-free when `store != NULL`; short
     mutex on `dsp` when `store == NULL`). `store` itself is host-owned and not thread-safe.
     Call before mixing a sound into the host's main audio output.
   - renhdrum_game_audio_sync_store: call from the UI or game thread when settings change; takes
     a short mutex on `dsp` (read-only on `store`). */
#define RENHDRUM_SND_NONE       0
#define RENHDRUM_SND_DEVICE     1  /* handheld device / radio / companion */
#define RENHDRUM_SND_WEAPON     2  /* bow draw, reload, dry fire, weapon mechanics */
#define RENHDRUM_SND_HIT        3  /* block, parry, collision, hit confirmation */
#define RENHDRUM_SND_PICKUP     4  /* item / coin / bolt pickup */
#define RENHDRUM_SND_UI         5  /* short menu / HUD chime */
#define RENHDRUM_SND_ALERT      6  /* low health, nearly broken weapon, attack warning */
#define RENHDRUM_SND_ENV        7  /* environment, rain, water */
#define RENHDRUM_SND_INSTRUMENT 8  /* handheld musical instrument */
#define RENHDRUM_SND_RACE       9  /* countdown, lap chime */
#define RENHDRUM_SND_DRIFT     10  /* drift sparks, rail grind, wall ride */

#define RENHDRUM_SND_OFF  0
#define RENHDRUM_SND_PAD  1  /* Controller only (auto-falls back to main if unavailable) */
#define RENHDRUM_SND_BOTH 2  /* Both main and controller */

#define RENHDRUM_ROUTE_MAIN 1  /* bit 0: mix into host main speaker */
#define RENHDRUM_ROUTE_PAD  2  /* bit 1: push to controller speaker */

int32_t renhdrum_game_audio_sync_store(RenHdcDualSenseDsp *dsp, const RenHdcStore *store);
/* Experimental: one short recorded sound on the controller speaker for a surface the player touches. Needs option
   dualsense_material_sounds (default 0) synced with renhdrum_game_audio_sync_store, and the speaker on. A new sound
   replaces the previous one; real game audio always wins. level 0..1. Short mutex on `dsp`, no allocation.
   Returns 1 = started, 0 = silent (option or speaker off, level 0, game sound playing), < 0 on error. */
#define RENHDRUM_MATERIAL_METAL  0
#define RENHDRUM_MATERIAL_WOOD   1
#define RENHDRUM_MATERIAL_STONE  2
#define RENHDRUM_MATERIAL_SAND   3
#define RENHDRUM_MATERIAL_GRAVEL 4
#define RENHDRUM_MATERIAL_GRASS  5
#define RENHDRUM_MATERIAL_SNOW   6
#define RENHDRUM_MATERIAL_WATER  7
#define RENHDRUM_MATERIAL_COUNT  8
int32_t renhdrum_dualsense_dsp_play_material(RenHdcDualSenseDsp *dsp, int32_t material, float level);
/* Returns bitmask RENHDRUM_ROUTE_MAIN (1) / RENHDRUM_ROUTE_PAD (2); `dsp` or `store` may be NULL. */
int32_t renhdrum_game_audio_route(
    const RenHdcDualSenseDsp *dsp,
    const RenHdcStore *store,
    int32_t cls
);
/* Push in real time (~5 ms chunks); each voice keeps only a ~170 ms ring buffer — never dump a multi-second file in one call. */
int32_t renhdrum_game_audio_push(
    RenHdcDualSenseDsp *dsp,
    uint32_t voice_id,
    int32_t cls,
    const float *mono_or_stereo,
    size_t frames,
    int32_t channels,
    int32_t rate
);
int32_t renhdrum_game_audio_headphones(RenHdcDualSenseDsp *dsp, int32_t plugged);

/* Sound-shaped haptics for DualSense (USB channels 2/3 and Bluetooth 0x32 / 0x36).
   Samples are mono 48 kHz float PCM. Call renhdrum_touch_look once per sound clip when queued
   (never on the audio thread), then start a voice with renhdrum_dualsense_dsp_touch_hit and feed
   samples via renhdrum_dualsense_dsp_touch_push (pre-push at least 1024 samples before fill_f32
   or build_bt36_report drains them; each of the 4 voices holds a fixed 8192-sample ring buffer
   with zero runtime allocation). Not used on Steam Controller grip handles. */
typedef struct RenHdcTouchInfo {
    float low;
    float hz;
    int32_t tail_ms;
    int32_t hit_ms;
    float sound;
    float grain;
} RenHdcTouchInfo;
/* Measure one mono 48 kHz clip once (off the audio thread). Returns RENHDRUM_OK (0) or RENHDRUM_ERR_NULL_PTR. */
int32_t renhdrum_touch_look(const float *x, size_t n, RenHdcTouchInfo *out);
/* Start a sound-shaped voice (wait_ms clamped to 0..2000; non-finite or negative fixed treated as 0).
   Returns a positive voice id, 0 if nothing will play, or RENHDRUM_ERR_NULL_PTR. */
int32_t renhdrum_dualsense_dsp_touch_hit(
    RenHdcDualSenseDsp *dsp,
    const RenHdcTouchInfo *info,
    int32_t wait_ms,
    float fixed
);
/* Push mono 48 kHz samples into an active voice's ring buffer (pre-push at least 1024 samples).
   Returns samples accepted, 0 when id is unknown or finished, or RENHDRUM_ERR_NULL_PTR. */
int32_t renhdrum_dualsense_dsp_touch_push(
    RenHdcDualSenseDsp *dsp,
    int32_t id,
    const float *x,
    size_t n
);
/* Clear all sound-shaped voices, queues, and smoothing state. Null-safe. */
void renhdrum_dualsense_dsp_touch_reset(RenHdcDualSenseDsp *dsp);

/* BARS / BWAV sound-name table and prefix-to-class classifier.
   Host decompresses .bars.zs (if Zstd-compressed) before calling add_bars; call multiple times
   for multiple BARS files. When multiple AMTA entries share one BWAV, the first name in table
   order is kept. Thread-safe (internal mutex); set up during game load, then query from audio_core
   or game threads. */
typedef struct RenHdcSoundTable RenHdcSoundTable;
RenHdcSoundTable *renhdrum_sound_table_create(void);
void renhdrum_sound_table_destroy(RenHdcSoundTable *t);
/* Returns newly added CRC32 entries (>= 0), or < 0 (RENHDRUM_ERR_DECODE_FAILED on malformed BARS). */
int32_t renhdrum_sound_table_add_bars(RenHdcSoundTable *t, const uint8_t *bytes, size_t len);
/* Rules text: lines "prefix=CLASS" (NONE/DEVICE/WEAPON/HIT/PICKUP/UI/ALERT/ENV/INSTRUMENT/RACE/DRIFT),
   longest prefix wins, '#' comments. Returns active rule count (>= 0), or < 0 on error. */
int32_t renhdrum_sound_table_set_rules(RenHdcSoundTable *t, const char *rules);
/* wave_head: at least 16 bytes starting at "BWAV". Returns RENHDRUM_SND_* (RENHDRUM_SND_NONE if unknown). */
int32_t renhdrum_sound_table_classify_wave(
    const RenHdcSoundTable *t,
    const uint8_t *wave_head,
    size_t len
);
/* Writes NUL-terminated asset name for crc into buf[..buflen]. Returns length excluding NUL (> 0),
   0 if crc is unknown (buf[0] = '\0'), or < 0 on error (RENHDRUM_ERR_INVALID_ARG if buffer too small). */
int32_t renhdrum_sound_table_name_of(
    const RenHdcSoundTable *t,
    uint32_t crc,
    char *buf,
    size_t buflen
);
/* Experimental: Steam Controller (2026) grips, report 0x88, built from iafx's measurements (RenHDrum#5).
   Create with renhdrum_valve_grip_dsp_create[_ex], then use renhdrum_dualsense_dsp_set_half_target and
   renhdrum_dualsense_dsp_destroy on the handle. One report every RENHDRUM_VALVE_GRIP_PERIOD_NS_*.
   build_report returns 1 when vibrating, 0 when silent, 2 (RENHDRUM_VALVE_GRIP_SKIP) when 40 ppm drift
   compensation skips this packet (only if created with drift_compensation = true; do not send, phase
   unchanged), < 0 on error (unknown format -> RENHDRUM_ERR_INVALID_ARG). out_report64: 64 bytes.
   mode_tick evaluates the 0x86 PCM mode keep-alive (on at first vibration, refresh every 3 s or on
   stalled=true, off after 100 ms silence) and writes 0 or 2 reports (4 bytes each) into out_reports8.
   mode_off writes 2 off reports (channels 2 and 5) into out_reports8 for detach/exit paths. */
#define RENHDRUM_VALVE_GRIP_REPORT_SIZE 64
#define RENHDRUM_VALVE_GRIP_FORMAT_MULAW_8K 8
#define RENHDRUM_VALVE_GRIP_FORMAT_MULAW_4K 9
#define RENHDRUM_VALVE_GRIP_PERIOD_NS_8K 3875000ULL
#define RENHDRUM_VALVE_GRIP_PERIOD_NS_4K 7750000ULL
#define RENHDRUM_VALVE_GRIP_SKIP 2
#define RENHDRUM_VALVE_GRIP_MODE_REPORT_SIZE 4
#define RENHDRUM_VALVE_GRIP_MODE_REPORT_COUNT 2
#define RENHDRUM_VALVE_GRIP_MODE_REPORTS_SIZE 8
RenHdcDualSenseDsp *renhdrum_valve_grip_dsp_create(int32_t volume_percent, bool crisp_notes);
RenHdcDualSenseDsp *renhdrum_valve_grip_dsp_create_ex(
    int32_t volume_percent,
    bool crisp_notes,
    bool drift_compensation
);
int32_t renhdrum_valve_grip_build_report(
    RenHdcDualSenseDsp *dsp,
    uint8_t format,
    uint8_t *out_report64
);
int32_t renhdrum_valve_grip_mode_tick(
    RenHdcDualSenseDsp *dsp,
    uint8_t format,
    uint64_t now_ns,
    bool stalled,
    uint8_t *out_reports8
);
int32_t renhdrum_valve_grip_mode_off(
    uint8_t format,
    uint8_t *out_reports8
);
/* Vibration-reactive trigger (one handle per trigger). update: 1 = changed (11 bytes written to
   out11, pack with the DS5 effects state), 0 = unchanged, <0 = error. */
typedef struct RenHdcTriTrigger RenHdcTriTrigger;
RenHdcTriTrigger *renhdrum_tri_trigger_create(void);
void renhdrum_tri_trigger_destroy(RenHdcTriTrigger *h);
int32_t renhdrum_tri_trigger_update(
    RenHdcTriTrigger *h,
    uint32_t now_ms,
    uint8_t depth,
    float amp_low,
    float freq_low,
    float amp_high,
    float freq_high,
    bool fresh,
    uint8_t *out11
);
/* Player is pressing another button (call every tick while held, before update, same clock):
   a streak started strictly before this trigger was held counts as a posture and does not mute;
   a streak started with or after trigger hold (gap > 30 ms starts a new streak) mutes new pulses
   while held and for 500 ms after the last call. */
void renhdrum_tri_trigger_note_action(RenHdcTriTrigger *h, uint32_t now_ms);
/* Xbox trigger rumble from the same state machine (call instead of update on Xbox pads): writes the
   level (0..65535, multiples of 655) to out_level every call; 1 = level changed, 0 = same, <0 = error. */
int32_t renhdrum_tri_trigger_update_xbox(
    RenHdcTriTrigger *h,
    uint32_t now_ms,
    uint8_t depth,
    float amp_low,
    float freq_low,
    float amp_high,
    float freq_high,
    bool fresh,
    uint16_t *out_level
);
/* Enables or disables Xbox reactive trigger kicks on this handle (default: enabled).
   When disabled, renhdrum_tri_trigger_update_xbox writes 0 (returning 1 once if previously
   non-zero); DualSense renhdrum_tri_trigger_update is unaffected. */
int32_t renhdrum_tri_trigger_set_xbox_enabled(RenHdcTriTrigger *h, bool enabled);
/* Scales only the force encoded in an 11-byte DualSense trigger effect (percent clamped to 0..=125).
   0 writes Off, 100 copies in11. In-place calls (in11 == out11) are supported. */
int32_t renhdrum_trigger_scale_force(const uint8_t *in11, int32_t percent, uint8_t *out11);
/* Scales an Xbox trigger motor level by percent (clamped to 0..=125), keeping multiples of 655 on grid. */
uint16_t renhdrum_trigger_scale_xbox(uint16_t level, int32_t percent);
/* Selects the pulse force table: 0 = standard (2/3, 3, 4), 1 = firm (5/6, 6, 7). */
int32_t renhdrum_tri_trigger_set_force_set(RenHdcTriTrigger *h, int32_t set);
/* Selects detection sensitivity: 0 = Low (1.4x thresholds), 1 = Normal (1.0x), 2 = High (0.7x). */
int32_t renhdrum_tri_trigger_set_sensitivity(RenHdcTriTrigger *h, int32_t level);
/* Named Xbox trigger-motor effect shapes (starting points for hand tuning).
   Every shape returns 0 at age_ms >= 3000; output levels are multiples of 655. */
#define RENHDRUM_XTRG_BOW_TENSION     0
#define RENHDRUM_XTRG_BOW_RELEASE     1
#define RENHDRUM_XTRG_WEAPON_DETENT   2
#define RENHDRUM_XTRG_SPRING_COIL     3
#define RENHDRUM_XTRG_JETPACK_VACUUM  4
#define RENHDRUM_XTRG_CONTINUOUS_GRIP 5
int32_t renhdrum_xbox_trigger_effect(int32_t effect, float pull01, uint32_t age_ms, uint16_t *out_level);
/* Shared adaptive trigger presets (Tier 2, one handle per trigger).
   Priority rule (the core does not blend Tier 1 and Tier 2): while a preset is active and non-Off
   (out11[0] != 0x05), the host sends the preset's 11 bytes; when the preset is Off, the host falls
   back to renhdrum_tri_trigger_update as before.
   tick returns 1 = send out11, 0 = nothing to send, < 0 = error (null pointer). */
#define RENHDRUM_TRIG_OFF          0  /* Forced release: smooth free trigger */
#define RENHDRUM_TRIG_TENSION      1  /* Progressive pull: bow, slingshot, charge (caps after 10 s) */
#define RENHDRUM_TRIG_TWO_STAGE    2  /* Two-stage: half-pull aim/mode, break through to fire */
#define RENHDRUM_TRIG_CRISP_SHOT   3  /* Crisp break: semi-auto firearm trigger */
#define RENHDRUM_TRIG_AUTO_FIRE    4  /* Automatic fire: pulsing kick (caps at 5 s) */
#define RENHDRUM_TRIG_EMPTY_SOFT   5  /* Empty soft: dry trigger with light bottom tap */
#define RENHDRUM_TRIG_JAMMED       6  /* Jammed wall: blocked early (caps after 3 s, soft release) */
#define RENHDRUM_TRIG_BRAKE        7  /* Progressive brake: heavier near full pull (caps after 8 s) */
#define RENHDRUM_TRIG_ABS_BRAKE    8  /* ABS brake: pulsed release (falls back to Brake after 4 s) */
#define RENHDRUM_TRIG_WHEELSPIN    9  /* Wheelspin / drift vibration (stops after 5 s) */
#define RENHDRUM_TRIG_THROTTLE     10 /* Throttle pedal: light continuous curve (capped at strength 4) */
#define RENHDRUM_TRIG_HEAVY_LOAD   11 /* Heavy load: carrying weight / raised shield (caps after 12 s) */
#define RENHDRUM_TRIG_IMPACT_PULSE 12 /* One-shot 150 ms impact pulse overlay (>= 80 ms gap) */
#define RENHDRUM_TRIG_ENGINE_ROUGH 13 /* Engine / rough surface vibration (caps after 10 s) */
#define RENHDRUM_TRIG_KNOCK        14 /* One-shot 50 ms feedback push-back (shield block) */
typedef struct RenHdcTriggerPreset RenHdcTriggerPreset;
RenHdcTriggerPreset *renhdrum_trigger_preset_create(void);
void renhdrum_trigger_preset_destroy(RenHdcTriggerPreset *h);
void renhdrum_trigger_preset_set(RenHdcTriggerPreset *h, uint8_t preset_id, float level, uint32_t now_ms);
/* Global force multiplier, percent 1..100 (100 = unchanged). Scales force only, never timing. */
void renhdrum_trigger_preset_set_strength(RenHdcTriggerPreset *h, int32_t percent);
int32_t renhdrum_trigger_preset_tick(RenHdcTriggerPreset *h, uint32_t now_ms, uint8_t *out11);

/* High-level adaptive trigger director (builds on Tier 2 presets, independent L2/R2 sides).
   Host reports player intents or item kind + pull depth + ammo + game rumble; core selects
   presets, handles anti-chatter hold, pulse priority, rumble modulation, and one-shot Off. */
typedef struct RenHdcTriggerDirector RenHdcTriggerDirector;
#define RENHDRUM_INTENT_NONE      0
#define RENHDRUM_INTENT_DRAW      1  /* sustained: pull tension -> TENSION */
#define RENHDRUM_INTENT_AIM       2  /* sustained: aiming notch -> TWO_STAGE */
#define RENHDRUM_INTENT_CHARGE    3  /* sustained: charge / heavy load -> HEAVY_LOAD */
#define RENHDRUM_INTENT_ENGINE    4  /* sustained: engine / spell -> ENGINE_ROUGH */
#define RENHDRUM_INTENT_BRAKE     5  /* sustained: progressive brake -> BRAKE */
#define RENHDRUM_INTENT_THROTTLE  6  /* sustained: light throttle -> THROTTLE */
#define RENHDRUM_INTENT_FIRE      7  /* event: shot/release (one-shot OFF for DRAW; IMPACT_PULSE for AIM/CHARGE) */
#define RENHDRUM_INTENT_EMPTY     8  /* event: dry/empty -> EMPTY_SOFT */
#define RENHDRUM_INTENT_IMPACT    9  /* event: hit/collision -> IMPACT_PULSE */
#define RENHDRUM_INTENT_MENU     10  /* release both triggers immediately; ignore events until another intent */
#define RENHDRUM_INTENT_QUIET    11  /* cutscene / instrument: release both triggers immediately; ignore events */
#define RENHDRUM_INTENT_KNOCK    12  /* event: one hard push-back (shield block) -> KNOCK */

#define RENHDRUM_ITEM_NONE       0
#define RENHDRUM_ITEM_BOW        1  /* slingshot / bow: pull = DRAW by depth, release = FIRE */
#define RENHDRUM_ITEM_AIM_TOOL   2  /* hookshot / grappling tool: pull = AIM, deep >= 0.95 = FIRE + IMPACT */
#define RENHDRUM_ITEM_SPELL      3  /* sustained spell / tool: pull = ENGINE, follows game rumble */
#define RENHDRUM_ITEM_HEAVY      4  /* hammer / heavy weapon: pull = CHARGE, rumble > 0.06 = IMPACT + quake */
#define RENHDRUM_ITEM_GUN        5  /* firearm / charge gun: pull = CHARGE, ammo == 0 = EMPTY */
#define RENHDRUM_ITEM_VEHICLE    6  /* L2 (side 0) = BRAKE, R2 (side 1) = THROTTLE */
#define RENHDRUM_ITEM_KART       7  /* L2 = item notch, R2 = hop / drift tension by steer + Mini/Super/Ultra tiers; host must call racing every input poll */

/* side: 0 = L2, 1 = R2. All setters are null-safe. */
RenHdcTriggerDirector *renhdrum_trigger_director_create(void);
void renhdrum_trigger_director_destroy(RenHdcTriggerDirector *d);
void renhdrum_trigger_director_intent(
    RenHdcTriggerDirector *d,
    uint8_t side,
    uint8_t intent,
    float level,
    uint32_t now_ms
);
void renhdrum_trigger_director_item(
    RenHdcTriggerDirector *d,
    uint8_t side,
    uint8_t kind
);
void renhdrum_trigger_director_item_by_code(
    RenHdcTriggerDirector *d,
    uint8_t side,
    int32_t code
);
int32_t renhdrum_trigger_director_set_item_rules(
    RenHdcTriggerDirector *d,
    const char *rules
);
void renhdrum_trigger_director_pull(
    RenHdcTriggerDirector *d,
    uint8_t side,
    float depth01,
    uint32_t now_ms
);
void renhdrum_trigger_director_ammo(
    RenHdcTriggerDirector *d,
    uint8_t side,
    int32_t n
);
void renhdrum_trigger_director_game_rumble(
    RenHdcTriggerDirector *d,
    float amp01,
    uint32_t now_ms
);
/* Global force multiplier for both triggers, percent 1..100 (100 = unchanged). Force only, never timing. */
void renhdrum_trigger_director_set_strength(RenHdcTriggerDirector *d, int32_t percent);
/* Who drives the DualSense trigger of a side (0 = L2, 1 = R2). With EXTERNAL the director writes no
   trigger packet (0x21/0x25/0x26) for that side, so the game's own adaptive trigger can coexist;
   HD haptics and the speaker keep running. Returns RENHDRUM_OK, RENHDRUM_ERR_NULL_PTR or
   RENHDRUM_ERR_INVALID_ARG (bad side / owner). */
#define RENHDRUM_TRIGGER_OWNER_RENHDRUM 0
#define RENHDRUM_TRIGGER_OWNER_EXTERNAL 1
int32_t renhdrum_trigger_owner_set(RenHdcTriggerDirector *d, uint8_t side, int32_t owner);
/* Reports kart racing inputs (steer in -1..1, accel: -1 = unknown, 0 = off, 1 = held,
   in_race flag, monotonic now_ms). Null-safe. */
void renhdrum_trigger_director_racing(
    RenHdcTriggerDirector *d,
    float steer,
    int8_t accel,
    bool in_race,
    uint32_t now_ms
);
/* Reports the game's real drift charge tier (-1 = timer mode, 0..3 = game-reported mode;
   values > 3 clamp to 3, < 0 act as -1). Null-safe. */
void renhdrum_trigger_director_racing_charge(RenHdcTriggerDirector *d, int32_t level);
/* Reports a kart collision (< 0 = guess from rumble, 0 = game-reported mode, > 0 = jolt held
   triggers now with 300 ms cooldown). Null-safe. */
void renhdrum_trigger_director_racing_impact(RenHdcTriggerDirector *d, int32_t level);
/* Returns 1 = preset bytes written to out11 (send out11; includes one-shot OFF [0x05,0..]),
   0 = nothing to send (if last sent was Off or never sent, host uses Tier 1 renhdrum_tri_trigger_update),
   < 0 = error. */
int32_t renhdrum_trigger_director_tick(
    RenHdcTriggerDirector *d,
    uint8_t side,
    uint32_t now_ms,
    uint8_t *out11
);
/* Advances kart Xbox impulse trigger level for side (0 = L2, 1 = R2).
   Returns 1 = new level written to out_level (multiple of 655, scaled by strength),
   0 = unchanged or side is not RENHDRUM_ITEM_KART, < 0 = error (null pointer / invalid side). */
int32_t renhdrum_trigger_director_tick_xbox(
    RenHdcTriggerDirector *d,
    uint8_t side,
    uint32_t now_ms,
    uint16_t *out_level
);
/* 47-byte DS5EffectsState_t blocks for HD Haptics+ (USB HID and Bluetooth 0x36 state47_or_null: speaker open/release, single-trigger update/off).
   Returns 0 on success, -1 (RENHDRUM_ERR_NULL_PTR) if out47 is NULL. */
#define RENHDRUM_DS5_EFFECTS_SIZE 47
int32_t renhdrum_hd_haptics_speaker_block(int32_t on, uint8_t *out47);
int32_t renhdrum_hd_haptics_trigger_block(
    int32_t is_right,
    const uint8_t *effect11_or_null,
    uint8_t *out47
);
int32_t renhdrum_dualsense_evaluate_triggers(
    uint64_t title_id,
    bool zl_held,
    bool zr_held,
    bool rumble_on,
    int64_t rumble_on_ms,
    int64_t pulse_age_ms,
    uint8_t *out_ds5_effects47
);

RenHdcXboxRumble *renhdrum_xbox_rumble_create(bool is_bluetooth);
/* motors: 2 = pad without trigger motors (triggers folded into grips), 4 = as _create. */
RenHdcXboxRumble *renhdrum_xbox_rumble_create_motors(bool is_bluetooth, int32_t motors);
void renhdrum_xbox_rumble_destroy(RenHdcXboxRumble *rumble);
int32_t renhdrum_xbox_rumble_push_half_sample(
    RenHdcXboxRumble *rumble,
    int64_t now_us,
    bool is_right,
    float low_amp,
    float low_freq,
    float high_amp,
    float high_freq
);
/* out_motors4: left grip, right grip, left trigger, right trigger. Returns 1 when they must be sent now. */
int32_t renhdrum_xbox_rumble_tick(RenHdcXboxRumble *rumble, int64_t now_us, uint16_t *out_motors4);
int32_t renhdrum_xbox_rumble_resend(RenHdcXboxRumble *rumble);
/* Enables or disables LT/RT trigger rumble on this converter (default: enabled).
   When disabled, out_motors4[2..4] stay 0 (not folded into grips). */
int32_t renhdrum_xbox_rumble_set_trigger_rumble(RenHdcXboxRumble *rumble, bool enabled);

/* Experimental: Switch 2 Pro Controller (057E:2069) HD Rumble 2 report 0x02 builder. The core builds the 64-byte
   report (linear amplitude with 0.98 factor across all modes, low band first, 10-bit frequency codes up to 1023,
   amp_ceiling caps both bands combined; default 1002 = the console's 0.98 limit); the host sends it (SDL raw effect over USB, or its own
   Bluetooth link). Emits 3 silent reports after vibration stops or 1 s idle.
   build_report returns 1 when out_report64 must be sent, 0 when nothing to send, < 0 on error. */
typedef struct RenHdcPro2 RenHdcPro2;
#define RENHDRUM_PRO2_REPORT_SIZE 64
#define RENHDRUM_PRO2_PERIOD_US 15000
#define RENHDRUM_PRO2_VID 0x057E
#define RENHDRUM_PRO2_PID 0x2069
#define RENHDRUM_PRO2_AMP_CEILING_DEFAULT 1002
RenHdcPro2 *renhdrum_pro2_create(uint16_t amp_ceiling);
void renhdrum_pro2_destroy(RenHdcPro2 *h);
int32_t renhdrum_pro2_push_half_sample(
    RenHdcPro2 *h,
    int64_t now_us,
    bool is_right,
    float al,
    float fl,
    float ah,
    float fh
);
int32_t renhdrum_pro2_build_report(RenHdcPro2 *h, int64_t now_us, uint8_t *out_report64);
int32_t renhdrum_pro2_silent_report(RenHdcPro2 *h, uint8_t *out_report64);

/* Experimental: one Joy-Con 2 (057E:2066 right, 057E:2067 left; RENHDRUM_DEVICE_JOYCON2). Same encoding and 15 ms
   pacing as the Switch 2 Pro Controller; build_report writes the 33-byte Bluetooth packet (0x00, then this
   half's 16-byte block twice; its first 17 bytes are a complete packet for links that cannot carry 33),
   3 silent packets after vibration stops. The host owns the Bluetooth link.
   A half ignores the other side's samples unless set_solo(true): then it plays the stronger side of each band. */
typedef struct RenHdcJoyCon2 RenHdcJoyCon2;
#define RENHDRUM_JOYCON2_REPORT_SIZE 33
#define RENHDRUM_JOYCON2_PERIOD_US 15000
#define RENHDRUM_JOYCON2_PID_RIGHT 0x2066
#define RENHDRUM_JOYCON2_PID_LEFT 0x2067
RenHdcJoyCon2 *renhdrum_joycon2_create(bool is_right, uint16_t amp_ceiling);
void renhdrum_joycon2_destroy(RenHdcJoyCon2 *h);
int32_t renhdrum_joycon2_set_solo(RenHdcJoyCon2 *h, bool solo);
int32_t renhdrum_joycon2_push_half_sample(
    RenHdcJoyCon2 *h,
    int64_t now_us,
    bool is_right,
    float al,
    float fl,
    float ah,
    float fh
);
/* 1 = send out_report33, 0 = nothing to send, < 0 on error. */
int32_t renhdrum_joycon2_build_report(RenHdcJoyCon2 *h, int64_t now_us, uint8_t *out_report33);
int32_t renhdrum_joycon2_silent_report(RenHdcJoyCon2 *h, uint8_t *out_report33);

/* Experimental: trackpad tones, one frequency per side, 250 ms each, never above 0 dB.
   DECK: feature report 0xEA for 28DE:1205, 65 bytes (leading 0), stronger band of each side.
   TRACKPAD: Steam Controller 2026 trackpads, high band only, output report 0x83 (10 bytes) or 0x82 stop (4 bytes).
   Send exactly the returned number of bytes, never padded. */
typedef struct RenHdcValveTone RenHdcValveTone;
#define RENHDRUM_VALVE_TONE_DECK 1
#define RENHDRUM_VALVE_TONE_TRACKPAD 2
#define RENHDRUM_VALVE_TONE_MAX_SIZE 65
RenHdcValveTone *renhdrum_valve_tone_create(int32_t kind);
void renhdrum_valve_tone_destroy(RenHdcValveTone *h);
int32_t renhdrum_valve_tone_push_half_sample(
    RenHdcValveTone *h,
    int64_t now_us,
    bool is_right,
    float al,
    float fl,
    float ah,
    float fh
);
/* Bytes to send, 0 = nothing due, < 0 on error; call again until 0 (one packet per call). */
int32_t renhdrum_valve_tone_build_report(RenHdcValveTone *h, int64_t now_us, uint8_t *out65);
int32_t renhdrum_valve_tone_stop_report(RenHdcValveTone *h, bool is_right, uint8_t *out65);

/* Experimental: Flydigi Apex 5 series (37D7:2501), 32-byte HID output reports for the vendor collection
   (usage page 0xFFA0, usage 1, 32-byte reports). Grips: feed renhdrum_xbox_rumble_create_motors(true, 2) and pack
   each tick that returns 1 (true = the 20 ms pacing this pad needs, also on a cable: every write delays its input
   reports by about 4 ms). Triggers: pack the 11-byte effects of renhdrum_tri_trigger_update,
   renhdrum_trigger_preset_tick and renhdrum_trigger_director_tick. A trigger effect stays in the pad until it is
   replaced: send both sides with NULL (free trigger) on detach. */
#define RENHDRUM_FLYDIGI_VID 0x37D7
#define RENHDRUM_FLYDIGI_PID_APEX5 0x2501
#define RENHDRUM_FLYDIGI_REPORT_SIZE 32
/* Multiply the two-motor mapper's levels by this (and clamp) before you send them: the mapper stops at 12 % motor
   power, which is tuned for Xbox pads and too weak on this one. The strongest hits then reach about half power. */
#define RENHDRUM_FLYDIGI_GRIP_GAIN 4
int32_t renhdrum_flydigi_rumble_report(const uint16_t *motors4, uint8_t *out_report32);
/* RENHDRUM_ERR_INVALID_ARG: unknown effect mode, nothing written, do not send. */
int32_t renhdrum_flydigi_trigger_report(int32_t is_right, const uint8_t *effect11_or_null, uint8_t *out_report32);
/* Optional check: send the request, then pass each input report (with its report id) to is_apex5.
   1 = Apex 5 series, 0 = not the answer, keep reading, RENHDRUM_ERR_DECODE_FAILED = another Flydigi model. */
int32_t renhdrum_flydigi_info_request(uint8_t *out_report32);
int32_t renhdrum_flydigi_is_apex5(const uint8_t *reply, size_t len);

/* Switch 2 rumble mode: 0 = Switch 1 default / untouched, 2 = Switch 2 Mode 2 translation */
void renhdrum_set_nx2_mode(int32_t mode);

/* Host compiled against this header can use DLL version v (renhdrum_version()). */
#define RENHDRUM_ABI_COMPATIBLE(v) ((((uint32_t)(v)) >> 16) == ((uint32_t)RENHDRUM_VERSION >> 16) && ((uint32_t)(v)) >= (uint32_t)RENHDRUM_VERSION)

#define RENHDRUM_FAMILY_NONE 0
#define RENHDRUM_FAMILY_SWITCH1 1
#define RENHDRUM_FAMILY_SWITCH2 2
#define RENHDRUM_FAMILY_DUALSENSE 3
#define RENHDRUM_FAMILY_DUALSENSE_EDGE 4
#define RENHDRUM_FAMILY_XBOX 5
#define RENHDRUM_FAMILY_STEAM 6
#define RENHDRUM_FAMILY_FLYDIGI 7           /* Apex 5 series, see renhdrum_flydigi_* */
#define RENHDRUM_DEVICE_EXPERIMENTAL 1u
#define RENHDRUM_DEVICE_NO_HD_WRITE 2u      /* never send HD Rumble packets: the pad powers off (057E:2073) */
#define RENHDRUM_DEVICE_COMBINED_JOYCON 4u  /* SDL's virtual Joy-Con pair */
#define RENHDRUM_DEVICE_JOYCON2 8u          /* one Joy-Con 2: renhdrum_joycon2_*, not renhdrum_pro2_* */
typedef struct RenHdcDeviceInfo {
    uint32_t struct_size;       /* host sets sizeof(RenHdcDeviceInfo) */
    int32_t family;
    uint32_t flags;
    int32_t steam_grip_format;  /* RENHDRUM_VALVE_GRIP_FORMAT_* or 0 */
} RenHdcDeviceInfo;
/* RENHDRUM_OK = known family, RENHDRUM_CLAIM_UNSUPPORTED_DEVICE = family NONE (out still filled). */
int32_t renhdrum_device_classify(uint16_t vid, uint16_t pid, RenHdcDeviceInfo *out);

/* Checks that this DLL matches the header the host was built with: same major, header not newer than
   the DLL, exact sizeof for RenHdcConfig and RenHdcSettings, and DLL sizeof >= host for RenHdcOption
   and RenHdcDeviceInfo. Returns RENHDRUM_OK or RENHDRUM_ERR_ABI_MISMATCH (reason on stderr).
   Call RENHDRUM_CHECK_ABI() right after loading the DLL; refuse to use it otherwise. */
int32_t renhdrum_check_abi(
    uint32_t header_version,
    uint32_t sizeof_config,
    uint32_t sizeof_settings,
    uint32_t sizeof_option,
    uint32_t sizeof_device_info
);
#define RENHDRUM_CHECK_ABI() \
    renhdrum_check_abi(RENHDRUM_VERSION, (uint32_t)sizeof(RenHdcConfig), (uint32_t)sizeof(RenHdcSettings), \
                       (uint32_t)sizeof(RenHdcOption), (uint32_t)sizeof(RenHdcDeviceInfo))

/* Writes a privacy-safe plain-text report (DLL version, ABI sizes, supported pads, override flag names as
   set/unset) to `path`, overwriting it. Never contains user name, machine name, serial or personal paths.
   Returns RENHDRUM_OK, RENHDRUM_ERR_NULL_PTR (path NULL) or RENHDRUM_ERR_INVALID_ARG (empty / unwritable). */
int32_t renhdrum_report_write(const char *path);

#define RENHDRUM_CLAIM_OK 0
#define RENHDRUM_CLAIM_UNSUPPORTED_DEVICE 1
#define RENHDRUM_CLAIM_BLOCKED_BY_HOST_DRIVER 2
#define RENHDRUM_CLAIM_RAW_PACKET_REFUSED 3
#define RENHDRUM_CLAIM_AUDIO_ENDPOINT_MISSING 4
#define RENHDRUM_CLAIM_AUDIO_FORMAT_MISMATCH 5
#define RENHDRUM_CLAIM_WINUSB_MI01_REQUIRED 6
#define RENHDRUM_CLAIM_ABI_MISMATCH 7
#define RENHDRUM_CLAIM_NO_HD_WRITE 8
/* Static English text with the fix, never NULL ("Unknown status." for other codes). */
const char *renhdrum_claim_status_text(int32_t code);

/* Supported-device table: every pad the core drives, its actuator type and capabilities. */
#define RENHDRUM_ACTUATOR_NONE 0
#define RENHDRUM_ACTUATOR_LRA_HD 1     /* Switch 1 HD Rumble (linear resonant actuator) */
#define RENHDRUM_ACTUATOR_LRA_HD2 2    /* Switch 2 HD Rumble 2 */
#define RENHDRUM_ACTUATOR_VCM 3        /* DualSense voice-coil */
#define RENHDRUM_ACTUATOR_ERM 4        /* Xbox / DS4 / X360 eccentric rotating mass */
#define RENHDRUM_ACTUATOR_VALVE_LRA 5  /* Steam 2026 grip LRA */
#define RENHDRUM_CAP_USB (1u << 0)                /* works over wired USB */
#define RENHDRUM_CAP_BT (1u << 1)                 /* works over Bluetooth */
#define RENHDRUM_CAP_HD_RUMBLE (1u << 2)          /* HD Rumble / HD Rumble 2 packets */
#define RENHDRUM_CAP_AUDIO_HAPTICS (1u << 3)      /* audio-driven haptics (voice coil, Steam grip) */
#define RENHDRUM_CAP_ERM_4MOTOR (1u << 4)         /* four ERM motors (Xbox style) */
#define RENHDRUM_CAP_ERM_2MOTOR (1u << 5)         /* two ERM motors (DS4 / Xbox 360) */
#define RENHDRUM_CAP_ADAPTIVE_TRIGGERS (1u << 6)  /* variable trigger resistance */
#define RENHDRUM_CAP_SPEAKER (1u << 7)            /* onboard speaker */
#define RENHDRUM_CAP_EXPERIMENTAL (1u << 8)       /* support not fully verified yet */
#define RENHDRUM_CAP_HW_VERIFIED (1u << 9)        /* verified on real hardware */
typedef struct RenHdcSupportedDevice {
    uint16_t vid;
    uint16_t pid;               /* 0 = any PID for this VID (e.g. Microsoft Xbox 0x045E) */
    int32_t family;             /* RENHDRUM_FAMILY_* */
    int32_t actuator;           /* RENHDRUM_ACTUATOR_* */
    uint32_t capabilities;      /* RENHDRUM_CAP_* bitmask */
    const char *name;           /* static NUL-terminated English name */
} RenHdcSupportedDevice;
/* Static table of every supported pad (stride-table shape, like the options table).
   out_count / out_stride are optional (NULL is a no-op); never NULL, no allocation.
   The pad the core refuses (057E:2073 GameCube) is not listed. */
const RenHdcSupportedDevice *renhdrum_supported_devices(int32_t *out_count, int32_t *out_stride);
/* RENHDRUM_CAP_* bitmask for (vid, pid); 0 when the pad is not in the table.
   A row with pid == 0 matches any PID of that VID. */
uint32_t renhdrum_device_capabilities(uint16_t vid, uint16_t pid);

#define RENHDRUM_DEMO_QUICK_PING 0  /* 150 ms tap left, then right: which pad is this slot */
#define RENHDRUM_DEMO_TECH_SHOW 1   /* ~2.4 s: tap, low-band sweep, high-band notes */
#define RENHDRUM_DEMO_CHECKUP 2     /* ~4 s: tap, sweep, 4 notes, 4 strength steps, stop */
/* Sample at t_ms since start. Returns 1 while running (feed both sides into the pad's usual sink:
   engine push_sample, DualSense / Steam set_target, Xbox, Pro 2), 0 once finished (outputs zero),
   <0 on error. */
int32_t renhdrum_demo_sample(int32_t preset, uint32_t t_ms, RenHdSideSample *out_left, RenHdSideSample *out_right);

/* Thread-safe send-rate meter used during checkup tests to record real packet writes. */
typedef struct RenHdTestMeter RenHdTestMeter;
/* Allocates a new meter; free with renhdrum_test_meter_destroy. */
RenHdTestMeter *renhdrum_test_meter_create(void);
/* Frees a meter (NULL is a no-op). */
void renhdrum_test_meter_destroy(RenHdTestMeter *meter);
/* Records one real packet write at monotonic timestamp t_us (NULL is a no-op). */
void renhdrum_test_meter_record(RenHdTestMeter *meter, uint64_t t_us, bool ok);
/* Formats "sent <ok>/<total>, <avg> ms avg, stuck <yes|no>" into out; returns bytes written (<0 on error). */
int32_t renhdrum_test_meter_format(const RenHdTestMeter *meter, char *out, size_t cap);

/* ---- Synthesized effects (renhdrum_fx_*) ----
   The fx block has no output of its own: it makes RenHdSideSample every 5 ms and mixes it with the
   game's HD Rumble sample; feed the result into the usual sink (DualSense DSP, engine, Xbox, Pro 2). */
typedef struct RenHdcFx RenHdcFx;
#define RENHDRUM_FX_DROPPED 0x7FFF0000 /* play/loop swallowed (cooldown, suspend, hands busy); not an error */
#define RENHDRUM_FX_THUD 0u
#define RENHDRUM_FX_TAP 1u
#define RENHDRUM_FX_DOUBLE_TAP 2u
#define RENHDRUM_FX_HIT_TAKEN 3u
#define RENHDRUM_FX_HIT_DEALT 4u
#define RENHDRUM_FX_SWEEP 5u
#define RENHDRUM_FX_SLAM 6u
#define RENHDRUM_FX_LAND 7u
#define RENHDRUM_FX_STEP_LIGHT 8u
#define RENHDRUM_FX_STEP_HEAVY 9u
#define RENHDRUM_FX_GRIT 10u
#define RENHDRUM_FX_CHAIN_PULL 11u
#define RENHDRUM_FX_SNAP 12u
#define RENHDRUM_FX_DRY 13u
#define RENHDRUM_FX_PICKUP 14u
#define RENHDRUM_FX_FANFARE 15u
#define RENHDRUM_FX_HEAL 16u
#define RENHDRUM_FX_HEARTBEAT 17u
#define RENHDRUM_FX_SPLASH 18u
#define RENHDRUM_FX_RUMBLE_DEEP 19u
#define RENHDRUM_FX_SHIMMER 20u
#define RENHDRUM_FX_CRACK 21u
#define RENHDRUM_FX_COLLAPSE 22u
#define RENHDRUM_FX_BUZZ 23u
#define RENHDRUM_FX_LAND_SOFT 24u
#define RENHDRUM_FX_STEP_GRASS 25u
#define RENHDRUM_FX_STEP_SAND 26u
#define RENHDRUM_FX_STEP_WATER 27u
#define RENHDRUM_FX_STEP_METAL 28u
#define RENHDRUM_FX_STEP_WOOD 29u
#define RENHDRUM_FX_STEP_ICE 30u
#define RENHDRUM_FX_STEP_SNOW 31u
#define RENHDRUM_FX_STEP_MUD 32u
#define RENHDRUM_FX_STEP_STONE 33u
#define RENHDRUM_FX_IMP_LIGHT_TAP 34u
#define RENHDRUM_FX_KIND_COUNT 35u
#define RENHDRUM_FX_LOOP_WIND 0u
#define RENHDRUM_FX_LOOP_RAIN 1u
#define RENHDRUM_FX_LOOP_WATER_PRESSURE 2u
#define RENHDRUM_FX_LOOP_ENGINE 3u
#define RENHDRUM_FX_LOOP_HEARTBEAT 4u
#define RENHDRUM_FX_LOOP_TENSION 5u
#define RENHDRUM_FX_LOOP_ICE_SLIDE 6u
#define RENHDRUM_FX_LOOP_WADE 7u
#define RENHDRUM_FX_LOOP_HAIL 8u
#define RENHDRUM_FX_LOOP_COUNT 9u
#define RENHDRUM_FX_STATE_SUSPEND    1u /* menu, instrument, dialog, cutscene, loading, focus lost */
#define RENHDRUM_FX_STATE_HANDS_BUSY 2u /* climbing, swimming, carrying: swallows SWEEP */
#define RENHDRUM_FX_STATE_UNDERWATER 4u /* muffled: less high band, more low band */
#define RENHDRUM_FX_STATE_HARD_MUTE  8u /* menu, focus lost, Effects off: silences curated FX and tone too */
/* family: RENHDRUM_FAMILY_* (Xbox keeps only the low band). NULL on failure. */
RenHdcFx *renhdrum_fx_create(int32_t family);
void renhdrum_fx_destroy(RenHdcFx *fx); /* NULL is a no-op */
/* One-shot. strength 0..1, pan -1 (left)..+1 (right), front -1 (behind)..+1 (ahead).
   Returns voice id >= 0, RENHDRUM_FX_DROPPED, or < 0 on error (unknown kind = RENHDRUM_ERR_INVALID_ARG). */
int32_t renhdrum_fx_play(RenHdcFx *fx, uint32_t kind, float strength, float pan, float front, uint32_t now_ms);
/* Continuous layer: level 0 fades out. Call again to change level/pan. Returns 0, RENHDRUM_FX_DROPPED or < 0. */
int32_t renhdrum_fx_loop(RenHdcFx *fx, uint32_t loop_kind, float level, float pan, uint32_t now_ms);
/* Host state flags (RENHDRUM_FX_STATE_*), report every frame. */
int32_t renhdrum_fx_state(RenHdcFx *fx, uint32_t flags, uint32_t now_ms);
/* Mix once per 5 ms on the output thread. game_l / game_r may be NULL (= silence). */
int32_t renhdrum_fx_mix(RenHdcFx *fx, uint32_t now_ms,
    const RenHdSideSample *game_l, const RenHdSideSample *game_r,
    RenHdSideSample *out_l, RenHdSideSample *out_r);
/* Trigger pulse. Returns 1 and *out_level (0..1) when a new short kick is due for side (0 = L2, 1 = R2):
   host then calls renhdrum_trigger_director_intent(d, side, RENHDRUM_INTENT_IMPACT, level, now_ms). 0 = none. */
int32_t renhdrum_fx_take_trigger_pulse(RenHdcFx *fx, uint8_t side, uint32_t now_ms, float *out_level);
/* Grab hold: on=1 starts (auto-release after 1500 ms; call on=0 before restarting), on=0 releases now.
   Returns 1 if a hold is active after the call, 0 otherwise. */
int32_t renhdrum_fx_grab(RenHdcFx *fx, int32_t on, float level, uint32_t now_ms);
/* While a grab is held returns 1 + *out_level for both triggers (host sends RENHDRUM_INTENT_CHARGE). 0 = none. */
int32_t renhdrum_fx_take_trigger_hold(RenHdcFx *fx, uint8_t side, uint32_t now_ms, float *out_level);
/* Safety helpers, host-chosen keys (up to 64 each).
   gate: 1 = allowed (starts cooldown_ms), 0 = still cooling down.
   settle: returns the settled value (value must stay unchanged for hold_ms to be accepted). */
int32_t renhdrum_fx_gate(RenHdcFx *fx, uint32_t key, uint32_t cooldown_ms, uint32_t now_ms);
int32_t renhdrum_fx_settle(RenHdcFx *fx, uint32_t key, int32_t value, uint32_t hold_ms, uint32_t now_ms);
/* Clean musical tone channel (e.g. Ocarina 5 notes): attack ~18 ms, release ~50 ms, auto-off after 1.8 s.
   Silent on FAMILY_XBOX and STATE_HARD_MUTE; never triggers pulses. */
int32_t renhdrum_fx_tone(RenHdcFx *fx, float lo_amp, float lo_hz, float hi_amp, float hi_hz, float pan, uint32_t now_ms);
/* Curated effects that bypass STATE_SUSPEND (still stopped by STATE_HARD_MUTE) and never trigger pulses. */
int32_t renhdrum_fx_play_curated(RenHdcFx *fx, uint32_t kind, float strength, float pan, uint32_t now_ms);
int32_t renhdrum_fx_loop_curated(RenHdcFx *fx, uint32_t loop_kind, float level, float pan, uint32_t now_ms);

/* Demo preset 3 for renhdrum_demo_sample: one pass over all RENHDRUM_FX_KIND_* (pan left / centre / right
   in turn, ~1 s each, ends by itself; poll it with t_ms like the other presets). */
#define RENHDRUM_DEMO_FX_TOUR 3

#ifdef __cplusplus
}
#endif

#endif /* RENHDRUM_H */
