// Start and Select are classified on the physical gamepad before bindings and before the guest polls them.
#pragma once
#include <stdint.h>

enum { PAD_GESTURE_SAVE = 1u, PAD_GESTURE_QUIT = 2u };
typedef struct {
    uint64_t since, pulse_end;
    unsigned previous, pulse, options;
    int chord, released, held, fired, blocked, passthrough;
} PadGesture;
typedef struct { unsigned buttons; int save, menu, quit; } PadGestureResult;

static inline PadGestureResult pad_gesture(PadGesture *s, uint64_t now, unsigned raw, unsigned options,
                                         int focused, int writing) {
    PadGestureResult r = {0};
    if (!focused || s->options != options) {
        *s = (PadGesture){.options = options, .blocked = raw != 0};
        if (!focused) return r;
    }
    if (s->blocked) { if (!raw) s->blocked = 0; return r; }
    if (!options) { r.buttons = raw; return r; }
    if (s->chord) {
        if (!s->released && now - s->since >= 2000000000ull) s->held = 1;
        if (raw != 3) s->released = 1;
        if ((options & PAD_GESTURE_QUIT) && s->held && !s->fired && !writing) {
            r.quit = 1; s->fired = 1;
        }
        if (!raw && (!s->held || s->fired)) {
            r.menu = !s->fired;
            *s = (PadGesture){.options = options};
        }
        return r;
    }
    // Give the second button a short window to join before exposing a standalone hold.
    // Once exposed, preserve native button levels until both buttons are up.
    if (s->passthrough) {
        r.buttons = raw;
        if (!raw) *s = (PadGesture){.options = options};
        return r;
    }
    if (s->previous && (raw & s->previous) && now - s->since >= 100000000ull &&
        !(s->previous == 1 && (options & PAD_GESTURE_SAVE))) {
        s->passthrough = 1;
        r.buttons = raw;
        return r;
    }
    if (raw == 3 && !s->fired) {
        *s = (PadGesture){.since = now, .options = options, .chord = 1};
        if (!(options & PAD_GESTURE_QUIT)) { r.menu = 1; s->fired = 1; }
        return r;
    }
    if (s->previous == 1 && (options & PAD_GESTURE_SAVE) && !s->fired && now - s->since >= 650000000ull) {
        r.save = 1; s->fired = 1; s->pulse = 0;
    }
    if (s->fired && raw) return r;
    if (raw != s->previous) {
        if (s->previous && !s->fired) { s->pulse = s->previous; s->pulse_end = now + 60000000ull; }
        s->previous = raw; s->since = now; s->fired = 0;
    }
    if (now < s->pulse_end) r.buttons = s->pulse;
    return r;
}
