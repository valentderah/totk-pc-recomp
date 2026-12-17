"""The live prompts' action diamond (runtime/ov_diamond.c ov_diamond_poll), compiled into a harness with a
DoCommand_00 pane tree of its own: no game files.

Each slot pair trades places only while its bit of ov_font.c ov_diamond_swaps (set by the harness) is set: A and B
alone (the Xbox layout with X and Y bound to their own corners), X and Y alone, both (the Xbox layout's defaults) or
neither, each piece taking its partner's values as tools/make_romfs_patches.py bflyt_xbox_diamond does, and switches
between the masks while the screen stays open; a change waits for the next tick; a screen built again elsewhere or at
the same address, closed and opened again is laid out; a pane holding other values is left as it is; without the live
prompts nothing is read; a layout without the _TW texts is read; a layout with a pane missing, a pane twice or the
letters elsewhere is left as it is and logged once.

Run with .venv: python tests/diamond_check.py --cc clang
"""
import argparse
import os
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='totk-diamond-') as temp:
        exe = Path(temp) / ('check.exe' if os.name == 'nt' else 'check')
        command = [args.cc, '-std=gnu2x', '-O1', '-Wall', '-Wextra', '-Wno-unused-function', '-I', str(ROOT / 'runtime'),
                   str(ROOT / 'tests/diamond_check.c'), '-o', str(exe)]
        if os.name == 'nt':
            command += ['-Wl,--exclude-all-symbols']
        else:
            command += ['-lpthread', '-lm']
        subprocess.run(command, check=True, timeout=120)
        raise SystemExit(subprocess.run([str(exe)], timeout=60).returncode)


if __name__ == '__main__':
    main()
