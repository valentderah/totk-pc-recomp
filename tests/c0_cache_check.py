"""Check graphics c0 reuse against a fresh driver constant bank for every request.

    python tests/c0_cache_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

TEST = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VK_C0_BYTES 0x800u
#define MX_EQ(a,b,n) (!memcmp(a,b,n))
#define MX_CPY(a,b,n) memcpy(a,b,n)
#define rt_fatal(...) abort()

enum { NVN_STAGE_VS = 0, NVN_STAGE_FS = 4, NVN_STAGE_CS = 5 };
typedef struct { int32_t stage, index; uint64_t addr, size; } p_bind_buf;
typedef struct { uint64_t buffer, offset, range; } VkDescriptorBufferInfo;
typedef struct { uint64_t serial; } CbRes;
typedef struct { CbRes *cur; uint32_t c0_dim[3], c0_binst; } VkExecDraw;
typedef struct { VkExecDraw *draw; p_bind_buf ssbo[6][16], ubo[6][18]; } VkExec;
static struct { int cur; } UL;
static struct { uint64_t hits, misses; } CC0;
static uint8_t arena[1024 * VK_C0_BYTES];
static uint64_t used;

static uint8_t *scratch(VkExec *ex, uint64_t size, uint64_t *buf, uint64_t *off) {
    assert(size == VK_C0_BYTES && used + size <= sizeof arena);
    *buf = ex->draw->cur->serial;
    *off = used;
    used += size;
    return arena + *off;
}

FUNCTIONS

static CbRes cb = {.serial = 1};
static VkExecDraw draw = {.cur = &cb};
static VkExec ex = {.draw = &draw};

static uint64_t request(int st, uint32_t instance) {
    draw.c0_binst = instance;
    VkDescriptorBufferInfo b = c0_graphics(&ex, st, st == NVN_STAGE_VS ? 0 : 1);
    uint8_t want[VK_C0_BYTES];
    vk_c0_fill(want, st, ex.ssbo[st], ex.ubo[st], draw.c0_dim, instance);
    assert(b.buffer == cb.serial && b.range == sizeof want && b.offset + b.range <= used);
    assert(!memcmp(want, arena + b.offset, sizeof want));
    return b.offset;
}

int main(void) {
    for (int pass = 0; pass < 2; pass++) {
        UL.cur = pass ? 3 : 1;
        uint64_t a = request(NVN_STAGE_VS, 0);
        uint64_t b = request(NVN_STAGE_VS, 1);
        assert(a != b && request(NVN_STAGE_VS, 0) == a);
        assert(request(NVN_STAGE_VS, 1) == b);
        assert(request(NVN_STAGE_FS, 1) != b);
        for (int i = 0; i < 16; i++) {
            ex.ssbo[0][i].addr += 0x123400005678ULL + i;
            assert(request(NVN_STAGE_VS, 1) != b);
            b = request(NVN_STAGE_VS, 1);
            ex.ssbo[0][i].size += 48 + i;
            assert(request(NVN_STAGE_VS, 1) != b);
            b = request(NVN_STAGE_VS, 1);
            ex.ssbo[4][i] = ex.ssbo[0][i];
            request(NVN_STAGE_FS, 1);
            assert(request(NVN_STAGE_VS, 1) == b);
        }
        // Collision and eviction must leave the bytes used by an earlier draw alone.
        uint8_t old[VK_C0_BYTES];
        memcpy(old, arena + b, sizeof old);
        for (int i = 0; i < 32; i++) request(NVN_STAGE_VS, 1u + 128u * (i + 1));
        assert(!memcmp(old, arena + b, sizeof old));
        request(NVN_STAGE_FS, UINT32_MAX);
        request(NVN_STAGE_VS, UINT32_MAX);
        cb.serial++;
        memset(arena, 0xdd, sizeof arena);
        used = 0;
        request(NVN_STAGE_VS, UINT32_MAX);
        request(NVN_STAGE_FS, UINT32_MAX);
    }
    assert(CC0.hits && CC0.misses);
    puts("graphics constant banks passed");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=shutil.which("clang") or "cc")
    args = parser.parse_args()
    text = (ROOT / "runtime/vk_exec_draw.c").read_text(encoding="utf-8")
    functions = []
    for name in ("static void c0_table(", "void vk_c0_fill(", "static VkDescriptorBufferInfo c0_graphics("):
        start = text.index(name)
        functions.append(text[start:text.index("\n}", start) + 2])
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="c0-", dir=ROOT / "build") as directory:
        source = Path(directory) / "check.c"
        exe = Path(directory) / "check.exe"
        source.write_text(TEST.replace("FUNCTIONS", "\n".join(functions)), encoding="utf-8")
        subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Werror", str(source), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
