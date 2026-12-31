"""Exercise Steam's ignore list using the runtime parser and synthetic raw gamepad IDs."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
STUBS = r"""
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "Failed: %s\n", #expr); return 1; } } while (0)
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t SDL_JoystickID;
static int cleared, motion = 1, fail;
#define cfg_bool(key) motion
#define SDL_SetHintWithPriority(key, value, priority) (cleared++)
#define rt_log(...) ((void)0)
#define calloc(n, size) (fail ? NULL : calloc(n, size))
static void raw_ids(SDL_JoystickID id, uint16_t *v, uint16_t *p) {
    *v = id >> 16;
    *p = (uint16_t)id;
}
"""
MAIN = r"""
int main(int argc, char **argv) {
    CHECK(argc == 3);
    int n = atoi(argv[1]);
    motion = strcmp(argv[2], "off") != 0;
    fail = !strcmp(argv[2], "oom");
    steam_reveal();
    CHECK(steam_hidden_n == n);
    CHECK(cleared == (n != 0));
    CHECK(steam_hidden_id(0x2dc86012) == (n != 0));
    CHECK(!steam_hidden_id(0x28de11ff));
    if (n > 1) {
        CHECK(steam_hidden_id(0xabcd0000));
        CHECK(steam_hidden_id(0xabcd003f));
    }
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    source = (ROOT / 'runtime/input.c').read_text(encoding='utf-8')
    declarations = '\n'.join(line for line in source.splitlines()
                             if line.startswith(('static uint16_t ', 'static int ', 'enum { STEAM_HIDDEN'))
                             and 'steam_hidden' in line.lower() and not line.endswith('{'))

    def function(signature):
        pos = source.index(signature)
        return source[pos:source.index('\n}', pos) + 2]

    code = '\n'.join([STUBS, declarations, function('static void steam_reveal(void) {'),
                      function('static int steam_hidden_id(SDL_JoystickID id) {'), MAIN])
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / 'steam.c'
        path.write_text(code, encoding='utf-8')
        exe = path.with_suffix('.exe')
        subprocess.run([args.cc, '-std=c11', str(path), '-o', str(exe)], check=True)

        def check(value, expected, mode='on'):
            env = dict(os.environ, SDL_GAMECONTROLLER_IGNORE_DEVICES=value)
            subprocess.run([str(exe), str(expected), mode], env=env, check=True)

        pad = '0x2dc8/0x6012'
        check(pad, 0, 'off')
        check('invalid,,', 0)
        check('invalid, ' + pad + ',', 1)
        for n in (65, 257):
            check(''.join(f'0xabcd/0x{i:04x},' for i in range(n - 1)) + pad, n)
        check(pad, 0, 'oom')


if __name__ == '__main__':
    main()
