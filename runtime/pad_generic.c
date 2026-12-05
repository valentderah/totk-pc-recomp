// The best-guess mapping of a joystick SDL3 has no gamepad mapping for (pad_generic.h).
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "pad_generic.h"

// Appends printf text at out[*len]; sets *len to cap when the text does not fit, which every later put keeps, so the
// caller checks once at the end.
static void put(char *out, size_t cap, size_t *len, const char *fmt, ...) {
    if (*len >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out + *len, cap - *len, fmt, ap);
    va_end(ap);
    *len = n < 0 || (size_t)n >= cap - *len ? cap : *len + (size_t)n;
}

// One trigger binding by the axis' resting value: a trigger that rests at its low end uses the whole range ("a4"), one
// that rests at its high end the inverted range ("a4~"), one that rests in the middle (or whose rest is not known) only
// the positive half ("+a4"), so a trigger resting at the middle is not read as half pressed.
static void trigger(char *out, size_t cap, size_t *len, const char *role, int axis, int rest) {
    if (rest != PAD_GENERIC_REST_UNKNOWN && rest <= -16384) put(out, cap, len, ",%s:a%d", role, axis);
    else if (rest != PAD_GENERIC_REST_UNKNOWN && rest >= 16384) put(out, cap, len, ",%s:a%d~", role, axis);
    else put(out, cap, len, ",%s:+a%d", role, axis);
}

size_t pad_generic_mapping(char *out, size_t cap, const char *guid, const char *name, int axes, int buttons, int hats,
                           int rest4, int rest5) {
    if (!out || !cap || !guid || !*guid || axes < 2 || buttons < 4) return 0;
    char label[128];
    snprintf(label, sizeof label, "%s", name && *name ? name : "Unknown joystick");
    for (char *c = label; *c; c++)
        if (*c == ',') *c = ' ';
    size_t len = 0;
    put(out, cap, &len, "%s,%.100s" PAD_GENERIC_SUFFIX ",a:b0,b:b1,x:b2,y:b3", guid, label);
    static const char *const more[] = {"leftshoulder", "rightshoulder", "back", "start", "leftstick", "rightstick"};
    for (int i = 0; i < 6 && 4 + i < buttons; i++) put(out, cap, &len, ",%s:b%d", more[i], 4 + i);
    put(out, cap, &len, ",leftx:a0,lefty:a1");
    if (axes >= 4) put(out, cap, &len, ",rightx:a2,righty:a3");
    if (axes >= 6) {
        trigger(out, cap, &len, "lefttrigger", 4, rest4);
        trigger(out, cap, &len, "righttrigger", 5, rest5);
    }
    if (hats >= 1) put(out, cap, &len, ",dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8");
    if (len >= cap) { out[0] = 0; return 0; }
    return len;
}

int pad_generic_named(const char *name) {
    size_t n = name ? strlen(name) : 0, s = sizeof PAD_GENERIC_SUFFIX - 1;
    return n >= s && !memcmp(name + n - s, PAD_GENERIC_SUFFIX, s);
}
