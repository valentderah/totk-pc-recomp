"""Check grass map write-back when replay stays one frame ahead of GPU completion.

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
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NVN_FORMAT_RGBA8 = 1, NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET = 2 };
enum { EAGER_OFF, EAGER_ON, EAGER_CHECK, WB_SMALL_DEFAULT = 65536, WB_RUN = 16 };
static int wb_eager = EAGER_ON, small_pending, wb_trace, vk_ahead_on;
static int wb_grass_lag = 1;
#define RT_KNOB_ON(mode) (mode)
static uint32_t grass_cut_px, generation = 1;
static uint64_t wb_limit = WB_SMALL_DEFAULT, grass_previous_taken, completed;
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
#define vk_texture_jobs_wait() ((void)0)
#define perf_count(kind) ((void)0)
#define vk_ahead_small(addr, fence) ((void)0)
#define rt_fatal(msg) abort()

typedef struct {
    struct { uint32_t width, height, format, flags; } d;
    struct { uint64_t size; } L;
} tex_t;
typedef struct {
    struct { uint64_t addr; } pub;
    tex_t t;
    uint64_t run_frame, gpu_fence, wr_fence, wb_last, gpu_seq;
    uint32_t gpu_gen;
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
static uint8_t guest, pixels[2];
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
static int storage_texels(const tex_t *t, const void *g, const void *r, uint8_t *mem, int write, int fast) {
    assert(t == &map.t && write);
    guest = *mem;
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
    eager_rotate_grass(&map);
    int slot = frame % 2;
    if (!map.eager) map.eager = &snapshots[slot];
    assert(map.eager != map.previous);
    pixels[slot] = frame;
    parts[slot] = (EagerPart){.g = {.row=1, .wb=1, .img=1, .nz=1}, .t = {.slice=1, .stg=&pixels[slot]}};
    *map.eager = (struct EagerSnap){.frame=frame, .value=guard, .gen=generation, .np=1, .p=&parts[slot]};
}

// Exercise the size chosen by the patch, including rounding below the default range.
static int percent;
static uint8_t patch_page[192];
#define grass_pct() percent
#define grass_pct_asked() percent
#define rt_patch_set(name) 0
#define rt_patch_page() patch_page
#define rt_patch_switch(set, on) ((void)0)
#define rt_log(...) ((void)0)
#define RT_V110 0
#define RT_V111 0
#define RT_V143 1
RESOLUTION

static void stream(int pct, unsigned side) {
    memset(oneoff_last, 0, sizeof oneoff_last);
    percent = pct;
    grass_cut_px = 0;
    res_grass_range();
    if (pct != 100) {
        uint32_t written;
        memcpy(&written, patch_page + 140, sizeof written);
        assert(written == side);
    }
    grass_cut_px = res_grass_cut_px();
    map = (Tex){.pub.addr=0x100000, .t.d={side, side, NVN_FORMAT_RGBA8, NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET}};
    max_owned = map.t.L.size = side * side * 4;
    // Only grown maps bypass an explicit write-back limit after consecutive draws.
    map.run = WB_RUN;
    wb_limit = 0;
    assert(wb_wanted(&map) == (side > 128));
    wb_limit = WB_SMALL_DEFAULT;
    map.run = 0;
    render(1);
    assert(vk_texture_oneshot(0, 2) == 2);
    completed = 2;
    vk_texture_write_back_small(completed);
    assert(guest == 1 && !small_pending);
    for (unsigned f = 2; f <= 101; f++) {
        render(f);
        struct EagerSnap *current = map.eager, *previous = map.previous;
        eager_rotate_grass(&map);    // a second submission in the same frame
        assert(map.eager == current && map.previous == previous);
        completed = map.gpu_fence - 2;
        assert(!vk_texture_oneshot(completed, map.gpu_fence));
        vk_texture_write_back_small(completed);
        assert(guest == f - 1 && map.gpu_dirty && small_pending && map.wb_last == completed);
        uint32_t before = generation;
        vk_texture_write_back_small(completed);
        assert(generation == before);
    }
    completed = map.gpu_fence;
    vk_texture_write_back_small(completed);
    assert(guest == 101 && !map.gpu_dirty && !small_pending);
    // Repeated writes keep the address streaming through the last frame of the window.
    assert(oneoff_streaming(map.pub.addr, gfx_counters.frames + ONEOFF_STREAM_FRAMES, 0));
    gfx_counters.frames += ONEOFF_STREAM_FRAMES + 1;
    assert(!oneoff_streaming(map.pub.addr, gfx_counters.frames, 0));
    map.run = 0;
    render(gfx_counters.frames);
    assert(vk_texture_oneshot(completed, map.gpu_fence) == map.gpu_fence);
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
    stream(50, 64);
    stream(62, 64);
    stream(63, 96);
    stream(75, 96);
    stream(87, 96);
    stream(88, 128);
    stream(100, 128);
    stream(400, 512);
    stream(150, 192);
    assert(grass_previous_taken == 9 * 99);
    Tex other = map;
    other.run = 2;
    other.run_frame++;
    other.t.d.flags = 0;
    eager_rotate_grass(&other);
    assert(other.eager == map.eager);
    other.t.d = map.t.d;
    wb_eager = EAGER_CHECK;
    eager_rotate_grass(&other);
    assert(other.eager == map.eager);
    wb_eager = EAGER_ON;
    wb_grass_lag = 0;
    eager_rotate_grass(&other);
    assert(other.eager == map.eager);
    wb_grass_lag = 1;
    unsigned resumed = map.run_frame;
    render(resumed + 1);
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
    map.previous->frame--;
    rejected();                    // stale snapshot
    map.previous->frame++;
    vk_texture_write_back_small(completed);
    assert(guest == resumed);
    render(resumed + 2);
    completed += 2;
    guest = 255;
    generation++;
    vk_texture_write_back_small(completed);
    assert(guest == 255 && map.gpu_dirty);   // new CPU content wins over both snapshots
    completed += 2;
    vk_texture_write_back_small(completed);
    assert(guest == 255 && !map.gpu_dirty);
    render(resumed + 3);
    guard++;
    vk_texture_storage_bound_locked(&map);
    render(resumed + 4);
    completed = map.gpu_fence - 2;
    vk_texture_write_back_small(completed);
    assert(guest == 255 && map.gpu_dirty);   // a storage write superseded the preceding frame
    puts("Grass map write-back passed");
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cc", default=shutil.which("clang") or r"C:\msys64\ucrt64\bin\clang.exe")
    args = parser.parse_args()
    source = (ROOT / "runtime/vk_texture.c").read_text(encoding="utf-8")

    def section(start, end):
        i = source.index(start)
        return source[i:source.index(end, i)]

    snapshot = section("struct EagerSnap {", "};") + "};"
    production = "".join([
        section("static int owned_lower(", "static void own_add("),
        section("static int grass_cut_map(", "// TOTK_WB_EAGER"),
        section("static void eager_rotate_grass(", "\n}") + "\n}\n",
        section("void vk_texture_storage_bound_locked(", "\n}") + "\n}\n",
        section("#define ONEOFF_N ", "// The image is the newest"),
        section("static void write_previous_grass(", "// -----"),
    ])
    resolution = (ROOT / "runtime/resolution.c").read_text(encoding="utf-8")
    resolution = resolution[resolution.index("uint32_t res_grass_cut_px("):resolution.index("void res_init(")]
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="grass-writeback-", dir=ROOT / "build") as directory:
        path, exe = Path(directory) / "check.c", Path(directory) / "check.exe"
        harness = HARNESS.replace("SNAPSHOT", snapshot).replace("PRODUCTION", production)
        path.write_text(harness.replace("RESOLUTION", resolution))
        subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Werror", str(path), "-lm", "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
