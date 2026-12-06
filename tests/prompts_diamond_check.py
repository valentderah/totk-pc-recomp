"""Check the action prompt's diamond of the live prompts (runtime/prompts_diamond.c): what each variant writes into a
layout made in host memory with the game's pane values, that variant 0 restores them, that nothing is written twice and
that other layouts and missing panes are left alone; needs no game files.

python tests/prompts_diamond_check.py --cc clang
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='totk-prompts-diamond-') as temp:
        folder = Path(temp)
        (folder / 'layout.h').write_text('#define MOD_MAIN_BASE 0x7000000000ull\n')   # the build generates the real one
        exe = folder / ('check.exe' if os.name == 'nt' else 'check')
        # the table of panes leaves the fields it has no use for (origin, text position) out
        subprocess.run([args.cc, '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers',
                        '-I', str(ROOT / 'runtime'),
                        '-I', str(folder), str(ROOT / 'tests/prompts_diamond_check.c'), str(ROOT / 'runtime/prompts_diamond.c'),
                        str(ROOT / 'runtime/prompts_live_file.c'), str(ROOT / 'runtime/sha256.c'), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=30)


if __name__ == '__main__':
    main()
