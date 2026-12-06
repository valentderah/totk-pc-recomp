// The "activated input" rule behind live button prompts: which prompt style (PROMPTS_*, input_map.h) the input method
// the player used last calls for, and when to switch to it. Pure, header only: no SDL, no globals; input.c feeds it the
// events of its poll, under its lock, with timestamps in ns. Behaviour as Weeping of the Empire's pc_device_switch.h
// (DeviceSwitch, MotionGate); the thresholds and the code are ours.
//
//  - A pad counts as used on a button press edge (paddles and the touchpad click too, not the triggers' button bits),
//    a trigger crossing half way upward, a stick crossing half way upward (it counts again only after it fell under a
//    quarter, so a stick resting near half way does not count at every poll) and a finger moving on the touchpad. The
//    motion sensors never count. The pad's own style is the caller's (a PlayStation pad gives PlayStation prompts).
//  - The keyboard and the mouse (style PC) count on a key or mouse button press edge, and on mouse motion once
//    PSW_MOUSE_COUNTS raw counts arrive within PSW_MOUSE_WINDOW_NS: a bumped desk or a drifting sensor never adds up.
//    Window keys (prompts_key_counts) never count. A first report after the window came back, or a pad connected, only
//    takes the held state: what was already down is no press.
//  - A change applies at once, unless the previous one is under PSW_DWELL_NS old: then it waits and applies when the
//    dwell ends, if it is still the latest request. A use that keeps the style shown cancels what was waiting, so two
//    devices used together (a stick and the mouse camera) change the prompts at most twice a second.
//  - While blocked (a text entry open; input.c does not block for the host menu) nothing counts, though the held state is
//    still followed.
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

// One report of the open pad: buttons, bit PAD_* position of each held input (the bits of PAD_ZL and PAD_ZR are
// ignored: the trigger axes decide), trigger axes, the largest axis magnitude of each stick, and whether a finger moved
// on the touchpad (travelled far enough, touchpad_moved).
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

// The style shown before any use (the start-time pick); no dwell comes of it. Counts as a change when it differs.
static inline void prompts_switch_set(PromptsSwitch *s, int style) {
    if (style != s->style) s->generation++;
    s->style = style;
    s->want = -1;
    s->changed_once = 0;
}

// Applies a waiting style once the dwell is over, and a new request at once outside it. 1 when the style changed.
static inline int prompts_switch_tick(PromptsSwitch *s, uint64_t now) {
    if (s->want < 0 || (s->changed_once && now - s->changed_at < PSW_DWELL_NS)) return 0;
    s->style = s->want;
    s->want = -1;
    s->changed_once = 1;
    s->changed_at = now;
    s->generation++;
    return 1;
}

// A text entry opens (1) or closes (0).
static inline void prompts_switch_block(PromptsSwitch *s, int on) {
    s->blocked = on != 0;
    if (on) s->gate_sum = 0;
}

// A use of an input method that calls for style, at now. 1 when the style changed.
static inline int prompts_switch_use(PromptsSwitch *s, int style, uint64_t now) {
    if (!s->blocked) s->want = style == s->style ? -1 : style;
    return prompts_switch_tick(s, now);
}

// The pad went away (or was swapped): its next report only takes the held state.
static inline void prompts_switch_pad_lost(PromptsSwitch *s) { s->pad_valid = 0; }

// A report of the open pad, whose style is `style`. 1 when the style changed.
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

// Keys that never count as using the keyboard: the window's (Alt; Esc, F1, F8, F10 and F11 have no key id, so they
// never reach the keys; Win and Print Screen are the system's), and no key.
static inline int prompts_key_counts(int key) { return key > KEY_NONE && key < KEY_COUNT && key != KEY_LALT; }

// The keyboard and the mouse buttons held now (down[KEY_*] != 0; the caller leaves out a mouse button whose click does
// nothing but capture the window). 1 when the style changed. keys_lost: the window is not in front.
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

// Real mouse motion: `counts` raw counts (|dx| + |dy|) that arrived since the previous call, at now. Counts the mouse
// injected by the touchpad are not real and are not fed. 1 when the style changed.
static inline int prompts_switch_mouse(PromptsSwitch *s, uint32_t counts, uint64_t now) {
    if (!counts || s->blocked) return prompts_switch_tick(s, now);
    if (!s->gate_sum || now - s->gate_t0 > PSW_MOUSE_WINDOW_NS) s->gate_sum = 0, s->gate_t0 = now;
    s->gate_sum += counts;
    if (s->gate_sum < PSW_MOUSE_COUNTS) return prompts_switch_tick(s, now);
    s->gate_sum = 0;
    return prompts_switch_use(s, PROMPTS_PC, now);
}
