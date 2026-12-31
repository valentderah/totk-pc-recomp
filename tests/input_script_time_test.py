"""Compile the actual input script reader and check both clock modes without a running game."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PRELUDE = r"""
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define STICK_MAX 32767
#define cfg_get(key) "events.txt"
#define rt_log(...) ((void)0)
"""
MAIN = r"""
int main(void) {
    script_load();
    printf("mixed=%d events=%d\n", script_mixed, script_n);
    for (int i = 0; i < script_n; i++)
        printf("%s %llu %llu\n", script_ev[i].text, (unsigned long long)script_ev[i].at,
               (unsigned long long)script_ev[i].hold);
    free(script_ev);
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    source = (ROOT / 'runtime/input.c').read_text(encoding='utf-8')
    start = source.index('typedef struct { uint64_t at, hold;')
    end = source.index('\n}', source.index('static void script_load(void)')) + 2
    reader = source[start:end]
    buttons = reader.index('static const struct')
    # Only A is needed here. Keep all time parsing and event storage from the game.
    reader = (reader[:buttons] + 'static const struct { const char *name; int bit; } '
              'script_buttons[] = {{"A", 0}};\n' + reader[reader.index('static ScriptEv *script_ev;'):])
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        (root / 'reader.c').write_text(PRELUDE + reader + MAIN, encoding='utf-8')
        subprocess.run([args.cc, '-std=c11', 'reader.c', '-o', 'reader.exe'], cwd=root, check=True)

        def check(events, expected):
            (root / 'events.txt').write_text(events, encoding='utf-8')
            actual = subprocess.check_output([str(root / 'reader.exe')], cwd=root, text=True)
            if actual != expected:
                raise AssertionError(f'{events!r} produced {actual!r}, expected {expected!r}')

        # A discarded timed line must not disable tick events when the world clock starts.
        for bad in ('@1 RSTICK 32768 0', '@1 LSTICK 0 -32768', '@1 MOUSE 2147483648 0',
                    '@2 WHEEL -2147483649', '@1 MOUSE 0 9999999999999999999999999',
                    '@1e20 A', '@nan A', '@inf QUICKLOAD', '@1 A nan', '@1 A inf',
                    '@1 RSTICK 0 1 1e20', '@10000000000000000 A 10000000000000000'):
            check(f'{bad}\n42 A\n', 'mixed=0 events=1\nA 42 4\n')
        check('1 LSTICK -32767 32767\n2 MOUSE -2147483648 2147483647\n3 WHEEL -2\n',
              'mixed=0 events=3\nLSTICK -32767 32767 1 4\nMOUSE -2147483648 2147483647 2 1\nWHEEL -2 3 1\n')
        check('1e20 A\n2 A 1e20\n0 LSTICK 1 2 inf\n', 'mixed=0 events=0\n')
        check('4 A 0\n@1.25 RSTICK 1 2 0.75\n@3 QUICKSAVE\n@4 A\n',
              'mixed=1 events=4\nA 4 4\nRSTICK 1 2 1250 750\nQUICKSAVE 3000 1\nA 4000 66667\n')


if __name__ == '__main__':
    main()
