"""Check the BC3 colour endpoint selection in runtime/shaders/bc3_encode.comp.

The bounding-box method with a fixed 1/16 inset shifted pure black/white 4x4 masks
inward by ~16 levels (0 -> 16, 255 -> 239), which showed up as gray 4x4 blocks on
empty HUD hearts under astc_bc = 1 (#2217). This extracts to565, from565, fit_colour
and the endpoint selection block from runtime/shaders/bc3_encode.comp, compiles them
with a tiny GLSL-like vector shim (no Vulkan device or game files needed), and checks
that high-contrast masks keep exact endpoints while smooth blocks still use the inset
box when it has lower squared error. It also checks runtime/bc3_encode_spv.h is up to
date with the shader source.

    python tests/bc3_encode_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
SHADER = ROOT / 'runtime' / 'shaders' / 'bc3_encode.comp'

SHIM = r'''
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t uint;
struct vec3 {
    float r, g, b;
    vec3() : r(0), g(0), b(0) {}
    vec3(float a) : r(a), g(a), b(a) {}
    vec3(float x, float y, float z) : r(x), g(y), b(z) {}
    vec3 operator+(const vec3 &o) const { return {r + o.r, g + o.g, b + o.b}; }
    vec3 operator-(const vec3 &o) const { return {r - o.r, g - o.g, b - o.b}; }
    vec3 operator*(const vec3 &o) const { return {r * o.r, g * o.g, b * o.b}; }
    vec3 operator*(float s) const { return {r * s, g * s, b * s}; }
    vec3 operator/(const vec3 &o) const { return {r / o.r, g / o.g, b / o.b}; }
    vec3 operator/(float s) const { return {r / s, g / s, b / s}; }
};
static inline vec3 operator*(float s, const vec3 &v) { return {s * v.r, s * v.g, s * v.b}; }
struct vec4 {
    float r, g, b, a;
    vec4() : r(0), g(0), b(0), a(0) {}
    vec4(float v) : r(v), g(v), b(v), a(v) {}
    vec4(float x, float y, float z, float w) : r(x), g(y), b(z), a(w) {}
    vec3 rgb() const { return {r, g, b}; }
    vec4 &operator+=(const vec4 &o) { r += o.r; g += o.g; b += o.b; a += o.a; return *this; }
    vec4 &operator/=(float s) { r /= s; g /= s; b /= s; a /= s; return *this; }
};
struct uvec3 {
    uint r, g, b;
    uvec3(const vec3 &v) : r((uint)v.r), g((uint)v.g), b((uint)v.b) {}
};
static inline float dot(const vec3 &a, const vec3 &b) { return a.r * b.r + a.g * b.g + a.b * b.b; }
static inline float max(float a, float b) { return a > b ? a : b; }
static inline float clamp(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline vec3 clamp(const vec3 &x, float lo, float hi) { return {clamp(x.r, lo, hi), clamp(x.g, lo, hi), clamp(x.b, lo, hi)}; }
static inline vec3 round(const vec3 &x) { return {roundf(x.r), roundf(x.g), roundf(x.b)}; }
static inline vec3 vmin(const vec3 &a, const vec3 &b) { return {a.r < b.r ? a.r : b.r, a.g < b.g ? a.g : b.g, a.b < b.b ? a.b : b.b}; }
static inline vec3 vmax(const vec3 &a, const vec3 &b) { return {a.r > b.r ? a.r : b.r, a.g > b.g ? a.g : b.g, a.b > b.b ? a.b : b.b}; }
'''

TEST_BODY = r'''
static void encode_block(const uint8_t rgba[16][4], uint &out_c0, uint &out_c1, uint &out_idx) {
    vec4 t[16];
    vec3 lo = vec3(255.0f), hi = vec3(0.0f), mean = vec3(0.0f);
    for (uint i = 0u; i < 16u; i++) {
        t[i] = vec4((float)rgba[i][0], (float)rgba[i][1], (float)rgba[i][2], (float)rgba[i][3]);
        lo = vmin(lo, t[i].rgb());
        hi = vmax(hi, t[i].rgb());
        mean = mean + t[i].rgb();
    }
    mean = mean / 16.0f;
    vec3 cmin = lo, cmax = hi;
    float crg = 0.0f, cbg = 0.0f;
    for (uint i = 0u; i < 16u; i++) {
        vec3 d = t[i].rgb() - mean;
        crg += d.r * d.g;
        cbg += d.b * d.g;
    }
    if (crg < 0.0f) { float s = cmin.r; cmin.r = cmax.r; cmax.r = s; }
    if (cbg < 0.0f) { float s = cmin.b; cmin.b = cmax.b; cmax.b = s; }
    // Extracted colour-encoding block from runtime/shaders/bc3_encode.comp:
    __PROD_MAIN__
    out_c0 = c0;
    out_c1 = c1;
    out_idx = idx;
}

static void decode_col(uint c0, uint c1, uint idx, uint8_t out[16][3]) {
    uint8_t p[4][3];
    uint v[2] = {c0, c1};
    for (int k = 0; k < 2; k++) {
        uint r = v[k] >> 11, g = (v[k] >> 5) & 63u, b = v[k] & 31u;
        p[k][0] = (uint8_t)((r << 3) | (r >> 2));
        p[k][1] = (uint8_t)((g << 2) | (g >> 4));
        p[k][2] = (uint8_t)((b << 3) | (b >> 2));
    }
    for (int c = 0; c < 3; c++) {
        p[2][c] = (uint8_t)((2u * p[0][c] + p[1][c] + 1u) / 3u);
        p[3][c] = (uint8_t)((p[0][c] + 2u * p[1][c] + 1u) / 3u);
    }
    for (int i = 0; i < 16; i++) memcpy(out[i], p[(idx >> (2 * i)) & 3u], 3);
}

static double sse_of(const uint8_t rgba[16][4], const uint8_t dec[16][3]) {
    double s = 0.0;
    for (int i = 0; i < 16; i++)
        for (int c = 0; c < 3; c++) {
            double d = (double)rgba[i][c] - (double)dec[i][c];
            s += d * d;
        }
    return s;
}

static void make_block(uint8_t rgba[16][4], const uint8_t vals[16]) {
    for (int i = 0; i < 16; i++) {
        rgba[i][0] = vals[i]; rgba[i][1] = vals[i]; rgba[i][2] = vals[i]; rgba[i][3] = 255;
    }
}

static float ref_fit(const vec4 t[16], uint c0, uint c1, uint &oidx) {
    if (c0 < c1) { uint s = c0; c0 = c1; c1 = s; }
    vec3 e0 = from565(c0), e1 = from565(c1), axis = e1 - e0;
    vec3 p2 = (2.0f * e0 + e1) / 3.0f, p3 = (e0 + 2.0f * e1) / 3.0f;
    float len2 = max(dot(axis, axis), 1e-6f), sse = 0.0f;
    uint idx = 0u;
    for (uint i = 0u; i < 16u; i++) {
        uint code = 0u;
        vec3 pal = e0;
        if (c0 != c1) {
            uint s = (uint)clamp(roundf(dot(t[i].rgb() - e0, axis) / len2 * 3.0f), 0.0f, 3.0f);
            code = s == 0u ? 0u : s == 3u ? 1u : s + 1u;
            pal = s == 0u ? e0 : s == 3u ? e1 : s == 1u ? p2 : p3;
        }
        idx |= code << (2u * i);
        vec3 d = t[i].rgb() - pal;
        sse += dot(d, d);
    }
    oidx = idx;
    return sse;
}

static void check_pair(const char *name, const uint8_t rgba[16][4], bool expect_exact_bw) {
    uint c0, c1, idx;
    uint8_t dec[16][3];
    encode_block(rgba, c0, c1, idx);
    decode_col(c0, c1, idx, dec);
    if (expect_exact_bw) {
        if (c0 != 0xffffu || c1 != 0x0000u) {
            fprintf(stderr, "FAIL %s: expected endpoints 0xffff/0x0000, got 0x%04x/0x%04x\n", name, c0, c1);
            assert(0);
        }
        for (int i = 0; i < 16; i++) {
            if (rgba[i][0] == 255 || rgba[i][0] == 0) {
                for (int c = 0; c < 3; c++) {
                    if (dec[i][c] != rgba[i][0]) {
                        fprintf(stderr, "FAIL %s: texel %d ch %d got %u want %u\n", name, i, c, dec[i][c], rgba[i][0]);
                        assert(0);
                    }
                }
            }
        }
    }
    // Check SSE is <= both pure-uninset and pure-inset candidates
    vec4 t[16];
    vec3 lo = vec3(255.0f), hi = vec3(0.0f);
    for (uint i = 0u; i < 16u; i++) {
        t[i] = vec4((float)rgba[i][0], (float)rgba[i][1], (float)rgba[i][2], 255.0f);
        lo = vmin(lo, t[i].rgb());
        hi = vmax(hi, t[i].rgb());
    }
    vec3 inset = (hi - lo) / 16.0f;
    uint uc0 = to565(hi), uc1 = to565(lo), uidx;
    uint ic0 = to565(hi - inset), ic1 = to565(lo + inset), iidx;
    if (uc0 < uc1) { uint s = uc0; uc0 = uc1; uc1 = s; }
    if (ic0 < ic1) { uint s = ic0; ic0 = ic1; ic1 = s; }
    float usse = ref_fit(t, uc0, uc1, uidx);
    float isse = ref_fit(t, ic0, ic1, iidx);
    uint8_t du[16][3], di[16][3];
    decode_col(uc0, uc1, uidx, du);
    decode_col(ic0, ic1, iidx, di);
    double sg = sse_of(rgba, dec);
    assert(sg <= usse + 1e-3 || sg <= sse_of(rgba, du) + 1e-3);
    assert(sg <= isse + 1e-3 || sg <= sse_of(rgba, di) + 1e-3);
}

int main(void) {
    uint8_t b[16][4];
    uint c0, c1, idx;
    uint8_t dec[16][3];

    // 1. Binary black/white mask (HeartSh_01_trim edge blocks)
    const uint8_t bw[16] = {0,0,0,0, 0,0,255,255, 255,255,255,255, 255,255,255,255};
    make_block(b, bw);
    check_pair("binary_bw", b, true);

    // 2. Binary black/white with an anti-aliased edge pixel
    const uint8_t bwaa[16] = {0,0,0,0, 188,249,255,255, 252,255,255,255, 255,255,255,255};
    make_block(b, bwaa);
    check_pair("binary_bw_aa", b, true);

    // 3. Peak below 255 with pure black floor (corner block pattern)
    const uint8_t corner[16] = {0,0,0,0, 0,0,0,0, 0,0,0,121, 0,0,0,243};
    make_block(b, corner);
    encode_block(b, c0, c1, idx);
    decode_col(c0, c1, idx, dec);
    assert(c1 == 0x0000u && dec[0][0] == 0 && dec[0][1] == 0 && dec[0][2] == 0);

    // 4. Smooth block with a single outlier where 1/16 inset beats un-inset
    const uint8_t smooth[16] = {0, 80,80,80, 80,80,80,80, 120,120,120,120, 120,120,120,255};
    make_block(b, smooth);
    check_pair("smooth_outlier", b, false);
    encode_block(b, c0, c1, idx);
    assert(c0 < 0xffffu && c1 > 0x0000u);   // inset strictly won here

    // 5. Flat solid blocks stay exact within 565 rounding
    const int flats[3] = {0, 128, 255};
    for (int k = 0; k < 3; k++) {
        int v = flats[k];
        uint8_t flat[16];
        memset(flat, v, sizeof flat);
        make_block(b, flat);
        encode_block(b, c0, c1, idx);
        decode_col(c0, c1, idx, dec);
        assert(abs((int)dec[0][0] - v) <= 4);
    }

    // 6. Negative-covariance diagonal (red drops as green rises)
    for (int i = 0; i < 16; i++) {
        b[i][0] = i < 8 ? 255 : 0;
        b[i][1] = i < 8 ? 0 : 255;
        b[i][2] = 0;
        b[i][3] = 255;
    }
    encode_block(b, c0, c1, idx);
    decode_col(c0, c1, idx, dec);
    assert(sse_of(b, dec) == 0.0);

    printf("bc3_encode_check: ok\n");
    return 0;
}
'''


def extract_shader_code(text):
    start_fn = text.index('uint to565(')
    end_fn = text.index('void main()')
    funcs = text[start_fn:end_fn]
    # Replace GLSL `out uint`/`out float` parameters with C++ references.
    funcs = re.sub(r'\bout\s+(uint|float)\s+', r'\1 &', funcs)
    funcs = funcs.replace('vec4 t[16]', 'const vec4 t[16]')
    funcs = funcs.replace('t[i].rgb', 't[i].rgb()')
    main_start = text.index('    vec3 inset = (cmax - cmin) / 16.0;')
    main_end = text.index('    blk[pc.out_base', main_start)
    block = text[main_start:main_end].replace('t[i].rgb', 't[i].rgb()')
    return funcs, block


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--shader', type=Path, default=SHADER)
    args = ap.parse_args()
    cc = shutil.which(args.cc) or args.cc

    if args.shader == SHADER:
        sys.path.insert(0, str(ROOT / 'tools'))
        import build_shaders
        bad = build_shaders.stale(ROOT / 'runtime')
        if SHADER in bad:
            print(f'FAIL: {build_shaders.header_path(SHADER)} is stale; run tools/build_shaders.py', file=sys.stderr)
            return 1

    text = args.shader.read_text(encoding='utf-8')
    funcs, block = extract_shader_code(text)
    src = SHIM + '\n' + funcs + '\n' + TEST_BODY.replace('__PROD_MAIN__', block)
    with tempfile.TemporaryDirectory() as tmp:
        cpp = Path(tmp) / 'bc3_encode_check.cpp'
        exe = Path(tmp) / ('bc3_encode_check.exe' if shutil.which('cmd.exe') else 'bc3_encode_check')
        cpp.write_text(src, encoding='utf-8')
        subprocess.run([cc, '-x', 'c++', '-std=c++17', '-O2', str(cpp), '-lm', '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
