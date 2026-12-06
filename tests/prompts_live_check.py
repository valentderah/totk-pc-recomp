"""Check the prompts-live.bin parser and the glyph remap of live button prompts (runtime/prompts_live_file.c); needs no
game files, SDL or controller. The C check builds files by hand; this runs also a file the Python writer
(tools/prompts_live.py pack) makes from synthetic data through the compiled parser, and compares what it read.

python tests/prompts_live_check.py --cc clang
"""
import argparse
import hashlib
import os
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import prompts_live  # noqa: E402

VARIANTS = 6   # PL_VARIANTS


def synthetic(rnd):
    """(textures, diamond) for prompts_live.pack: the sizes of the game's images, a texture of another size, a name of
    the longest the parser takes (63 bytes), and diamonds with the letters the styles put in the panes."""
    textures = []
    for name, side, fmt, size in (('Nt_KeyTexA_00', 108, 0x201, 16384), ('Nt_KeyTexL_00', 72, 0x201, 8192),
                                  ('N' * 63, 4, 0x1a01, 1)):
        images = [rnd.randbytes(size) for _ in range(VARIANTS)]
        textures.append((name, side, side, fmt, images[0], images))
    diamond = [(False, 'ABXY'), (False, 'BAYX'), (True, 'ABXY'), (False, '○×△□'), (True, '×○□△'), (False, 'E↑▬￿')]
    return textures, diamond


def parsed(exe, path, game='v143'):
    """The compiled parser's lines for a file, and its exit code."""
    done = subprocess.run([str(exe), str(path), game], capture_output=True, text=True, encoding='utf-8', errors='replace',
                          timeout=30)
    return done.stdout.splitlines(), done.returncode


def expected(textures, diamond):
    lines = [f'file version {prompts_live.VERSION} count {len(textures)} diamond 1']
    for i, (name, width, height, fmt, served, images) in enumerate(textures):
        digests = ' '.join(hashlib.sha256(image).hexdigest()[:8] for image in images)
        lines.append(f'texture {i} {name} {width} {height} {fmt} {len(served)} {hashlib.sha256(served).hexdigest()} {digests}')
    lines += [f'diamond {v} {int(shape)} ' + ' '.join(f'{ord(c):04x}' for c in letters)
              for v, (shape, letters) in enumerate(diamond)]
    return lines


def written_file(exe, temp):
    """The Python writer's file goes through the C parser: counts, sizes, hashes and diamond records come back the same,
    and a damaged copy is refused by both parsers."""
    textures, diamond = synthetic(random.Random(1))
    data = prompts_live.pack('v143', textures, VARIANTS, diamond)
    path = Path(temp) / prompts_live.NAME
    path.write_bytes(data)
    got, code = parsed(exe, path)
    assert code == 0 and got == expected(textures, diamond), f'the C parser read {got}, not {expected(textures, diamond)}'
    game, variants, read, read_diamond = prompts_live.read(data, 'v143')
    assert (game, variants, read_diamond) == ('v143', VARIANTS, diamond), 'the Python reader disagrees'
    assert [t['name'] for t in read] == [t[0] for t in textures]
    # a file with one texture only is read as well
    path.write_bytes(prompts_live.pack('v143', textures[:1], VARIANTS, diamond))
    got, code = parsed(exe, path)
    assert code == 0 and got == expected(textures[:1], diamond), got
    # both parsers refuse the same damage; the other game version is refused by the C one
    other = 'v121'
    for what, bad in (('body byte', data[:-20] + bytes([data[-20] ^ 1]) + data[-19:]), ('cut short', data[:-1]),
                      ('bytes left over', data + b'\0'), ('magic', b'XKPL' + data[4:])):
        path.write_bytes(bad)
        refused_by_both(exe, path, bad, what)
    path.write_bytes(data)
    got, code = parsed(exe, path, other)
    assert code == 1 and 'game version' in got[0], got
    try:
        prompts_live.read(data, other)
        raise AssertionError('the Python reader took a file for another game version')
    except ValueError:
        pass
    print('prompts_live: the Python writer\'s file is read back the same by the C parser')


def refused_by_both(exe, path, data, what, game='v143'):
    """Neither parser takes the file: the Python reader (the setup's and make_romfs_patches.py's test of a finished live
    folder) must not call whole a file the runtime then refuses."""
    path.write_bytes(data)
    try:
        prompts_live.read(data, game)
        raise AssertionError(f'{what}: the Python reader took it')
    except ValueError:
        pass
    got, code = parsed(exe, path, game)
    assert code == 1 and got and got[0].startswith('fail '), f'{what}: the C parser took it: {got}'


def forged(game=b'v143', variants=VARIANTS, textures=1, name=b'Nt_KeyTexA_00', width=4, height=4, size=16):
    """A file with the header and texture fields given as they are, the hashes right: what prompts_live.pack refuses to
    write but a damaged or other tool's file may hold."""
    image = b'a' * size
    body = struct.pack('<II', variants, textures)
    for _ in range(textures):
        body += struct.pack('<I', len(name)) + name + struct.pack('<4I', width, height, 0x201, size)
        body += hashlib.sha256(image).digest() + image * variants
    body += struct.pack('<I4H', 0, 65, 66, 88, 89) * variants
    return b'TKPL' + struct.pack('<II', prompts_live.VERSION, len(game)) + game + hashlib.sha256(body).digest() + body


def limits(exe, temp):
    """The Python reader refuses what the C parser refuses: the game version, the counts, a texture's name and size."""
    path = Path(temp) / prompts_live.NAME
    ok = forged()
    path.write_bytes(ok)
    got, code = parsed(exe, path)
    assert code == 0 and got[0].startswith('file version'), f'the forged file is not whole: {got}'
    assert prompts_live.read(ok, 'v143')[0] == 'v143'
    edge = forged(textures=prompts_live.MAX_TEXTURES, name=b'N' * 63, width=16384, height=16384)   # the largest the C parser takes
    path.write_bytes(edge)
    got, code = parsed(exe, path)
    assert code == 0, f'the C parser refuses the largest file: {got}'
    prompts_live.read(edge, 'v143')
    odd = forged(name=b'Nt_Key\xff\xfeTex')   # not UTF-8: the C parser takes any byte but NUL, so the Python reader does too
    path.write_bytes(odd)
    got, code = parsed(exe, path)
    assert code == 0, f'the C parser refuses a name that is not UTF-8: {got}'
    assert prompts_live.read(odd, 'v143')[2][0]['name'] == 'Nt_Key\\xff\\xfeTex'
    for what, bad in (('empty game version', forged(game=b'')), ('game version too long', forged(game=b'v' * 33)),
                      ('another game version', forged(game=b'v121')),
                      ('5 variants', forged(variants=5)), ('7 variants', forged(variants=7)),
                      ('no texture', forged(textures=0)), ('17 textures', forged(textures=17)),
                      ('empty name', forged(name=b'')), ('64-byte name', forged(name=b'N' * 64)),
                      ('NUL in the name', forged(name=b'Nt\0Key')),
                      ('width 0', forged(width=0)), ('height 0', forged(height=0)),
                      ('width 16385', forged(width=16385)), ('height 16385', forged(height=16385)),
                      ('empty image', forged(size=0)), ('image over 1 MiB', forged(size=prompts_live.MAX_BYTES + 1))):
        refused_by_both(exe, path, bad, what)
    print('prompts_live: the Python reader refuses what the C parser refuses')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='totk-prompts-live-') as temp:
        exe = Path(temp) / ('check.exe' if os.name == 'nt' else 'check')
        subprocess.run([args.cc, '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'runtime'),
                        str(ROOT / 'tests/prompts_live_check.c'), str(ROOT / 'runtime/prompts_live_file.c'),
                        str(ROOT / 'runtime/sha256.c'), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=30)
        written_file(exe, temp)
        limits(exe, temp)


if __name__ == '__main__':
    main()
