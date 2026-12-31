"""Compile and run a small counted AArch64 loop with a pending preemption at its back-edge."""
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests'))
from exefs_patches_test import JT_DATA, JT_RO, JT_TEXT, RET, nso  # noqa: E402

# mov w8, #0. Loop at 0xc adds v1 to v0 and increments w8, then subs w0, w0, #1 and b.ne 0xc.
# Fall through to mov w0, w8 and ret. Reuse the header and function seed of the jump table fixture.
WORDS = (0x52800008, 0x4EA18400, 0x11000508, 0x71000400, 0x54FFFFA1, 0x2A0803E0, RET)
CHECK = r'''
#include <assert.h>
#include "cpu.h"
void TEST_FUNCTION(Cpu *);
volatile int g_fnprof;
void fnprof_hit(uint64_t pc, uint64_t lr, uint64_t x0) { (void)pc; (void)lr; (void)x0; }
int kern_loop_poll_enabled;
static int requests, clear_once, pending;

void kern_loop_checkpoint(void *thread) {
    assert(thread == &pending && pending);
    requests++;
    if (clear_once) pending = 0;
}

static void trial(unsigned trips, int on, int has_thread, int request, int clear) {
    pending = request;
    clear_once = clear;
    kern_loop_poll_enabled = on;
    requests = 0;
    Cpu c = {0};
    c.thread = has_thread ? &pending : NULL;
    c.x[0] = trips;
    c.v[1] = ((__uint128_t)9 << 96) + 5;
    TEST_FUNCTION(&c);
    assert(c.x[0] == trips && c.v[0] == trips * c.v[1]);
    int expect = on && has_thread && request ? (int)trips - 1 : 0;
    assert(requests == (clear && expect ? 1 : expect));
}

int main(void) {
    for (unsigned n = 1; n <= 256; n++)
        for (int bits = 0; bits < 16; bits++)
            trial(n, bits & 1, bits & 2, bits & 4, bits & 8);
    return 0;
}
'''


def main():
    compiler = os.environ.get('CC') or shutil.which('clang') or 'clang'
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        exefs = root / 'exefs'
        exefs.mkdir()
        (exefs / 'main').write_bytes(nso(JT_TEXT[:8] + struct.pack('<7I', *WORDS), JT_RO, JT_DATA))
        patches = root / 'gates.txt'
        emit = [sys.executable, str(ROOT / 'recomp/gen.py'), '--modules', 'main', '--jobs', '1',
                '--exefs', str(exefs), '--out', str(root / 'gen'), '--patches', str(patches)]
        for invalid, why in [('poll main 10 18\n', 'not a direct branch'),
                             ('poll main c 18\nspin main c 18\n', 'back-edge twice'),
                             ('spin main c 18\npoll main c 18\n', 'back-edge twice')]:
            patches.write_text(invalid)
            result = subprocess.run(emit, text=True, capture_output=True)
            assert result.returncode and why in result.stderr, result.stderr
        patches.write_text('poll main c 18\n')
        subprocess.run(emit, check=True)
        directory = root / 'gen/main'
        assert json.loads((directory / 'manifest.json').read_text())['stats']['loop_polls'] == 1
        chunks = sorted(directory.glob('main_*.c'))
        matches = [c for c in chunks if 'rt_loop_poll(' in c.read_text()]
        assert len(matches) == 1
        text = matches[0].read_text().split('rt_loop_poll(')[0]
        name = re.findall(r'void (f_[0-9a-f]+)\(Cpu \*c_\) \{', text)[-1]
        harness = root / 'exercise.c'
        harness.write_text(CHECK.replace('TEST_FUNCTION', name))
        exe = root / ('check.exe' if os.name == 'nt' else 'check')
        for level in ('-O1', '-O2'):
            subprocess.run([compiler, level, '-fno-strict-aliasing', '-Wno-unused-label',
                            '-I', str(ROOT / 'runtime'), '-I', str(root / 'gen'), str(matches[0]),
                            str(harness), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)
    print('Loop polls passed 4096 cases each at -O1 and -O2, plus three invalid tables.')


if __name__ == '__main__':
    main()
