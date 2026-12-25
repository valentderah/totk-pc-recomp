"""Check that a crash report ends with the line that names its fault.

python tests/crash_report_check.py build/<dir>/totk.exe
Runs the four --probe-crash-* modes of the built runtime, each of which faults on purpose. No game files and no window.
"""
import argparse
from pathlib import Path
import re
import subprocess

PROBES = ('host', 'call', 'null', 'race')
# "FATAL: <what> (<code>) at host <pointer> (<module>[+<offset>])[, <access> address <address>]"
FATAL = re.compile(r'^FATAL: (.+?) \(0x[0-9a-f]+\) at (host \S+) \((.+?)\)(, \w+ address \w+)?$')


def check(exe, probe):
    """The failure of one probe's report, or None."""
    run = subprocess.run([str(exe), f'--probe-crash-{probe}'], capture_output=True, text=True, errors='replace',
                         timeout=120)
    lines = [line for line in (run.stdout + run.stderr).splitlines() if line.strip()]
    fatal = next((m for m in map(FATAL.match, lines) if m), None)
    if run.returncode != 71 or not fatal:
        return f'exit {run.returncode}, {"a" if fatal else "no"} FATAL line'
    what, host, where, access = fatal.groups()
    if where == 'outside every module':   # no module, no offset: the address itself
        where = f'{host} ({where})'
    want = f'crash: {what} at {where}{access or ""}'
    if lines[-1] != want:
        return f'last line is\n    {lines[-1][:200]}\n  expected\n    {want}'
    print(f'{probe}: {lines[-1]}')
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('exe', type=Path, help='a built totk.exe')
    exe = parser.parse_args().exe.resolve()
    failed = 0
    for probe in PROBES:
        why = check(exe, probe)
        if why:
            failed += 1
            print(f'{probe}: FAILED: {why}')
    print(f'crash report: {"FAILED" if failed else "passed"} ({len(PROBES)} probes, {failed} failed)')
    return 1 if failed else 0


if __name__ == '__main__':
    raise SystemExit(main())
