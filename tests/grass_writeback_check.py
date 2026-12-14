"""Check streamed texture write-back when replay stays one frame ahead of GPU completion.

    python tests/grass_writeback_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent

HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NVN_FORMAT_RGBA32F = 3, NVN_FORMAT_RGBA8 = 1, NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET = 2 };
enum { EAGER_OFF, EAGER_ON, EAGER_CHECK, WB_SMALL_DEFAULT = 65536, WB_RUN = 16 };
static int wb_eager = EAGER_ON, small_pending, wb_trace, vk_ahead_on;
static int wb_grass_lag = 1;
enum { RT_TRACE_PRESENT = 1 };
static int rt_trace;
static char trace_line[256];
#define rt_log(...) snprintf(trace_line, sizeof trace_line, __VA_ARGS__)
#define RT_KNOB_ON(mode) (mode)
static uint32_t grass_cut_px, generation = 1;
static uint64_t wb_limit = WB_SMALL_DEFAULT, stream_previous_taken, completed;
static struct { int oneshot; } vk_ahead_g = {1};
static struct { uint64_t frames; } gfx_counters;
static uint64_t vk_sync_fence_done(void) { return completed; }
#define lock() ((void)0)
#define unlock() ((void)0)
#define plat_mutex_lock_shared(p) ((void)0)
#define plat_mutex_unlock_shared(p) ((void)0)
#define wb_cfg_init() ((void)0)
#define wb_note(e, kind) ((void)0)
#define eager_sweep(fence) ((void)0)
#define perf_count(kind) ((void)0)
#define vk_ahead_small(addr, fence) ((void)0)
#define rt_fatal(msg) abort()

typedef struct {
    struct { uint32_t width, height, format, flags; } d;
    struct { uint64_t size; } L;
    uint8_t *mem;
} tex_t;
typedef struct {
    struct { uint64_t addr; } pub;
    tex_t t;
    uint64_t run_frame, gpu_fence, wr_fence, wb_last, gpu_seq;
    uint32_t gpu_gen;
    uint8_t *snap;
    int run, gpu_dirty;
    struct EagerSnap *eager, *previous;
} Tex;
static Tex map, alias, *owned[] = {&map, &alias};
static int nowned = 1;
static uint64_t max_owned;

// A frame number stands in for the contents of a tightly packed map.
typedef struct {
    struct { unsigned row, wb, img, nz; } g;
    struct { unsigned ib, slice; uint8_t *stg; } t;
    int r;
} EagerPart;
SNAPSHOT
static uint64_t guard;
static uint64_t nvn_sync_ahead_guard(void) { return guard; }
typedef Tex VkTexImage;
static uint64_t vk_exec_recording_fence(void) { return guard; }
static uint8_t guest, pixels[2], storage[512], saved[512];
static int tracked = 1;
static int vk_mem_changed(uint64_t addr, uint64_t size, uint32_t since, uint32_t *now) {
    assert(addr == map.pub.addr && size == map.t.L.size);
    *now = generation;
    return tracked ? generation > since : -1;
}
#define storage_rewritten(e, since, now) vk_mem_changed((e)->pub.addr, (e)->t.L.size, since, now)
#define VK_SUCCESS 0
static int invalidate_result;
#define vmaInvalidateAllocation(...) invalidate_result
static int fail_part = -1;
static void texels_unpack_rows(const Tex *e, const void *g, const void *t, uint8_t *rows) {
    *rows = 42;
}
static int storage_texels(const tex_t *t, const void *g, const void *r, uint8_t *mem, int write, int fast) {
    assert(write);
    int part = *(const int *)r;
    if (part == fail_part) return 0;
    if (t->mem) {
        t->mem[part] = *mem;
        return 1;
    }
    guest = *mem;
    if (map.snap) storage[0] = guest;
    generation++;
    return 1;
}
// The normal path may take the current image only when its fence has passed.
static void write_back_n(Tex **hit, int n) {
    if (!n) return;
    assert(n == 1 && hit[0] == &map && map.gpu_fence <= completed);
    guest = map.run_frame;
    generation++;
    map.wb_last = map.gpu_fence;
    map.gpu_dirty = 0;
}
PRODUCTION

static void render(unsigned frame) {
    static struct EagerSnap snapshots[2];
    static EagerPart parts[2];
    gfx_counters.frames = map.run_frame = frame;
    map.gpu_fence = map.wr_fence = guard = frame * 2;
    map.gpu_gen = generation;
    small_pending = map.gpu_dirty = 1;
    if (map.run < WB_RUN) map.run++;
    eager_rotate_stream(&map);
    if (!map.eager) map.eager = map.previous == snapshots ? snapshots + 1 : snapshots;
    int slot = map.eager == snapshots + 1;
    free(map.eager->original);
    assert(map.eager != map.previous);
    pixels[slot] = frame;
    parts[slot] = (EagerPart){.g = {.row=1, .wb=1, .img=1, .nz=1}, .t = {.slice=1, .stg=&pixels[slot]}};
    *map.eager = (struct EagerSnap){.frame=frame, .value=guard, .gen=generation, .levels=1, .layers=1, .np=1, .p=&parts[slot]};
    if (map.snap) memcpy(map.snap, storage, sizeof storage);
    eager_save_storage(map.eager, &map);
}

static void stream(unsigned side) {
    memset(oneoff_last, 0, sizeof oneoff_last);
    grass_cut_px = side <= 128 ? 0 : side;
    map = (Tex){.pub.addr=0x100000, .t.d={side, side, NVN_FORMAT_RGBA8, NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET}};
    if (side == 1 || side == 7) {
        if (side == 1) map.t.d.format = NVN_FORMAT_RGBA32F;
        map.t.d.flags = 0;
        map.pub.addr = (uintptr_t)storage;
        map.snap = saved;
    }
    max_owned = map.t.L.size = side == 1 ? 128 : side == 7 ? 512 : side * side * 4;
    render(1);
    rt_trace = 0;
    trace_line[0] = 0;
    assert(vk_texture_oneshot(0, 2) == 2);
    assert(!trace_line[0]);
    rt_trace = RT_TRACE_PRESENT;
    completed = 2;
    vk_texture_write_back_small(completed);
    assert(guest == 1 && !small_pending);
    for (unsigned f = 2; f <= 101; f++) {
        render(f);
        struct EagerSnap *current = map.eager, *previous = map.previous;
        eager_rotate_stream(&map);    // a second submission in the same frame
        assert(map.eager == current && map.previous == previous);
        completed = map.gpu_fence - 2;
        assert(!vk_texture_oneshot(completed, map.gpu_fence));
        if (map.snap) generation++;   // a neighbour on the page was returned first
        vk_texture_write_back_small(completed);
        assert(guest == f - 1 && map.gpu_dirty && small_pending && map.wb_last == completed);
        uint32_t before = generation;
        vk_texture_write_back_small(completed);
        assert(generation == before);
    }
    completed = map.gpu_fence;
    vk_texture_write_back_small(completed);
    assert(guest == 101 && !map.gpu_dirty && !small_pending);
    gfx_counters.frames += 17;
    map.run = 0;
    render(gfx_counters.frames);
    assert(!trace_line[0]);
    assert(vk_texture_oneshot(completed, map.gpu_fence) == map.gpu_fence);
    assert(strstr(trace_line, "frame 118: one-off wait 202 -> 236, target "));
    // At a gap, retain no usable image from the old stream.
    assert(!map.previous || map.previous->frame + 1 != map.run_frame);
}

static void rejected(void) {
    uint32_t before = generation;
    vk_texture_write_back_small(map.gpu_fence - 2);
    assert(generation == before && map.gpu_dirty && small_pending);
    assert(!oneoff_streaming(map.pub.addr, map.run_frame, 0));
}

int main(void) {
    stream(1);
    assert(stream_previous_taken == 99);
    completed = map.gpu_fence;
    storage[0] = 255;   // the CPU changed the pixel before replay recorded the next frame
    generation++;
    render(119);
    vk_texture_write_back_small(completed);
    assert(storage[0] == 255 && stream_previous_taken == 99);
    stream(7);
    assert(stream_previous_taken == 198);
    completed = map.gpu_fence;
    storage[400]++;   // a CPU edit outside the first 128 bytes must also win
    generation++;
    render(119);
    vk_texture_write_back_small(completed);
    assert(stream_previous_taken == 198);
    stream(128);
    stream(192);
    assert(stream_previous_taken == 4 * 99);
    Tex other = map;
    other.run = 2;
    other.run_frame++;
    other.wb_last = other.eager->value;
    eager_rotate_stream(&other);   // already delivered
    assert(other.eager == map.eager);
    other.wb_last = map.wb_last;
    wb_eager = EAGER_CHECK;
    eager_rotate_stream(&other);
    assert(other.eager == map.eager);
    wb_eager = EAGER_ON;
    wb_grass_lag = 0;
    eager_rotate_stream(&other);
    assert(other.eager == map.eager);
    wb_grass_lag = 1;
    render(119);
    completed = map.gpu_fence - 3;
    rejected();                    // still in flight
    completed++;
    guard--;
    rejected();                    // replay of the current frame is not covered yet
    guard++;
    map.wr_fence++;
    rejected();                    // another GPU writer
    map.wr_fence--;
    alias = map;
    alias.gpu_dirty = 0;
    alias.pub.addr += 4096;
    nowned = 2;
    rejected();                    // overlapping storage
    nowned = 1;
    tracked = 0;
    rejected();
    tracked = 1;
    invalidate_result = -1;
    rejected();
    invalidate_result = VK_SUCCESS;
    map.previous->layers = 2;
    rejected();                    // one layer missing from the snapshot
    map.previous->layers = 1;
    map.previous->frame--;
    rejected();                    // stale snapshot
    map.previous->frame++;
    vk_texture_write_back_small(completed);
    assert(guest == 118);
    render(120);
    completed += 2;
    guest = 255;
    generation++;
    vk_texture_write_back_small(completed);
    assert(guest == 255 && map.gpu_dirty);   // new CPU content wins over both snapshots
    completed += 2;
    vk_texture_write_back_small(completed);
    assert(guest == 255 && !map.gpu_dirty);
    render(121);
    guard++;
    vk_texture_storage_bound_locked(&map);
    render(122);
    completed = map.gpu_fence - 2;
    vk_texture_write_back_small(completed);
    assert(guest == 255 && map.gpu_dirty);   // a storage write superseded frame 121 before frame 122
    uint8_t image[] = {7, 8, 9};
    EagerPart parts[2] = {*map.previous->p, *map.previous->p};
    parts[0].t.ib = 1;   // conversion required
    parts[1].r = 1;
    parts[1].t.stg = &guest;
    Tex layered = {.t.mem=image, .t.L.size=sizeof image};
    struct EagerSnap z = {.np=2, .p=parts, .levels=1, .layers=2};
    fail_part = 1;
    assert(!write_snapshot(&layered, &z));
    assert(image[0] == 7 && image[1] == 8);
    fail_part = -1;
    assert(write_snapshot(&layered, &z));
    assert(image[0] == 42 && image[1] == 255 && image[2] == 9);
    puts("Streamed texture write-back passed");
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cc", default=shutil.which("clang") or r"C:\msys64\ucrt64\bin\clang.exe")
    args = parser.parse_args()
    source = (ROOT / "runtime/vk_texture.c").read_text()

    def section(start, end):
        i = source.index(start)
        return source[i:source.index(end, i)]

    snapshot = section("struct EagerSnap {", "};") + "};"
    production = "".join([
        section("static int owned_lower(", "static void own_add("),
        section("static int grass_cut_map(", "// TOTK_WB_EAGER"),
        section("static void eager_save_storage(", "static void eager_rotate_stream("),
        section("static void eager_rotate_stream(", "\n}") + "\n}\n",
        section("void vk_texture_storage_bound_locked(", "\n}") + "\n}\n",
        section("#define ONEOFF_N ", "// The image is the newest"),
        section("static int write_snapshot(", "// -----"),
    ])
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="grass-writeback-", dir=ROOT / "build") as directory:
        path, exe = Path(directory) / "check.c", Path(directory) / "check.exe"
        path.write_text(HARNESS.replace("SNAPSHOT", snapshot).replace("PRODUCTION", production))
        subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Werror", str(path), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
