"""Check the activated-input rule of live button prompts (runtime/prompts_switch.h); needs no SDL, game files or controller.

python tests/prompts_switch_check.py --cc clang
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
    with tempfile.TemporaryDirectory(prefix='totk-prompts-switch-') as temp:
        exe = Path(temp) / ('check.exe' if os.name == 'nt' else 'check')
        subprocess.run([args.cc, '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'runtime'),
                        str(ROOT / 'tests/prompts_switch_check.c'), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=30)


if __name__ == '__main__':
    main()
