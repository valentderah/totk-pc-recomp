"""Counterbalanced in-launch A/B series of one switch (runtime/perf.c rt_ab): a warm-up run, then pairs of runs with the
blocks in the order A B B A and B A A B, then tools/ab_summary.py over the pairs.

usage: ab_series.py <build dir> --save <backup> --script <input.txt> --seconds S --switch <NAME> [--pairs 2] [--block 2]
                    [--env K=V ...] [--out <dir>] [--tag <name>] [--affinity FF] [--no-warmup]

The switch (TOTK_<NAME>) must accept "ab" (rt_knob + RT_KNOB_ON, or its own parser): it is set to ab in every run, so
both sides run the same exe in the same launch and the run-to-run spread drops out. A route's heavy stretches fall into
the same blocks every run; the baab run of each pair puts them on the other side, so the mean of a pair cancels them.
Each run is a run_game.py --quiet launch at 1920x1080, immediate present, TOTK_TRACE=perf, its process limited to the
logical processors of --affinity (hex mask; FF = the first 4 cores with SMT on machine A).
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WIN = os.name == 'nt'
PY = ROOT / '.venv' / ('Scripts/python.exe' if WIN else 'bin/python')
BASE_ENV = ('TOTK_OUTPUT_RES=1920x1080', 'TOTK_FPS_LIMIT=240', 'TOTK_FULLSCREEN=0', 'TOTK_VK_PRESENT=immediate',
            'TOTK_TRACE=perf', 'TOTK_BACKGROUND_WINDOW=1', 'TOTK_ASSUME_FOCUS=1')


def run(a, tag, extra):
    log = a.out / f'{tag}.log'
    args = [str(PY), str(ROOT / 'tools' / 'run_game.py'), str(a.build), '--save', a.save, '--script', str(a.script),
            '--seconds', str(a.seconds), '--quiet', '--tag', tag, '--log', str(log)]
    for kv in BASE_ENV + tuple(a.env) + tuple(extra):
        args += ['--env', kv]
    # Set affinity before run_game.py starts so the game inherits the same mask.
    if WIN:
        # One command line: list2cmdline would escape the empty title as \"\", which cmd does not read.
        cmd = f'cmd /c start "" /b /wait /affinity {a.affinity} ' + subprocess.list2cmdline(args)
    else:
        cmd = ['taskset', a.affinity] + args
    print(f'{tag}: start', flush=True)
    rc = subprocess.call(cmd, cwd=ROOT)
    print(f'{tag}: rc={rc}', flush=True)
    if not WIN and rc:
        sys.exit(rc)   # taskset can fail before run_game.py replaces an old log
    return log


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('build', type=Path)
    ap.add_argument('--save', required=True)
    ap.add_argument('--script', type=Path, required=True)
    ap.add_argument('--seconds', type=float, required=True, help='world clock seconds per run')
    ap.add_argument('--switch', required=True, help='TOTK_<NAME> set to ab in every run')
    ap.add_argument('--pairs', type=int, default=2)
    ap.add_argument('--block', type=float, default=2, help='TOTK_AB block length, seconds of world clock')
    ap.add_argument('--env', action='append', default=[], metavar='K=V', help='more environment for every run')
    ap.add_argument('--out', type=Path, help='log directory; default <build>/logs/ab-<tag>')
    ap.add_argument('--tag', default='ab')
    ap.add_argument('--affinity', default='FF')
    ap.add_argument('--skip', type=float, default=3, help='ab_summary.py --skip')
    ap.add_argument('--no-warmup', action='store_true')
    a = ap.parse_args()
    a.out = (a.out or a.build / 'logs' / f'ab-{a.tag}').resolve()
    a.out.mkdir(parents=True, exist_ok=True)
    ab = [f'TOTK_{a.switch}=ab', f'TOTK_AB={a.block:g}']
    if not a.no_warmup:
        run(a, f'{a.tag}-warm', ab)
    logs = []
    for i in range(1, a.pairs + 1):
        logs.append(run(a, f'{a.tag}-{i}-abba', ab))
        logs.append(run(a, f'{a.tag}-{i}-baab', ab + ['TOTK_AB_ORDER=baab']))
    return subprocess.call([str(PY), str(ROOT / 'tools' / 'ab_summary.py'), '--skip', str(a.skip)] + [str(p) for p in logs])


if __name__ == '__main__':
    sys.exit(main())
