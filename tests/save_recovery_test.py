"""Run with python3 tests/save_recovery_test.py as an unprivileged Linux user. No game files needed."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

RUNTIME = Path(__file__).resolve().parents[1] / 'runtime'

# Each process starts with a fresh transaction state. Use the real Linux filesystem and commit worker.
HARNESS = r'''
#include "fs_host.c"

const RtConfig *rt_config(void) {
    static const RtConfig config = {.profile = "profile"};
    return &config;
}
void account_uid(uint64_t uid[2]) { uid[0] = 1; uid[1] = 0; }
void rt_log(const char *fmt, ...) { (void)fmt; }
void rt_fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(1);
}

int main(int argc, char **argv) {
    ready();
    work_create();
    if (argc == 2 && !strcmp(argv[1], "commit")) {
        char *file = join(work_root, "progress.sav");
        save_touched();
        need(plat_file_write(file, "third", 5), "write progress");
        free(file);
        need(save_commit() == 0, "commit progress");
        fs_save_flush();
    }
    return 0;
}
'''


@unittest.skipUnless(sys.platform == 'linux', 'requires Linux directory permissions')
class SaveRecovery(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.exe = Path(temp.name) / 'recover'
        # fs_host.c includes cpu.h, which uses Clang builtins.
        subprocess.run(['clang', '-O2', '-march=x86-64-v2', '-ffunction-sections', '-fdata-sections',
                        '-Wl,--gc-sections', '-I', RUNTIME, '-x', 'c', '-', RUNTIME / 'platform/linux.c',
                        RUNTIME / 'platform/common.c', '-pthread', '-ldl', '-lm', '-o', cls.exe],
                       input=HARNESS, text=True, check=True, timeout=120)

    def test_restart_after_partial_removal(self):
        self.check_recovery(commit=False)

    def test_commit_after_partial_removal(self):
        self.check_recovery(commit=True)

    def check_recovery(self, commit):
        with tempfile.TemporaryDirectory() as tmp:
            profile = Path(tmp) / 'profile'
            tx = profile / 'save-tx'
            older = tx / 'ready-0000000001'
            newer = tx / 'ready-0000000002'
            protected = older / 'slot'
            protected.mkdir(parents=True)
            (protected / 'marker').write_bytes(b'old')
            (older / 'progress.sav').write_bytes(b'first')
            (newer / 'slot').mkdir(parents=True)
            (newer / 'slot/marker').write_bytes(b'new')
            (newer / 'progress.sav').write_bytes(b'second')

            # An open file can still be unlinked on Linux. Deny unlink in just one subdirectory.
            protected.chmod(0o500)
            try:
                if os.access(protected, os.W_OK):
                    self.skipTest('this user or filesystem can write to a 0500 directory')
                subprocess.run([self.exe, 'commit' if commit else 'load'], cwd=tmp, check=True, timeout=15)
                self.assertFalse((older / 'progress.sav').exists())
                self.assertEqual((protected / 'marker').read_bytes(), b'old')
                self.assertEqual((tx / 'work/slot/marker').read_bytes(), b'new')
            finally:
                if protected.exists():
                    protected.chmod(0o700)

            subprocess.run([self.exe, 'load'], cwd=tmp, check=True, timeout=15)
            for folder in (profile / 'save' / f'{1:032x}', tx / 'work'):
                self.assertEqual((folder / 'slot/marker').read_bytes(), b'new')
                self.assertEqual((folder / 'progress.sav').read_bytes(), b'third' if commit else b'second')
            self.assertEqual(list(tx.glob('ready-*')), [])


if __name__ == '__main__':
    unittest.main()
