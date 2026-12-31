"""Exercise the depth-first drawing of draws that read the linear depth they write (vk_exec_draw.c depth_first, and
feedback_prepare, which tells it what a draw reads).

The real functions run against a small model of one pixel: overlapping triangles of one draw arrive in every order, each
sees all writes before it (the worst order a GPU may take), and the draw must read what was there before it.

usage: python tests/depth_first_check.py [--cc path/to/clang]
"""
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

typedef uint32_t VkColorComponentFlags;
typedef int VkCommandBuffer;
typedef struct GfxShader GfxShader;
enum { VK_FORMAT_R8G8B8A8_UNORM = 37, VK_FORMAT_R32_SFLOAT = 100 };
enum { VK_COMPARE_OP_LESS = 1, VK_COMPARE_OP_EQUAL, VK_COMPARE_OP_LESS_OR_EQUAL, VK_COMPARE_OP_GREATER,
       VK_COMPARE_OP_NOT_EQUAL, VK_COMPARE_OP_GREATER_OR_EQUAL, VK_COMPARE_OP_ALWAYS };
enum { NVN_DEPTH_FUNC_NEVER = 1, NVN_DEPTH_FUNC_LESS, NVN_DEPTH_FUNC_EQUAL, NVN_DEPTH_FUNC_LEQUAL, NVN_DEPTH_FUNC_GREATER,
       NVN_DEPTH_FUNC_NOTEQUAL, NVN_DEPTH_FUNC_GEQUAL, NVN_DEPTH_FUNC_ALWAYS };
enum { NVN_LOGIC_OP_COPY = 3, NVN_LOGIC_OP_XOR = 6 };
enum { VK_FEEDBACK_OFF, VK_FEEDBACK_RESTART, VK_FEEDBACK_LAYOUT };
enum { W_DEPTH_FIRST };
typedef struct {
    const GfxShader *vs, *fs;
    struct { int dt, dw, df, st; } ds;
    struct { unsigned blend_en, logic_op; } color;
    unsigned wmask[8];
    int n;
} VkPipeState;
typedef struct { int format, fb_usage, fb_learned; } VkTexImage;
typedef struct { const VkTexImage *img; } VkExecTarget;
typedef struct { struct { VkPipeState st; } B; int storage; } VkExecDraw;
typedef struct {
    VkExecDraw *draw;
    uint32_t fb_reads, fb_dirty, fbl_mask, pass_ncolor;
    VkExecTarget color[8], depth;
    int in_pass, oq_counting, oq_open, cb;
    uint64_t recorded;
    struct { uint64_t fb_first, fb_draws, fb_restarts; } fr;
} VkExec;
typedef struct { int32_t count, instances, base_vertex, base_instance; } p_draw_idx;

static struct { int dyn_wmask; void *set_wmask; } P = {1, NULL};
static struct { int anv_preempt_bug; } vk_caps;
static int knob = 1, warned;
static const char *knob_env;
static const char *cfg_get(const char *name) { assert(!strcmp(name, "TOTK_FEEDBACK_DEPTH_FIRST")); return knob_env; }
static int rt_knob(const char *name, const char *def) { assert(!strcmp(name, "FEEDBACK_DEPTH_FIRST") && !strcmp(def, "1")); return knob; }
#define RT_KNOB_ON(m) (knob_env ? knob : (m))
#define rt_log(...) ((void)0)
#define warn_once(...) ((void)warned++)
static struct { int feedback; } ctx = {VK_FEEDBACK_LAYOUT};
static __typeof__(&ctx) vk_ctx(void) { return &ctx; }
static void vk_exec_feedback_end(VkExec *ex) { ex->in_pass = 0; }
static void vk_exec_pass_begin(VkExec *ex) { ex->in_pass = 1, ex->fb_dirty = 0; }
static uint32_t scan_reads, scans;   // what the shader samples, and how often it was looked up
static uint32_t feedback_scan(VkExec *ex, const GfxShader *fs) { return (void)ex, (void)fs, scans++, scan_reads; }
static int draw_may_write_storage(VkExecDraw *D, const GfxShader *vs, const GfxShader *fs) { return (void)vs, (void)fs, D->storage; }
static uint32_t target_wmask(const VkPipeState *s, int i) { return s->wmask[i]; }
static uint32_t vk_pipeline_target_wmask(const VkPipeState *s, int i) { return target_wmask(s, i); }
static int target_count(const VkPipeState *s) { return s->n; }
static int compare_op(int f) { return f - 1; }

// The dynamic state as the command buffer holds it, and one pixel: depth buffer, linear depth and a colour.
static struct { uint32_t wm[8]; int dw, df; } now;
static void rec_write_mask(void *fn, VkCommandBuffer cb, uint32_t first, uint32_t n, const VkColorComponentFlags *m) {
    (void)fn, (void)cb;
    assert(!first);
    for (uint32_t i = 0; i < n; i++) now.wm[i] = m[i];
}
static void vkCmdSetDepthWriteEnable(VkCommandBuffer cb, int on) { (void)cb; now.dw = on; }
static void vkCmdSetDepthCompareOp(VkCommandBuffer cb, int op) { (void)cb; now.df = op; }
#define LINEAR 7   // the linear depth target's slot, as in the game's G-buffer pass
static float frag[4], zbuf, linear, before;
static int nfrag, draws, writes, stale;   // stale: writes of a fragment that read another value than before the draw
static int passes(float z) {
    switch (now.df) {
    case VK_COMPARE_OP_LESS: return z < zbuf;
    case VK_COMPARE_OP_LESS_OR_EQUAL: return z <= zbuf;
    case VK_COMPARE_OP_EQUAL: return z == zbuf;
    case VK_COMPARE_OP_GREATER: return z > zbuf;
    case VK_COMPARE_OP_GREATER_OR_EQUAL: return z >= zbuf;
    default: return 1;
    }
}
static void vkCmdDrawIndexed(VkCommandBuffer cb, uint32_t count, uint32_t inst, uint32_t first, int32_t vtx, uint32_t base) {
    (void)cb;
    assert(count == 1644 && inst == 1 && !first && vtx == 5 && base == 9);   // both draws are the game's
    draws++;
    for (int i = 0; i < nfrag; i++) {
        if (!passes(frag[i])) continue;
        float seen = linear;   // the fragment shader's read
        if (now.dw) zbuf = frag[i];
        if (!now.wm[LINEAR]) continue;
        linear = frag[i], writes++, stale += seen != before;
    }
}

PIPELINE

PREPARE

DRAW

static void draw(VkExec *ex, const p_draw_idx *d) {
    DRAW_CALLS
}

static const VkTexImage colour = {.format = VK_FORMAT_R8G8B8A8_UNORM}, depth = {.format = VK_FORMAT_R32_SFLOAT};

// One draw of state s: the pixel starts at the far plane, the dynamic state as the draw's own.
static void run(VkExec *ex, VkExecDraw *D, float far) {
    const p_draw_idx d = {1644, 0, 5, 9};
    ex->draw = D, ex->recorded = 0, ex->fr.fb_first = 0;
    for (int i = 0; i < 8; i++) now.wm[i] = D->B.st.wmask[i];
    now.dw = D->B.st.ds.dw, now.df = compare_op(D->B.st.ds.df);
    zbuf = far, linear = before = 1.0f, draws = writes = stale = 0;
    draw(ex, &d);
    for (int i = 0; i < 8; i++) assert(now.wm[i] == D->B.st.wmask[i]);   // the recorded state is the draw's again
    assert(now.dw == D->B.st.ds.dw && now.df == compare_op(D->B.st.ds.df));
}

int main(int argc, char **argv) {
    VkExecDraw D0 = {.B.st = {.ds = {1, 1, NVN_DEPTH_FUNC_LEQUAL, 0}, .color = {0, NVN_LOGIC_OP_COPY},
                              .wmask = {0, 15, 0, 15, 0, 0, 0, 1}, .n = 8}};
    VkExec E0 = {.fb_reads = 0x8a, .pass_ncolor = 8, .oq_open = -1};
    for (int i = 0; i < 8; i++) E0.color[i].img = i == LINEAR ? &depth : &colour;
    if (argc > 1 && !strcmp(argv[1], "anv-default")) {
        vk_caps.anv_preempt_bug = 1, knob_env = NULL, knob = 1;
        nfrag = 1, frag[0] = 0.5f;
        run(&E0, &D0, 1.0f);
        assert(draws == 1 && !E0.fr.fb_first);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "anv-force")) {
        vk_caps.anv_preempt_bug = 1, knob_env = "1", knob = 1;
        nfrag = 1, frag[0] = 0.5f;
        run(&E0, &D0, 1.0f);
        assert(draws == 2 && E0.fr.fb_first == 1);
        return 0;
    }
    knob_env = "1";
    static const float z[4] = {0.2f, 0.4f, 0.6f, 0.8f};
    static const int func[4] = {NVN_DEPTH_FUNC_LEQUAL, NVN_DEPTH_FUNC_GEQUAL, NVN_DEPTH_FUNC_LESS, NVN_DEPTH_FUNC_GREATER};
    int orders = 0, raced = 0;
    for (nfrag = 1; nfrag <= 4; nfrag++)
        for (int p = 0; p < 256; p++) {   // every order of up to four overlapping triangles
            int used = 0, k = p;
            for (int i = 0; i < nfrag; i++, k >>= 2) used |= 1 << (k & 3), frag[i] = z[k & 3];
            if (__builtin_popcount((unsigned)used) != nfrag || k) continue;
            orders++;
            for (int f = 0; f < 2; f++) {
                VkExec ex = E0;
                VkExecDraw D = D0;
                D.B.st.ds.df = func[f];
                float far = f ? 0.0f : 1.0f, want = far;
                for (int i = 0; i < nfrag; i++) want = f ? (frag[i] > want ? frag[i] : want) : (frag[i] < want ? frag[i] : want);
                run(&ex, &D, far);
                assert(draws == 2 && writes == 1 && !stale && linear == want && zbuf == want && ex.fr.fb_first == 1);
                knob = 0;
                run(&ex, &D, far);   // the switch off: drawn once, the same surface, but a fragment may read its own draw
                assert(draws == 1 && linear == want && zbuf == want && !ex.fr.fb_first && ex.recorded == 1);
                raced += stale != 0;
                knob = 1;
            }
        }
    assert(orders == 4 + 12 + 24 + 24 && raced > 0);

    // Two triangles at the very same depth, over the far plane and over a surface that is there already: as many writes
    // as drawn once. LESS and GREATER reject an equal depth, which the second draw's EQUAL would take: drawn once.
    nfrag = 2, frag[0] = frag[1] = z[1];
    for (int f = 0; f < 4; f++)
        for (int there = 0; there < 2; there++) {
            VkExec ex = E0;
            VkExecDraw D = D0;
            D.B.st.ds.df = func[f];
            float at = there ? z[1] : f & 1 ? 0.0f : 1.0f;
            run(&ex, &D, at);
            assert(draws == (f < 2 ? 2 : 1) && writes == (f < 2 ? 2 : !there) && zbuf == z[1]);
            int n = writes;
            knob = 0;
            run(&ex, &D, at);
            assert(draws == 1 && writes == n);
            knob = 1;
        }

    // What feedback_prepare leaves for the draw: a mask after a scan, ~0u for the first draw of a pass, which is scanned
    // when it is drawn, and 0 where it does not look, whatever the draw before left. One scan at the most.
    static const struct { int feedback, shader, in_pass; uint32_t dirty, layout, reads; int draws, scans; } prep[] = {
        {VK_FEEDBACK_LAYOUT, 1, 1, 0x80, 0x80, 0x8a, 2, 1}, {VK_FEEDBACK_LAYOUT, 1, 1, 0, 0, ~0u, 2, 1},
        {VK_FEEDBACK_RESTART, 1, 1, 0x80, 0, 0x8a, 2, 1},   {VK_FEEDBACK_RESTART, 1, 1, 0, 0, ~0u, 2, 1},
        {VK_FEEDBACK_OFF, 1, 1, 0x80, 0, 0, 1, 0},          {VK_FEEDBACK_LAYOUT, 0, 1, 0x80, 0, 0, 1, 0},
        {VK_FEEDBACK_LAYOUT, 1, 0, 0x80, 0, 0, 1, 0},
    };
    frag[0] = z[2], frag[1] = z[1], scan_reads = 0x8a;
    for (unsigned i = 0; i < sizeof prep / sizeof *prep; i++) {
        VkExec ex = E0;
        ex.fb_reads = 0x8a, ex.in_pass = prep[i].in_pass, ex.fb_dirty = prep[i].dirty, ex.fbl_mask = prep[i].layout;
        ctx.feedback = prep[i].feedback, scans = 0;
        feedback_prepare(&ex, prep[i].shader ? (const GfxShader *)&ctx : NULL);
        assert(ex.fb_reads == prep[i].reads);
        run(&ex, &D0, 1.0f);
        assert(draws == prep[i].draws && scans == (uint32_t)prep[i].scans && (draws == 1 || (writes == 1 && !stale)));
    }
    VkExec off = E0;
    off.fb_reads = ~0u, knob = 0, scans = 0;   // the switch off: no scan either
    run(&off, &D0, 1.0f);
    assert(draws == 1 && !scans);
    knob = 1;

    // Draws that must go out once, with their state untouched.
    int once = 0;
    for (int c = 0; c < 22; c++) {
        VkExec ex = E0;
        VkExecDraw D = D0;
        if (c == 0) ex.fb_reads = 0;                         // samples no attachment
        if (c == 1) ex.fb_reads = 0x0a;                      // samples colours, not the linear depth
        if (c == 2) D.B.st.wmask[LINEAR] = 0;                // does not write the linear depth
        if (c == 3) ex.fb_reads |= 0x100;                    // samples the depth buffer as well
        if (c == 4) D.B.st.color.blend_en = 2;
        if (c == 5) D.B.st.ds.st = 1;
        if (c == 6) D.B.st.ds.dw = 0;
        if (c == 7) D.B.st.ds.dt = 0;
        if (c == 8) D.B.st.ds.df = NVN_DEPTH_FUNC_EQUAL;
        if (c == 9) ex.oq_counting = 1;
        if (c == 10) ex.oq_open = 3;
        if (c == 11) D.storage = 1;
        if (c == 12) ex.fb_reads = ~0u, scan_reads = 0x0a;   // a pass's first draw: scanned here, samples colours only
        if (c == 13) ex.fb_reads = ~0u, scan_reads = 0x18a;  // the same, samples the depth buffer as well
        if (c == 14) ex.fb_reads = ~0u, scan_reads = 0x8a, D.B.st.wmask[LINEAR] = 0;   // needs no scan
        if (c == 15) D.B.st.ds.df = NVN_DEPTH_FUNC_LESS;
        if (c == 16) D.B.st.ds.df = NVN_DEPTH_FUNC_GREATER;
        if (c == 17) D.B.st.color.logic_op = NVN_LOGIC_OP_XOR;
        if (c == 18) ex.fb_reads = 0x80;                     // terrain: samples no colour, only the linear depth
        if (c == 19) ex.fb_reads = ~0u, scan_reads = 0x80;   // the same as a pass's first draw
        if (c == 20) D.B.st.wmask[1] = D.B.st.wmask[3] = 0;  // does not write the colours it samples
        if (c == 21) P.dyn_wmask = 0;                        // a GPU without the dynamic colour write mask
        scans = 0;
        run(&ex, &D, 1.0f);
        assert(draws == 1 && !ex.fr.fb_first && ex.recorded == 1 && warned == (c == 21));
        assert(scans == (c == 12 || c == 13 || c == 19));
        once++;
    }
    printf("depth first passed: %d orders of overlapping triangles in 2 depth tests, %d of them race when drawn once, "
           "%d kinds of draw left alone\n", orders, raced, once);
    return 0;
}
"""


def function(text, start):
    """The C function that begins with `start`, up to its closing brace in the first column."""
    i = text.index(start)
    return text[i:text.index("\n}", i) + 2]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default=shutil.which("clang") or "cc")
    args = parser.parse_args()
    draw = (ROOT / "runtime/vk_exec_draw.c").read_text(encoding="utf-8")
    pipeline = (ROOT / "runtime/vk_pipeline.c").read_text(encoding="utf-8")
    body = function(draw, "static void op_draw_idx(VkExec *ex, const p_draw_idx *d) {")
    calls = body[body.index("    uint32_t inst = "):]
    calls = calls[:calls.index("ex->recorded += ")]
    calls += "ex->recorded += " + body.split("ex->recorded += ", 1)[1].split(";", 1)[0] + ";"
    source = HARNESS.replace("DRAW_CALLS", calls)
    source = source.replace("PIPELINE", function(pipeline, "int vk_pipeline_depth_first("))
    source = source.replace("PREPARE", function(draw, "static uint32_t feedback_prepare(VkExec *ex, const GfxShader *fs) {"))
    source = source.replace("DRAW\n", function(draw, "static int depth_first(VkExec *ex, int step) {") + "\n", 1)
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="depth-first-", dir=ROOT / "build") as tmp:
        path = Path(tmp) / "check.c"
        path.write_text(source, encoding="utf-8")
        exe = Path(tmp) / "check.exe"
        subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O1", str(path), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
        subprocess.run([str(exe), "anv-default"], check=True)
        subprocess.run([str(exe), "anv-force"], check=True)


if __name__ == "__main__":
    main()
