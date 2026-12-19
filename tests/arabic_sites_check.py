"""Check the Arabic callback ABI in a local 1.4.3 lift without executing guest code."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
# Each BL wrapper sets LR to site + 4 and dispatches to the same function as the original.
CALLS = {
    0x10baf50: 0x10b7538, 0x1d89a4: 0x10b77fc, 0x1d89f4: 0x10b7808,
    0x9a0d4c: 0x10ba970, 0x10ba930: 0x10ba970,
    0x1d8ab0: 0x1d8b54, 0x2d9f5c: 0x1d8b54, 0xcf56dc: 0x1d8b54,
}
READER = 0x10bbaec


def check(folder):
    table = (folder / 'main_table.c').read_bytes()
    header = (folder.parent / 'patches.h').read_bytes()
    slot, = re.findall(rb'X\((\d+), arabic, "TOTK_LANG", 0\)', header)
    guard = b'if (rt_patch_on[' + slot + b']) {'
    seen = set()
    for path in folder.glob('main_*.c'):
        data = path.read_bytes()
        if b'rt_arabic' not in data:
            continue
        for line in data.splitlines():
            if b'rt_arabic' not in line:
                continue
            m = re.search(rb'rt_arabic\(c, (0x[0-9a-f]+)ull, (0x[0-9a-f]+)ull\);', line)
            assert m, path
            base, site = (int(x, 16) for x in m.groups())
            assert site not in seen, hex(site)
            seen.add(site)
            enabled, original = line.split(b'} else {', 1)
            assert enabled.lstrip().startswith(guard) and b'rt_arabic' not in original, hex(site)
            if site == READER:
                assert b'return;' in enabled
                continue
            function = ('f_%x' % (base + CALLS[site])).encode()
            assert function + b'(c)' in original and function in table, hex(site)
            # A missed vlocals.py call leaves the cached return value in V0 stale.
            for op in (rb'VSYNC_OUT_D\(\d+\)', rb'VSYNC_IN\(\d+\)'):
                assert re.findall(op, enabled) == re.findall(op, original), hex(site)
    assert seen == set(CALLS) | {READER}, seen
    print(f'{len(seen)} Arabic sites verified')


if __name__ == '__main__':
    check(ROOT / 'generated/v143/main')
