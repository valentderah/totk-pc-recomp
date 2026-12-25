"""Unit tests for shader fixes and released texture preservation."""
import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

NAN_MINMAX_HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct { int nan_minmax; } P = {.nan_minmax = 1};
static void rt_log(const char *fmt, ...) { (void)fmt; }
NAN_FN

#define OP(len, op) (((uint32_t)(len) << 16) | (uint32_t)(op))

int main(void) {
    // 0x4c534c47 = "GLSL", 0x6474732e = ".std", 0x3035342e = ".450", 0 = NUL word
    const uint32_t mod[] = {
        0x07230203u, 0x00010300u, 0u, 40u, 0u,
        OP(6, 11), 1, 0x4c534c47u, 0x6474732eu, 0x3035342eu, 0u,  // %1 = GLSL.std.450
        OP(6, 11), 2, 0x45505553u, 0x52u, 0u, 0u,                  // %2 = other set
        OP(7, 12), 3, 10, 1, 37, 20, 21,                           // FMin -> NMin (79)
        OP(7, 12), 3, 11, 1, 40, 20, 21,                           // FMax -> NMax (80)
        OP(8, 12), 3, 12, 1, 43, 20, 21, 22,                       // FClamp -> NClamp (81)
        OP(7, 12), 3, 13, 1, 39, 20, 21,                           // SMin -> unchanged
        OP(7, 12), 3, 14, 2, 37, 20, 21,                           // other set -> unchanged
    };
    uint64_t out_n = 0;
    uint32_t *patched = spirv_nan_minmax(mod, sizeof mod / 4, &out_n);
    assert(patched && out_n == sizeof mod / 4);
    assert(patched[21] == 79 && patched[28] == 80 && patched[35] == 81 && patched[43] == 39 && patched[50] == 37);

    // Idempotent: patching again returns NULL.
    uint64_t out_n2 = 0;
    assert(spirv_nan_minmax(patched, out_n, &out_n2) == NULL);
    free(patched);

    // Disabled flag returns NULL.
    P.nan_minmax = 0;
    assert(spirv_nan_minmax(mod, sizeof mod / 4, &out_n2) == NULL);
    P.nan_minmax = 1;

    // Malformed module returns NULL.
    const uint32_t bad[] = {0x07230203u, 0x00010300u, 0u, 8u, 0u, OP(9, 17)};
    assert(spirv_nan_minmax(bad, sizeof bad / 4, &out_n2) == NULL);

    puts("spirv_nan_minmax passed");
    return 0;
}
'''

CASCADE_HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
CASCADE_FN

#define OP(len, op) ((len##u << 16) | (op))

// Synthetic instruction stream containing the parts of the module the matcher inspects.
int main(void) {
    uint32_t w[640] = {
        0x07230203, 0x00010300, 0, 200, 0,
        OP(6, 11), 1, 0x4c534c47, 0x6474732e, 0x3035342e, 0,  // GLSL.std.450
        OP(4, 71), 2, 33, 12, OP(4, 71), 3, 33, 7,          // camera and sun bindings
        OP(4, 21), 4, 32, 1, OP(3, 22), 5, 32,
        OP(4, 43), 4, 6, 0, OP(4, 43), 4, 7, 1, OP(4, 43), 4, 8, 58,
        OP(4, 43), 5, 9, 0, OP(4, 43), 5, 10, 0x3f800000, OP(4, 43), 5, 11, 0x3c23d70a,
        OP(7, 65), 12, 13, 2, 6, 8, 6, OP(4, 61), 5, 14, 13, OP(5, 186), 15, 16, 17, 14,
        OP(7, 65), 12, 18, 2, 6, 8, 7, OP(4, 61), 5, 19, 18, OP(5, 186), 15, 20, 17, 19,
    };
    uint64_t n = 5;
    while (w[n]) n += w[n] >> 16;
    for (unsigned g = 0; g < 5; g++) {
        uint32_t image = 30 + 10*g;
        uint32_t load[] = {OP(4, 61), 21, image, 3, OP(2, 248), 90 + g};
        memcpy(w+n, load, sizeof load);
        n += COUNT(load);
        for (unsigned j = 1; j <= 9; j++) {
            uint32_t sample[] = {OP(8, 90), 5, image+j, image, 22, 23, 2, 9};
            memcpy(w+n, sample, sizeof sample);
            n += COUNT(sample);
        }
    }
    uint32_t join[] = {OP(7, 245), 5, 80, 81, 82, 71, 94, OP(7, 12), 5, 84, 1, 37, 85, 80, OP(1, 56)};
    memcpy(w+n, join, sizeof join);
    n += COUNT(join);
    uint64_t out_n = 0;
    uint32_t *p = spirv_blend_cascades(w, n, 12, 7, &out_n);
    assert(p && out_n > n && p[3] > w[3] && p[out_n-1] == OP(1, 56));
    // Keep the original minimum for depth > split.y and the original result id for both paths.
    assert(p[out_n-7] == OP(6, 169) && p[out_n-5] == 84 && p[out_n-4] == 20);
    assert(p[out_n-14] == OP(7, 12) && p[out_n-12] == p[out_n-3] && p[out_n-10] == 37);
    assert(p[out_n-9] == 85 && p[out_n-8] == 80);
    // At the first split select the mix, with the near sample weighted by the fade.
    assert(p[out_n-22] == OP(8, 12) && p[out_n-18] == 46 && p[out_n-20] == p[out_n-2]);
    assert(p[out_n-17] == 85 && p[out_n-16] == 80);
    assert(!spirv_blend_cascades(p, out_n, 12, 7, &out_n));
    free(p);
    assert(!spirv_blend_cascades(w, n, 12, 8, &out_n));
    assert(!spirv_blend_cascades(w, n, 13, 7, &out_n));
    assert(!spirv_blend_cascades(w, n-2, 12, 7, &out_n));
    w[n-9] = 93;   // the plain sample is from a different block
    assert(!spirv_blend_cascades(w, n, 12, 7, &out_n));
    w[n-9] = 94;
    w[n-2] = 81;   // unrelated FMin
    assert(!spirv_blend_cascades(w, n, 12, 7, &out_n));
    puts("spirv_blend_cascades passed");
    return 0;
}
'''

SWEEP_HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct Tex {
    struct { uint32_t mirrored, gpu_owned; } pub;
    uint8_t gpu_dirty, released;
    struct Tex *rel_prev, *rel_next;
    uint64_t rel_bytes;
    int id;
} Tex;

static int nreleased, destroyed_order[8192], ndestroyed;
static uint64_t rel_bytes_total;
static Tex *rel_head, *rel_tail, *rel_scan;

static uint64_t own_bytes(const Tex *e) { (void)e; return 1024; }
static void rel_unlink(Tex *e);
static void destroy_tex(Tex *e) {
    if (e->released) nreleased--, rel_unlink(e);
    destroyed_order[ndestroyed++] = e->id;
    e->released = 0;
}

REL_HELPERS
SWEEP_FN

int main(void) {
    static Tex items[RELEASED_MAX + 10];
    // Push 3 GPU-owned released entries first, then RELEASED_MAX recreatable entries, then 1 more.
    for (int i = 0; i < RELEASED_MAX + 4; i++) {
        items[i].id = i;
        items[i].pub.mirrored = 1;
        items[i].pub.gpu_owned = (i < 3);
        items[i].gpu_dirty = (i < 3);
        items[i].released = 1;
        nreleased++;
        rel_append(&items[i]);
        sweep_released();
    }
    // At most RELEASED_MAX remain, and all 3 GPU-written entries (0, 1, 2) must still be preserved.
    assert(nreleased == RELEASED_MAX);
    assert(rel_bytes_total == (uint64_t)RELEASED_MAX * 1024);
    assert(items[0].released && items[1].released && items[2].released);
    assert(ndestroyed == 4);
    assert(destroyed_order[0] == 3 && destroyed_order[1] == 4 && destroyed_order[2] == 5 && destroyed_order[3] == 6);

    // If rel_scan is exhausted because > RELEASED_MAX GPU-owned entries exist, fallback drops rel_head.
    nreleased = 0; ndestroyed = 0; rel_head = rel_tail = rel_scan = NULL; rel_bytes_total = 0;
    for (int i = 0; i < RELEASED_MAX + 2; i++) {
        items[i] = (Tex){.pub = {.mirrored = 1, .gpu_owned = 1}, .gpu_dirty = 1, .released = 1, .id = i};
        nreleased++;
        rel_append(&items[i]);
        sweep_released();
    }
    assert(nreleased == RELEASED_MAX);
    assert(!items[0].released && !items[1].released && items[2].released);
    puts("sweep_released preservation passed");
    return 0;
}
'''


HASH_HARNESS = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
HASH_FN

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define HEAD 0x07230203u, 0x00010300u, 0u, 8u, 0u
#define CAP(c) (2u << 16 | 17u), (c)   // 1 Shader, 46 SampledBuffer, 10 Float64, 5378 the pixel interlock
#define TAIL (3u << 16 | 14u), 0u, 1u

static uint64_t bytes(const void *p, size_t n) {   // as vk_dump.c names shaders and FXAA_FS lists them
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 0x100000001b3ull;
    return h;
}

int main(void) {
    const uint32_t with[] = {HEAD, CAP(1u), CAP(46u), CAP(10u), CAP(5378u), TAIL};
    const uint32_t without[] = {HEAD, CAP(1u), CAP(46u), CAP(5378u), TAIL};
    const uint32_t foreign[] = {HEAD, CAP(1u), CAP(5378u), TAIL};
    // A module that declares Float64 keeps its hash, and the one a host without 64-bit floats gets has the same.
    assert(module_hash(with, COUNT(with)) == bytes(with, sizeof with));
    assert(module_hash(without, COUNT(without)) == bytes(with, sizeof with));
    assert(bytes(without, sizeof without) != bytes(with, sizeof with));
    // Not the translator's head: hashed as it is. No module: the empty hash.
    assert(module_hash(foreign, COUNT(foreign)) == bytes(foreign, sizeof foreign));
    assert(module_hash(NULL, 0) == bytes(NULL, 0));
    puts("module_hash passed");
    return 0;
}
'''


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cc", default=shutil.which("clang") or r"C:\msys64\ucrt64\bin\clang.exe")
    args = ap.parse_args()

    pipe_src = (ROOT / "runtime/vk_pipeline.c").read_text(encoding="utf-8")
    nan_i = pipe_src.index("static uint64_t nan_minmax_mods")
    nan_end = pipe_src.index("static VkShaderModule make_module", nan_i)
    nan_fn = pipe_src[nan_i:nan_end]

    shader_src = (ROOT / "runtime/gfx_shader.c").read_text(encoding="utf-8")
    start = shader_src.index("static uint32_t *spirv_blend_cascades(")
    cascade_fn = shader_src[start:shader_src.index("static void patch_sun_cascades(", start)]

    tex_src = (ROOT / "runtime/vk_texture.c").read_text(encoding="utf-8")
    rel_i = tex_src.index("static void rel_append(")
    rel_end = tex_src.index("// A clock read per submit", rel_i)
    rel_helpers = tex_src[rel_i:rel_end]
    sw_i = tex_src.index("#define RELEASED_MAX ")
    sw_end = tex_src.index("// TOTK_TEX_VRAM_PRESSURE", sw_i)
    sweep_fn = tex_src[sw_i:sw_end]

    dlaa_src = (ROOT / "runtime/vk_dlaa.c").read_text(encoding="utf-8")
    hash_i = dlaa_src.index("static uint64_t fnv_word(")
    hash_fn = dlaa_src[hash_i:dlaa_src.index("// Chunks of one submission", hash_i)]

    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="gfx-fixes-test-", dir=ROOT / "build") as tmp:
        d = Path(tmp)
        for name, code in [
            ("nan_minmax", NAN_MINMAX_HARNESS.replace("NAN_FN", nan_fn)),
            ("cascade", CASCADE_HARNESS.replace("CASCADE_FN", cascade_fn)),
            ("sweep_rel", SWEEP_HARNESS.replace("REL_HELPERS", rel_helpers).replace("SWEEP_FN", sweep_fn)),
            ("module_hash", HASH_HARNESS.replace("HASH_FN", hash_fn)),
        ]:
            src, exe = d / f"{name}.c", d / f"{name}.exe"
            src.write_text(code, encoding="utf-8")
            subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
