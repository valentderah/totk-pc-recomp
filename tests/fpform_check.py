"""Build and run tests/fpform_check.c: the RT_FPFORM forms of runtime/simd_fp.h and simd.h against the plain forms.

Usage: fpform_check.py [random cases per FPCR value and op, default 200000]
"""
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests' / 'diff'))
from common import MSYS_BIN, compiler  # noqa: E402

FLAGS = ['-fno-strict-aliasing', '-march=x86-64-v3', '-Wno-unused-function', '-I', str(ROOT / 'runtime')]


def main():
    work = ROOT / 'build' / 'test' / 'fpform'
    work.mkdir(parents=True, exist_ok=True)
    src = str(ROOT / 'tests' / 'fpform_check.c')
    exe = work / ('fpform_check.exe' if os.name == 'nt' else 'fpform_check')
    env = dict(os.environ)
    if os.name == 'nt' and MSYS_BIN.exists():
        env['PATH'] = str(MSYS_BIN) + os.pathsep + env.get('PATH', '')
    sides = [('plain_', []), ('form_', ['-DRT_FPFORM'])]
    for opt in ('-O1', '-O2'):   # the dev build's level and the release (PGO) level
        objs = []
        for side, extra in sides:
            obj = work / f'{side}side.o'
            subprocess.check_call([compiler(), opt, *FLAGS, *extra, f'-DFPFORM_SIDE={side}', '-c', src, '-o', str(obj)],
                                  env=env)
            objs.append(str(obj))
        subprocess.check_call([compiler(), opt, *FLAGS, '-DFPFORM_MAIN', src, *objs, '-o', str(exe)], env=env)
        print(opt, end=': ', flush=True)
        if subprocess.run([str(exe), *sys.argv[1:]], env=env).returncode:
            return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
