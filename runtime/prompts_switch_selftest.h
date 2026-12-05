// The checks of prompts_switch.h, shared by totk.exe --selftest (main.c) and tests/prompts_switch_check.c. Header only.
// prompts_switch_selftest() prints one line per failed check and returns how many failed.
#pragma once
#include <stdio.h>

#include "prompts_switch.h"

#define PSW_MS 1000000ull

static inline int prompts_switch_selftest(void) {
    int failures = 0;
#define PSW_CHECK(cond, what) do { if (!(cond)) { failures++; printf("  FAIL: prompts switch: %s\n", what); } } while (0)
    PromptsSwitch s;
    PromptsPad idle = {0}, press = {.buttons = 1u << PAD_SOUTH};
    uint8_t keys[KEY_COUNT] = {0};
    uint64_t t = 10000 * PSW_MS;

    // the initial style stands until something is used; a pad's first report only takes what is held
    prompts_switch_init(&s, PROMPTS_NINTENDO);
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &press, t) == 0 && s.style == PROMPTS_NINTENDO,
              "a button already held at the first report counts");
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &press, t + 16 * PSW_MS) == 0, "a held button counts again");

    // immediate switch, with the pad's style; a button press edge
    prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &idle, t + 20 * PSW_MS);
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &press, t + 32 * PSW_MS) == 1 && s.style == PROMPTS_PLAYSTATION &&
                  s.generation == 1, "a button press does not switch at once");

    // the same style used again is a no-op, and the dwell keeps a change under 500 ms back
    prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &idle, t + 48 * PSW_MS);
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &press, t + 64 * PSW_MS) == 0 && s.generation == 1,
              "a use that keeps the style changed something");
    keys[KEY_W] = 1;
    prompts_switch_keys(&s, keys, t + 70 * PSW_MS);   // first report of the keys: takes the state
    keys[KEY_W] = 0;
    prompts_switch_keys(&s, keys, t + 80 * PSW_MS);
    keys[KEY_E] = 1;
    PSW_CHECK(prompts_switch_keys(&s, keys, t + 100 * PSW_MS) == 0 && s.style == PROMPTS_PLAYSTATION && s.want == PROMPTS_PC,
              "a change inside the dwell applied at once");
    PSW_CHECK(prompts_switch_tick(&s, t + 32 * PSW_MS + PSW_DWELL_NS - 1) == 0, "the dwell ended early");
    PSW_CHECK(prompts_switch_tick(&s, t + 32 * PSW_MS + PSW_DWELL_NS) == 1 && s.style == PROMPTS_PC && s.generation == 2,
              "the waiting change did not apply when the dwell ended");

    // the latest request wins: back to a style that is shown cancels the wait, another style replaces it
    uint64_t u = t + 2000 * PSW_MS;
    keys[KEY_E] = 0;
    prompts_switch_keys(&s, keys, u);
    prompts_switch_pad(&s, PROMPTS_XBOX, &idle, u);
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_XBOX, &press, u + 16 * PSW_MS) == 1 && s.style == PROMPTS_XBOX,
              "a change outside the dwell was held back");
    keys[KEY_E] = 1;
    prompts_switch_keys(&s, keys, u + 100 * PSW_MS);
    PSW_CHECK(s.want == PROMPTS_PC, "a keyboard use inside the dwell is not waiting");
    prompts_switch_pad(&s, PROMPTS_XBOX, &idle, u + 200 * PSW_MS);
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_XBOX, &press, u + 216 * PSW_MS) == 0 && s.want == -1,
              "a use of the style shown left a change waiting");
    PSW_CHECK(prompts_switch_tick(&s, u + 700 * PSW_MS) == 0 && s.style == PROMPTS_XBOX, "a cancelled change applied");
    prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &idle, u + 720 * PSW_MS);
    prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &press, u + 740 * PSW_MS);
    PSW_CHECK(s.style == PROMPTS_PLAYSTATION, "a change after the dwell was held back");
    prompts_switch_pad(&s, PROMPTS_XBOX, &idle, u + 760 * PSW_MS);
    prompts_switch_pad(&s, PROMPTS_XBOX, &press, u + 780 * PSW_MS);
    PSW_CHECK(s.want == PROMPTS_XBOX, "the first waiting style was not kept");
    keys[KEY_E] = 0;
    prompts_switch_keys(&s, keys, u + 800 * PSW_MS);
    keys[KEY_E] = 1;
    prompts_switch_keys(&s, keys, u + 820 * PSW_MS);
    PSW_CHECK(s.want == PROMPTS_PC, "a later request did not replace the waiting one");
    PSW_CHECK(prompts_switch_tick(&s, u + 740 * PSW_MS + PSW_DWELL_NS) == 1 && s.style == PROMPTS_PC,
              "the latest request did not win");

    // the mouse gate: 39 counts no, 40 within 250 ms yes, 40 spread over 300 ms no
    uint64_t m = t + 10000 * PSW_MS;
    prompts_switch_init(&s, PROMPTS_XBOX);
    PSW_CHECK(prompts_switch_mouse(&s, 39, m) == 0 && s.style == PROMPTS_XBOX, "39 counts switch");
    PSW_CHECK(prompts_switch_mouse(&s, 1, m + 10 * PSW_MS) == 1 && s.style == PROMPTS_PC, "40 counts in 250 ms do not switch");
    prompts_switch_init(&s, PROMPTS_XBOX);
    for (int i = 0; i < 4; i++) prompts_switch_mouse(&s, 10, m + (uint64_t)i * 100 * PSW_MS);
    PSW_CHECK(s.style == PROMPTS_XBOX, "40 counts spread over 300 ms switch");
    PSW_CHECK(prompts_switch_mouse(&s, 29, m + 350 * PSW_MS) == 0 && prompts_switch_mouse(&s, 1, m + 400 * PSW_MS) == 1,
              "the window does not restart at the first count after it ran out");
    prompts_switch_init(&s, PROMPTS_XBOX);   // drift: a few counts now and then never add up
    for (int i = 0; i < 100; i++) prompts_switch_mouse(&s, 2, m + (uint64_t)i * 300 * PSW_MS);
    PSW_CHECK(s.style == PROMPTS_XBOX, "a slow drift switches");

    // a stick: half way counts once, and again only after it fell under a quarter
    prompts_switch_init(&s, PROMPTS_PC);
    PromptsPad st = {0};
    uint64_t p = t + 30000 * PSW_MS;
    prompts_switch_pad(&s, PROMPTS_XBOX, &st, p);
    st.stick[0] = PSW_STICK_ON;   // at half way, not past it
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_XBOX, &st, p + 16 * PSW_MS) == 0, "a stick at half way counts");
    st.stick[0] = -(PSW_STICK_ON + 1);
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_XBOX, &st, p + 32 * PSW_MS) == 1 && s.style == PROMPTS_XBOX,
              "a stick past half way does not count");
    prompts_switch_use(&s, PROMPTS_PC, p + 1000 * PSW_MS);
    PSW_CHECK(s.style == PROMPTS_PC, "a keyboard use did not switch back");
    st.stick[0] = PSW_STICK_REARM + 100;   // dips, but not under a quarter: still the same push
    prompts_switch_pad(&s, PROMPTS_XBOX, &st, p + 1100 * PSW_MS);
    st.stick[0] = PSW_STICK_ON + 100;
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_XBOX, &st, p + 1200 * PSW_MS) == 0 && s.style == PROMPTS_PC,
              "a stick that did not fall under a quarter counts again");
    st.stick[0] = PSW_STICK_REARM - 1;
    prompts_switch_pad(&s, PROMPTS_XBOX, &st, p + 1500 * PSW_MS);
    st.stick[0] = PSW_STICK_ON + 100;
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_XBOX, &st, p + 1600 * PSW_MS) == 1 && s.style == PROMPTS_XBOX,
              "a stick that fell under a quarter does not count again");

    // a trigger crossing half way upward, once
    prompts_switch_init(&s, PROMPTS_PC);
    PromptsPad tr = {0};
    prompts_switch_pad(&s, PROMPTS_NINTENDO, &tr, p);
    tr.trigger[1] = PSW_TRIGGER_ON;
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_NINTENDO, &tr, p + 16 * PSW_MS) == 0, "a trigger at half way counts");
    tr.trigger[1] = PSW_TRIGGER_ON + 1;
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_NINTENDO, &tr, p + 32 * PSW_MS) == 1 && s.style == PROMPTS_NINTENDO,
              "a trigger past half way does not count");
    tr.buttons = 1u << PAD_ZL | 1u << PAD_ZR;   // the trigger bits of the buttons are the axes' business
    prompts_switch_use(&s, PROMPTS_PC, p + 1000 * PSW_MS);
    tr.trigger[1] = 0;
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_NINTENDO, &tr, p + 1100 * PSW_MS) == 0, "a trigger button bit counts");

    // paddles and the touchpad click are buttons; the touchpad's finger is the pad's; nothing else is
    prompts_switch_init(&s, PROMPTS_PC);
    PromptsPad ex = {0};
    prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &ex, p);
    ex.buttons = 1u << PAD_TOUCHPAD;
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &ex, p + 16 * PSW_MS) == 1 && s.style == PROMPTS_PLAYSTATION,
              "the touchpad click does not count");
    prompts_switch_init(&s, PROMPTS_PC);
    ex.buttons = 0;
    prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &ex, p);
    ex.buttons = 1u << PAD_RPADDLE2;
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_XBOX, &ex, p + 16 * PSW_MS) == 1 && s.style == PROMPTS_XBOX, "a paddle does not count");
    prompts_switch_init(&s, PROMPTS_PC);
    PromptsPad tp = {.touch_moved = 1};
    prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &idle, p);
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &tp, p + 16 * PSW_MS) == 1 && s.style == PROMPTS_PLAYSTATION,
              "a finger on the touchpad is not the pad in use");

    // window keys never count; a held key at the first report and after the window came back is no press
    prompts_switch_init(&s, PROMPTS_XBOX);
    memset(keys, 0, sizeof keys);
    prompts_switch_keys(&s, keys, p);
    keys[KEY_LALT] = 1;
    PSW_CHECK(prompts_switch_keys(&s, keys, p + 16 * PSW_MS) == 0 && s.want == -1, "Alt counts");
    PSW_CHECK(!prompts_key_counts(KEY_NONE) && !prompts_key_counts(KEY_COUNT) && prompts_key_counts(KEY_W) &&
                  prompts_key_counts(KEY_MOUSE_L), "prompts_key_counts");
    keys[KEY_Q] = 1;
    prompts_switch_keys_lost(&s);
    PSW_CHECK(prompts_switch_keys(&s, keys, p + 32 * PSW_MS) == 0 && s.want == -1, "a key held as the window came back counts");
    keys[KEY_MOUSE_R] = 1;
    PSW_CHECK(prompts_switch_keys(&s, keys, p + 48 * PSW_MS) == 1 && s.style == PROMPTS_PC, "a mouse button does not count");

    // nothing counts while blocked (a text entry open; the host menu does not block, input.c), and what is held then is
    // no press when it opens up again
    prompts_switch_init(&s, PROMPTS_XBOX);
    PromptsPad bp = {0};
    prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &bp, p);
    memset(keys, 0, sizeof keys);
    prompts_switch_keys(&s, keys, p);
    prompts_switch_block(&s, 1);
    bp.buttons = 1u << PAD_EAST;
    bp.stick[1] = 32767;
    keys[KEY_W] = 1;
    int moved = prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &bp, p + 16 * PSW_MS);
    moved |= prompts_switch_keys(&s, keys, p + 16 * PSW_MS);
    moved |= prompts_switch_mouse(&s, 500, p + 16 * PSW_MS);
    moved |= prompts_switch_use(&s, PROMPTS_PC, p + 16 * PSW_MS);
    PSW_CHECK(!moved && s.style == PROMPTS_XBOX && s.want == -1, "something counted while blocked");
    prompts_switch_block(&s, 0);
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &bp, p + 1000 * PSW_MS) == 0 &&
                  prompts_switch_keys(&s, keys, p + 1000 * PSW_MS) == 0 && s.style == PROMPTS_XBOX,
              "an input held while blocked counts as a press afterwards");

    // a pad that went away: its next report takes the held state; a style set at the start has no dwell
    prompts_switch_pad_lost(&s);
    bp.buttons |= 1u << PAD_NORTH;
    PSW_CHECK(prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &bp, p + 1100 * PSW_MS) == 0, "a pad's first report counts");
    prompts_switch_set(&s, PROMPTS_PLAYSTATION);
    PSW_CHECK(s.style == PROMPTS_PLAYSTATION && prompts_switch_use(&s, PROMPTS_PC, p + 1200 * PSW_MS) == 1,
              "the start style left a dwell");
#undef PSW_CHECK
#undef PSW_MS
    return failures;
}
