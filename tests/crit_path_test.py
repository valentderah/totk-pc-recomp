"""Check the reporting boundary between runtime/kernel.c and tools/crit_path.py."""
import contextlib
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import crit_path  # noqa: E402


def recording(kind=2):
    header = struct.pack('<4sII', b'CRIT', 1, 2)
    thread = struct.pack('<IiII', 1, 0, 2, 7)
    events = [struct.pack('<QQIIHHI', i * 16000000, 18 + i, 1, 0, kind, 0, 0) for i in range(2)]
    return header + thread + b''.join(events)


class CoverageTest(unittest.TestCase):
    def analyze(self, data):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'capture.bin'
            path.write_bytes(data)
            out, err = io.StringIO(), io.StringIO()
            with patch.object(sys, 'argv', ['crit_path', str(path)]), contextlib.redirect_stdout(out), \
                    contextlib.redirect_stderr(err):
                crit_path.main()
            return out.getvalue(), err.getvalue()

    def test_range_and_mean(self):
        out, err = self.analyze(recording())
        self.assertIn('18 through 19 (0.016 s)', out)
        self.assertIn('mean interval 16.00 ms', out)
        self.assertEqual(err, '')

    def test_full_buffer_keeps_usable_interval(self):
        with patch.object(crit_path, 'CRIT_N', 2):
            out, err = self.analyze(recording())
        self.assertIn('buffer full', err)
        self.assertIn('18 through 19', out)

    def test_invalid_interval(self):
        data = bytearray(recording())
        struct.pack_into('<Q', data, len(data) - 32, 0)
        with self.assertRaisesRegex(SystemExit, 'timestamp at present 19'):
            self.analyze(data)

    def test_bad_input(self):
        for data, reason in [(b'CRIT', 'header'), (recording()[4:], 'header'),
                             (recording()[:14], 'truncated'), (recording()[:-1], 'truncated'),
                             (recording(9), 'unknown CRIT event')]:
            with self.subTest(reason=reason), self.assertRaisesRegex(SystemExit, reason):
                self.analyze(data)


if __name__ == '__main__':
    unittest.main()
