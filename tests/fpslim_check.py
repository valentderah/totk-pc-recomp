"""Build and run tests/fpslim_check.c: the FP ops of runtime/simd_fp.h against the same ops of an earlier commit.

The base side's headers come from git (runtime/*.h at the base commit) into build/test/fpslim/base/. The default base
is the last commit before the result check's slow-path entries moved out of the call sites (FN(rd), FN(vrd)).

Usage: fpslim_check.py [random cases per FPCR value and op, default 100000] [--base <commit>]
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests' / 'diff'))
from common import MSYS_BIN, compiler  # noqa: E402

BASE = 'c1b5772b43ab5e14e3ed7974d207836ef10beb6a'
FLAGS = ['-fno-strict-aliasing', '-march=x86-64-v3', '-Wno-unused-function']


def base_headers(ref, dst):
    """Write runtime/*.h of commit ref into dst/runtime and return that directory."""
    out = dst / 'runtime'
    out.mkdir(parents=True, exist_ok=True)
    names = subprocess.check_output(['git', '-C', str(ROOT), 'ls-tree', '--name-only', ref, 'runtime/'], text=True)
    for name in names.split():
        if name.endswith('.h'):
            data = subprocess.check_output(['git', '-C', str(ROOT), 'show', f'{ref}:{name}'])
            (out / Path(name).name).write_bytes(data)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('n', nargs='?', default='100000')
    ap.add_argument('--base', default=BASE)
    args = ap.parse_args()
    work = ROOT / 'build' / 'test' / 'fpslim'
    work.mkdir(parents=True, exist_ok=True)
    base_rt = base_headers(args.base, work / 'base')
    src = str(ROOT / 'tests' / 'fpslim_check.c')
    exe = work / ('fpslim_check.exe' if os.name == 'nt' else 'fpslim_check')
    env = dict(os.environ)
    if os.name == 'nt' and MSYS_BIN.exists():
        env['PATH'] = str(MSYS_BIN) + os.pathsep + env.get('PATH', '')
    sides = [('base_', base_rt), ('cur_', ROOT / 'runtime')]
    for opt in ('-O1', '-O2'):   # the lifted code's level and the runtime's
        objs = []
        for side, inc in sides:
            obj = work / f'{side}side.o'
            subprocess.check_call([compiler(), opt, *FLAGS, '-I', str(inc), f'-DFPSLIM_SIDE={side}', '-c', src,
                                   '-o', str(obj)], env=env)
            objs.append(str(obj))
        subprocess.check_call([compiler(), opt, *FLAGS, '-I', str(ROOT / 'runtime'), '-DFPSLIM_MAIN', src, *objs,
                               '-o', str(exe)], env=env)
        print(opt, end=': ', flush=True)
        if subprocess.run([str(exe), args.n], env=env).returncode:
            return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
