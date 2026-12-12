"""In-launch A/B summary of a TOTK_AB run (runtime/prof_win.c rt_ab): per perf window of 60 presents wholly in an A or a
B block, the frame interval, the replay time and, when logged, the CPU time per frame of the guest main thread and of the worker threads (not the render or replay thread); their means per frame on each side, and B - A.
Given several logs (tools/ab_series.py passes them as abba, baab of pair 1, then of pair 2, ...), it then prints per
metric the estimate of each pair (the mean of its two runs' B - A), their mean, the order bias (half the abba run's
B - A minus the baab run's, averaged over the pairs) and "resolved" when every pair has the same sign.

usage: ab_summary.py <log> [<log> ...] [--skip <seconds>]
"""
import argparse
import re
import sys

LINE = re.compile(r'perf: frame (\d+): interval avg ([0-9.]+) ms .*replay avg ([0-9.]+) ms; ab (\d+)/(\d+); world (-?[0-9.]+) s(?:; main avg ([0-9.]+) ms; workers avg ([0-9.]+) ms)?')


def summarize(path, skip):
    """Prints one log's A and B sides and B - A; returns B - A per metric (interval, replay, main, workers; main and
    workers None when the log has no chain numbers), or None when the log has no whole A and B windows."""
    side = {0: [], 1: []}
    for line in open(path, encoding='utf-8', errors='replace'):
        m = LINE.search(line)
        if not m or float(m.group(6)) < skip:
            continue
        b, n = int(m.group(4)), int(m.group(5))
        if b and b != n:
            continue   # a window across a block edge
        chain = (float(m.group(7)), float(m.group(8))) if m.group(7) else None
        side[1 if b else 0].append((n, float(m.group(2)), float(m.group(3)), chain))
    if not side[0] or not side[1]:
        print('no whole A and B windows (TOTK_AB unset, or the run too short)')
        return None

    def means(w):   # per frame over the side's frames: each window weighs its frames
        frames = sum(x[0] for x in w)
        return sum(x[0] * x[1] for x in w) / frames, sum(x[0] * x[2] for x in w) / frames, sum(x[0] * x[1] for x in w) / 1000

    def chain_means(w):   # main and workers CPU per frame, over the windows that carry them; None when none does
        c = [x for x in w if x[3]]
        frames = sum(x[0] for x in c)
        if not frames:
            return None
        return sum(x[0] * x[3][0] for x in c) / frames, sum(x[0] * x[3][1] for x in c) / frames

    ch = [chain_means(side[0]), chain_means(side[1])]
    for k, name in ((0, 'A'), (1, 'B')):
        iv, rp, secs = means(side[k])
        extra = f', main {ch[k][0]:5.2f} ms, workers {ch[k][1]:5.2f} ms' if ch[k] else ''
        print(f'{name}: {len(side[k]):3d} windows ({secs:5.1f} s), interval {iv:6.2f} ms ({1000 / iv:5.1f} fps), replay {rp:5.2f} ms{extra}')
    (ia, ra, _), (ib, rb, _) = means(side[0]), means(side[1])
    replay_change = f'{100 * (rb - ra) / ra:+.1f}%' if ra else 'n/a: A is zero'
    print(f'B - A: interval {ib - ia:+.2f} ms ({100 * (ib - ia) / ia:+.1f}%), replay {rb - ra:+.2f} ms ({replay_change})')
    d = {'interval': ib - ia, 'replay': rb - ra, 'main': None, 'workers': None}
    if ch[0] and ch[1]:
        print(f'B - A: main {ch[1][0] - ch[0][0]:+.2f} ms, workers {ch[1][1] - ch[0][1]:+.2f} ms (CPU time per frame; thread cycles)')
        d['main'], d['workers'] = ch[1][0] - ch[0][0], ch[1][1] - ch[0][1]
    return d


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('logs', nargs='+', help='one log, or the abba and baab logs of each pair in order')
    ap.add_argument('--skip', type=float, default=10, help='seconds of world clock left out after the load')
    a = ap.parse_args()
    runs = []
    for path in a.logs:
        if len(a.logs) > 1:
            print(f'== {path}')
        runs.append(summarize(path, a.skip))
    if len(a.logs) == 1:
        return 0 if runs[0] else 1
    if len(runs) % 2 or any(r is None for r in runs):
        print('pairs: need an even number of logs, each with whole A and B windows')
        return 1
    print(f'pairs: {len(runs) // 2} (abba + baab each)')
    for k in ('interval', 'replay', 'main', 'workers'):
        if any(r[k] is None for r in runs):
            continue
        pairs = [(runs[i][k] + runs[i + 1][k]) / 2 for i in range(0, len(runs), 2)]
        bias = sum((runs[i][k] - runs[i + 1][k]) / 2 for i in range(0, len(runs), 2)) / len(pairs)
        resolved = all(p < 0 for p in pairs) or all(p > 0 for p in pairs)
        print(f'B - A {k:8s}: {sum(pairs) / len(pairs):+.2f} ms, pairs ' + ' '.join(f'{p:+.2f}' for p in pairs)
              + f', order bias {bias:+.2f}, {"resolved" if resolved else "not resolved"}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
