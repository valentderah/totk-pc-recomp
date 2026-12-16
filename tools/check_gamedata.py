"""Report repeated GameDataList hashes within each data type (#1773).

Python 3.14. Pass the unpacked mod file, plus the installed romfs directory
for dictionary-compressed input. No files are changed.

    python tools/check_gamedata.py GameDataList.Product.110.byml.zs --romfs path/to/romfs

Exit 0 for no repeats, 1 for repeats, 2 for unreadable input. Repeated hashes
are a reason to check a merge, not proof of save loss.
"""
import argparse
from collections import Counter
import compression.zstd as zstd
import json
from pathlib import Path
import struct

LIMIT = 64 << 20


def decompress(raw, dictionary=None):
    decoder = zstd.ZstdDecompressor(zstd_dict=dictionary, options={zstd.DecompressionParameter.window_log_max: 26})
    data = decoder.decompress(raw, LIMIT + 1)
    if len(data) > LIMIT or not decoder.eof or decoder.unused_data:
        raise ValueError('Expected a single complete Zstandard frame up to 64 MiB')
    return data


def dictionary_for(romfs, wanted):
    if not romfs:
        raise ValueError('This frame needs a dictionary. Pass --romfs pointing to the installed romfs directory')
    from shader_census import sarc

    files = json.loads((romfs / 'index.json').read_bytes())['files']
    for entry in files:
        if entry['path'] != 'Pack/ZsDic.pack.zs':
            continue
        with (romfs / 'romfs.bin').open('rb') as image:
            image.seek(entry['offset'])
            pack = decompress(image.read(min(entry['size'], LIMIT)))
        for member in sarc(pack).values():
            dictionary = zstd.ZstdDict(member)
            if dictionary.dict_id == wanted:
                return dictionary
    raise ValueError(f'Dictionary {wanted} missing from the installed RomFS')


def read_data(path, romfs=None):
    with path.open('rb') as stream:
        raw = stream.read(LIMIT + 1)
    if len(raw) > LIMIT:
        raise ValueError('File exceeds 64 MiB')
    if raw[:2] in (b'BY', b'YB'):
        return raw
    wanted = zstd.get_frame_info(raw).dictionary_id
    return decompress(raw, dictionary_for(romfs, wanted) if wanted else None)


def records(data):
    """Walk just Data -> type -> rows. Hash is an inline u32 or an offset to a u64."""
    if data[:2] not in (b'BY', b'YB'):
        raise ValueError('Expected a BYML file')
    little = data[:2] == b'YB'
    order = '<' if little else '>'
    word = struct.Struct(order + 'I')

    def u32(pos):
        return word.unpack_from(data, pos)[0]

    def count(pos, kind, limit):
        if data[pos] != kind:
            raise ValueError(f'Unexpected BYML node at {pos}')
        size = u32(pos) >> 8 if little else u32(pos) & 0xffffff
        if size > limit:
            raise ValueError('Unexpected BYML node size')
        return size

    table = u32(4)
    names = []
    for i in range(count(table, 0xc2, 65536)):
        start = table + u32(table + 4 + i * 4)
        names.append(data[start:data.index(0, start, start + 256)].decode('utf-8'))

    def mapping(pos):
        fields = {}
        for i in range(count(pos, 0xc1, 256)):
            p = pos + 4 + 8 * i
            key = names[u32(p) & 0xffffff if little else u32(p) >> 8]
            if key in fields:
                raise ValueError('Repeated BYML mapping key')
            fields[key] = data[p + 3], u32(p + 4)
        return fields

    kind, types = mapping(u32(12))['Data']
    if kind != 0xc1:
        raise ValueError('Expected a Data mapping')
    remaining = 1000000
    for name, (kind, pos) in mapping(types).items():
        if kind != 0xc0:
            raise ValueError(f'Expected an array for {name}')
        size = count(pos, 0xc0, remaining)
        remaining -= size
        offsets = pos + 4 + ((size + 3) & ~3)
        for i in range(size):
            if data[pos + 4 + i] != 0xc1:
                raise ValueError(f'Expected a mapping for {name}[{i}]')
            row = mapping(u32(offsets + i * 4))
            tag, key = row['Hash']
            if tag in (0xd4, 0xd5):
                key = struct.unpack_from(order + 'Q', data, key)[0]
            elif tag not in (0xd1, 0xd3):
                raise ValueError('Unsupported Hash type')
            tag, index = row['SaveFileIndex']
            if tag not in (0xd1, 0xd3):
                raise ValueError('Unsupported SaveFileIndex type')
            yield name, key, index, i


def report(data, show_all=False):
    seen = {}
    totals = Counter()
    repeated = Counter()
    examples = []
    for name, key, index, i in records(data):
        totals[index] += 1
        previous = seen.setdefault((name, key), (index, i))
        if previous[1] != i:
            repeated[name] += 1
            if show_all or len(examples) < 10:
                examples.append(f'{name} 0x{key:08x} rows {previous[1]} and {i} (indices {previous[0]}, {index})')
    if not totals:
        raise ValueError('Empty GameDataList')
    for index, total in sorted(totals.items()):
        print(f'SaveFileIndex {index if index != 0xffffffff else -1}: {total} rows')
    for name, total in sorted(repeated.items()):
        print(f'{name} extra rows with repeated hashes: {total}')
    print(f'Rows checked: {sum(totals.values())}. Extra rows with repeated hashes: {sum(repeated.values())}')
    if len(examples) < sum(repeated.values()):
        print('Showing the first ten repeats. Use --all for the complete list.')
    for example in examples:
        print(example)
    return int(bool(repeated))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('file', type=Path)
    parser.add_argument('--romfs', type=Path)
    parser.add_argument('--all', action='store_true', help='List all repeated rows instead of the first ten')
    args = parser.parse_args()
    try:
        return report(read_data(args.file, args.romfs), args.all)
    except (ValueError, OSError, LookupError, struct.error, zstd.ZstdError) as error:
        parser.error(f'Cannot read GameDataList ({error})')


if __name__ == '__main__':
    raise SystemExit(main())
