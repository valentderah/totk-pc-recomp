"""The move of an open Special Controls tip to another device's set (runtime/ov_controls.c tip_move,
ov_controls_poll), compiled into a harness with tip animations of its own: no game files.

Every tip of every set moves to every set; a tip two frames could be, whose wanted values differ, is left as it is,
and one whose values agree moves; the turn the sets share tells two frames apart; an unknown tip, a pane name found
twice and a closed page are left as they are; the poll moves a known tip at once and gives up on an unknown one after
TIP_TRY_MS.

Run with .venv: python tests/controls_tip_check.py --cc clang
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
    with tempfile.TemporaryDirectory(prefix='totk-controls-tip-') as temp:
        exe = Path(temp) / ('check.exe' if os.name == 'nt' else 'check')
        command = [args.cc, '-std=gnu2x', '-O1', '-Wall', '-Wextra', '-Wno-unused-function', '-I', str(ROOT / 'runtime'),
                   str(ROOT / 'tests/controls_tip_check.c'), '-o', str(exe)]
        if os.name == 'nt':
            command += ['-Wl,--exclude-all-symbols']
        else:
            command += ['-lpthread', '-lm']
        subprocess.run(command, check=True, timeout=120)
        raise SystemExit(subprocess.run([str(exe)], timeout=60).returncode)


if __name__ == '__main__':
    main()
