"""Complete a replay wait while perf_present is reporting a frame and a window."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#include <assert.h>
#include "perf.c"

static uint64_t now, seen, overlay_seen;
static uint32_t tid = 1;
unsigned rt_trace;
int flight_on = 1;
VkExecFrame vk_exec_frame;
uint32_t plat_thread_id(void) { return tid; }
uint64_t kern_now_ns(void) { return now; }

// Run the replay thread's part of the interleaving without relying on the scheduler.
static void finish(uint64_t ns) {
    tid = 2;
    perf_end(PERF_TEX, now - ns);
    tid = 1;
}

void perfmon_frame(uint64_t t, uint64_t d, const uint64_t *wait, uint64_t rep, int64_t uploads) {
    overlay_seen = wait[PERF_TEX];
    if (now == 600000000) finish(3000000);
}
void flight_frame(uint64_t f, uint64_t t, uint64_t d, const uint64_t *wait, const volatile int64_t *counts) {
    seen = wait[PERF_TEX];
}
static int windows;
void rt_log(const char *fmt, ...) {
    if (!strstr(fmt, "interval avg")) return;
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (++windows == 1) finish(9000000);
    else assert(strstr(line, "texture 2%"));  // 12 ms over the next 600 ms
}

void flight_init(void) {}
void kern_sched_report(uint64_t f) {}
void kern_core_diag_frame(uint64_t f, uint64_t d) {}
void kern_chain_cpu(uint64_t *a, uint64_t *b) { *a = *b = 0; }
void gfx_shader_counts(uint64_t *a, uint64_t *b) { *a = *b = 0; }
void plat_process_memory(uint64_t *a, uint64_t *b) { *a = *b = 0; }
int plat_cpu_cores(uint64_t *a, uint64_t *b) { return 0; }
int plat_process_affinity(uint64_t m) { return 0; }
int plat_thread_perf_core(void) { return 0; }
const char *cfg_get(const char *name) { return NULL; }
int64_t frame_step_world_us(void) { return 0; }

int main(int argc, char **argv) {
    rt_trace = argc > 1 ? RT_TRACE_PERF : 0;
    tid = 2;
    perf_replay_thread();
    tid = 1;
    perf_set_overlay(2);
    for (int i = 1; i <= 120; ++i) {
        now = i * 10000000ull;
        if (i == 60) perf_end(PERF_TEX, now - 1000000);
        perf_present(i);
        uint64_t expected = i == 60 ? 1000000 : i == 61 ? (rt_trace ? 12000000 : 3000000) : 0;
        assert(overlay_seen == expected);
        assert(seen == expected);
    }
    assert(windows == (rt_trace ? 2 : 0));
}
'''


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        shutil.copy(ROOT / 'runtime/perf.c', d)
        (d / 'vk_exec.h').write_text(
            'typedef struct { uint64_t draws, draws_seen, passes, dispatches, submits; } VkExecFrame;\n'
            'extern VkExecFrame vk_exec_frame;\n')
        (d / 'check.c').write_text(HARNESS)
        exe = d / 'check.exe'
        subprocess.run([args.cc, '-O2', '-I', str(ROOT / 'runtime'), 'check.c', '-o', str(exe)], cwd=d, check=True)
        for flags in ([], ['perf']):
            subprocess.run([str(exe), *flags], cwd=d, check=True)


if __name__ == '__main__':
    main()
