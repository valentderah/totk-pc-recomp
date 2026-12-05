"""Check the DualSense adaptive trigger payload (runtime/pad_trigger_effect.c): size, enable bits and trigger bytes."""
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
    with tempfile.TemporaryDirectory(prefix='totk-trigger-') as temp:
        exe = Path(temp) / ('check.exe' if os.name == 'nt' else 'check')
        subprocess.run([args.cc, '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'runtime'),
                        str(ROOT / 'tests/pad_trigger_effect_check.c'), str(ROOT / 'runtime/pad_trigger_effect.c'),
                        '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=30)


if __name__ == '__main__':
    main()
