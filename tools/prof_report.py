"""Report for a TOTK_PROFILE sampling profile (runtime/prof_win.c): top functions and the guest/runtime/outside split.

usage: prof_report.py <profile> <totk.map> [--top 40] [--chains 30]

The map is the lld one from the link (build/<version>/totk.map); its addresses are RVAs, the profile header carries the
runtime image base, so ASLR does not matter. Symbols in the map are labels without sizes: a Rip belongs to the nearest
symbol at or below it.

A profile taken with TOTK_PROFILE_RENDER=1 or TOTK_PROFILE_CHAINS=1 also has call chains: the report then adds the inclusive time per
function (a function counted once per chain), and for each module outside the exe the exe functions that call into it
and the longest common chains down to it.

A profile with per-thread lines (rip <hex> <count> <tid>, tinfo, window_*) also gets ms per frame and a per-thread
table: cycles over the window, running samples, samples at a syscall return (blocked or in the kernel), guest code, and
cycles minus running (kernel time at waits and wakes plus what sampling missed). Older profiles still load; when their
writer kept only the top Rips the report says how many samples are missing.
"""
import argparse
import bisect
import collections
import functools
import re
import sys
from pathlib import Path

# lld COFF LLDMapFile.cpp leaves Out and In empty for symbols: one header space plus sixteen column spaces.
SYM = re.compile(r'^([0-9a-f]{8}) +[0-9a-f]{8} +\d+ {17}(\S.*)$')


def load_map(path):
    syms = {}
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            m = SYM.match(line.rstrip('\n'))
            if m:
                syms.setdefault(int(m.group(1), 16), m.group(2))
    addrs = sorted(syms)
    return addrs, [syms[a] for a in addrs]


HEADER_INTS = ('samples', 'dropped', 'ticks', 'window_ns', 'window_tsc', 'window_frames', 'chainless', 'stacks_dropped')


def load_profile(path):
    """The profile as a dict. rips: (rip, count) of all threads (a Rip repeats once per thread in a profile with
    per-thread lines); rip_threads: (rip, count, tid), empty in an old profile; tinfo: tid -> (role, syscall samples,
    start cycles, end cycles), empty in an old profile; window_*, ticks: 0 in an old profile; truncated: 1 when the
    file does not end with a newline, so its last line was cut (the warning says where)."""
    prof = {'rips': [], 'rip_threads': [], 'modules': [], 'threads': [], 'tinfo': {}, 'stacks': [], 'base': 0,
            'truncated': 0}
    prof.update(dict.fromkeys(HEADER_INTS, 0))

    def parse(line):
        p = line.split(None, 3)
        if not p:
            return
        if p[0] == 'base':
            prof['base'] = int(p[1], 16)
        elif p[0] in HEADER_INTS:
            prof[p[0]] = int(p[1])
        elif p[0] == 'thread':
            prof['threads'].append((int(p[1]), int(p[2]), int(p[3])))
        elif p[0] == 'tinfo':
            f = line.split()
            prof['tinfo'][int(f[1])] = (f[2], int(f[3]), int(f[4]), int(f[5]))
        elif p[0] == 'module':
            prof['modules'].append((int(p[1], 16), int(p[2], 16), p[3]))
        elif p[0] == 'rip':
            rip, n = int(p[1], 16), int(p[2])
            prof['rips'].append((rip, n))
            if len(p) > 3:
                prof['rip_threads'].append((rip, n, int(p[3])))
        elif p[0] == 'stack':
            f = line.split()
            prof['stacks'].append((int(f[1]), [int(x, 16) for x in f[2:]]))

    text = Path(path).read_text()
    lines = text.splitlines()
    # The profiler ends every line with a newline (runtime/prof_win.c): a file that does not was cut, and its last
    # line is dropped even when it reads.
    cut = lines.pop() if text and not text.endswith('\n') else None
    for no, line in enumerate(lines, 1):
        try:
            parse(line)
        except (IndexError, ValueError):
            sys.exit(f'{path}: line {no} cannot be parsed ({line})')
    if cut is not None:
        print(f'WARNING: {path}: line {len(lines) + 1} is incomplete ({cut}), the profile ends there', file=sys.stderr)
        prof['truncated'] = 1
    return prof


def unwritten(prof):
    """Samples counted in the header but in no rip line and not dropped: an old writer kept only the top Rips."""
    return prof['samples'] - prof['dropped'] - sum(n for _, n in prof['rips'])


def ms_per_frame(prof):
    """(ms per frame of one sample, ms per frame of one cycle), or None without a window (old profile)."""
    if not (prof['ticks'] and prof['window_ns'] and prof['window_frames'] and prof['window_tsc']):
        return None
    frames = prof['window_frames']
    return prof['window_ns'] / prof['ticks'] / 1e6 / frames, prof['window_ns'] / prof['window_tsc'] / 1e6 / frames


def report_chains(prof, name_of, in_exe, top):
    stacks = prof['stacks']
    total = sum(n for n, _ in stacks) or 1
    print(f'\ncall chains: {total} samples in {len(stacks)} chains (render thread, or every thread with TOTK_PROFILE_CHAINS); '
          f'chain table full {prof["stacks_dropped"]}, no stack copy {prof["chainless"]}')
    lost = prof['samples'] - total - prof['stacks_dropped'] - prof['chainless']
    if lost and not prof['truncated']:
        print(f'WARNING: {lost} samples are in no stack line (the writer of this profile kept only the top chains)')
    incl = collections.Counter()
    for n, chain in stacks:
        for f in set(name_of(r) for r in chain):
            incl[f] += n
    print(f'\ninclusive, top {top} (% of chain samples)')
    for f, n in incl.most_common(top):
        print(f'  {100 * n / total:6.2f}%  {n:8d}  {f}')
    # Per outside module: the innermost exe frame of each chain whose leaf is in that module
    by_mod = collections.defaultdict(collections.Counter)
    paths = collections.defaultdict(collections.Counter)
    for n, chain in stacks:
        if not chain:   # prof_win.c never writes a stack line without frames; skip one rather than index it
            continue
        if in_exe(chain[0]):
            continue
        mod = name_of(chain[0]).split('!')[0]
        i = next((k for k, r in enumerate(chain) if in_exe(r)), None)
        if i is None:
            by_mod[mod]['(no exe frame in the chain)'] += n
            continue
        by_mod[mod][name_of(chain[i])] += n
        paths[mod][' < '.join(name_of(r) for r in chain[i:i + 4])] += n
    for mod, c in sorted(by_mod.items(), key=lambda kv: -sum(kv[1].values())):
        m = sum(c.values())
        print(f'\n{mod}: {100 * m / total:.2f}% of chain samples; exe callers')
        for f, n in c.most_common(12):
            print(f'  {100 * n / total:6.2f}%  {n:8d}  {f}')
        for pth, n in paths[mod].most_common(6):
            print(f'      {100 * n / total:6.2f}%  {pth}')


GAME_ROLES = ('main', 'guest')   # the game chain: the guest main thread and the workers (render and replay apart)


def report_threads(prof, name_of, conv, top):
    """Per thread: cycles, running and syscall samples, guest code, as ms per frame; then guest code on game threads."""
    ms, cyc_ms = conv
    guest = collections.Counter()
    by_fn = collections.Counter()
    for rip, n, tid in prof['rip_threads']:
        fn = name_of(rip)
        if fn.startswith('f_'):
            guest[tid] += n
            if prof['tinfo'].get(tid, ('host',))[0] in GAME_ROLES:
                by_fn[fn] += n
    samples = {tid: n for tid, n, _ in prof['threads']}
    rows = []
    for tid, (role, sys_n, c0, c1) in prof['tinfo'].items():
        n = samples.get(tid, 0)
        rows.append((cyc_ms * (c1 - c0) if c1 > c0 else 0.0, tid, role, n, sys_n))
    rows.sort(reverse=True)
    print(f'\nthreads, ms per frame ({prof["window_frames"]} frames, {prof["window_ns"] / 1e9:.2f} s, {prof["ticks"]} rounds; '
          'running = samples off a syscall return; kernel+unsampled = cycles - running)')
    print(f'  {"tid":>6s} {"role":6s} {"cycles":>7s} {"running":>7s} {"syscall":>7s} {"guest f_":>8s} {"krn+uns":>7s}')
    for cyc, tid, role, n, sys_n in rows:
        if cyc < 0.05 and n - sys_n == 0:
            continue
        run = ms * (n - sys_n)
        print(f'  {tid:6d} {role:6s} {cyc:7.2f} {run:7.2f} {ms * sys_n:7.2f} {ms * guest[tid]:8.2f} {cyc - run:7.2f}')
    groups = collections.Counter()
    for tid, (role, *_rest) in prof['tinfo'].items():
        groups[role] += guest[tid]
    print('guest f_ ms/frame by role: ' + ', '.join(f'{r} {ms * n:.2f}' for r, n in groups.most_common()) +
          f'; game threads (main + guest) {ms * sum(groups[r] for r in GAME_ROLES):.2f}')
    print(f'\ntop {top} guest functions on game threads (main + guest), ms per frame')
    for fn, n in by_fn.most_common(top):
        print(f'  {ms * n:7.3f}  {n:8d}  {fn}')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('profile')
    ap.add_argument('map')
    ap.add_argument('--top', type=int, default=40)
    ap.add_argument('--chains', type=int, default=30, help='inclusive functions listed from the call chains')
    a = ap.parse_args()
    prof = load_profile(a.profile)
    addrs, names = load_map(a.map)
    base = prof['base']
    exe = next((m for m in prof['modules'] if m[0] == base), None)
    exe_end = base + exe[1] if exe else base

    def in_exe(rip):
        return base <= rip < exe_end

    @functools.lru_cache(maxsize=None)
    def name_of(rip):
        if in_exe(rip):
            i = bisect.bisect_right(addrs, rip - base) - 1
            return names[i] if i >= 0 else '?'
        m = next((m for m in prof['modules'] if m[0] <= rip < m[0] + m[1]), None)
        return f'{Path(m[2]).name}!+{rip - m[0]:#x}' if m else 'unknown'
    total = sum(n for _, n in prof['rips']) or 1
    funcs = collections.Counter()
    cats = collections.Counter()
    for rip, n in prof['rips']:
        name = name_of(rip)
        funcs[name] += n
        if in_exe(rip):
            cats['guest (f_*)' if name.startswith('f_') else 'runtime host (exe)'] += n
        else:
            cats['outside: ' + name.split('!')[0]] += n
    blocked = ('outside: ntdll', 'outside: win32u', 'outside: KERNELBASE')   # waits and message loops: threads not running
    idle = sum(n for k, n in cats.items() if k.startswith(blocked))
    act = (total - idle) or 1
    conv = ms_per_frame(prof)
    print(f'samples {prof["samples"]} (in rip lines {total}, dropped {prof["dropped"]}), 1 ms nominal period; '
          f'ntdll/win32u/KERNELBASE (blocked threads) {100 * idle / total:.1f}%')
    lost = unwritten(prof)
    if lost and not prof['truncated']:
        print(f'WARNING: {lost} samples ({100 * lost / max(prof["samples"], 1):.1f}%) are in no rip line: the writer of this '
              'profile kept only the top Rips, so shares are of the written samples and absolute times undercount')
    print('\ncategory (% of all samples, % of running samples = all minus ntdll/win32u/KERNELBASE)')
    for k, n in cats.most_common():
        print(f'  {100 * n / total:6.2f}%  {"" if k.startswith(blocked) else format(100 * n / act, "6.2f") + "%":>7}  {n:8d}  {k}')
    print(f'\ntop {a.top} functions (% of samples{", ms per frame" if conv else ""})')
    for k, n in funcs.most_common(a.top):
        print(f'  {100 * n / total:6.2f}%  {format(conv[0] * n, "7.3f") if conv else ""}  {n:8d}  {k}')
    print('\nthreads (samples, % of them inside the exe)')
    for tid, n, ie in sorted(prof['threads'], key=lambda t: -t[1])[:12]:
        print(f'  tid {tid:6d} {n:8d}  {100 * ie / max(n, 1):5.1f}% in exe')
    if conv and prof['tinfo'] and prof['rip_threads']:
        report_threads(prof, name_of, conv, 25)
    if prof['stacks']:
        report_chains(prof, name_of, in_exe, a.chains)


if __name__ == '__main__':
    sys.exit(main())
