"""Unit checks for runtime/vk_feedback_split.h (piece welding, DAG layering, spatial grid, index reordering, decode)."""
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
    assert(fbs_layer_runs(sc, 2, all, 1e-3f, &mono) == 1);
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
    uint32_t nlayers = fbs_layer_runs(sc, nruns, all, 0.05f, &mono);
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
    uint32_t nl = fbs_layer_runs(sc, nruns, all, 0.001f, &mono);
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
    uint32_t nl = fbs_layer_runs(sc, nruns, all, eps, &mono);
    assert(nl >= 3);
    for (uint32_t r = 0; r < nruns; r++) {
        assert(sc->run_layer[r] == ref[r]);
    }
    check_order(sc->run_comp, sc->box, sc->run_layer, nruns, eps);

    // Also verify eps == 0 boundary touches match brute force exactly.
    brute_layers(sc->run_comp, sc->box, ref, nruns, 0.0f);
    nl = fbs_layer_runs(sc, nruns, all, 0.0f, &mono);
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

int main(void) {
    FbsScratch sc = {0};
    test_single_and_disjoint(&sc);
    test_interleaved_pairs(&sc);
    test_three_stack_and_same_comp(&sc);
    test_grid_matches_bruteforce(&sc);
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
