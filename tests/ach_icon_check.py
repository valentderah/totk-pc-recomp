"""Check decode_bntx_zs in runtime/ui/ach_icon.cpp bounds its block-linear read.

A BNTX header declares img_sz, but the copy tex_bl_copy reads the GOB span of the
(w, h, bh_log2) geometry, which a malformed header can make far larger than img_sz
and than the unpacked buffer. The stubbed tex_bl_copy fails when the read leaves the
buffer, so the malformed cases must be rejected before the copy runs.

    python tests/ach_icon_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent

HARNESS = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef nullptr
#define nullptr NULL
#endif

static uint8_t *g_raw_base;
static size_t g_raw_n;
static int g_bl_calls;

// The read span tex_bl_copy covers, as an oracle: GOBs of 512 bytes fill blocks of
// 2^th GOB rows, blocks fill the level row-major (tex_deswizzle.c nvn_bl_offset).
static size_t span_oracle(uint32_t row_bytes, uint32_t rows, unsigned th) {
    uint64_t gobs_x = ((uint64_t)row_bytes + 63) / 64;
    uint64_t gob_rows = (uint64_t)8 << th;
    uint64_t blocks_y = ((uint64_t)rows + gob_rows - 1) / gob_rows;
    return (size_t)(gobs_x * blocks_y * (512ull << th));
}

static void tex_bl_copy(uint8_t *bl, uint8_t *lin, size_t pitch, uint32_t row_bytes, uint32_t rows, uint32_t slices,
                        unsigned th, unsigned td, int to_linear) {
    (void)pitch; (void)slices; (void)td; (void)to_linear;
    size_t off = (size_t)(bl - g_raw_base);
    size_t need = span_oracle(row_bytes, rows, th);
    assert(off + need <= g_raw_n);   // the read must stay inside the unpacked file
    memset(lin, 0x5a, (size_t)row_bytes * rows);
    g_bl_calls++;
}

static void astc_decode_ldr(const uint8_t *blocks, uint32_t width, uint32_t height, uint32_t bw, uint32_t bh, bool srgb,
                            uint8_t *rgba_out) {
    (void)blocks; (void)bw; (void)bh; (void)srgb;
    memset(rgba_out, 0x5a, (size_t)width * height * 4);
}

// The synthesized file: romfs_load hands it back as the "zs" bytes, romfs_zs_unpack copies it out.
static uint8_t *g_file;
static size_t g_file_n;

static uint8_t *romfs_load(const char *rel, size_t *n, const char *why) {
    (void)rel; (void)why;
    *n = g_file_n;
    uint8_t *b = (uint8_t *)malloc(g_file_n);
    memcpy(b, g_file, g_file_n);
    return b;
}

static uint8_t *romfs_zs_unpack(const uint8_t *zs, size_t zs_n, uint32_t cap, size_t *raw_n) {
    (void)zs;
    size_t n = zs_n < cap ? zs_n : cap;
    uint8_t *b = (uint8_t *)malloc(n);
    memcpy(b, g_file, n);
    g_raw_base = b;
    g_raw_n = n;
    *raw_n = n;
    return b;
}

PRODUCTION

static void put32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }

// BNTX at 0; the table at 0x40 holds the BRTI offset (0x80); the mip table pointer sits
// inside BRTI at +0x70 and points to 0x100, whose first 8 bytes are the mip0 offset (0x200).
static void make_bntx(uint32_t fmt, uint32_t w, uint32_t h, uint32_t bh_log2, uint32_t img_sz, size_t n) {
    if (!n) n = 0x400 + img_sz;
    free(g_file);
    g_file = (uint8_t *)malloc(n);
    g_file_n = n;
    memset(g_file, 0, n);
    memcpy(g_file, "BNTX", 4);
    put64(g_file + 0x28, 0x40);          // brti_tbl -> table
    put64(g_file + 0x40, 0x80);          // table -> BRTI
    memcpy(g_file + 0x80, "BRTI", 4);
    put32(g_file + 0x80 + 0x1c, fmt);
    put32(g_file + 0x80 + 0x24, w);
    put32(g_file + 0x80 + 0x28, h);
    put32(g_file + 0x80 + 0x34, bh_log2);
    put32(g_file + 0x80 + 0x50, img_sz);
    put64(g_file + 0x80 + 0x70, 0x100);  // mip_tbl -> mip0 table
    put64(g_file + 0x100, 0x200);        // mip0 pixels
}

static uint32_t span_of(uint32_t fmt, uint32_t w, uint32_t h, uint32_t bh_log2) {
    uint32_t bx = fmt == 0x2d06 ? (w + 3) / 4 : w;
    uint32_t row_bytes = fmt == 0x2d06 ? bx * 16 : w * 4;
    uint32_t rows = fmt == 0x2d06 ? (h + 3) / 4 : h;
    uint64_t gobs_x = (row_bytes + 63) / 64, gob_rows = (uint64_t)8 << bh_log2;
    uint64_t blocks_y = (rows + gob_rows - 1) / gob_rows;
    return (uint32_t)(gobs_x * blocks_y * (512ull << bh_log2));
}

static void case_ok(uint32_t fmt, uint32_t w, uint32_t h, uint32_t bh_log2) {
    uint32_t img_sz = span_of(fmt, w, h, bh_log2);
    make_bntx(fmt, w, h, bh_log2, img_sz, 0x200 + img_sz);
    g_bl_calls = 0;
    uint32_t ow = 0, oh = 0;
    uint8_t *rgba = decode_bntx_zs("icon.bntx.zs", &ow, &oh);
    assert(rgba && ow == w && oh == h && g_bl_calls == 1);
    assert(rgba[0] == 0x5a);
    free(rgba);
}

static void case_rejected(uint32_t fmt, uint32_t w, uint32_t h, uint32_t bh_log2, uint32_t img_sz, size_t n) {
    make_bntx(fmt, w, h, bh_log2, img_sz, n);
    int before = g_bl_calls;
    uint32_t ow = 0, oh = 0;
    uint8_t *rgba = decode_bntx_zs("icon.bntx.zs", &ow, &oh);
    assert(!rgba && g_bl_calls == before);   // rejected before the copy reads anything
    free(rgba);
}

int main(void) {
    // ASTC 4x4 and RGBA8 with img_sz equal to the real GOB span: decoded.
    case_ok(0x2d06, 64, 64, 2);
    case_ok(0x0b06, 8, 8, 2);
    // Malformed: img_sz tiny, geometry huge. The old check only verified img_sz against the
    // file, so tex_bl_copy read a 1 MiB span out of a 16 KiB buffer.
    case_rejected(0x2d06, 1024, 1024, 5, 64, 0x400 + 64);
    case_rejected(0x0b06, 1024, 1024, 5, 16, 0x400 + 16);
    // Trailing bytes outside the declared image cannot satisfy a short image.
    case_rejected(0x2d06, 64, 64, 2, 64, 0x200 + 4096);
    case_rejected(0x0b06, 64, 64, 2, 16, 0x200 + 16384);
    // Boundary: the file ends one byte short of the span; img_sz alone would pass.
    {
        uint32_t img_sz = span_of(0x2d06, 16, 16, 2) - 1;
        case_rejected(0x2d06, 16, 16, 2, img_sz, 0x200 + img_sz);
    }
    puts("ach icon bounds passed");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cc", default=shutil.which("clang") or r"C:\msys64\ucrt64\bin\clang.exe")
    args = parser.parse_args()
    source = (ROOT / "runtime/ui/ach_icon.cpp").read_text(encoding="utf-8")

    def extract(start, end="\n}\n"):
        i = source.index(start)
        return source[i:source.index(end, i) + len(end)]

    production = (
        extract("static uint32_t rd32(")
        + "\n" + extract("static uint64_t rd64(", "}\n")
        + "\n" + extract("static bool fits(", "}\n")
        + "\n" + extract("static size_t bl_span(")
        + "\n" + extract("static uint8_t *decode_bntx_zs(")
    )
    harness = HARNESS.replace("PRODUCTION", production)
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="ach-icon-", dir=ROOT / "build") as directory:
        path, exe = Path(directory) / "check.c", Path(directory) / "check.exe"
        path.write_text(harness)
        subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O1", str(path), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
