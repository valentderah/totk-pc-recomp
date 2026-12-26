"""Synthetic fixtures for the copy-only Autobuild history check (#1269)."""
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import check_autobuild as tool


def fixture():
    data = bytearray(2307856)
    struct.pack_into('<III', data, 0, 0x01020304, 0x49E946, 246072)
    struct.pack_into('<4I', data, 40, tool.ORDER, 311928, tool.HISTORY, 883524)
    struct.pack_into('<32I', data, 311928, 30, 0, *([999] * 29), 12345)
    struct.pack_into('<I', data, 883524, 30)
    for i in range(30):
        struct.pack_into('<I', data, 883528 + i * 6692, 6688)
    return data


class OrderTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.src = Path(temp.name) / 'progress.sav'
        self.dst = Path(temp.name) / 'result.sav'
        self.data = fixture()
        self.src.write_bytes(self.data)

    def test_check_and_rebuild(self):
        tool.check(self.src)
        self.assertFalse(self.dst.exists())
        tool.check(self.src, self.dst)
        self.assertEqual(self.src.read_bytes(), self.data)
        struct.pack_into('<29I', self.data, 311936, *range(1, 30))
        self.assertEqual(self.dst.read_bytes(), self.data)

    def test_never_replace(self):
        self.dst.write_bytes(b'existing')
        for path in (self.src, self.dst):
            with self.assertRaises(FileExistsError):
                tool.check(self.src, path)
        self.assertEqual(self.src.read_bytes(), self.data)
        self.assertEqual(self.dst.read_bytes(), b'existing')

    def test_valid_order_is_untouched(self):
        struct.pack_into('<30I', self.data, 311932, *reversed(range(30)))
        self.src.write_bytes(self.data)
        tool.check(self.src, self.dst)
        self.assertFalse(self.dst.exists())

    def test_reject_unknown_or_malformed(self):
        for pos, value in [(0, 1), (4, 1), (8, 0xffffffff), (44, 16), (52, 311928),
                           (56, tool.ORDER), (311928, 29), (311936, 7), (883524, 1), (883528, 0)]:
            with self.subTest(pos=pos):
                bad = self.data.copy()
                struct.pack_into('<I', bad, pos, value)
                self.src.write_bytes(bad)
                with self.assertRaises(ValueError):
                    tool.check(self.src, self.dst)
                self.assertFalse(self.dst.exists())
        for size in (20, 312000, 1084287, len(self.data) - 1):
            self.src.write_bytes(self.data[:size])
            with self.assertRaises(ValueError):
                tool.check(self.src, self.dst)
            self.assertFalse(self.dst.exists())


if __name__ == '__main__':
    unittest.main()
