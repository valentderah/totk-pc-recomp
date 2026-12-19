"""Run the host text writer against synthetic strings without a game build."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / ('writer.exe' if os.name == 'nt' else 'writer')
        for cpu in ('v2', 'v3'):
            subprocess.run([args.cc, '--driver-mode=g++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
                            '-march=x86-64-' + cpu, 'tests/arabic_test.cpp', '-o', exe], cwd=ROOT, check=True)
            subprocess.run([exe], check=True)


if __name__ == '__main__':
    main()
