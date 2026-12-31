"""Check Autobuild history order in a copy of progress.sav (issue #1269).

Close the game and back up the whole profile first. Run on a copy of a slot file:
    python tools/check_autobuild.py path/to/progress.sav
    python tools/check_autobuild.py path/to/progress.sav --output recovered.sav

Only the observed full-history pattern [0, 999, ..., 999] can be rebuilt. The
replacement uses slot order. The lost chronology cannot be inferred. Test the
result as progress.sav in a separate profile copy with cheats off. This does
not restore missing blueprint data or check other save fields.
"""
import argparse
from pathlib import Path
import struct

# Field IDs identified by Nivgnis in #1269. Values are offsets into the data area.
HISTORY = 0xA56722B6
ORDER = 0xD27F8651
COUNT = 30
RANKS = struct.Struct('<30I')
DAMAGED = (0,) + (999,) * 29
# Only offer output for the header and record sizes verified in the 1.4.3 report.
LAYOUT = (0x49E946, 246072, 2307856, 883524)


def inspect(data):
    if len(data) < 40:
        raise ValueError('Truncated save header')
    magic, version, start = struct.unpack_from('<III', data)
    if magic != 0x01020304 or not 40 <= start <= len(data) or start % 8:
        raise ValueError('Unsupported progress.sav header')
    fields = {}
    for key, offset in struct.iter_unpack('<II', memoryview(data)[40:start]):
        if key in (HISTORY, ORDER):
            if key in fields or offset % 4 or not start <= offset <= len(data) - 4:
                raise ValueError('Invalid or duplicate Autobuild field')
            fields[key] = offset
    if len(fields) != 2:
        raise ValueError('Missing Autobuild fields')
    for offset in fields.values():
        if struct.unpack_from('<I', data, offset)[0] != COUNT:
            raise ValueError('Unexpected Autobuild slot count')
    order = fields[ORDER] + 4
    history = fields[HISTORY]
    if order + RANKS.size > history:
        raise ValueError('Unexpected order table location')
    pos = history + 4
    for _ in range(COUNT):
        if pos + 4 > len(data) or struct.unpack_from('<I', data, pos)[0] != 6688:
            raise ValueError('Only a full history with the tested record sizes is supported')
        pos += 4 + 6688
    if pos > len(data):
        raise ValueError('Truncated history')
    return order, RANKS.unpack_from(data, order), (version, start, len(data), history)


def check(source, output=None):
    with source.open('rb') as stream:
        data = stream.read(4 * 1024 * 1024 + 1)
    if len(data) > 4 * 1024 * 1024:
        raise ValueError('Unexpected save size')
    offset, ranks, layout = inspect(data)
    if sorted(ranks) == list(range(COUNT)):
        print('History ranks are a permutation of 0 through 29. No output written.')
        return
    if ranks != DAMAGED:
        raise ValueError('Inconsistent ranks differ from #1269. No repair attempted.')
    print('Found rank 0 followed by 29 ranks of 999, as in #1269.')
    if output is None:
        return
    if layout != LAYOUT or offset != 311932:
        raise ValueError('Untested save layout. No output written.')
    result = bytearray(data)
    RANKS.pack_into(result, offset, *range(COUNT))
    with output.open('xb') as stream:
        stream.write(result)
    print(f'Created {output} in slot order. Original chronology is unknown.')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('source', type=Path)
    parser.add_argument('--output', type=Path, help='Create a new file without overwriting any existing file')
    args = parser.parse_args()
    try:
        check(args.source, args.output)
    except (ValueError, OSError) as error:
        parser.error(str(error))


if __name__ == '__main__':
    main()
