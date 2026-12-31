/* renhdrum_recomp_bridge.h - Generic RenHDrum 0.9.1 bridge for static recompilations
   Supports Pro Controller (USB & BT), Switch 2 Pro Controller (USB, experimental),
   DualSense / Edge (USB HD Haptics + BT 0x36 Opus), Xbox One S (4 motors, trigger motors playing situation
   accents, + Direct mode), two-motor pads (Xbox 360, trigger-less Xbox pads, DualShock 4: the core folds the
   triggers into the grips), Flydigi Apex 5 (2 motors + force triggers, experimental), synthesized effects (rh_fx_*, off by default), and Steam Controller 2026 grips
   (experimental).
   MIT OR Apache-2.0 / GPL-3.0 compatibility */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "renhdrum.h"

#ifdef __cplusplus
extern "C" {
#endif

int rh_load(void);
/* Call before SDL_Init(). On SDL 3.4.x (3004000..3004999), when renhdrum.dll loads, xbox_enabled is on,
   and SDL_JOYSTICK_RAWINPUT is unset (NULL), sets SDL_JOYSTICK_RAWINPUT="1" and returns 1.
   Leaves all hints untouched (never sets WGI, XInput, DirectInput, or GameInput) and returns 0 otherwise. */
int rh_sdl_hints(void);
void rh_attach(void *pad);
int rh_detach(void *pad);
int rh_vibration(int side, float al, float fl, float ah, float fh);
int rh_vibration_for(void *pad, int side, float al, float fl, float ah, float fh);
void rh_permit(int on);
void rh_cleanup(void);
void rh_shutdown(void);
int rh_is_active(void *pad);
int rh_pad_claimed(int i);
int rh_pad_is_claimed(void *pad);
void rh_set_enabled(int on);
void rh_set_switch_gen(int gen);
const char *rh_status_line(void);
int rh_ds_render_frames(float *out, int frames);

/* Synthesized effects (renhdrum_fx_*, core 0.8.0+). Off by default: rh_vibration then pushes the game's rumble
   straight to the controller as before. On (and the core has the fx functions): the game's rumble is mixed with
   effects every 5 ms. rh_fx_play / rh_fx_loop send to every live effect block (front = 0); the return is how many
   accepted. rh_fx_gate: 1 = allowed (cooldown starts), 0 = cooling down or no effect block. All may be called from
   any thread; they take only the bridge's innermost fx lock. flags: RENHDRUM_FX_STATE_*, report every frame. */
void rh_fx_enable(int on);
int rh_fx_play(uint32_t kind, float strength, float pan);
/* Like rh_fx_play, but skips DualSense slots that can receive sound-shaped haptics (rh_touch_*). */
int rh_fx_play_others(uint32_t kind, float strength, float pan);
int rh_fx_loop(uint32_t loop_kind, float level, float pan);
/* Sound-shaped haptics for DualSense (core 0.9.0+). Requires HD Rumble and effects on; returns 0 on older cores,
   when disabled, or with no DualSense attached. rh_touch_hit returns one host id mapped across all DualSense slots
   (16-entry table; oldest entry evicted when full). rh_touch_push returns the smallest sample count accepted across
   the live slots of that voice. */
int rh_touch_hit(const RenHdcTouchInfo *info, int wait_ms, float fixed);
int rh_touch_push(int id, const float *x, size_t n);
void rh_touch_reset(void);
/* Opt-in speaker mode for hosts using rh_touch_* (default 0: unchanged). When on and dualsense_game_sounds is on,
   the DualSense speaker is opened with tap level 0 plus game_speaker enabled (USB and Bluetooth) when supported. */
void rh_touch_use(int on);
/* Experimental, option dualsense_material_sounds (default 0): RENHDRUM_MATERIAL_* on the speaker of every connected
   DualSense, level 0..1. Returns how many started it. rh_fx_play already adds the matching sound to the
   RENHDRUM_FX_STEP_* kinds (not ice and mud), so call this only for sounds without a step. */
int rh_material_play(int material, float level);
void rh_fx_state(uint32_t flags);
int rh_fx_gate(uint32_t key, uint32_t cooldown_ms);
/* 1 when effects are on and a connected controller receives them (Steam grips, Xbox Direct and DualSense Standard do not). */
int rh_fx_active_for_current(void);

/* Fallback trigger preset IDs when compiling against an older host/renhdrum.h (before 0.6.0). */
#ifndef RENHDRUM_TRIG_OFF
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
#endif

/* Host manual Tier 2 preset override: calling rh_trigger_preset(side, id, level) with
   id != RENHDRUM_TRIG_OFF hands trigger control on that side to the host, and the
   trigger director stops sending on that side until rh_trigger_preset(side, RENHDRUM_TRIG_OFF, 0.0f)
   is called. */
void rh_trigger_preset(int side, uint8_t id, float level);
void rh_trigger_test_start(void);
int rh_migrate_trigger_strength(int has_ds_str, int ds_str, int has_fly, int fly_mode,
                                int has_ds_hd, int ds_hd, int *out_strength, int *out_follow);
int rh_hd_triggers_on(void); /* 1 = HD Triggers on, DualSense and Flydigi Apex 5 (core keys dualsense_haptics, dualsense_hd_haptics, dualsense_hd_triggers); game-state trigger layers check it before rh_trigger_preset */
/* The game's last rumble amplitude 0..1 (the larger of both sides' al / ah), 0 when the last sample is older than 60 ms. */
float rh_game_rumble_amp(void);

/* Fallback HD Haptics+ constants when compiling against an older host/renhdrum.h (0.6.0 / 0.6.1). */
#ifndef RENHDRUM_OPT_NEEDS_GAME_AUDIO
#define RENHDRUM_OPT_NEEDS_GAME_AUDIO 2u
#endif

#ifndef RENHDRUM_INTENT_NONE
#define RENHDRUM_INTENT_NONE      0
#define RENHDRUM_INTENT_DRAW      1
#define RENHDRUM_INTENT_AIM       2
#define RENHDRUM_INTENT_CHARGE    3
#define RENHDRUM_INTENT_ENGINE    4
#define RENHDRUM_INTENT_BRAKE     5
#define RENHDRUM_INTENT_THROTTLE  6
#define RENHDRUM_INTENT_FIRE      7
#define RENHDRUM_INTENT_EMPTY     8
#define RENHDRUM_INTENT_IMPACT    9
#define RENHDRUM_INTENT_MENU     10
#define RENHDRUM_INTENT_QUIET    11
#define RENHDRUM_INTENT_KNOCK    12  /* event: one hard push-back (shield block) -> KNOCK */

#define RENHDRUM_ITEM_NONE       0
#define RENHDRUM_ITEM_BOW        1
#define RENHDRUM_ITEM_AIM_TOOL   2
#define RENHDRUM_ITEM_SPELL      3
#define RENHDRUM_ITEM_HEAVY      4
#define RENHDRUM_ITEM_GUN        5
#define RENHDRUM_ITEM_VEHICLE    6
#define RENHDRUM_ITEM_KART       7
typedef struct RenHdcTriggerDirector RenHdcTriggerDirector;
#endif
#ifndef RENHDRUM_ITEM_KART
#define RENHDRUM_ITEM_KART       7
#endif

#ifndef RENHDRUM_SND_NONE
#define RENHDRUM_SND_NONE       0
#define RENHDRUM_SND_DEVICE     1
#define RENHDRUM_SND_WEAPON     2
#define RENHDRUM_SND_HIT        3
#define RENHDRUM_SND_PICKUP     4
#define RENHDRUM_SND_UI         5
#define RENHDRUM_SND_ALERT      6
#define RENHDRUM_SND_ENV        7
#define RENHDRUM_SND_INSTRUMENT 8
#define RENHDRUM_SND_RACE       9
#define RENHDRUM_SND_DRIFT     10

#define RENHDRUM_SND_OFF  0
#define RENHDRUM_SND_PAD  1
#define RENHDRUM_SND_BOTH 2

#define RENHDRUM_ROUTE_MAIN 1
#define RENHDRUM_ROUTE_PAD  2
typedef struct RenHdcSoundTable RenHdcSoundTable;
#endif

/* Adaptive trigger director (optional; no-op / returns 0 on older DLLs). */
int rh_trigger_director_ok(void);
/* Game-owned trigger: rh_trigger_external(side, 1) stops RenHDrum sending trigger effects on that side
   (0 = L2, 1 = R2) so the game's own adaptive trigger coexists; HD haptics and speaker keep running.
   Needs a core with renhdrum_trigger_owner_set (0.9.0+); remembered and applied once the director exists.
   If RenHDrum is currently holding force on that side, hand-over sends one Off release (both USB and
   Bluetooth 0x36); if no force is held, nothing is sent so an effect the game just wrote is kept. */
void rh_trigger_external(int side, int on);
/* Bridge version string ("X.Y.Z", matches MANIFEST.json of renhdrum-bridge-X.Y.Z.zip) and the core ABI
   major it was built against. The bridge loads any renhdrum.dll with the same major and version >= its header. */
const char *rh_bridge_version(void);
uint32_t rh_bridge_abi_major(void);
int rh_trigger_item_rules(const char *rules);
void rh_trigger_item_code(int side, int32_t code);
void rh_trigger_item(int side, int kind);
void rh_trigger_pull(int side, float depth01);
void rh_trigger_racing(float steer, int accel, int in_race);
void rh_trigger_racing_charge(int level);
void rh_trigger_racing_impact(int level);
void rh_trigger_ammo(int side, int32_t n);
void rh_trigger_intent(int side, int intent, float level);

/* Controller speaker game audio (optional; route returns RENHDRUM_ROUTE_MAIN on older DLLs). */
int rh_game_audio_route(int cls);
int rh_game_audio_push(uint32_t voice_id, int cls, const float *pcm, size_t frames, int channels, int rate);
void rh_game_audio_headphones(int plugged);

/* BARS / BWAV sound classifier (optional; no-op / returns 0 on older DLLs). */
int rh_sound_table_add_bars(const uint8_t *bytes, size_t len);
int rh_sound_table_rules(const char *rules);
int rh_sound_classify(const uint8_t *wave_head, size_t len);
int rh_sound_name_of(uint32_t crc, char *buf, size_t n);

int rh_option_count(void);
const RenHdcOption *rh_option_at(int i);
int rh_option_get(const char *key, int *out);
int rh_option_set(const char *key, int value);
void rh_option_reset(void);

#ifdef RENHDRUM_LAB_BENCH
/* Lab Bench only: override DualSense speaker output route byte (0x38 default or 0x30). */
void rh_lab_speaker_route(int route);
void rh_lab_xbox_hold(int on);  /* 1 = pause bridge Xbox body/trigger sends so Lab Bench owns them */
#endif

int rh_test_rumble(uint32_t duration_ms);

#ifdef __cplusplus
}
#endif
