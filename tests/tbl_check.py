"""Build and run tests/tbl_check.c: runtime/simd.h's TBL/TBX against the byte loop, exhaustively over index bytes.

Builds for x86-64-v3 and v2 (the PSHUFB form) and plain x86-64 (the byte loop, which has no SSSE3), at -O0 and -O1,
each with and without RT_VLOCALS.

Usage: tbl_check.py
"""
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests' / 'diff'))
from common import MSYS_BIN, compiler  # noqa: E402


def main():
    work = ROOT / 'build' / 'test' / 'tbl'
    work.mkdir(parents=True, exist_ok=True)
    exe = work / ('tbl_check.exe' if os.name == 'nt' else 'tbl_check')
    env = dict(os.environ)
    if os.name == 'nt' and MSYS_BIN.exists():
        env['PATH'] = str(MSYS_BIN) + os.pathsep + env.get('PATH', '')
    for march in ('x86-64-v3', 'x86-64-v2', 'x86-64'):
        for opt in ('-O0', '-O1'):
            for vl in ([], ['-DRT_VLOCALS=1']):
                subprocess.check_call([compiler(), opt, f'-march={march}', '-fno-strict-aliasing', *vl,
                                       '-I', str(ROOT / 'runtime'), str(ROOT / 'tests' / 'tbl_check.c'),
                                       '-o', str(exe)], env=env)
                print(march, opt, 'vlocals' if vl else 'plain', end=': ', flush=True)
                if subprocess.run([str(exe)], env=env).returncode:
                    return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
