"""Check the host-side pass marks in runtime/vk_crumbs.c for drivers without a GPU marker.

Without VK_AMD_buffer_marker or NVIDIA checkpoints the replay must still fill the ring
and track the newest mark, and the device-loss report must name it; with a GPU
marker or TOTK_PASS_CRUMBS=0 the behaviour must stay as before (no host recording).

    python tests/pass_marks_host_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent

HARNESS = r'''
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef void *VkCommandBuffer;
typedef uint32_t VkFormat;
typedef struct GfxShader GfxShader;
typedef void (*PFN_vkCmdSetCheckpointNV)(void *, const void *);
typedef void (*PFN_vkCmdWriteBufferMarkerAMD)(void *, int, void *, uint64_t, uint32_t);
#define VK_PASS_MARKS 4096
enum { VK_MARK_PASS = 1, VK_MARK_DISPATCH };
typedef struct {
    uint32_t id;
    uint8_t kind;
    uint8_t ncolor;
    uint32_t step;
    uint32_t w, h, d;
    uint32_t draws;
    uint64_t fence;
    VkFormat color[8], depth;
    const GfxShader *first[2], *last[2];
} VkPassMark;

static int vk_pass_marks_on;
static int pm_amd;
static int pm_host;
static VkPassMark host_last;
static int host_lock;
static void plat_mutex_lock(int *lock) { assert(!*lock); *lock = 1; }
static void plat_mutex_unlock(int *lock) { assert(*lock); *lock = 0; }
static PFN_vkCmdWriteBufferMarkerAMD write_marker;
static PFN_vkCmdSetCheckpointNV set_checkpoint;
static volatile uint32_t *words;
static uint32_t words_buf[4];
static VkPassMark ring[VK_PASS_MARKS];
static uint32_t seq;

static char last_log[1024];
static void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, ap);
    va_end(ap);
}
static const char *cfg_env;
static const char *cfg_get(const char *name) { (void)name; return cfg_env; }
static void *vkGetDeviceProcAddr(void *device, const char *name) { (void)device; (void)name; return NULL; }
typedef struct { int has_nv_checkpoints; void *device; } VkCtx;

static int rec_calls;
static void rec_pass_mark(VkCommandBuffer cb, uint32_t id, int end) { (void)cb; (void)id; (void)end; rec_calls++; }
static int vk_pass_marks_read(uint32_t *started, uint32_t *finished) { (void)started; (void)finished; return 0; }
static void vk_pass_marks_format(const char *source, uint32_t started, uint32_t finished, char *o, size_t size) {
    (void)source; (void)started; (void)finished; snprintf(o, size, "%u %u", started, finished);
}
static void log_lines(char *t) { (void)t; }
static void nv_report(void) {}
static const uint8_t *gfx_shader_input_id(const GfxShader *s) { (void)s; static const uint8_t id[8] = {1, 2, 3, 4, 5, 6, 7, 8}; return id; }

PRODUCTION

static void reset_all(const char *cfg, int marker, int nv) {
    cfg_env = cfg;
    write_marker = marker ? (PFN_vkCmdWriteBufferMarkerAMD)(uintptr_t)1 : NULL;
    words = marker ? words_buf : NULL;
    set_checkpoint = nv ? (PFN_vkCmdSetCheckpointNV)(uintptr_t)1 : NULL;
    vk_pass_marks_on = pm_amd = pm_host = 0;
    host_last.id = 0;
    seq = 0;
    rec_calls = 0;
    last_log[0] = 0;
    memset(ring, 0, sizeof ring);
}

int main(void) {
    VkCtx ctx = {.has_nv_checkpoints = 0, .device = NULL};
    // No GPU marker on the driver: host-side recording on, the ring fills, no commands are recorded.
    (void)describe_mark;
    reset_all(NULL, 0, 0);
    pass_marks_init(&ctx);
    assert(!vk_pass_marks_on && pm_host && !pm_amd);
    assert(strstr(last_log, "host-side recording on"));
    VkPassMark *m = vk_pass_mark_begin((VkCommandBuffer)(uintptr_t)1, VK_MARK_PASS, 42);
    assert(m && m->id == 1 && m->kind == VK_MARK_PASS && m->fence == 42);
    assert(!host_last.id && rec_calls == 0);
    vk_pass_marks_report();
    assert(strstr(last_log, "no completed host recording"));
    m->step = 3, m->w = 1920, m->h = 1080, m->d = 1, m->ncolor = 2;
    vk_pass_mark_end((VkCommandBuffer)(uintptr_t)1, m);
    assert(rec_calls == 0 && host_last.id == 1);
    last_log[0] = 0;
    vk_pass_marks_report();
    assert(strstr(last_log, "mark 1") && strstr(last_log, "pass 3 of submission 42"));
    m->step = 99; // reusing a slot must not change the published snapshot
    vk_pass_marks_report();
    assert(strstr(last_log, "pass 3 of submission 42"));
    m = vk_pass_mark_begin((VkCommandBuffer)(uintptr_t)1, VK_MARK_DISPATCH, 43);
    m->step = 4;
    vk_pass_mark_end((VkCommandBuffer)(uintptr_t)1, m);
    vk_pass_marks_report();
    assert(strstr(last_log, "dispatch 4 of submission 43") && !host_lock && !rec_calls);
    puts("host-side pass marks passed");
    // A GPU marker present: marks go to the GPU, no host tracking, as before.
    reset_all(NULL, 1, 0);
    pass_marks_init(&ctx);
    assert(vk_pass_marks_on && pm_amd && !pm_host);
    m = vk_pass_mark_begin((VkCommandBuffer)(uintptr_t)1, VK_MARK_PASS, 7);
    assert(m && rec_calls == 1 && host_last.id == 0);
    vk_pass_mark_end((VkCommandBuffer)(uintptr_t)1, m);
    assert(rec_calls == 2);
    // TOTK_PASS_CRUMBS=0: nothing recorded anywhere.
    reset_all("0", 0, 0);
    pass_marks_init(&ctx);
    assert(!vk_pass_marks_on && !pm_host);
    assert(vk_pass_mark_begin((VkCommandBuffer)(uintptr_t)1, VK_MARK_PASS, 1) == NULL);
    last_log[0] = 0;
    vk_pass_marks_report();
    assert(!last_log[0]);
    puts("pass marks gates passed");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cc", default=shutil.which("clang") or r"C:\msys64\ucrt64\bin\clang.exe")
    args = parser.parse_args()
    source = (ROOT / "runtime/vk_crumbs.c").read_text(encoding="utf-8")

    def extract(start, end="\n}\n"):
        i = source.index(start)
        return source[i:source.index(end, i) + len(end)]

    production = (
        extract("static void pass_marks_init(VkCtx *c) {")
        + "\n" + extract("VkPassMark *vk_pass_mark_begin(")
        + "\n" + extract("void vk_pass_mark_end(")
        + "\n" + extract("const VkPassMark *vk_pass_mark_record(")
        + "\n" + extract("static unsigned long long shader_id(")
        + "\n" + extract("static void describe_mark(")
        + "\n" + extract("void vk_pass_marks_report(")
    )
    harness = HARNESS.replace("PRODUCTION", production)
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="pass-marks-", dir=ROOT / "build") as directory:
        path, exe = Path(directory) / "check.c", Path(directory) / "check.exe"
        path.write_text(harness)
        subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O1", str(path), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
