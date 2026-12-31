"""Exercise the visibility-readback hint with the real split and dispatch guards."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]

HARNESS = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint8_t id[32]; } GfxShader;
typedef struct { int x, y, z; } Dispatch;
typedef struct {
    int split_draws, part_start, recorded, in_pass, chunked, dirty, pending, cb;
    uint64_t part_t0, fence;
} VkExec;

static int phase, enabled, hdr, vk_dump_armed, changed, merges, splits, barriers, dumps;
static uint64_t now;
static int split_n = 64, split_alt_mode, split_alt_n, split_gate = -1, split_visibility;
static uint64_t split_ns = 600000, split_alt_ns, n_parts;
#define RT_KNOB_ON(v) ((v) == 1 || ((v) == 2 && phase))
#define VK_EXEC_DIRTY_ALL 42
#define rt_log(...) ((void)0)
static int cfg_int(const char *s) { (void)s; abort(); }
static const char *cfg_get(const char *s) { (void)s; abort(); }
static int rt_knob(const char *s, const char *d) { (void)s; (void)d; abort(); }
static int vk_hdr_wanted(void) { return hdr; }
static int vk_mem_parts_on(void) { return enabled; }
static uint64_t kern_now_ns(void) { return now; }
static int vk_exec_ub_pending(const VkExec *ex) { return ex->pending; }
static const uint8_t *gfx_shader_input_id(const GfxShader *cs) { return cs->id; }
static void vk_exec_barrier(VkExec *ex) { ex->pending = 0; barriers++; }
static void clear_flush(VkExec *ex) { (void)ex; }
static void vk_exec_draw_new_cb(VkExec *ex) { assert(ex->cb == 9 && splits == 1); changed++; }
static int vk_sync_split(void) { assert(merges == 1); splits++; return 9; }
static int vk_mem_mirror_part_end(int cb, uint64_t fence) {
    assert(!splits && cb == 3 && fence == 17);
    merges++;
    return 2;
}
#define vk_dump_dispatch(...) (++dumps)

PRODUCTION

static void end_dispatch(VkExec *ex, const GfxShader *cs, const Dispatch *d) {
    DISPATCH_END
}

int main(void) {
    GfxShader correct = {{SHADER_ID}};
    Dispatch d = {1, 1, 1};
    unsigned split = 0;
    now = 5000;
    for (int k = 0; k < 4096; k++) {
        split_visibility = k & 1 ? 0 : k & 2 ? 2 : 1;
        phase = !(k & 4);
        split_n = k & 8 ? 0 : 64;
        enabled = !(k & 16);
        hdr = !!(k & 32);
        vk_dump_armed = !!(k & 64);
        VkExec ex = {.split_draws = 2, .part_start = 1, .recorded = 6, .cb = 3, .fence = 17,
                     .chunked = !!(k & 128), .pending = !!(k & 256), .in_pass = !!(k & 512)};
        if (k & 2048) ex.recorded = ex.part_start;
        GfxShader cs = correct;
        if (k & 1024) cs.id[k % 32] ^= 0x01;
        int expect = !(k & ~6) && ((k & 6) != 6);
        merges = splits = barriers = changed = dumps = 0;
        n_parts = 0;
        end_dispatch(&ex, &cs, &d);
        assert(splits == expect && merges == expect && changed == expect && n_parts == (uint64_t)expect);
        assert(!barriers && dumps == vk_dump_armed);
        if (expect) {
            split++;
            assert(!ex.split_draws && ex.part_start == 8 && ex.recorded == 8 && ex.part_t0 == now);
            assert(ex.dirty == VK_EXEC_DIRTY_ALL);
        }
    }
    assert(split == 3);
    split_visibility = enabled = 1;
    hdr = vk_dump_armed = 0;
    split_n = 64;
    splits = merges = barriers = changed = 0;
    VkExec ex = {.split_draws = 2, .recorded = 1, .cb = 3, .fence = 17};
    for (int j = 0; j < 32; j++) {
        GfxShader cs = correct;
        cs.id[j] ^= 0x40;
        end_dispatch(&ex, &cs, &d);
    }
    for (int j = 0; j < 3; j++) {
        Dispatch larger = {1 + (j == 0), 1 + (j == 1), 1 + (j == 2)};
        end_dispatch(&ex, &correct, &larger);
    }
    assert(!splits);
    split_alt_mode = 2;
    phase = 1;
    split_alt_n = 0;
    end_dispatch(&ex, &correct, &d);
    assert(!splits);
    split_alt_n = 7;
    split_alt_ns = 100000;
    maybe_split(&ex, 0);
    assert(!splits);
    ex.split_draws = 7;
    maybe_split(&ex, 0);
    assert(!splits);
    ex.pending = 1;
    now = 100000;
    maybe_split(&ex, 0);
    assert(splits == 1 && merges == 1 && barriers == 1 && !ex.pending && !ex.split_draws);
    printf("visibility split passed, 4096 guard combinations, identity, group counts and alternate thresholds\n");
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default=shutil.which("clang") or "cc")
    args = parser.parse_args()
    core = (ROOT / "runtime/vk_exec.c").read_text(encoding="utf-8")
    draw = (ROOT / "runtime/vk_exec_draw.c").read_text(encoding="utf-8")
    start = core.index("static int pass_changes(")
    code = core[start:core.index("\n}", start) + 2]
    start = core.index("static void maybe_split(")
    code += "\n" + core[start:core.index("// --probe-vkexec: a split every", start)]
    begin = draw.index("    if (vk_dump_armed) vk_dump_dispatch(ex, cs, p, info, d);")
    body = draw[begin:draw.index("\n}", begin)]
    identity = bytes.fromhex("ad34779219a410fafc4e99f8fe6df4f7c637fabae72dbb6089e7d16e94545b36")
    source = HARNESS.replace("PRODUCTION", code).replace("DISPATCH_END", body)
    source = source.replace("SHADER_ID", ", ".join(str(x) for x in identity))
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="visibility-", dir=ROOT / "build") as tmp:
        path = Path(tmp) / "check.c"
        path.write_text(source, encoding="utf-8")
        output = path.with_suffix(".exe")
        subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Werror", str(path), "-o", str(output)], check=True)
        subprocess.run([output], check=True)


if __name__ == "__main__":
    main()
