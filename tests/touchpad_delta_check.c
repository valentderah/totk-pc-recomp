// The touchpad finger's motion between two polls (runtime/touchpad.c): a new touch and a lift give no motion, a moving
// finger gives the difference, and whole counts keep the fraction of a count for the next call. Also when the finger's
// travel counts as mouse use, and the click's latch (what a press is, until it is released).
#include <math.h>
#include <stdio.h>

#include "touchpad.c"

static int failures, checks;

static void check(int ok, const char *what) {
    checks++;
    if (!ok) failures++, fprintf(stderr, "FAIL %s\n", what);
}

static int near(float a, float b) { return fabsf(a - b) < 1e-6f; }

int main(void) {
    TouchFinger prev = {0};
    float d[2];

    // A finger lands far from where the last one lifted: no jump
    touchpad_delta(&prev, &(TouchFinger){1, 0.9f, 0.8f}, d);
    check(d[0] == 0 && d[1] == 0, "a new touch gives no motion");
    check(prev.down && near(prev.x, 0.9f) && near(prev.y, 0.8f), "the new touch becomes the previous sample");

    // It slides: the difference between the polls, either way
    touchpad_delta(&prev, &(TouchFinger){1, 0.6f, 0.85f}, d);
    check(near(d[0], -0.3f) && near(d[1], 0.05f), "a moving finger gives the difference");
    touchpad_delta(&prev, &(TouchFinger){1, 0.6f, 0.85f}, d);
    check(d[0] == 0 && d[1] == 0, "a resting finger gives none");

    // It lifts, with a position the pad may still report, and lands again somewhere else
    touchpad_delta(&prev, &(TouchFinger){0, 0.1f, 0.1f}, d);
    check(d[0] == 0 && d[1] == 0 && !prev.down, "a lift gives no motion");
    touchpad_delta(&prev, &(TouchFinger){1, 0.2f, 0.3f}, d);
    check(d[0] == 0 && d[1] == 0, "a touch after a lift gives no motion");
    touchpad_delta(&prev, &(TouchFinger){1, 0.25f, 0.3f}, d);
    check(near(d[0], 0.05f) && d[1] == 0, "the motion goes on from the new touch");

    // A reading that is not a number is no touch
    touchpad_delta(&prev, &(TouchFinger){1, NAN, 0.3f}, d);
    check(d[0] == 0 && d[1] == 0 && !prev.down, "a NaN position is no touch");
    touchpad_delta(&prev, &(TouchFinger){1, 0.5f, 0.5f}, d);
    check(d[0] == 0 && d[1] == 0, "the touch after a NaN reading gives no motion");

    // Whole counts: a slow finger adds up to a count instead of being rounded away
    float rem = 0;
    int32_t sum = 0, n;
    for (int i = 0; i < 100; i++) sum += touchpad_counts(&rem, 0.0625f, 4.0f);   // a quarter count a poll, exact in a float
    check(sum == 25 && rem == 0, "100 polls of a quarter count give 25 counts");
    sum = 0;
    for (int i = 0; i < 6; i++) sum += touchpad_counts(&rem, -0.0625f, 4.0f);
    check(sum == -1 && near(rem, -0.5f), "a move the other way counts down and keeps its remainder");
    rem = 0;
    n = touchpad_counts(&rem, 1.0f, TOUCHPAD_MAP_COUNTS);
    check(n == 2000 && rem == 0, "a swipe across the pad's width is TOUCHPAD_MAP_COUNTS");
    rem = 0;
    n = touchpad_counts(&rem, 1.0f, TOUCHPAD_MAP_COUNTS / TOUCHPAD_ASPECT);
    check(n == 1125, "a swipe down the pad's height is its width's counts over the aspect");

    // Mouse use: the motion adds up from the last pad use, so a resting thumb's jitter stays under it and a swipe is over
    float travel = 0;
    int moved = 0;
    for (int i = 0; i < 10; i++) moved |= touchpad_moved(&travel, (float[2]){0.0005f, -0.0005f}, TOUCHPAD_ASPECT);
    check(!moved && travel < TOUCHPAD_USE, "ten polls of jitter (0.001 of the width each) are not mouse use");
    check(touchpad_moved(&travel, (float[2]){0.0f, 0.0f}, TOUCHPAD_ASPECT) == 0, "no motion adds nothing");
    check(touchpad_moved(&travel, (float[2]){-0.01f, 0.0f}, TOUCHPAD_ASPECT) == 1, "the jitter adds up with the motion either way, past the threshold");
    check(touchpad_moved(&travel, (float[2]){0.0f, 0.0f}, TOUCHPAD_ASPECT) == 1, "and it stays use until the caller zeroes the travel");
    travel = 0;
    check(touchpad_moved(&travel, (float[2]){0.0f, 0.02f}, TOUCHPAD_ASPECT) == 0, "0.02 of the height is under 0.015 of the width");
    travel = 0;
    check(touchpad_moved(&travel, (float[2]){0.0f, 0.03f}, TOUCHPAD_ASPECT) == 1, "0.03 of the height is over it");
    travel = 0;
    check(touchpad_moved(&travel, (float[2]){0.0f, 0.03f}, TOUCHPAD_ASPECT_DS4) == 0,
          "the DualShock 4's shorter pad makes the same fraction of its height less");
    travel = 0;
    check(touchpad_moved(&travel, (float[2]){0.2f, 0.0f}, TOUCHPAD_ASPECT) == 1, "a swipe is use at once");

    // The click's latch: where the press goes down decides what it is until it is released
    int held = 0, left = 0;
    check(touchpad_click(&held, &left, 0, 1, 0) == 0, "no press is not the left button");
    check(touchpad_click(&held, &left, 1, 1, 0) == 1, "a press in a menu is the left button");
    check(touchpad_click(&held, &left, 1, 0, 0) == 1, "it stays the left button when the menu closes under it");
    check(touchpad_click(&held, &left, 1, 1, 1) == 1, "and when a binding is set meanwhile");
    check(touchpad_click(&held, &left, 0, 0, 0) == 0 && !held && !left, "a release ends it");
    check(touchpad_click(&held, &left, 1, 0, 0) == 0 && held, "a press elsewhere keeps its binding");
    check(touchpad_click(&held, &left, 1, 1, 0) == 0, "and stays on it when a menu opens under it");
    check(touchpad_click(&held, &left, 0, 1, 0) == 0, "a release ends that too");
    check(touchpad_click(&held, &left, 1, 1, 0) == 1, "the next press in a menu is the left button again");
    touchpad_click(&held, &left, 0, 1, 0);
    check(touchpad_click(&held, &left, 1, 1, 1) == 0 && held, "a touchpad with a binding is never the left button");
    check(touchpad_click(&held, &left, 1, 1, 0) == 0, "not even when the binding goes away while it is held");
    touchpad_click(&held, &left, 0, 0, 0);
    // The setting turned off in the middle of a press: acts goes to 0, and nothing changes until the release
    check(touchpad_click(&held, &left, 1, 1, 0) == 1, "a press with the setting on is the left button");
    check(touchpad_click(&held, &left, 1, 0, 0) == 1, "the setting turned off mid-press changes nothing");
    check(touchpad_click(&held, &left, 0, 0, 0) == 0, "until the release");
    check(touchpad_click(&held, &left, 1, 0, 0) == 0, "and the next press keeps its binding");

    printf("touchpad_delta_check: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
