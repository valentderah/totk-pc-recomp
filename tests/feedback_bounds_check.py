"""Exercise the feedback screen bounds with synthetic meshes, transforms and draw orders.

    python tests/feedback_bounds_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent

HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include "vk_feedback_bounds.h"


typedef uint64_t VkBuffer;
#define VK_NULL_HANDLE 0
#define rt_log(...) ((void)0)
static uint32_t epoch, generation, changed;
static int watched;
static struct { int on, differ; } FBC;
static uint32_t vk_texture_epoch(void) { return epoch; }
static uint32_t vk_mem_gen_now(void) { return generation; }
static int vk_mem_changed_snap(uint64_t addr, uint64_t size, uint32_t since, uint32_t at, uint32_t *stamp) {
    assert(addr && size && at == epoch);
    *stamp = generation;
    return watched ? changed > since : -1;
}

MESH_TYPE
static struct { FbMesh mesh[1024][4]; } FB;
MESH_CACHE

static void cache(void) {
    _Float16 xyz[] = {1, 2, 3, 4, -5, -6, NAN, 8};
    uint16_t ix[] = {1, 0, 1};
    uint64_t addr = (uintptr_t)xyz;
    #define positions() fb_stable(1, addr, sizeof xyz, 6, 4)
    #define indices() fb_stable(2, (uintptr_t)ix, sizeof ix, 2, 5)
    generation = 1, changed = 1, epoch = 1, watched = 1;
    assert(!positions() && !indices());
    assert(!positions() && !indices());  // still in the first submission
    epoch++;
    assert(positions()->limit == 2 && indices()->limit == 2);
    generation++;
    assert(positions() && indices());  // a different page changed
    xyz[0] = 50;
    ix[1] = 2;
    changed = ++generation;
    assert(!positions() && !indices());
    assert(!positions() && !indices());
    epoch++;
    assert(positions()->box.hi[0] == 50 && indices()->limit == 3);
    assert(!fb_within(indices()->limit, 0, positions()->limit));
    assert(!fb_stable(1, addr, sizeof xyz, 6, 0));   // not a tracked mirror
    assert(!fb_stable(1, addr, sizeof xyz, 6, 6));   // a different mirror
    assert(!fb_stable(1, addr, 6, 6, 4));            // a shorter buffer binding
    watched = 0, epoch++;
    assert(!positions());
    watched = 1, epoch++;
    assert(!positions());                           // lost tracking, must learn again
    epoch++;
    assert(positions());
    FBC.on = 3;
    assert(positions() && indices() && FBC.differ == 0);
    xyz[1] = 100, ix[1] = 30;
    assert(!positions() && !indices() && FBC.differ == 2);
    #undef positions
    #undef indices
}

static uint32_t state = 71583;
static float between(float lo, float hi) {
    state = state * 1664525u + 1013904223u;
    return lo + (hi - lo) * (float)(state >> 8) / 16777216.f;
}

// Evaluate individual vertices in shader order, independently of the interval calculation.
static float row(const float *m, const float *v) {
    return fmaf(m[2], v[2], fmaf(m[1], v[1], m[0] * v[0])) + m[3];
}

static void check_vertex(FbRect b, const float *p, const float *m, const float *a, float w, float h) {
    float world[] = {row(m, p), row(m+4, p), row(m+8, p)};
    float view[] = {row(a, world), row(a+4, world), row(a+8, world)};
    float x = row(a+28, view), y = row(a+32, view), clip_w = row(a+40, view);
    assert(clip_w > 0);
    float px = w * .5f * (x / clip_w), py = h * .5f * (y / clip_w);
    float u = w * ((clip_w + x) * .5f / clip_w - .5f);
    float v = h * (.5f - (clip_w - y) * .5f / clip_w);
    assert(b.left + 3 <= px && px <= b.right - 3 && b.bottom + 3 <= py && py <= b.top - 3);
    assert(b.left + 3 <= u && u <= b.right - 3 && b.bottom + 3 <= v && v <= b.top - 3);
    u = fminf(w * .5f, fmaxf(-w * .5f, u));
    v = fminf(h * .5f, fmaxf(-h * .5f, v));
    assert(b.left + 3 <= u && u <= b.right - 3 && b.bottom + 3 <= v && v <= b.top - 3);
}

static void mesh(void) {
    _Float16 p[] = {1, 2, 3, 4, -5, -6, -9, 8};
    float q[] = {1, 2, 3, 4, -5, -6, -9, 8};
    FbBox a, b;
    assert(fb_mesh_bounds(&a, p, sizeof p, 6));
    assert(fb_mesh_bounds(&b, q, sizeof q, 12));
    assert(!memcmp(&a, &b, sizeof a));
    assert(a.lo[0] == -9 && a.lo[1] == -5 && a.lo[2] == -6);
    assert(a.hi[0] == 4 && a.hi[1] == 8 && a.hi[2] == 3);
    assert(fb_mesh_bounds(&a, p, 6, 6));
    assert(!a.lo[0] && !a.lo[1] && !a.lo[2]);
    assert(!fb_mesh_bounds(&a, p, 6, 8));
    assert(!fb_mesh_bounds(&a, p, 7, 6));
    assert(!fb_mesh_bounds(&a, q, 0, 12));

    // Invalid allocation tails are usable only if the complete, bound index range
    // excludes them. Robust fetches alone cannot justify ignoring a partial vertex.
    _Float16 pad[] = {1, 2, 3, 4, -5, -6, NAN, 8, 9, 10};
    assert(fb_vertex_limit(&a, p, sizeof p, 6) == UINT32_MAX);
    for (unsigned n = 14; n <= sizeof pad; n += 2) {
        assert(!fb_mesh_bounds(&a, pad, n, 6));
        assert(fb_vertex_limit(&a, pad, n, 6) == 2);
        assert(a.hi[0] == 4 && a.lo[1] == -5 && a.lo[2] == -6);
    }
    assert(!fb_vertex_limit(&a, pad, 15, 6));
    assert(!fb_vertex_limit(&a, pad, sizeof pad, 0));
    pad[1] = INFINITY;
    assert(!fb_vertex_limit(&a, pad, sizeof pad, 6));
    uint16_t ix[] = {1, 0, 1, UINT16_MAX};
    assert(fb_index_end(ix, 6) == 2 && fb_index_end(ix, 8) == 65536);
    assert(!fb_index_end(ix, 0) && !fb_index_end(ix, 3));
    assert(fb_within(2, 0, 2) && fb_within(2, 1, 3));
    assert(!fb_within(2, 1, 2) && !fb_within(2, -1, 2));
    assert(!fb_within(0, 0, 2) && !fb_within(65536, INT32_MAX, 2));
    p[2] = INFINITY;
    q[4] = NAN;
    assert(!fb_mesh_bounds(&a, p, sizeof p, 6));
    assert(!fb_mesh_bounds(&b, q, sizeof q, 12));
}

static void blocks(void) {
    for (int k = 0; k < 20000; k++) {
        uint32_t w = (uint32_t)between(640, 3940), h = (uint32_t)between(360, 2260);
        FbRect a = {between(-900, 800), between(-500, 400)};
        a.right = a.left + between(1, 300), a.top = a.bottom + between(1, 300);
        FbRect b = a;
        fb_blocks(&b, w, h);
        assert(b.left <= a.left && b.bottom <= a.bottom && b.right >= a.right && b.top >= a.top);
        assert(a.left - b.left < 8.01f && b.right - a.right < 8.01f && a.bottom - b.bottom < 8.01f && b.top - a.top < 8.01f);
        float l = b.left + w * .5f, r = b.right + w * .5f, t = h * .5f - b.top, m = h * .5f - b.bottom;
        assert(fmodf(l, 8) == 0 && fmodf(r, 8) == 0 && fmodf(t, 8) == 0 && fmodf(m, 8) == 0);
    }
}

// The verdict that a box misses the screen: every vertex lies past one and the same edge.
static void check_nothing(float (*p)[3], int n, const float *m, const float *a, float w, float h) {
    int side = 15;
    for (int i = 0; i < n; i++) {
        float q[3], v[3];
        for (int j = 0; j < 3; j++) q[j] = row(m+4*j, p[i]);
        for (int j = 0; j < 3; j++) v[j] = row(a+4*j, q);
        float cw = row(a+40, v), x = row(a+28, v) / cw * w * .5f, y = row(a+32, v) / cw * h * .5f;
        assert(cw > 0);
        side &= (x > w * .5f + 3) | (x < -w * .5f - 3) << 1 | (y > h * .5f + 3) << 2 | (y < -h * .5f - 3) << 3;
    }
    assert(side);
}

// The error bound of a point through both transforms against double precision, far from the world's origin, where the
// camera takes away nearly all of a large sum.
static void rounding(void) {
    double worst = 0;
    for (int k = 0; k < 200000; k++) {
        float m[12], a[12], p[3], e[3] = {0};
        double d[3], q[3];
        for (int j = 0; j < 3; j++) d[j] = p[j] = between(-40, 40);
        for (int j = 0; j < 12; j++) m[j] = j % 4 == 3 ? between(-9000, 9000) : between(-1, 1), a[j] = between(-1, 1);
        for (int j = 0; j < 3; j++) a[4*j+3] = -row(a+4*j, (float[]){m[3],m[7],m[11]}) + between(-20, 20);
        assert(fb_point(p, e, m, 2) && fb_point(p, e, a, 2));
        for (int j = 0; j < 3; j++) q[j] = (double)m[4*j]*d[0] + (double)m[4*j+1]*d[1] + (double)m[4*j+2]*d[2] + m[4*j+3];
        for (int j = 0; j < 3; j++) {
            double err = fabs((double)a[4*j]*q[0] + (double)a[4*j+1]*q[1] + (double)a[4*j+2]*q[2] + a[4*j+3] - p[j]);
            assert(err <= e[j]);
            if (err > worst) worst = err;
        }
    }
    assert(worst > 1e-4);   // the errors are real: without the bound this fails
    float huge[12] = {1e14f,1e14f,1e14f,0, 1,0,0,0, 0,1,0,0}, p[3] = {1,1,1}, e[3] = {1e4f,1e4f,1e4f};
    assert(!fb_point(p, e, huge, 2));
}

static void project(void) {
    float m[12] = {1,0,0,0, 0,1,0,0, 0,0,1,0}, a[44] = {0};
    memcpy(a, m, sizeof m);
    a[28] = a[33] = a[42] = 1;
    FbBox cube = {{-1,-1,-1}, {1,1,1}};
    FbRect b;
    assert(!fb_project(&b, cube, m, a, 3840, 2160));
    m[11] = 20;
    assert(fb_project(&b, cube, m, a, 3840, 2160) == FB_RECT);
    assert(!fb_project(&b, cube, m, a, 0, 2160));
    assert(!fb_project(&b, cube, m, a, 3840, 10000));
    m[3] = 19;
    assert(fb_project(&b, cube, m, a, 3840, 2160) == FB_RECT);
    assert(b.left < 1920 && b.right > 1920);
    m[3] = -19;
    assert(fb_project(&b, cube, m, a, 3840, 2160) == FB_RECT);
    assert(b.left < -1920 && b.right > -1920);
    m[3] = 25;
    assert(fb_project(&b, cube, m, a, 3840, 2160) == FB_NOTHING);
    m[3] = 0, m[7] = -25;
    assert(fb_project(&b, cube, m, a, 3840, 2160) == FB_NOTHING);
    m[7] = 0;
    // The near face just beyond W 4 and just within it; the far face may lie many times as far away.
    FbBox deep = {{-1,-1,0}, {1,1,60}};
    m[3] = 0, m[11] = 4.01f;
    assert(fb_project(&b, deep, m, a, 3840, 2160) == FB_RECT);
    assert(b.left < -1920 / 4.01f - 3 && b.right > 1920 / 4.01f + 3 && b.right < 1920 / 4.01f + 6);
    m[11] = 3.99f;
    assert(fb_project(&b, deep, m, a, 3840, 2160) == FB_UNKNOWN);
    m[11] = 20;
    m[3] = NAN;
    assert(!fb_project(&b, cube, m, a, 3840, 2160));
    m[3] = 0;
    a[42] = INFINITY;
    assert(!fb_project(&b, cube, m, a, 3840, 2160));
    unsigned accepted = 0, jittered = 0, nothing = 0;
    for (int k = 0; k < 40000; k++) {
        float xyz[9][3] = {{0}};
        for (int i = 1; i < 9; i++)
            for (int j = 0; j < 3; j++) xyz[i][j] = between(-6, 6);
        FbBox box;
        assert(fb_mesh_bounds(&box, xyz, sizeof xyz, 12));
        for (int j = 0; j < 12; j++) {
            m[j] = between(-2, 2);
            a[j] = between(-1, 1);
        }
        for (int j = 3; j < 12; j += 4) m[j] = between(-5000, 5000);
        for (int j = 0; j < 3; j++)
            a[4*j+3] = -row(a+4*j, (float[]){m[3],m[7],m[11]}) + (j == 2 ? between(1, 4000) : between(-500, 500));
        for (int j = 28; j < 44; j++) a[j] = between(-.2f, .2f);
        a[28] = between(.1f, 2.f), a[33] = between(.1f, 2.f), a[42] = 1.f;
        uint32_t w = k & 1 ? 3840 : 7680, h = k & 1 ? 2160 : 4320;
        // An upscaler's camera jitter of half a pixel, which the GPU's copy of the camera can already have lost.
        float jit[44], sx = between(-1.f, 1.f) / w, sy = between(-1.f, 1.f) / h;
        memcpy(jit, a, sizeof jit);
        for (int j = 0; j < 4; j++) jit[28+j] += sx * a[40+j], jit[32+j] += sy * a[40+j];
        if (fb_project(&b, box, m, jit, w, h) == FB_RECT) {
            jittered++;
            for (int i = 0; i < 9; i++) {
                check_vertex(b, xyz[i], m, jit, w, h);
                check_vertex(b, xyz[i], m, a, w, h);
            }
        }
        int on = fb_project(&b, box, m, a, w, h);
        if (on == FB_NOTHING) nothing++, check_nothing(xyz, 9, m, a, w, h);
        if (on != FB_RECT) continue;
        accepted++;
        for (int i = 0; i < 9; i++) check_vertex(b, xyz[i], m, a, w, h);
        for (int i = 0; i < 8; i++) {
            float p[3];
            for (int j = 0; j < 3; j++) p[j] = (i >> j) & 1 ? box.lo[j] : box.hi[j];
            check_vertex(b, p, m, a, w, h);
        }
    }
    assert(accepted > 20000 && jittered > 20000 && nothing > 500);
    printf("%u projected vertices and corners checked\n", accepted * 17 + jittered * 18);
}

static void order(void) {
    FbBatch batch = {0};
    FbRect first = {-10, -10, 10, 10};
    assert(!fb_can_share(&batch, first));
    batch.rect[batch.n++] = first;
    assert(!fb_can_share(&batch, (FbRect){10,10,20,20}));
    assert(fb_can_share(&batch, (FbRect){5,11,10,20}));
    for (int i = 1; i < 16; i++) {
        FbRect next = {30*i-10, -10, 30*i+10, 10};
        assert(fb_can_share(&batch, next));
        assert(!fb_can_share(&batch, first));
        batch.rect[batch.n++] = next;
    }
    assert(!fb_can_share(&batch, (FbRect){500,0,510,10}));

    FbRect other = {11, 11, 20, 20};
    batch = (FbBatch){0};
    assert(!fb_append(&batch, &first, 21, 9, 51, 1));
    fb_skip(&batch, 52), fb_skip(&batch, 53);           // two draws off the screen in between
    assert(fb_append(&batch, &other, 21, 9, 54, 1));
    fb_skip(&batch, 56);                                 // not the next draw: 55 may have written anything
    assert(!fb_append(&batch, &(FbRect){30, 30, 40, 40}, 21, 9, 57, 1));
    batch = (FbBatch){0};
    assert(!fb_append(&batch, &first, 21, 9, 51, 1));
    assert(fb_append(&batch, &other, 21, 9, 52, 1));
    assert(!fb_append(&batch, &first, 21, 9, 53, 1));   // overlaps an earlier draw
    assert(fb_append(&batch, &other, 21, 9, 54, 1));
    assert(!fb_append(&batch, NULL, 21, 9, 55, 1));
    assert(!fb_append(&batch, &first, 21, 9, 56, 1));
    assert(!fb_append(&batch, &other, 21, 9, 58, 1));   // intervening draw
    assert(!fb_append(&batch, &first, 21, 9, 59, 2));   // intervening clear
    assert(!fb_append(&batch, &other, 21, 10, 60, 2));
    assert(!fb_append(&batch, &first, 22, 10, 61, 2));
    assert(fb_append(&batch, &other, 22, 10, 62, 2));
}

static int sample(FbBudget *b, uint64_t cpu, uint64_t gpu, uint64_t draws) {
    b->draws += draws * 48;
    b->replay += cpu * 48;
    return fb_budget(b, b->frame + 48, b->gpu + gpu * 48);
}

static void budget(void) {
    FbBudget b = {0};
    assert(!fb_budget(&b, 1, 1));
    assert(!fb_budget(&b, 48, 1000000));    // incomplete window
    assert(!sample(&b, 6000, 8500, 63));    // too few draws
    assert(!sample(&b, 6000, 8500, 64));    // first vote
    assert(!sample(&b, 6000, 6600, 64));    // only just meets the margin
    assert(!sample(&b, 6000, 8500, 64));
    assert(sample(&b, 6000, 8500, 64));
    assert(sample(&b, 6000, 5100, 90));     // on the lower threshold
    assert(sample(&b, 6000, 4000, 90));     // isolated dip
    assert(sample(&b, 6000, 6100, 90));
    assert(sample(&b, 6000, 4000, 90));
    assert(!sample(&b, 6000, 4000, 90));
    assert(!sample(&b, 6000, 8500, 64));
    assert(sample(&b, 6000, 8500, 64));
    assert(!sample(&b, 6000, 0, 90));       // no completed GPU timing
    assert(!sample(&b, 0, 8500, 64));
    assert(!sample(&b, 6000, 8500, 64));
    assert(sample(&b, 6000, 8500, 64));
    assert(!fb_budget(&b, b.frame, b.gpu - 1));
    assert(!sample(&b, 6000, 8500, 64));
    assert(sample(&b, 6000, 8500, 64));
    assert(!fb_budget(&b, 0, b.gpu));
    assert(!b.pending && !b.replay && !b.draws);
}

int main(void) {
    budget();
    mesh();
    cache();
    rounding();
    project();
    blocks();
    order();
    puts("feedback bounds passed");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=shutil.which("clang") or "cc")
    args = parser.parse_args()
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="feedback-", dir=ROOT / "build") as directory:
        source = Path(directory) / "check.c"
        exe = Path(directory) / "check.exe"
        # Run the same cache code as the renderer, with controllable page stamps and epochs.
        text = (ROOT / "runtime/vk_exec_draw.c").read_text(encoding="utf-8")
        start = text.index("typedef struct {", text.index("// TOTK_FEEDBACK_BOUNDS (fb_order)"))
        mesh = text[start:text.index("} FbMesh;", start) + len("} FbMesh;")]
        start = text.index("static uint32_t fb_measure(")
        cache = text[start:text.index("\n}", text.index("static const FbMesh *fb_stable(", start)) + 2]
        source.write_text(HARNESS.replace("MESH_TYPE", mesh).replace("MESH_CACHE", cache), encoding="utf-8")
        subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Werror", "-I", str(ROOT / "runtime"),
                        str(source), "-lm", "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
