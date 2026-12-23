"""Check the native Load-screen save history on synthetic saves, without the game.

Writes a small profile, compiles runtime/native_save_history.c and the save storage of runtime/fs_host.c with
tests/native_save_history_check.c, and drives the hooks as the game's menus would. Also checks that the patch table
sends each site to the hook that expects it. That the sites are the right ones in the game needs a run of the game.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FILES = ('progress.sav', 'caption.sav', 'footprint.sav', 'direct_file_save_related.sav')
MANUAL_SLOT = 5
HISTORY = ROOT / 'runtime/native_save_history.c'


def jpeg(level):
    """A 256x144 baseline JPEG of one grey level: a DC step in the first block, then empty blocks."""
    def part(marker, body):
        return bytes([0xff, marker]) + struct.pack('>H', len(body) + 2) + body
    dc = bytes([1, 1] + [0] * 14 + [0, 7])   # code 0: no step, code 10: a 7-bit step
    ac = bytes([1] + [0] * 15 + [0])         # code 0: end of block
    bits = f'10{level:07b}0' + '00' * (32 * 18 - 1)
    bits += '1' * (-len(bits) % 8)
    data = bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8)).replace(b'\xff', b'\xff\0')
    return (b'\xff\xd8' + part(0xdb, b'\0' + b'\x08' * 64) + part(0xc0, struct.pack('>BHHB', 8, 144, 256, 1) + b'\1\x11\0') +
            part(0xc4, b'\0' + dc) + part(0xc4, b'\x10' + ac) + part(0xda, b'\1\1\0\0\x3f\0') + data + b'\xff\xd9')


def caption(date, place='', auto=0, level=64):
    """caption.sav: key and value pairs from 0x28, with the save's kind at 0x40 and its date from 0x68."""
    year, month, day, hour, minute, second = date
    pairs = [(1, 0)] * 3 + [(0x25f03caa, auto), (0xf74e0e8e, 0x100)] + [(1, 0)] * 3 + [
        (0xdfd840d3, month), (0x5ee50bed, second), (0x9811a3f7, year), (0xbd46f485, day),
        (0x23f3d75e, hour), (0x27853bf7, minute)]
    picture = jpeg(level)
    head = struct.pack('<III', 0, 0, 0x28 + 8 * len(pairs)).ljust(0x28, b'\0')
    head += b''.join(struct.pack('<II', *p) for p in pairs)
    return ((head.ljust(0x100, b'\0') + place.encode()).ljust(0x470, b'\0') + struct.pack('<I', len(picture)) + picture)


def save(date, seconds=None, **kw):
    """The four files of a save. seconds: the play time, None for a progress.sav that has none."""
    key = (0xe573f564, seconds) if seconds is not None else (1, 0)
    progress = struct.pack('<III', 0, 0, 0x40).ljust(0x28, b'\0') + struct.pack('<IIIIII', 1, 0, *key, 1, 0)
    return dict(zip(FILES, (progress, caption(date, **kw), b'footprint ' + repr(date).encode(), b'related')))


def digest(files):
    h = hashlib.sha256()
    for name in FILES:
        h.update(struct.pack('<q', len(files[name])) + files[name])
    return h.hexdigest()[:32]


def write(folder, files):
    folder.mkdir(parents=True)
    for name, data in files.items():
        (folder / name).write_bytes(data)


def play_text(seconds):
    return 'DAY' if seconds is None else f'DAY   {seconds // 3600} ч {seconds % 3600 // 60:02d} min'


def write_profile(profile, live, archived):
    """archived: (stamp, files). Returns each archived save's folder name."""
    for slot, files in live.items():
        write(profile / 'save' / f'{2:016x}{1:016x}' / f'slot_{slot:02d}', files)
    names = [f'{stamp:010d}-{digest(files)}' for stamp, files in archived]
    for name, (_, files) in zip(names, archived):
        write(profile / 'manual-history' / name, files)
    return names


def make_fixture(folder):
    live = {   # slot: (date, play time, automatic)
        1: ((2026, 5, 2, 9, 0, 0), 40000, 1),
        MANUAL_SLOT: ((2026, 5, 3, 8, 30, 0), 41000, 0),
        0: ((2026, 5, 4, 10, 0, 0), 44580, 1),
    }
    live_files = {slot: save(d, s, auto=a) for slot, (d, s, a) in live.items()}
    dates = {
        'new': ((2026, 5, 3, 12, 0, 0), 7322, 1700000900),
        'tie_late': ((2026, 5, 2, 9, 0, 0), 59, 1700000802),    # the date of a live save, twice
        'tie_early': ((2026, 5, 2, 9, 0, 0), 60, 1700000801),
        'damaged': ((2025, 6, 1, 0, 0, 0), 3600, 1700000700),
        'old': ((2025, 1, 2, 3, 4, 5), None, 1700000600),
    }
    dates |= {f'bulk{i}': ((2024, 1, i, 0, 0, 0), i, 1700000000 + i) for i in range(1, 21)}   # overfill the cache
    saves = []
    for n, (label, (date, seconds, stamp)) in enumerate(dates.items()):
        level = 20 + 4 * n
        files = save(date, seconds, place=f'Place_{label}', level=level + 64)
        saves.append(dict(label=label, date=date, seconds=seconds, stamp=stamp, files=files, level=level + 64))
    names = write_profile(folder / 'full', live_files, [(s['stamp'], s['files']) for s in saves])
    write_profile(folder / 'empty', live_files, [])

    history = folder / 'full/manual-history'
    hidden = [   # none of these may get a row
        (1700000950, live_files[MANUAL_SLOT]),               # the live manual save
        (1700000960, save((2026, 13, 1, 0, 0, 0))),          # no such month
        (1700000970, save((2026, 5, 9, 0, 0, 0), auto=1)),   # an autosave
    ]
    for stamp, files in hidden:
        write(history / f'{stamp:010d}-{digest(files)}', files)
    write(history / 'notes', save((2026, 5, 10, 0, 0, 0)))
    (history / names[3] / 'footprint.sav').write_bytes(b'damaged')

    rows = [(d, 1, slot, '', '', s, 0) for slot, (d, s, _) in live.items()]
    rows += [(s['date'], 0, 1, name, f"Place_{s['label']}", s['seconds'], s['level']) for s, name in zip(saves, names)]
    rows.sort(key=lambda r: (r[0], r[1], r[3]), reverse=True)   # newest first; a live save before its equals
    lines = [
        '#pragma once', '#include <stdint.h>', '#define FAKE_MAIN_SIZE 0x3b00000', 'extern uint8_t fake_main[];',
        '#define MOD_MAIN_BASE ((uint64_t)(uintptr_t)fake_main)', '#define RT_PATCH_PAGE 0x7000000000ull',
        f'#define LIVE_COUNT {len(live)}', f'#define MANUAL_SLOT {MANUAL_SLOT}', f'#define ROW_COUNT {len(rows)}',
        *(f'#define {macro} "{names[i]}"' for macro, i in (('NEW_SAVE', 0), ('DAMAGED_SAVE', 3), ('OLD_SAVE', 4))),
        '#ifdef FIXTURE_ROWS', f'static const int live_slots[] = {{{", ".join(map(str, live))}}};',
        'static const struct { int slot; int32_t date[6]; const char *name, *place, *text; int luma; } rows[] = {']
    for date, _, slot, name, place, seconds, level in rows:
        lines.append(f'    {{{slot}, {{{", ".join(map(str, date))}}}, "{name}", "{place}", "{play_text(seconds)}", {level + 128}}},')
    (folder / 'fixture.h').write_text('\n'.join(lines + ['};', '#endif', '']), encoding='utf-8')
    for header in ('layout.h', 'patches.h'):
        (folder / header).write_text('#include "fixture.h"\n', encoding='utf-8')


def check_sites():
    """The branch at each native_history site must reach the page offset whose hook was written for that site."""
    source = HISTORY.read_text(encoding='utf-8')
    offsets = {name: int(at, 16) for name, at in re.findall(r'#define (HOST_\w+)\s+\(RT_PATCH_PAGE \+ (0x\w+)\)', source)}
    hooks = {fn: offsets[name] for name, fn in re.findall(r'rt_register_host\((HOST_\w+), (\w+)\)', source)
             if name not in ('HOST_LIST_DAY', 'HOST_CONFIRM_DAY')}
    want = {int(site, 16): hooks[fn] for site, fn in
            re.findall(r'^// 0x(\w+): (?:ldr|bl|strb) .*\n(?://.*\n)*static void (hook_\w+)\(', source, re.M) if fn in hooks}
    want |= {0xcdadc8: offsets['HOST_LIST_DAY'], 0xba3ccc: offsets['HOST_CONFIRM_DAY']}
    table = (ROOT / 'recomp/patches-v143.txt').read_text(encoding='utf-8')
    sites = re.findall(r'^site native_history main (\w+) (\w+) (\w+)', table, re.M)

    def target(site, word):
        assert word >> 26 == 0x25, f'{site:#x}: {word:08x} is not a bl'
        step = word & 0x3ffffff
        return site + 4 * (step - (step >> 25 << 26))
    pages = {int(site, 16): target(int(site, 16), int(new, 16)) - want[int(site, 16)] for site, _, new in sites}
    assert set(pages) == set(want), f'sites {sorted(map(hex, pages))}, hooks for {sorted(map(hex, want))}'
    assert len(set(pages.values())) == 1, f'branches disagree on the patch page: {pages}'
    calls = {int(site, 16): target(int(site, 16), int(old, 16)) for site, old, _ in sites if int(old, 16) >> 26 == 0x25}
    assert calls == {0xba3ab4: 0xb49240, 0xb491a8: 0xb49240, 0xcdadc8: 0xba1730, 0xba3ccc: 0xba1730}, calls
    print(f'PASS {len(sites)} patch sites reach their hooks', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    sys.stdout.reconfigure(errors='backslashreplace')
    check_sites()
    with tempfile.TemporaryDirectory(prefix='totk-native-history-') as temp:
        folder = Path(temp)
        make_fixture(folder)
        source = (ROOT / 'runtime/fs_host.c').read_text(encoding='utf-8')
        marker = '// ---- mounts and paths'
        assert source.count(marker) == 1, 'save startup source boundary changed'
        (folder / 'save_startup.c').write_text(source[:source.index(marker)], encoding='utf-8')
        flags = [args.cc, '-O1', '-flto', '-march=x86-64-v3', '-ffunction-sections', '-fdata-sections', '-I', str(folder),
                 '-I', str(ROOT / 'runtime'), '-I', str(ROOT / 'runtime/platform')]
        if os.name == 'nt':
            flags += ['-D_WIN32_WINNT=0x0A00']
        hooks, exe = folder / 'hooks.o', folder / 'check.exe'
        # The hooks' time limits run on the check's clock; the storage keeps the real one.
        subprocess.run([*flags, '-Dplat_now_ns=fake_now_ns', '-c', str(HISTORY), '-o', str(hooks)], check=True)
        libs = ['-fuse-ld=lld', '-Wl,--exclude-all-symbols', '-lbcrypt', '-lpsapi', '-luser32', '-lwinmm', '-lole32',
                '-lshell32', '-luuid'] if os.name == 'nt' else ['-lpthread', '-ldl', '-lm']
        subprocess.run([*flags, '-Wl,--gc-sections', str(ROOT / 'tests/native_save_history_check.c'),
                        str(ROOT / 'runtime/sha256.c'), str(hooks), '-o', str(exe), *libs], check=True)
        for profile in ('full', 'empty'):
            result = subprocess.run([str(exe), str(folder / profile), profile], timeout=60)
            if result.returncode:
                return result.returncode
    return 0


if __name__ == '__main__':
    sys.exit(main())
