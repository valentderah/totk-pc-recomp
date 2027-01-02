"""Check which half of the touchpad a click is held as (runtime/input.c touchpad_halves), with a mock SDL touchpad.

What it checks: a click on the left or right half, a finger that slides over the middle during a click, a click with no
finger down, the second finger when the first is up, a touch without a click, and a gamepad without a touchpad.

python tests/touchpad_halves_test.py [--cc clang]
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
DRIVER = r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "input_map.h"
typedef struct SDL_Gamepad SDL_Gamepad;
typedef struct { uint8_t pd[PAD_COUNT + 1]; } PadState;
static SDL_Gamepad *pad;
static int touchpads = 1;
static struct { bool down; float x; } finger[2];
static int SDL_GetNumGamepadTouchpads(SDL_Gamepad *g) { (void)g; return touchpads; }
static int SDL_GetNumGamepadTouchpadFingers(SDL_Gamepad *g, int t) { (void)g; (void)t; return 2; }
static bool SDL_GetGamepadTouchpadFinger(SDL_Gamepad *g, int t, int f, bool *down, float *x, float *y, float *p) {
    (void)g; (void)t;
    *down = finger[f].down; *x = finger[f].x; *y = 0.5f; *p = 1.0f;
    return true;
}
@FUNCTION@
static int fails;
// One sample: the first finger at x (below 0: up) and the click; want: '-' no half, 'L' or 'R'.
static void sample(const char *what, float x, int click, char want) {
    finger[0].down = x >= 0;
    finger[0].x = x >= 0 ? x : 0;
    PadState s;
    memset(&s, 0, sizeof s);
    s.pd[PAD_TOUCHPAD] = (uint8_t)click;
    touchpad_halves(&s);
    int l = s.pd[PAD_TOUCHPAD_LEFT], r = s.pd[PAD_TOUCHPAD_RIGHT];
    char got = l && r ? '2' : l ? 'L' : r ? 'R' : '-';
    if (got != want || s.pd[PAD_TOUCHPAD] != click) {
        printf("FAIL %s: got %c, expected %c\n", what, got, want);
        fails++;
    }
}
int main(void) {
    sample("touch without a click", 0.2f, 0, '-');
    sample("click on the left half", 0.2f, 1, 'L');
    sample("release", 0.2f, 0, '-');
    sample("click on the right half", 0.8f, 1, 'R');
    sample("release", 0.8f, 0, '-');
    sample("click left, before the slide", 0.4f, 1, 'L');
    sample("slide over the middle", 0.9f, 1, 'L');
    sample("release after the slide", 0.9f, 0, '-');
    sample("next click, on the right", 0.9f, 1, 'R');
    sample("release", 0.9f, 0, '-');
    sample("last touch on the left", 0.1f, 0, '-');
    sample("finger up", -1, 0, '-');
    sample("click with no finger down", -1, 1, 'L');
    sample("release", -1, 0, '-');
    finger[1].down = true;
    finger[1].x = 0.8f;
    sample("second finger, the first is up", -1, 1, 'R');
    sample("release", -1, 0, '-');
    touchpads = 0;
    sample("a gamepad without a touchpad", 0.2f, 0, '-');
    sample("click on a gamepad without touchpoints", -1, 1, '-');
    touchpads = 1;
    finger[1].down = false;
    sample("hold left on pad A", 0.2f, 1, 'L');
    pad = (SDL_Gamepad *)0x1;
    sample("switch to pad B while held, finger right", 0.8f, 1, 'R');
    sample("release on pad B", 0.8f, 0, '-');
    if (!fails) puts("touchpad_halves_test: all cases pass");
    return fails != 0;
}
'''


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    args = ap.parse_args()
    source = (ROOT / 'runtime' / 'input.c').read_text(encoding='utf-8')
    start = source.index('static void touchpad_halves(PadState *s) {')
    function = source[start:source.index('\n}', start) + 2]
    with tempfile.TemporaryDirectory(prefix='totk-touchpad-') as tmp:
        driver, exe = Path(tmp) / 'check.c', Path(tmp) / 'check.exe'
        driver.write_text(DRIVER.replace('@FUNCTION@', function), encoding='utf-8')
        subprocess.run([args.cc, '-std=gnu23', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'runtime'), str(driver),
                        '-o', str(exe)], check=True)
        return subprocess.run([str(exe)], timeout=10).returncode


if __name__ == '__main__':
    raise SystemExit(main())
