"""Exercise the snapshot worker with real platform threads and synthetic host and device ranges."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r'''
#include "platform/platform.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint64_t lo, hi, off; unsigned host; } Reg;
typedef struct { uint8_t *map, *cpu; } Arena;
enum { COUNT = 256, STRIDE = 4096, BYTES = COUNT * STRIDE };
static uint8_t guest[BYTES], gpu[BYTES], host[BYTES];
static Arena arena = {gpu, host};
static struct { Arena *arena; Reg reg[COUNT]; int nreg; } U;
static int enable, fail, starts, mirror_count, indexes, checks;
static uint64_t mirror_fence, written;
static uint32_t submitter, last_mirror;
#define RT_KNOB_ON(mode) ((mode) && enable)
static int vk_mirror_on = 1;   // 0: no mirrors to prepare, the worker only copies
enum { PCORE_SNAPSHOT = 5 };
static void perf_core_thread(int role) { (void)role; }
#define rt_knob(name, def) 1
#define rt_log(...) ((void)0)

static PlatThread *start_thread(PlatThreadFn fn, void *arg, const char *name) {
    starts++;
    return fail ? NULL : plat_thread_new(fn, arg, name);
}
#define plat_thread_new start_thread
static void vk_mem_mirror_begin(void) {
    last_mirror = plat_thread_id();
    mirror_count++;
    mirror_fence = (uint64_t)mirror_count;
}
static void ix_build(void) { assert(plat_thread_id() == submitter); indexes++; }
static void binds_build(void) { assert(plat_thread_id() == submitter); checks++; }

WORKER
    assert(plat_thread_id() == submitter);
    if (!n) return;
    int fast = n != 2;
    uint64_t total = n == 3 ? BYTES - 1 : BYTES;
    uint8_t *map = gpu, *cpu = n == 4 ? NULL : host;
TEST_COPY_BLOCK
    written = hbytes;
}

SUBMIT
SHUTDOWN
}

int main(int argc, char **argv) {
    fail = argc > 1;
    submitter = plat_thread_id();
    U.arena = &arena;
    int want_index = 0;
    for (int trial = 0; trial < 256; trial++) {
        int mode = trial % 5;
        enable = trial % 7 != 0;
        vk_mirror_on = trial % 3 != 0;
        U.nreg = trial % 11 ? COUNT : COUNT - 1;
        uint8_t value = (uint8_t)(1 + trial % 247);
        memset(gpu, 0, sizeof gpu);
        memset(host, 0, sizeof host);
        memset(guest, value, sizeof guest);
        uint64_t expected = 0;
        for (int i = 0; i < U.nreg; i++) {
            uint64_t at = (uint64_t)i * STRIDE;
            uint64_t size = STRIDE - (i + trial) % 61;
            uint64_t p = (uintptr_t)(guest + at);
            int keep = mode != 4 && i % 3 < 2;
            U.reg[i] = (Reg){p, p + size, at, keep};
            guest[at] = (uint8_t)(i + trial);
            if (keep) expected += size;
        }
        written = 0;
        vk_usnap_prepare(NULL, mode, trial + 1);
        assert(mirror_fence == trial + 1);
        assert((last_mirror == submitter) == (!enable || fail || !vk_mirror_on));
        want_index += mode && mode != 2;
        assert(indexes == want_index && checks == want_index);
        assert(written == (mode ? expected : 0));
        for (int i = 0; i < U.nreg; i++) {
            Reg r = U.reg[i];
            uint64_t size = r.hi - r.lo;
            if (mode) assert(!memcmp(gpu+r.off, guest+r.off, size));
            else assert(gpu[r.off+1] == 0);
            if (mode && r.host) assert(!memcmp(host+r.off, guest+r.off, size));
            else assert(host[r.off+1] == 0);
            if (size < STRIDE) assert(!gpu[r.off+size] && !host[r.off+size]);
        }
        if (trial % 41 == 40) vk_usnap_shutdown();
    }
    vk_usnap_shutdown();
    vk_usnap_shutdown();
    assert(!W.thread && starts == (fail ? 1 : 7));
    puts(fail ? "worker start failure fallback passed" : "snapshot handoff and shutdown passed");
    return 0;
}
'''


def harness(s):
    worker = s[s.index("static uint64_t copy_regions("):s.index("\n", s.index("static void snapshot_begin("))]
    copy = s[s.index("    int cut = 0;"):s.index("    U.on = 1;\n")]
    copy = "\n".join(line for line in copy.splitlines() if "vmaFlushAllocation" not in line)
    submit = s[s.index("void vk_usnap_begin("):s.index("void vk_usnap_end(")]
    shutdown = s[s.index("void vk_usnap_shutdown("):s.index("    plat_mutex_lock(&free_lock);", s.index("void vk_usnap_shutdown("))]
    return HARNESS.replace("WORKER", worker).replace("TEST_COPY_BLOCK", copy).replace("SUBMIT", submit).replace("SHUTDOWN", shutdown)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default=shutil.which("clang") or "cc")
    args = parser.parse_args()
    s = (ROOT / "runtime/vk_usnap.c").read_text(encoding="utf-8")
    platform = ROOT / "runtime/platform"
    win = sys.platform == "win32"
    flags = ["-D_WIN32_WINNT=0x0A00", "-Wl,--gc-sections", "-lwinmm", "-lpdh", "-lbcrypt",
             "-lole32", "-lshell32", "-lrstrtmgr", "-luser32", "-luuid"] if win else ["-Wl,--gc-sections", "-pthread", "-ldl", "-lm"]
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=ROOT / "build", prefix="snapshot-") as tmp:
        source, exe = Path(tmp) / "test.c", Path(tmp) / "test.exe"
        source.write_text(harness(s), encoding="utf-8")
        subprocess.run([args.cc, "-std=gnu17", "-O2", "-ffunction-sections", "-I", str(ROOT / "runtime"),
                        str(source), str(platform / "common.c"), str(platform / ("win32.c" if win else "linux.c")),
                        "-o", str(exe), *flags], check=True)
        for options in ([], ["fail"]):
            subprocess.run([str(exe), *options], check=True, timeout=30)


if __name__ == "__main__":
    main()
