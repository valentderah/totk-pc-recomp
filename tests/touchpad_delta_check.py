"""Check the touchpad finger's motion between two polls (runtime/touchpad.c), without SDL or game files.

python tests/touchpad_delta_check.py --cc clang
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
    with tempfile.TemporaryDirectory(prefix='totk-touchpad-') as temp:
        exe = Path(temp) / ('check.exe' if os.name == 'nt' else 'check')
        subprocess.run([args.cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-I', str(ROOT / 'runtime'),
                        str(ROOT / 'tests/touchpad_delta_check.c'), '-lm', '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=30)


if __name__ == '__main__':
    main()
