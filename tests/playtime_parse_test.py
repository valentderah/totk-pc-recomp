"""Exercise the production playtime parser with complete, bounded file contents.

PLAYTIME_TEST_SOURCE selects unchanged playtime.c for a before comparison.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
DRIVER = r'''
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 2;
    uint8_t bytes[4096];
    size_t n = fread(bytes, 1, sizeof bytes, f);
    fclose(f);
    uint64_t seconds = 999;
    int accepted = parse(bytes, n, &seconds);
    int want = strcmp(argv[2], "reject") != 0;
    if (accepted != want || (want && seconds != strtoull(argv[2], NULL, 10))) {
        fprintf(stderr, "accepted=%d seconds=%llu expected=%s\n", accepted, (unsigned long long)seconds, argv[2]);
        return 1;
    }
    return 0;
}
'''


class PlaytimeParseTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cc = shutil.which(os.environ.get('CC', r'C:\msys64\ucrt64\bin\clang.exe' if os.name == 'nt' else 'clang'))
        if not cc:
            raise unittest.SkipTest('C compiler required')
        cls.temp = tempfile.TemporaryDirectory(prefix='totk-playtime-parse-')
        cls.addClassCleanup(cls.temp.cleanup)
        cls.folder = Path(cls.temp.name)
        source = Path(os.environ.get('PLAYTIME_TEST_SOURCE', str(ROOT / 'runtime/playtime.c'))).read_text(encoding='utf-8')
        cap = re.search(r'^#define TOTAL_CAP_S .*$', source, re.MULTILINE).group(0)
        start = source.index('static int parse(')
        end = source.index('// Holding lock.', start)
        cfile = cls.folder / 'parse.c'
        cfile.write_text('#include <stdint.h>\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n' + cap + '\n' + source[start:end] + DRIVER, encoding='utf-8')
        cls.exe = cls.folder / ('parse.exe' if os.name == 'nt' else 'parse')
        subprocess.run([cc, '-O2', '-Wall', '-Wextra', '-Werror', str(cfile), '-o', str(cls.exe)], check=True)

    def check_bytes(self, data, expected):
        path = self.folder / 'playtime.txt'
        path.write_bytes(data)
        result = subprocess.run([str(self.exe), str(path), str(expected) if expected is not None else 'reject'], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_valid_totals_and_line_endings(self):
        for data, total in ((b'total_seconds 0', 0), (b'total_seconds 42\n', 42),
                            (b'total_seconds 42\r\n', 42), (b'total_seconds 42\r', 42),
                            (b'\xef\xbb\xbftotal_seconds 7\n', 7),
                            (b'total_seconds\t00042', 42), (b'total_seconds 3153600000', 3153600000)):
            with self.subTest(data=data):
                self.check_bytes(data, total)

    def test_extra_file_contents_are_rejected(self):
        for data in (b'total_seconds 42\nextra', b'total_seconds 42\r\nextra',
                     b'total_seconds 42\x00extra', b'total_seconds 42\n' + b'x' * 100,
                     b'total_seconds 42\n\n'):
            with self.subTest(data=data):
                self.check_bytes(data, None)

    def test_invalid_or_out_of_range_numbers_are_rejected(self):
        for data in (b'total_seconds42', b'total_seconds -0', b'total_seconds +42',
                     b'total_seconds -18446744073709551615', b'total_seconds 3153600001',
                     b'total_seconds 18446744073709551616', b'total_seconds ', b''):
            with self.subTest(data=data):
                self.check_bytes(data, None)


if __name__ == '__main__':
    unittest.main(verbosity=2)
