"""Synthetic GameDataList fixtures. Run with Python 3.14."""
from contextlib import redirect_stdout
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import check_gamedata as check


def fixture(order, keys=(17, 17, 21), wide=False):
    """Build a Data map with one type and a row for each key."""
    data = bytearray(256)
    endian = 'little' if order == '<' else 'big'

    def node(pos, tag, size):
        data[pos:pos + 4] = bytes([tag]) + size.to_bytes(3, endian)

    def field(pos, key, tag, value):
        data[pos:pos + 4] = key.to_bytes(3, endian) + bytes([tag])
        struct.pack_into(order + 'I', data, pos + 4, value)

    struct.pack_into(order + '2sHIII', data, 0, b'YB' if order == '<' else b'BY', 2, 16, 0, 80)
    names = [b'Data', b'Bool64bitKey' if wide else b'Bool', b'Hash', b'SaveFileIndex']
    node(16, 0xc2, 4)
    pos = 40
    for i, name in enumerate(names):
        struct.pack_into(order + 'I', data, 20 + i * 4, pos - 16)
        data[pos:pos + len(name)] = name
        pos += len(name) + 1
    struct.pack_into(order + 'I', data, 36, pos - 16)
    node(80, 0xc1, 1)
    field(84, 0, 0xc1, 92)
    node(92, 0xc1, 1)
    field(96, 1, 0xc0, 104)
    node(104, 0xc0, len(keys))
    for i, key in enumerate(keys):
        data[108 + i] = 0xc1
        row = 132 + 20 * i
        struct.pack_into(order + 'I', data, 112 + i * 4, row)
        node(row, 0xc1, 2)
        if wide:
            struct.pack_into(order + 'Q', data, 224 + 8 * i, key)
        field(row + 4, 2, 0xd5 if wide else 0xd3, 224 + 8 * i if wide else key)
        field(row + 12, 3, 0xd1, i)
    return data


class GameDataTest(unittest.TestCase):
    def test_repeats(self):
        for order in ('<', '>'):
            with redirect_stdout(io.StringIO()) as output:
                self.assertEqual(check.report(fixture(order)), 1)
            self.assertIn('Bool extra rows with repeated hashes: 1', output.getvalue())
            self.assertIn('rows 0 and 1 (indices 0, 1)', output.getvalue())

    def test_full_width(self):
        for order in ('<', '>'):
            keys = (1, 2**32 + 1, 2**63 + 1)
            with redirect_stdout(io.StringIO()):
                self.assertEqual(check.report(fixture(order, keys, True)), 0)
                self.assertEqual(check.report(fixture(order, (keys[2], keys[2]), True)), 1)

    def test_files(self):
        raw = bytes(fixture('<'))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'test.byml'
            for data in (raw, check.zstd.compress(raw)):
                path.write_bytes(data)
                self.assertEqual(check.read_data(path), raw)
                self.assertEqual(path.read_bytes(), data)
            for bad in (data[:-1], data + b'extra'):
                path.write_bytes(bad)
                with self.assertRaises(ValueError):
                    check.read_data(path)

    def test_all_occurrences(self):
        with redirect_stdout(io.StringIO()) as output:
            self.assertEqual(check.report(fixture('<', (17, 17, 17))), 1)
        self.assertIn('Bool extra rows with repeated hashes: 2', output.getvalue())
        self.assertIn('rows 0 and 2', output.getvalue())

    def test_bad_input(self):
        bad = fixture('>')
        bad[108] = 0
        for data in [bad, b'', fixture('<')[:120], fixture('>')[:20]]:
            with self.assertRaises((ValueError, IndexError, struct.error)):
                check.report(data)


if __name__ == '__main__':
    unittest.main()
