"""The rewrite of held button cells in runtime/ov_font.c (show_all), compiled into a harness with a texture and glyph
nodes of its own: no game files. A cell the game evicted keeps its node while a G is plotted in its place; the rewrite
leaves the G, drops that cell, and still writes the others.

Run with .venv: python tests/font_cells_check.py --cc clang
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
    with tempfile.TemporaryDirectory(prefix='totk-font-cells-') as temp:
        exe = Path(temp) / ('check.exe' if os.name == 'nt' else 'check')
        command = [args.cc, '-std=gnu2x', '-O1', '-Wall', '-Wextra', '-Wno-unused-function', '-I', str(ROOT / 'runtime'),
                   str(ROOT / 'tests/font_cells_check.c'), '-o', str(exe)]
        if os.name == 'nt':
            command += ['-Wl,--exclude-all-symbols']
        else:
            command += ['-lpthread', '-lm']
        subprocess.run(command, check=True, timeout=120)
        raise SystemExit(subprocess.run([str(exe)], timeout=60).returncode)


if __name__ == '__main__':
    main()
