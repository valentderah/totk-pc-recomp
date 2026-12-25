"""Exercise the uniform-only descriptor update with synthetic snapshots and resource changes.

    python tests/ubo_lean_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { NVN_STAGE_VS = 0, NVN_STAGE_FS = 4, VK_MCLS_SCRATCH, VK_MUSE_UBO, BI_TEX = 1, BI_BUF = 2 };
typedef struct { uint64_t buffer, offset, range; } VkDescriptorBufferInfo;
typedef union { VkDescriptorBufferInfo buffer; uint64_t words[3]; } VkDescSlot;
typedef struct { uint8_t vol, n; int16_t cls; int32_t use; uint64_t bytes; } BiMeta;
typedef struct { uint64_t addr, size; } p_bind_buf;
typedef struct { uint64_t rserial, raddr; int reg; } UbSlot;
typedef struct { VkDescSlot d; BiMeta m; uint64_t addr, size; uint32_t v; } SldUbo;
typedef struct { SldUbo u[2][18]; uint32_t uv[2], gbv; } SlotDesc;
typedef struct {
    uint32_t um[2], nd;
    uint64_t c0[2];
    uint8_t ubo[2][18];
    uint16_t doff[128];
} BiSparse;
typedef struct {
    BiSparse *sp;
    struct { uint32_t bytes[2]; } bf;
    struct { int dep; } t[32];
} RsList;
enum { GFX_RES_UBO = 1 };
typedef struct { int slot; } GfxShaderRes;
typedef struct { int kind, stage; unsigned count; const GfxShaderRes *res; } VkPipeBinding;
typedef struct {
    int n_sets;
    unsigned n_bindings;
    VkPipeBinding bindings[128];
} VkPipeInfo;
typedef struct {
    struct { int bi_valid; } B;
    struct { int ok, mode; uint64_t fence, serial; } UC;
    struct { VkDescSlot d[32]; BiMeta meta[32]; int volm[2], vol[32]; } BI;
    UbSlot US[5][18];
    struct { uint32_t binst; } BL;
    uint32_t c0_binst;
    uint64_t usnap_hits;
    SlotDesc SD;
    int sld_side;
} VkExecDraw;
typedef struct { VkExecDraw *draw; uint64_t fence, recorded; struct { uint32_t ubo[5]; } dirt; p_bind_buf ubo[5][18]; } VkExec;

static struct { unsigned cur, draws, differ, retries, raced; } UL;
static int constants = 1;
#define c0_on() constants
#define nvn_stage_of(stage) (stage)
static VkDescriptorBufferInfo c0_info(VkExec *ex, int st) {
    return (VkDescriptorBufferInfo){90 + st, ex->draw->c0_binst * 2048ull, 2048};
}
static struct { uint64_t ubo_max, ubo_align; } LIM = {1024, 16};
static struct { uint64_t fence, lo, hi, n; } OV;
static int mo_ovr_on, vk_drawrest = 1, generation_change, updates, changes, ref;
static VkDescSlot bf_d[32];
static BiMeta bf_m[32];
#define drawplan_check() 0
#define rt_log(...) ((void)0)
#define bi_moved(ex, mask, gt, gb) (generation_change & (mask))
#define bind_sets(ex, info, d, d0, nd, lo, hi, bim, inc, chg, keep, trim) \
    (updates++, changes = (chg)[0] + (chg)[1] * 2)

static int vk_usnap_peek_reg(int i, uint64_t addr, uint64_t n, uint64_t at, uint64_t align,
                             VkDescriptorBufferInfo *out) {
    if (i < 0 || addr % align || at != UINT32_MAX) return 0;
    *out = (VkDescriptorBufferInfo){7, addr, n};
    return 1;
}
static void bind_resources(VkExec *ex, const VkPipeInfo *info, const uint64_t *gt, const uint64_t *gb) {
    ex->draw->BI.d[1].buffer = (VkDescriptorBufferInfo){7, 0x100, 128};
    ex->draw->BI.meta[1] = (BiMeta){.n=1,.cls=VK_MCLS_SCRATCH,.use=VK_MUSE_UBO,.bytes=128};
    ex->draw->BI.d[2].buffer = (VkDescriptorBufferInfo){7, 0x200, 1024};
    ex->draw->BI.meta[2] = (BiMeta){.n=1,.cls=VK_MCLS_SCRATCH,.use=VK_MUSE_UBO,.bytes=1024};
    if (ref) ex->draw->BI.d[0].words[0]++, generation_change = BI_TEX;
    if (ref == 2) ex->draw->BI.d[2].buffer.offset++;
}

UPDATE_FN

int main(void) {
    VkExecDraw d = {.B.bi_valid=1, .UC={1,1,13,4}, .sld_side=1, .SD.gbv=17};
    VkExec e = {.draw=&d, .fence=13};
    BiSparse map = {.um={4,8}, .nd=3, .doff={0,1,2}};
    RsList l = {.sp=&map, .bf.bytes={2*sizeof(VkDescSlot),sizeof(VkDescSlot)}};
    VkPipeInfo p = {.n_sets=2, .n_bindings=3};
    l.t[0].dep = BI_TEX;
    map.ubo[0][2] = 1, map.ubo[1][3] = 2;
    e.dirt.ubo[0] = 4, e.dirt.ubo[4] = 8;
    e.ubo[0][2] = (p_bind_buf){0x100,128}, e.ubo[4][3] = (p_bind_buf){0x200,2048};
    d.US[0][2] = (UbSlot){4,0x100,1}, d.US[4][3] = (UbSlot){4,0x200,2};
    UL.cur = 1;
    #define update() bind_uniforms(&e, &p, &l, NULL, NULL)
    // Misses at the second slot cannot leave the first change in the descriptor or slot cache.
    d.US[4][3].reg = -1;
    assert(!update());
    d.US[4][3].reg = 2, d.US[4][3].rserial--;
    assert(!update());
    d.US[4][3].rserial++, p.bindings[2].count = 2;
    assert(!update());
    p.bindings[2].count = 1;
    OV.n = 1, OV.fence = 13, OV.lo = 0x220, OV.hi = 0x240;
    assert(!update() && !d.BI.d[1].buffer.buffer && !d.SD.uv[0] && !updates);
    OV.fence--;
    assert(update() && changes == 3 && e.recorded == 1 && d.usnap_hits == 2);
    assert(d.SD.uv[0] == 4 && d.SD.uv[1] == 8 && d.SD.u[1][3].v == 17);
    assert(d.SD.u[1][3].size == 2048 && d.BI.d[2].buffer.range == 1024);
    assert(update() && changes == 0);
    d.BI.d[2].buffer.buffer = 0;
    assert(update() && changes == 2);
    p.n_sets = 1, d.BI.d[2].buffer.buffer = 0;
    assert(update() && changes == 1);
    generation_change = BI_TEX;
    assert(!update() && UL.retries == 1 && !d.B.bi_valid && !d.sld_side && updates == 4);
    generation_change = 0, UL.cur = 3;
    assert(update() && !UL.differ && !UL.raced);
    ref = 1;
    assert(update() && !UL.differ && UL.raced == 1);
    generation_change = 0, ref = 2;
    assert(update() && UL.differ == 1 && UL.raced == 2 && updates == 4);
    // Changing only the base instance updates both graphics banks. There are no new
    // guest slots, even for a binding in the high word of the sparse mask.
    UL.cur = 1, generation_change = ref = 0;
    e.dirt.ubo[0] = e.dirt.ubo[4] = 0;
    GfxShaderRes r = {.slot = 0};
    p.n_sets = 2;
    p.bindings[0] = (VkPipeBinding){GFX_RES_UBO, NVN_STAGE_VS, 1, &r};
    p.bindings[66] = (VkPipeBinding){GFX_RES_UBO, NVN_STAGE_FS, 1, &r};
    map.c0[0] = 1, map.c0[1] = 4, map.doff[66] = 2;
    d.BL.binst = 0, d.c0_binst = 17;
    d.sld_side = 1, d.SD.uv[0] = d.SD.uv[1] = 0;
    uint64_t hits = d.usnap_hits;
    assert(update() && changes == 3 && d.usnap_hits == hits);
    assert(d.BI.d[0].buffer.buffer == 90 && d.BI.d[2].buffer.buffer == 94);
    assert(d.BI.d[2].buffer.offset == 17 * 2048 && !d.BI.meta[2].n && !d.BI.meta[2].bytes);
    assert(!d.SD.uv[0] && !d.SD.uv[1]);
    d.c0_binst++;
    p.bindings[66].count = 2;
    assert(!update() && d.BI.d[0].buffer.offset == 17 * 2048);
    p.bindings[66].count = 1, p.bindings[66].stage = 5;
    assert(!update());
    p.bindings[66].stage = NVN_STAGE_FS, constants = 0;
    assert(!update());
    constants = 1, r.slot = 1;
    assert(!update());
    r.slot = 0, e.dirt.ubo[0] = 4;
    assert(update() && changes == 3 && d.usnap_hits == hits + 1);
    assert(d.SD.uv[0] == 4 && !d.SD.uv[1]);
    generation_change = BI_BUF;
    assert(!update() && UL.retries == 2 && !d.sld_side);
    puts("uniform descriptor updates and fallbacks passed");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=shutil.which("clang") or "cc")
    args = parser.parse_args()
    text = (ROOT / "runtime/vk_exec_draw.c").read_text(encoding="utf-8")
    start = text.index("static int bind_uniforms(")
    function = text[start:text.index("\n}", start) + 2]
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="ubo-", dir=ROOT / "build") as directory:
        source = Path(directory) / "check.c"
        exe = Path(directory) / "check.exe"
        source.write_text(HARNESS.replace("UPDATE_FN", function), encoding="utf-8")
        subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Werror", str(source), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
