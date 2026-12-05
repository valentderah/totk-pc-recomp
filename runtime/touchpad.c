#include <math.h>

#include "touchpad.h"

void touchpad_delta(TouchFinger *prev, const TouchFinger *now, float d[2]) {
    int down = now->down && isfinite(now->x) && isfinite(now->y);
    d[0] = d[1] = 0;
    if (prev->down && down) d[0] = now->x - prev->x, d[1] = now->y - prev->y;
    prev->down = down;
    prev->x = now->x, prev->y = now->y;
}

int touchpad_moved(float *sum, const float d[2], float aspect) {
    *sum += fabsf(d[0]) + fabsf(d[1]) / aspect;
    return *sum >= TOUCHPAD_USE;
}

int touchpad_click(int *held, int *left, int pressed, int acts, int bound) {
    if (!pressed) *held = *left = 0;
    else if (!*held) *held = 1, *left = acts && !bound;
    return *left;
}

int32_t touchpad_counts(float *rem, float delta, float per_pad) {
    *rem += delta * per_pad;
    int32_t n = (int32_t)*rem;
    *rem -= (float)n;
    return n;
}
