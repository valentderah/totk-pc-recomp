"""Unit checks for runtime/vk_feedback_split.h (piece welding, DAG layering, spatial grid, surface overlap, index
reordering, decode)."""
import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

HARNESS = r"""
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vk_feedback_split.h"

static void set_box(float b[6], float x0, float y0, float z0, float x1, float y1, float z1) {
    b[0] = x0, b[1] = y0, b[2] = z0, b[3] = x1, b[4] = y1, b[5] = z1;
}

static void add_quad(uint16_t *ix, uint32_t *t, uint16_t v0) {
    ix[(*t) * 3 + 0] = v0 + 0;
    ix[(*t) * 3 + 1] = v0 + 1;
    ix[(*t) * 3 + 2] = v0 + 2;
    (*t)++;
    ix[(*t) * 3 + 0] = v0 + 0;
    ix[(*t) * 3 + 1] = v0 + 2;
    ix[(*t) * 3 + 2] = v0 + 3;
    (*t)++;
}

static void check_order(const uint32_t *comp, float (*box)[6], const uint32_t *layer, uint32_t nruns, float eps) {
    for (uint32_t r = 0; r < nruns; r++) {
        for (uint32_t q = 0; q < r; q++) {
            if (comp[q] != comp[r] && fbs_boxes_meet(box[r], box[q], eps)) {
                assert(layer[q] < layer[r]);
            }
        }
    }
}

static void brute_layers(const uint32_t *comp, float (*box)[6], uint32_t *out, uint32_t nruns, float eps) {
    for (uint32_t r = 0; r < nruns; r++) {
        uint32_t lay = 0;
        for (uint32_t q = 0; q < r; q++) {
            if (comp[q] != comp[r] && fbs_boxes_meet(box[r], box[q], eps)) {
                uint32_t cand = out[q] + 1;
                if (cand > lay) lay = cand;
            }
        }
        out[r] = lay;
    }
}

static uint32_t lcg(uint32_t *s) {
    *s = *s * 1664525u + 1013904223u;
    return *s;
}

static void test_single_and_disjoint(FbsScratch *sc) {
    uint16_t ix[24];
    uint32_t t = 0;
    add_quad(ix, &t, 0);
    int64_t mn = 0, mx = 0;
    assert(fbs_copy_indices(sc, ix, 1, t * 3, 0, &mn, &mx));
    assert(mn == 0 && mx == 3);
    assert(fbs_piece_runs(sc, t) == 1);

    // Two disjoint quads: 2 runs, 1 layer.
    t = 0;
    add_quad(ix, &t, 0);
    add_quad(ix, &t, 4);
    assert(fbs_copy_indices(sc, ix, 1, t * 3, 0, &mn, &mx));
    assert(fbs_piece_runs(sc, t) == 2);
    set_box(sc->box[0], 0, 0, 0, 1, 0, 1);
    set_box(sc->box[1], 5, 0, 5, 6, 0, 6);
    float all[6] = {0, 0, 0, 6, 0, 6};
    int mono = 0;
    assert(fbs_layer_runs(sc, 2, all, 1e-3f, NULL, &mono) == 1);
    assert(mono == 1);
}

static void test_interleaved_pairs(FbsScratch *sc) {
    const uint32_t pairs = 500;
    uint32_t ntri = pairs * 4;
    uint16_t *ix = malloc(sizeof *ix * ntri * 3);
    assert(ix);
    uint32_t t = 0;
    for (uint32_t p = 0; p < pairs; p++) {
        add_quad(ix, &t, (uint16_t)(p * 8 + 0));
        add_quad(ix, &t, (uint16_t)(p * 8 + 4));
    }
    int64_t mn = 0, mx = 0;
    assert(fbs_copy_indices(sc, ix, 1, t * 3, 0, &mn, &mx));
    uint32_t nruns = fbs_piece_runs(sc, t);
    assert(nruns == pairs * 2);
    for (uint32_t p = 0; p < pairs; p++) {
        float x = (float)(p % 25) * 4.0f, z = (float)(p / 25) * 4.0f;
        set_box(sc->box[2 * p + 0], x, 0.0f, z, x + 2.0f, 0.0f, z + 2.0f);
        set_box(sc->box[2 * p + 1], x + 0.5f, 0.0f, z + 0.5f, x + 2.5f, 0.0f, z + 2.5f);
    }
    float all[6] = {0, 0, 0, 100.0f, 0, 80.0f};
    int mono = 0;
    uint32_t nlayers = fbs_layer_runs(sc, nruns, all, 0.05f, NULL, &mono);
    assert(nlayers == 2);
    assert(mono == 0);
    check_order(sc->run_comp, sc->box, sc->run_layer, nruns, 0.05f);

    uint32_t ends[2] = {0};
    size_t bytes = 0;
    assert(fbs_build_layers(sc, nruns, nlayers, mono, 1, ends, &bytes));
    assert(ends[0] == pairs * 2 && ends[1] == pairs * 4);
    assert(bytes == (size_t)ntri * 3 * sizeof(uint16_t));
    // Verify every triangle index in layer 0 comes from even runs and layer 1 from odd runs.
    const uint16_t *out = (const uint16_t *)sc->reord;
    for (uint32_t p = 0; p < pairs; p++) {
        assert(out[p * 6 + 0] == (uint16_t)(p * 8 + 0));
        assert(out[(pairs + p) * 6 + 0] == (uint16_t)(p * 8 + 4));
    }
    free(ix);
}

static void test_three_stack_and_same_comp(FbsScratch *sc) {
    // Runs: A_part1 (comp 0), B (comp 1), A_part2 (comp 0) -> all overlap -> 3 layers preserving A_part1 < B < A_part2.
    uint32_t nruns = 3;
    assert(fbs_ensure_runs(sc, 6));
    sc->run_comp[0] = 0; sc->run_end[0] = 1;
    sc->run_comp[1] = 1; sc->run_end[1] = 2;
    sc->run_comp[2] = 0; sc->run_end[2] = 3;
    set_box(sc->box[0], 0, 0, 0, 2, 0, 2);
    set_box(sc->box[1], 0, 0, 0, 2, 0, 2);
    set_box(sc->box[2], 0, 0, 0, 2, 0, 2);
    float all[6] = {0, 0, 0, 2, 0, 2};
    int mono = 0;
    uint32_t nl = fbs_layer_runs(sc, nruns, all, 0.001f, NULL, &mono);
    assert(nl == 3 && mono == 1);
    assert(sc->run_layer[0] == 0 && sc->run_layer[1] == 1 && sc->run_layer[2] == 2);
}

static void test_grid_matches_bruteforce(FbsScratch *sc) {
    const uint32_t nruns = 1000;
    assert(fbs_ensure_runs(sc, nruns));
    uint32_t rng = 0x12345678u;
    float all[6] = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
    for (uint32_t r = 0; r < nruns; r++) {
        sc->run_comp[r] = r;
        sc->run_end[r] = r + 1;
        if (r == 10 || r == 400) {
            // Huge spanning quads to exercise the overflow list.
            set_box(sc->box[r], 0.0f, 0.0f, 0.0f, 50.0f, 0.0f, 50.0f);
        } else {
            float x = (float)(lcg(&rng) % 5000) * 0.01f;
            float z = (float)(lcg(&rng) % 5000) * 0.01f;
            float w = 0.5f + (float)(lcg(&rng) % 400) * 0.01f;
            float h = 0.5f + (float)(lcg(&rng) % 400) * 0.01f;
            float y = (r & 7) == 0 ? 0.0005f : 0.0f;
            set_box(sc->box[r], x, y, z, x + w, y, z + h);
        }
        for (int c = 0; c < 3; c++) {
            if (sc->box[r][c] < all[c]) all[c] = sc->box[r][c];
            if (sc->box[r][3 + c] > all[3 + c]) all[3 + c] = sc->box[r][3 + c];
        }
    }
    uint32_t *ref = malloc(sizeof *ref * nruns);
    assert(ref);
    float eps = 0.025f;
    brute_layers(sc->run_comp, sc->box, ref, nruns, eps);
    int mono = 0;
    uint32_t nl = fbs_layer_runs(sc, nruns, all, eps, NULL, &mono);
    assert(nl >= 3);
    for (uint32_t r = 0; r < nruns; r++) {
        assert(sc->run_layer[r] == ref[r]);
    }
    check_order(sc->run_comp, sc->box, sc->run_layer, nruns, eps);

    // Also verify eps == 0 boundary touches match brute force exactly.
    brute_layers(sc->run_comp, sc->box, ref, nruns, 0.0f);
    nl = fbs_layer_runs(sc, nruns, all, 0.0f, NULL, &mono);
    assert(nl >= 1);
    for (uint32_t r = 0; r < nruns; r++) {
        assert(sc->run_layer[r] == ref[r]);
    }
    free(ref);
}

static void test_decode_pos3(void) {
    float f3[3] = {1.5f, -2.25f, 3.0f}, out[3];
    assert(fbs_decode_pos3((const uint8_t *)f3, 0x22, out));
    assert(out[0] == 1.5f && out[1] == -2.25f && out[2] == 3.0f);

    uint16_t h3[3] = {0x3c00, 0xc000, 0x0000}; // 1.0, -2.0, 0.0
    assert(fbs_decode_pos3((const uint8_t *)h3, 0x1d, out));
    assert(out[0] == 1.0f && out[1] == -2.0f && out[2] == 0.0f);

    uint16_t u3[3] = {10, 20, 65000};
    assert(fbs_decode_pos3((const uint8_t *)u3, 0x1e, out));
    assert(out[0] == 10.0f && out[1] == 20.0f && out[2] == 65000.0f);

    int16_t s3[3] = {-100, 0, 1234};
    assert(fbs_decode_pos3((const uint8_t *)s3, 0x1f, out));
    assert(out[0] == -100.0f && out[1] == 0.0f && out[2] == 1234.0f);

    uint16_t nan_h[3] = {0x7e00, 0, 0};
    assert(!fbs_decode_pos3((const uint8_t *)nan_h, 0x1d, out));
    float inf_f[3] = {1e35f, 0, 0};
    assert(!fbs_decode_pos3((const uint8_t *)inf_f, 0x22, out));
}

// Fills the runs, boxes, corners and normals of ntri separate triangles, one run and piece each.
static void set_tris(FbsScratch *sc, float (*tri)[3][3], uint32_t ntri, float all[6]) {
    assert(fbs_ensure_runs(sc, ntri) && fbs_ensure_tris(sc, ntri));
    for (int c = 0; c < 3; c++) all[c] = 1e30f, all[3 + c] = -1e30f;
    for (uint32_t t = 0; t < ntri; t++) {
        memcpy(sc->tri_pos[t], tri[t], sizeof tri[t]);
        fbs_normal((const float (*)[3])tri[t], sc->tri_nrm[t]);
        sc->run_comp[t] = t, sc->run_end[t] = t + 1;
        for (int c = 0; c < 3; c++) {
            float lo = fminf(tri[t][0][c], fminf(tri[t][1][c], tri[t][2][c]));
            float hi = fmaxf(tri[t][0][c], fmaxf(tri[t][1][c], tri[t][2][c]));
            sc->box[t][c] = lo, sc->box[t][3 + c] = hi;
            all[c] = fminf(all[c], lo), all[3 + c] = fmaxf(all[3 + c], hi);
        }
    }
}

static uint32_t tri_layers(FbsScratch *sc, uint32_t ntri, const float all[6], int exact, int both_sides) {
    float ext = fmaxf(all[3] - all[0], fmaxf(all[4] - all[1], all[5] - all[2]));
    FbsSurface sf = {.touch = ext / FBS_EPS_DIV, .gap = ext / FBS_NEAR_DIV, .both_sides = both_sides, .left = FBS_SURFACE_TESTS};
    int mono = 0;
    return fbs_layer_runs(sc, ntri, all, ext / FBS_EPS_DIV, exact ? &sf : NULL, &mono);
}

// A dome of separate triangles, as ground and rock are cut into patches: the boxes of neighbours meet, the surfaces
// only touch. The same dome again a little above it is a real second layer over every triangle.
static void test_patches_and_layers(FbsScratch *sc) {
    enum { N = 12, TRIS = 2 * N * N };
    static float tri[2 * TRIS][3][3];
    uint32_t t = 0;
    for (int copy = 0; copy < 2; copy++)
        for (int z = 0; z < N; z++)
            for (int x = 0; x < N; x++) {
                float q[4][3];
                for (int k = 0; k < 4; k++) {
                    float px = (float)(x + (k & 1)) - N / 2.0f, pz = (float)(z + (k >> 1)) - N / 2.0f;
                    q[k][0] = 0.8f * px - 0.6f * pz, q[k][2] = 0.6f * px + 0.8f * pz;   // not along the axes
                    q[k][1] = 6.0f - 0.08f * (px * px + pz * pz) + 0.02f * (float)copy;
                }
                memcpy(tri[t][0], q[0], 12), memcpy(tri[t][1], q[2], 12), memcpy(tri[t++][2], q[1], 12);
                memcpy(tri[t][0], q[1], 12), memcpy(tri[t][1], q[2], 12), memcpy(tri[t++][2], q[3], 12);
            }
    float all[6];
    set_tris(sc, tri, TRIS, all);
    assert(tri_layers(sc, TRIS, all, 0, 0) > 8);
    assert(tri_layers(sc, TRIS, all, 1, 0) == 1);
    set_tris(sc, tri, 2 * TRIS, all);
    assert(tri_layers(sc, 2 * TRIS, all, 1, 0) == 2);
    for (uint32_t i = 0; i < TRIS; i++) assert(sc->run_layer[TRIS + i] == 1);
    // Out of tests the boxes decide, as without the surface test.
    float ext = 12.0f;
    FbsSurface none = {.touch = ext / FBS_EPS_DIV, .gap = ext / FBS_NEAR_DIV, .left = 0};
    int mono = 0;
    uint32_t boxes = tri_layers(sc, 2 * TRIS, all, 0, 0);
    assert(fbs_layer_runs(sc, 2 * TRIS, all, ext / FBS_EPS_DIV, &none, &mono) >= boxes);
    // Running out midway only adds order: a real layer still comes after the one below it.
    none.left = 5000;
    assert(fbs_layer_runs(sc, 2 * TRIS, all, ext / FBS_EPS_DIV, &none, &mono) >= 2 && !none.left);
    for (uint32_t i = 0; i < TRIS; i++) assert(sc->run_layer[TRIS + i] > sc->run_layer[i]);
}

static void test_facing_and_distance(FbsScratch *sc) {
    // The second triangle lies on the first, turned over: drawn together only without culling. The third is the first
    // again, far above it; the box test alone keeps it apart.
    float tri[3][3][3] = {{{0, 0, 0}, {0, 0, 4}, {4, 0.1f, 0}}, {{0, 0, 0}, {4, 0.1f, 0}, {0, 0, 4}}, {{0, 0.5f, 0}, {0, 0.5f, 4}, {4, 0.6f, 0}}};
    float all[6];
    set_tris(sc, tri, 2, all);
    assert(tri_layers(sc, 2, all, 0, 0) == 2);
    assert(tri_layers(sc, 2, all, 1, 0) == 1);
    assert(tri_layers(sc, 2, all, 1, 1) == 2);
    set_tris(sc, tri, 3, all);
    assert(tri_layers(sc, 3, all, 1, 1) == 2);
    // Without an area a triangle draws nothing and orders nothing.
    float flat[2][3][3] = {{{0, 0, 0}, {0, 0, 4}, {4, 0.1f, 0}}, {{0, 0, 0}, {1, 0, 1}, {2, 0, 2}}};
    set_tris(sc, flat, 2, all);
    assert(tri_layers(sc, 2, all, 1, 1) == 1);
}

static void test_shared_face_and_thin(FbsScratch *sc) {
    // Two boxes side by side, each with its wall at x = 1: the boxes share only that face, the walls lie on each other.
    float tri[4][3][3] = {{{0, 0, 0}, {1, 0, 0}, {0, 0, 1}}, {{1, 0, 0}, {1, 1, 0}, {1, 0, 1}},
                          {{1, 0, 0}, {2, 0, 0}, {1, 0, 1}}, {{1, 0, 0}, {1, 1, 0}, {1, 0, 1}}};
    float all[6];
    set_tris(sc, tri, 4, all);
    for (int k = 0; k < 2; k++) {   // two runs of two triangles
        sc->run_end[k] = 2 * k + 2;
        for (int c = 0; c < 3; c++) sc->box[k][c] = c == 0 ? (float)k : 0.0f, sc->box[k][3 + c] = c == 0 ? (float)k + 1.0f : 1.0f;
    }
    assert(tri_layers(sc, 2, all, 1, 0) == 2);
    // A sliver far narrower than the touch width, twice in the same place; then one that only shares its long edge.
    float thin[2][3][3] = {{{0, 0, 0}, {100, 0, 0}, {0, 0, 0.04f}}, {{0, 0, 0}, {100, 0, 0}, {0, 0, 0.04f}}};
    set_tris(sc, thin, 2, all);
    assert(tri_layers(sc, 2, all, 1, 0) == 2);
    float edge[2][3][3] = {{{0, 0, 0}, {100, 0, 0}, {0, 0, 0.04f}}, {{0, 0, 0}, {0, 0, -0.04f}, {100, 0, 0}}};
    set_tris(sc, edge, 2, all);
    assert(tri_layers(sc, 2, all, 1, 1) == 1);
}

static void test_tilt_and_gap(void) {
    // b crosses a's plane at a slope: 45 degrees apart they share an area around the line, 63 degrees apart they do not.
    float a[3][3] = {{0, 0, 0}, {4, 0, 0}, {0, 0, 4}}, na[3], nb[3];
    assert(fbs_normal((const float (*)[3])a, na));
    for (int steep = 0; steep < 2; steep++) {
        float k = steep ? 2.0f : 1.0f;
        float b[3][3] = {{0, -k, 0}, {4, 3 * k, 0}, {0, -k, 4}};
        assert(fbs_normal((const float (*)[3])b, nb));
        assert(fbs_tris_overlap((const float (*)[3])a, (const float (*)[3])b, na, nb, 0.002f, 0.05f, 0) == !steep);
    }
    // Parallel layers count up to gap apart, on either side.
    for (int k = 0; k < 4; k++) {
        float y = k & 1 ? 0.06f : 0.04f;
        if (k & 2) y = -y;
        float b[3][3] = {{0, y, 0}, {4, y, 0}, {0, y, 4}};
        assert(fbs_tris_overlap((const float (*)[3])a, (const float (*)[3])b, na, na, 0.002f, 0.05f, 0) == !(k & 1));
    }
}

// Random triangle pairs close to one plane against dense sampling: a pair that shares more than the touch width must be
// found, and a pair found must share samples or be as narrow as the sampling.
static void test_overlap_matches_sampling(void) {
    uint32_t rng = 0x2468ace1u, found = 0, wides = 0;
    for (int n = 0; n < 4000; n++) {
        float t[2][3][3], nrm[2][3];
        for (int i = 0; i < 6; i++) {
            float x = (float)(lcg(&rng) >> 8 & 0xffff) / 65536.0f * 4.0f, z = (float)(lcg(&rng) >> 8 & 0xffff) / 65536.0f * 4.0f;
            t[i / 3][i % 3][0] = x + (i >= 3 ? 1.5f : 0.0f), t[i / 3][i % 3][1] = 0.0f, t[i / 3][i % 3][2] = z;
        }
        if (!fbs_normal((const float (*)[3])t[0], nrm[0]) || !fbs_normal((const float (*)[3])t[1], nrm[1])) continue;
        int in_both = 0;
        for (int i = 0; i < 6400; i++) {
            float x = (float)(i % 80) * 0.07f + 0.035f, z = (float)(i / 80) * 0.05f + 0.025f;
            int in[2];
            for (int k = 0; k < 2; k++) {
                int pos = 0, neg = 0;
                for (int e = 0; e < 3; e++) {
                    const float *p = t[k][e], *q = t[k][(e + 1) % 3];
                    float s = (q[0] - p[0]) * (z - p[2]) - (q[2] - p[2]) * (x - p[0]);
                    pos += s > 0.02f, neg += s < -0.02f;
                }
                in[k] = pos == 3 || neg == 3;
            }
            in_both += in[0] && in[1];
        }
        int got = fbs_tris_overlap((const float (*)[3])t[0], (const float (*)[3])t[1], nrm[0], nrm[1], 0.002f, 0.05f, 1);
        int wide = fbs_tris_overlap((const float (*)[3])t[0], (const float (*)[3])t[1], nrm[0], nrm[1], 0.5f, 0.05f, 1);
        if (in_both) assert(got);
        float height = 1e30f;   // the narrower triangle's least height: touch is a quarter of it at most
        for (int k = 0; k < 2; k++) {
            float area = 0, edge = 0;
            for (int e = 0; e < 3; e++) {
                const float *p = t[k][e], *q = t[k][(e + 1) % 3];
                area += p[0] * q[2] - p[2] * q[0];
                edge = fmaxf(edge, hypotf(q[0] - p[0], q[2] - p[2]));
            }
            height = fminf(height, fabsf(area) / edge);
        }
        if (wide && height > 1.0f) assert(in_both), wides++;
        found += (uint32_t)got;
    }
    assert(found > 400 && found < 3900 && wides > 100);
}

static void test_degenerate_grid(FbsScratch *sc) {
    enum { N = FBS_GRID_THRESHOLD + 64 };
    static float tri[N][3][3];
    float all[6];
    // Zero-extent mesh: all triangles collapse to one point.
    for (uint32_t i = 0; i < N; i++)
        for (int v = 0; v < 3; v++)
            tri[i][v][0] = 1.0f, tri[i][v][1] = 2.0f, tri[i][v][2] = 3.0f;
    set_tris(sc, tri, N, all);
    assert(tri_layers(sc, N, all, 0, 0) >= 1);
    assert(tri_layers(sc, N, all, 1, 0) >= 1);
    // Tiny-extent mesh (1e-9): well below cell floor.
    for (uint32_t i = 0; i < N; i++) {
        float d = (float)(i % 4) * 2.5e-10f;
        tri[i][0][0] = 1.0f + d, tri[i][0][1] = 2.0f, tri[i][0][2] = 3.0f;
        tri[i][1][0] = 1.0f + d + 1e-10f, tri[i][1][1] = 2.0f, tri[i][1][2] = 3.0f;
        tri[i][2][0] = 1.0f + d, tri[i][2][1] = 2.0f, tri[i][2][2] = 3.0f + 1e-10f;
    }
    set_tris(sc, tri, N, all);
    assert(tri_layers(sc, N, all, 0, 0) >= 1);
    assert(tri_layers(sc, N, all, 1, 0) >= 1);
}

int main(void) {
    FbsScratch sc = {0};
    test_single_and_disjoint(&sc);
    test_interleaved_pairs(&sc);
    test_three_stack_and_same_comp(&sc);
    test_grid_matches_bruteforce(&sc);
    test_patches_and_layers(&sc);
    test_facing_and_distance(&sc);
    test_shared_face_and_thin(&sc);
    test_tilt_and_gap();
    test_overlap_matches_sampling();
    test_degenerate_grid(&sc);
    test_decode_pos3();
    fbs_scratch_free(&sc);
    printf("feedback_split_check passed\n");
    return 0;
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default=shutil.which("clang") or "cc")
    args = parser.parse_args()
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="fbs-check-", dir=ROOT / "build") as tmp:
        path = Path(tmp) / "check.c"
        path.write_text(HARNESS, encoding="utf-8")
        exe = Path(tmp) / "check.exe"
        inc = ROOT / "runtime"
        subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O1", f"-I{inc}",
                        str(path), "-lm", "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
