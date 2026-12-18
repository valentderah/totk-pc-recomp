"""Build and run tests/deck_imu_decode_check.c: runtime/deck_imu.c's report decoder for the Steam Deck and the Steam
Controller on fixed reports. No device is opened, no game files.

python tests/deck_imu_decode_check.py --cc clang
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
    with tempfile.TemporaryDirectory(prefix='totk-deck-imu-') as temp:
        exe = Path(temp) / ('check.exe' if os.name == 'nt' else 'check')
        subprocess.run([args.cc, '-std=gnu2x', '-O1', '-Wall', '-Wextra', '-Wno-unused-function', '-I',
                        str(ROOT / 'runtime'), str(Path(__file__).with_suffix('.c')), str(ROOT / 'runtime/deck_imu.c'),
                        *([] if os.name == 'nt' else ['-lm']), '-o', str(exe)], check=True, timeout=120)
        raise SystemExit(subprocess.run([str(exe)], timeout=30).returncode)


if __name__ == '__main__':
    main()
