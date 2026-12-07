"""Shorten the two 1.4.3 scenery fades in verified copies of the user's sequences."""
import hashlib
import json
import struct
import os
import sys
import tempfile
from pathlib import Path

if sys.version_info >= (3, 14):
    from compression import zstd
else:
    from backports import zstd
from ultrawide_layout import anim_keys, panes, sarc_members

DICTIONARIES = 'Pack/ZsDic.pack.zs'


def dictionaries(frame):
    pack = zstd.decompress(frame)
    result = {}
    for lo, hi in sarc_members(pack).values():
        dictionary = zstd.ZstdDict(pack[lo:hi])
        result[dictionary.dict_id] = dictionary
    return result


def write_if_changed(path, data):
    if path.is_file() and path.read_bytes() == data:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    name = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as f:
            name = f.name
            f.write(data)
        os.replace(name, path)
    finally:
        if name:
            Path(name).unlink(missing_ok=True)


# Offsets of SeqOneShot{Open,Close}Scenery.FadeTime in each exact input.
FILES = {
    'Sequence/PrepareScreensOfLoading.module.ainb': (3916, '0ddccff59e2213954f7963b76a3b3225bbe1b28559c07ce7316f4335b818c722'),
    'Sequence/CloseLoadingFade.module.ainb': (6144, 'de4486900d4437d9e3978d2e1774eab104318b064a70cc466ee96d15db934d55'),
}

ICON = 'loading-symbol.bin'
OPTIONAL_FILES = (ICON,)
LAYOUT = 'UI/LayoutArchive/Common.Product.140.Nin_NX_NVN.blarc.zs'
LAYOUT_SHA256 = '613af5ec5547e27a025d0b603ef91fa48912c5109c1fffb7917276d1fd98d424'


def loading_symbol(packed, dictionary_pack):
    """Export the SaveLoadIcon positions and Loop scale curves from the 1.4.3 layout."""
    ds = dictionaries(dictionary_pack)
    archive = zstd.decompress(packed, zstd_dict=ds[zstd.get_frame_info(packed).dictionary_id])
    members = sarc_members(archive)

    def member(name):
        start, end = members[name]
        return archive[start:end]

    outer = member('blyt/SaveLoadIcon_00.bflyt')
    shapes = member('blyt/PaSaveLoadIcon_00.bflyt')
    loop = member('anim/PaSaveLoadIcon_00_Loop.bflan')
    anchors = panes(outer, 0, len(outer))
    dots = panes(shapes, 0, len(shapes))
    x, y = 960.0, 540.0
    for name in ('N_InOut_00', 'Pa_Load_00'):
        dx, dy = struct.unpack_from('<2f', outer, anchors[name] + 44)
        x, y = x + dx, y - dy
    period = struct.unpack_from('<H', loop, loop.index(b'pai1') + 8)[0]
    symbol = bytearray(struct.pack('<8sI4fI', b'LDICON01', 10, period, 30, x, y, 0xffc6fcff))
    for i in range(5):
        for side in ('U', 'D'):
            name = f'P_Pentagon{side}_{i:02}'
            at = dots[name]
            dx, dy = struct.unpack_from('<2f', shapes, at + 44)
            width, = struct.unpack_from('<f', shapes, at + 76)
            symbol.extend(struct.pack('<3f', dx, dy, width / 2))
            keys, = anim_keys(loop, 0, name, b'FLPA', 6)
            for key in keys:
                symbol.extend(loop[key:key + 12])
    return bytes(symbol)


def prepare(romfs, out):
    folder = out / 'quick-loading'
    manifest = folder / 'manifest.tsv'
    wanted = FILES.keys() | {DICTIONARIES, LAYOUT}
    inputs = {e['path']: e for e in json.loads((romfs / 'index.json').read_bytes())['files'] if e['path'] in wanted}
    rows = []
    with (romfs / 'romfs.bin').open('rb') as image:
        def read(path):
            entry = inputs[path]
            image.seek(entry['offset'])
            return image.read(entry['size'])

        for path, (offset, original_hash) in FILES.items():
            if path not in inputs:
                break
            data = bytearray(read(path))
            if hashlib.sha256(data).hexdigest() != original_hash:
                break
            struct.pack_into('<f', data, offset, .05)
            write_if_changed(folder / path, data)
            rows.append(f'{path}\t{len(data)}\t{hashlib.sha256(data).hexdigest()}\t{original_hash}\n')
        packed = read(LAYOUT) if LAYOUT in inputs and DICTIONARIES in inputs else b''
        if len(rows) == len(FILES) and hashlib.sha256(packed).hexdigest() == LAYOUT_SHA256:
            write_if_changed(folder / ICON, loading_symbol(packed, read(DICTIONARIES)))
        else:
            (folder / ICON).unlink(missing_ok=True)
    if len(rows) != len(FILES):
        manifest.unlink(missing_ok=True)
        return False
    write_if_changed(manifest, ''.join(rows).encode('ascii'))
    return True
