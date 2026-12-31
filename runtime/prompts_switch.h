// Adapted from PR #1716 (IamSwan), behaviour from Weeping of the Empire's pc_device_switch.h (MIT).
// The "activated input" rule behind live button prompts: which prompt style (PROMPTS_*, input_map.h) the input method
// the player used last calls for, and when to switch to it. Pure, header only: no SDL, no globals.
#pragma once
#include <stdint.h>
#include <string.h>

#include "input_map.h"

enum {
    PSW_DWELL_NS = 500000000,
    PSW_MOUSE_COUNTS = 40,
    PSW_MOUSE_WINDOW_NS = 250000000,
    PSW_TRIGGER_ON = 16384,    // a trigger axis (0..32767) above this is half way down
    PSW_STICK_ON = 16384,      // a stick's largest axis (magnitude) above this is half way
    PSW_STICK_REARM = 8192     // and counts again only after it fell under this (a quarter)
};

typedef struct {
    uint32_t buttons;
    int trigger[2];
    int stick[2];
    int touch_moved;
} PromptsPad;

typedef struct {
    int style;                    // the PROMPTS_* shown now
    int want;                     // the style waiting for the dwell to end, -1 none
    int changed_once;             // changed_at is valid
    uint64_t changed_at;          // when the style last changed
    unsigned generation;          // counts the changes
    int blocked;
    int pad_valid;                // pad_held, trigger_on and stick_on follow a pad report
    uint32_t pad_held;
    uint8_t trigger_on[2], stick_on[2];
    int keys_valid;
    uint8_t key_held[KEY_COUNT];
    uint32_t gate_sum;            // mouse counts in the window that began at gate_t0
    uint64_t gate_t0;
} PromptsSwitch;

static inline void prompts_switch_init(PromptsSwitch *s, int style) {
    memset(s, 0, sizeof *s);
    s->style = style;
    s->want = -1;
}

static inline void prompts_switch_set(PromptsSwitch *s, int style) {
    if (style != s->style) s->generation++;
    s->style = style;
    s->want = -1;
    s->changed_once = 0;
}

static inline int prompts_switch_tick(PromptsSwitch *s, uint64_t now) {
    if (s->want < 0 || (s->changed_once && now - s->changed_at < PSW_DWELL_NS)) return 0;
    s->style = s->want;
    s->want = -1;
    s->changed_once = 1;
    s->changed_at = now;
    s->generation++;
    return 1;
}

static inline void prompts_switch_block(PromptsSwitch *s, int on) {
    s->blocked = on != 0;
    if (on) s->gate_sum = 0;
}

static inline int prompts_switch_use(PromptsSwitch *s, int style, uint64_t now) {
    if (!s->blocked) s->want = style == s->style ? -1 : style;
    return prompts_switch_tick(s, now);
}

static inline void prompts_switch_pad_lost(PromptsSwitch *s) { s->pad_valid = 0; }

static inline int prompts_switch_pad(PromptsSwitch *s, int style, const PromptsPad *r, uint64_t now) {
    const uint32_t mask = ~(1u << PAD_ZL | 1u << PAD_ZR);
    uint32_t held = r->buttons & mask, pressed = held & ~s->pad_held;
    int used = pressed != 0 || r->touch_moved != 0;
    for (int i = 0; i < 2; i++) {
        int on = r->trigger[i] > PSW_TRIGGER_ON;
        used |= on && !s->trigger_on[i];
        s->trigger_on[i] = (uint8_t)on;
        int m = r->stick[i] < 0 ? -r->stick[i] : r->stick[i];
        if (m > PSW_STICK_ON && !s->stick_on[i]) used = 1, s->stick_on[i] = 1;
        else if (m < PSW_STICK_REARM) s->stick_on[i] = 0;
    }
    s->pad_held = held;
    int first = !s->pad_valid;
    s->pad_valid = 1;
    return first || !used ? prompts_switch_tick(s, now) : prompts_switch_use(s, style, now);
}

static inline int prompts_key_counts(int key) { return key > KEY_NONE && key < KEY_COUNT && key != KEY_LALT; }

static inline void prompts_switch_keys_lost(PromptsSwitch *s) { s->keys_valid = 0; }

static inline int prompts_switch_keys(PromptsSwitch *s, const uint8_t down[KEY_COUNT], uint64_t now) {
    int used = 0;
    for (int k = KEY_NONE + 1; k < KEY_COUNT; k++) {
        int d = down[k] != 0;
        used |= d && !s->key_held[k] && prompts_key_counts(k);
        s->key_held[k] = (uint8_t)d;
    }
    int first = !s->keys_valid;
    s->keys_valid = 1;
    return first || !used ? prompts_switch_tick(s, now) : prompts_switch_use(s, PROMPTS_PC, now);
}

static inline int prompts_switch_mouse(PromptsSwitch *s, uint32_t counts, uint64_t now) {
    if (!counts || s->blocked) return prompts_switch_tick(s, now);
    if (!s->gate_sum || now - s->gate_t0 > PSW_MOUSE_WINDOW_NS) s->gate_sum = 0, s->gate_t0 = now;
    s->gate_sum += counts;
    if (s->gate_sum < PSW_MOUSE_COUNTS) return prompts_switch_tick(s, now);
    s->gate_sum = 0;
    return prompts_switch_use(s, PROMPTS_PC, now);
}
