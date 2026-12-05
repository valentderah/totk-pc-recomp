"""Check the DualSense adaptive trigger state machine of runtime/input.c against a recording SDL stub: connect, bow,
host menu, setting, pad replacement, SDL refusing the effect, the rumble re-issue and exit. No SDL library, no controller."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', required=True)
    parser.add_argument('--deps', type=Path, help='dependency include directory (SDL3/Vulkan); default: include/ beside '
                        "the compiler's bin/")
    args = parser.parse_args()
    nt = os.name == 'nt'
    if not args.deps:
        args.deps = Path(args.cc).resolve().parent.parent / 'include'
    with tempfile.TemporaryDirectory(prefix='totk-trigger-state-') as temp:
        exe = Path(temp) / ('check.exe' if nt else 'check')
        # input.c's code the test does not reach is dropped by the linker (-flto, --gc-sections), as in mouse_direct_check.py
        subprocess.run([args.cc, '-O2', '-flto', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                        *(['-fuse-ld=lld', '-Wl,--exclude-all-symbols'] if nt else []),
                        '-I', str(ROOT / 'runtime'), '-I', str(args.deps), '-I', str(args.deps / 'vma'),
                        str(ROOT / 'tests/pad_trigger_state_check.c'), str(ROOT / 'runtime/pad_trigger_effect.c'),
                        *([] if nt else ['-lm']), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=30)


if __name__ == '__main__':
    main()
