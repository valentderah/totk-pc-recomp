"""Exercise the GPU timer with a part and its later-recorded prologue in submission order."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

CODE = r'''
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

SUBMIT_TIMES
typedef struct { int device; } VkCtx;
typedef unsigned VkCommandBuffer;
enum { VK_SUCCESS, VK_QUERY_RESULT_64_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT };
static VkCtx context;
static VkCtx *vk_ctx(void) { return &context; }
static volatile uint8_t ts_busy[10];
static uint64_t ts_sub_ns[10], ts_last_end_ns, ts_last_end, ts_mask = UINT64_MAX;
static int64_t cal_ns, cal_tick;
static double ts_period = 1;
static volatile int64_t ts_parts, ts_missed, ts_idle_ns, ts_starved_ns, ts_queued_ns, ts_gaps, ts_max_gap_ns, ts_busy_ns;
static uint64_t submitted, accounted, cur_fence = 15;
static uint64_t intervals[10][2];
static int ts_pool;
static void (*callbacks[16])(void *);
static void *data[16];
static unsigned count;
#define rt_fatal(x) abort()
#define plat_add64(p,v) (*(p) += (v))
#define plat_inc64(p) (++*(p))
#define cal_refresh(c) (1)
static uint64_t plat_now_ns(void) { return submitted; }
static void perf_gpu_busy(uint64_t ns) { accounted += ns; }
static void vk_completion_add(uint64_t f, void (*cb)(void *), void *p) {
    assert(f == cur_fence && count < 16);
    callbacks[count] = cb;
    data[count++] = p;
}
static int vkGetQueryPoolResults(int dev, int pool, unsigned first, unsigned n, size_t len,
                                 uint64_t *out, size_t stride, int flags) {
    assert(!(first & 1) && first < 20 && n == 2 && len == 16 && stride == 8 && ts_busy[first / 2]);
    memcpy(out, intervals[first / 2], len);
    return VK_SUCCESS;
}
static void vkCmdWriteTimestamp(unsigned cb, int when, int pool, unsigned slot) {
    assert(slot == 2 * cb + 1 && when == VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    ts_busy[cb] = 1;
}

CALLBACKS

static RecSubmitTimes record(int part, int prologue) {
    unsigned n = count;
    vk_sync_ts_close((unsigned)part, part);
    vk_sync_ts_close((unsigned)prologue, prologue);
    assert(n == count);
    RecSubmitTimes times = ts_submit_times(prologue, part);
    assert(times.n == (part >= 0) + (prologue >= 0) && n + times.n == count);
    if (prologue >= 0) assert(times.pair[0] == prologue);
    if (part >= 0) assert(times.pair[times.n - 1] == part);
    for (unsigned i = n; i < count; i++) {
        unsigned pair = times.pair[i - n];
        assert((uintptr_t)data[i] == pair && !ts_sub_ns[pair]);
    }
    return times;
}

static void submit(RecSubmitTimes times, uint64_t at) {
    submitted = at;
    vk_sync_stamp_submit(&times);
    for (unsigned i = 0; i < times.n; i++) assert(ts_sub_ns[times.pair[i]] == at);
}

int main(void) {
    memcpy(intervals, (uint64_t[][2]){{135, 160}, {100, 130}, {170, 230}, {235, 245}, {275, 309}, {248, 280}}, 6 * sizeof intervals[0]);
    memset(ts_sub_ns, 0xff, sizeof ts_sub_ns);
    // A delayed recorder receives independent packets, including the untimed submit.
    RecSubmitTimes a = record(0, 1), b = record(2, -1), c = record(-1, 3);
    RecSubmitTimes d = record(4, 5), e = record(-1, -1);
    submit(a, 90);
    assert(!ts_sub_ns[2] && !ts_sub_ns[3] && !ts_sub_ns[4] && !ts_sub_ns[5]);
    submit(b, 155);
    submit(c, 233);
    submit(d, 240);
    submit(e, 315);
    assert(ts_sub_ns[0] == 90 && ts_sub_ns[1] == 90 && ts_sub_ns[2] == 155 && ts_sub_ns[3] == 233);
    assert(ts_sub_ns[4] == 240 && ts_sub_ns[5] == 240);
    assert(count == 6);
    for (unsigned i = 0; i < count; i++) callbacks[i](data[i]);
    for (unsigned i = 0; i < 6; i++) assert(!ts_busy[i]);
    assert(ts_missed == 0 && ts_parts == 6 && ts_last_end_ns == 309);
    // Gaps of 5, 10, 5, 3. Overlapping timestamps at 275 and 280 count once.
    assert(ts_busy_ns == 186 && ts_idle_ns == 23 && ts_starved_ns == 3 && ts_max_gap_ns == 10);
    assert(ts_busy_ns == accounted && accounted + ts_idle_ns == 209);
    puts("GPU timestamps passed, including prologues, gaps and overlapping intervals");
}
'''


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cc", default=shutil.which("clang") or "clang")
    args = ap.parse_args()
    s = (ROOT / "runtime/vk_sync.c").read_text(encoding="utf-8")
    rec = (ROOT / "runtime/vk_rec.h").read_text(encoding="utf-8")
    times = next(line for line in rec.splitlines() if line.endswith("} RecSubmitTimes;"))
    callbacks = s[s.index("static int64_t tick_ns("):s.index("static int ts_take(")]
    callbacks += s[s.index("static void ts_register("):s.index("int vk_sync_ts_open(")]
    callbacks += s[s.index("void vk_sync_ts_close("):s.index("static void ts_begin(")]
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="gpu-time-", dir=ROOT / "build") as directory:
        c = Path(directory) / "test.c"
        c.write_text(CODE.replace("SUBMIT_TIMES", times).replace("CALLBACKS", callbacks), encoding="utf-8")
        exe = c.with_suffix(".exe")
        subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Werror", str(c), "-o", str(exe)], check=True)
        subprocess.run([exe], check=True)


if __name__ == "__main__":
    main()
