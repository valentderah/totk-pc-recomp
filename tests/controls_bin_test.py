"""controls.bin as tools/controls_page.py controls_bin writes it (make_romfs_patches.py --prompts live) against the size
rules of the loader (runtime/prompts_controls.c prompts_controls_load), read here again in Python: the sections follow
each other with nothing between and nothing after the texture list, the sets all have the one picture, shadow and
Pattern size, the keyboard's picture and the lines' table have the shapes the loader reads, and a blob that breaks one of
them is refused by this reader as the loader refuses it. The compiled loader is run on a blob of this writer by
tests/prompts_controls_check.py.

Usage: python tests/controls_bin_test.py
"""
import importlib.util
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('controls_page', ROOT / 'tools' / 'controls_page.py')
page = importlib.util.module_from_spec(spec)
spec.loader.exec_module(page)

PIC_W, PIC_H, N_LINES, N_VALUES = 580, 340, 10, 8
MAX_SLOTS, MAX_SETS, MAX_KEY_IDS, MAX_GUIDES, MAX_TEX = 32, 8, 128, 4, 16
LINES = N_LINES * (17 + N_VALUES * 25) + 20


def read(d):
    """The loader's reading of d: None when it refuses, else (sets, keys, tips, textures)."""
    n = len(d)
    if n < 36 or d[:4] != b'TKCP':
        return None
    version, _, slots, _, pat, pic, sh, sets = struct.unpack_from('<8I', d, 4)
    if version not in (3, 4) or slots > MAX_SLOTS or not 1 <= sets <= MAX_SETS or not (pic and sh and pat):
        return None
    at = 36 + 8 * slots
    at += (pic + sh + pat) * sets
    if at + 16 > n:
        return None
    bw, bh, block, keys = struct.unpack_from('<4I', d, at)
    at += 16
    if keys > MAX_KEY_IDS or bw * 4 < PIC_W or bh * 4 < PIC_H or not block or block > 32:
        return None
    at += PIC_W * PIC_H * 2 + sh + 8 * keys + 8 + LINES
    if at + 8 > n or d[at:at + 4] != b'TKAG':
        return None
    tips = struct.unpack_from('<I', d, at + 4)[0]
    at += 8
    if tips > MAX_GUIDES or at + 8 * tips > n:
        return None
    guide_set = sum(struct.unpack_from('<I', d, at + 8 * i + 4)[0] for i in range(tips))
    at += 8 * tips + guide_set * (sets + 1)
    textures = []
    if version >= 4:
        if at + 8 > n or d[at:at + 4] != b'TKTX' or struct.unpack_from('<I', d, at + 4)[0] > MAX_TEX:
            return None
        count = struct.unpack_from('<I', d, at + 4)[0]
        at += 8
        if at + 16 * count > n:
            return None
        for i in range(count):
            kind, _, digest = struct.unpack_from('<IIQ', d, at + 16 * i)
            if kind not in (page.TEX_PICTURE, page.TEX_SHADOW):
                return None
            textures.append((kind, digest))
        at += 16 * count
    if at < n:   # the optional last section: the tips for the Xbox layout, one list of animations per set
        if n - at < 8 or d[at:at + 4] != b'TKXL' or struct.unpack_from('<I', d, at + 4)[0] != sets:
            return None
        at += 8 + guide_set * sets
    return (sets, keys, tips, textures) if at == n else None


def blob(sets=5, tips=2, textures=((9, 1), (9, 2), (9, 3), (10, 4), (10, 5), (10, 6)), keys=90, xbox=False):
    pic, sh, pat = 4096, 512, 96
    s = [(bytes([i]) * pic, bytes([i]) * sh, bytes([i]) * pat) for i in range(sets)]
    boxes = [(0, 0, 0, 0)] * keys
    kbd = (148, 88, 16, bytes(PIC_W * PIC_H * 2), bytes(sh), boxes, (0, 0, 0, 0))
    sizes = [60 + 4 * i for i in range(tips)]
    tip_sets = [[bytes(z) for z in sizes] for _ in range(sets + 1)]
    return page.controls_bin(1000, [(8, 0), (16, 1), (24, 2)], 0, pat, s, kbd, bytes(LINES),
                             [(0, z) for z in sizes], tip_sets, list(textures),
                             [[bytes([1]) * z for z in sizes] for _ in range(sets)] if xbox else None)


def main():
    fails = 0

    def check(ok, what):
        nonlocal fails
        print(f'{"pass" if ok else "FAIL"}: {what}')
        fails += not ok
    check(len(page.LINE_ORDER) == N_LINES and page.MAX_KEYS == 6 and len(page.VALUES) == N_VALUES,
          'the lines table has the loader\'s N_LINES lines of N_VALUES values of six offsets')
    check(struct.calcsize('<Bffff') + N_VALUES * struct.calcsize('<B6I') == 17 + N_VALUES * 25,
          'a line of the table is the 17 + 8 x 25 bytes the loader skips')
    check((page.TEX_PICTURE, page.TEX_SHADOW) == (9, 10) and page.CONTROLS_VERSION == 4, 'version 4, kinds 9 and 10')
    good = blob()
    got = read(good)
    check(got is not None and got[0] == 5 and got[1] == 90 and got[2] == 2 and len(got[3]) == 6,
          'a v4 blob reads: sets, keys, tips and the texture list all there')
    check(good[4:8] == struct.pack('<I', 4), 'the version field is 4')
    check(read(blob(textures=())) is not None, 'an empty texture list is a blob the loader reads')
    check(read(good + b'\0') is None, 'a byte after the texture list is refused')
    check(read(good[:-1]) is None, 'a texture list cut short is refused')
    check(read(blob(textures=[(11, 1)])) is None, 'a texture of an unknown kind is refused')
    check(read(blob(textures=[(9, 1)] * 17)) is None, 'more than 16 textures are refused')
    check(read(blob(sets=9)) is None, 'more than 8 sets are refused')
    check(read(blob(tips=5)) is None, 'more than 4 tips are refused')
    check(read(blob(keys=129)) is None, 'more than 128 keys are refused')
    v3 = bytearray(good[:-8 - 16 * 6])
    v3[4:8] = struct.pack('<I', 3)
    check(read(bytes(v3)) is not None, 'version 3 (no texture list) still reads')
    check(read(bytes(v3) + good[-8 - 16 * 6:]) is None, 'version 3 with a texture list after it is refused')
    x = blob(xbox=True)
    check(read(x) is not None and x.startswith(good) and x[4:8] == good[4:8] and len(x) > len(good),
          'the Xbox tips section follows the old sections, which are written as before, version unchanged')
    check(read(x[:-1]) is None and read(x + b'\0') is None, 'a cut or longer Xbox tips section is refused')
    check(read(good) is not None, 'a file without the Xbox tips section is still accepted')
    check(read(x[:len(good)] + b'TKXL' + struct.pack('<I', 4) + x[len(good) + 8:]) is None,
          'Xbox tips of another number of sets are refused')
    try:
        blob(sets=0)
        check(False, 'a blob of no sets is refused by the writer')
    except (AssertionError, IndexError):
        check(True, 'a blob of no sets is refused by the writer')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
