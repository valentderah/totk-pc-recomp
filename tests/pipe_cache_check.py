"""Check the replay cache's tag collisions, replacement order and full state comparison."""
import argparse
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#if defined(__SSE4_2__) && defined(__x86_64__)
#include <nmmintrin.h>
#else
HASH
#endif

typedef struct { uint8_t b[BYTES]; } VkPipeState;
typedef unsigned VkPipeInfo, VkVtxIn;
#define MX_EQ(a, b, n) (!memcmp(a, b, n))
CACHE

static PipeGroup groups[PC_N / PC_WAYS];
static PipeCache slots[PC_N];
static VkPipeInfo identities[PC_N];
static unsigned hits;
static void put(unsigned key, const VkPipeState *s, unsigned id) {
    unsigned i = pc_slot(groups, key);
    assert(i < PC_N);
    PipeCache *pc = &slots[i];
    if (pc_match(pc, s)) {
        assert(*pc->info == id);
        hits++;
    } else {
        identities[i] = id;
        pc->s = *s;
        pc->info = identities + i;
    }
}

int main(void) {
    VkPipeState s = {0};
    assert(!pc_match(&slots[0], &s));
    unsigned stride = PC_N / PC_WAYS;
    for (unsigned i = 0; i < stride; i++) {
        for (unsigned k = 0; k < PC_WAYS; k++)
            assert(pc_slot(groups, i + stride * k) == i * PC_WAYS + k);
        for (unsigned k = 0; k < PC_WAYS; k++)
            assert(pc_slot(groups, i + stride * k) == i * PC_WAYS + k);
        assert(pc_slot(groups, i + stride * PC_WAYS) == i * PC_WAYS);
    }
    memset(groups, 0, sizeof groups);
    unsigned key = pc_hash(&s);
    put(key, &s, 0);
    for (unsigned i = 0; i < sizeof s; i++) {
        // Force the very same tag even when only one byte changed.
        s.b[i] = 1;
        put(key, &s, i + 1);
        put(key, &s, i + 1);
        s.b[i] = 0;
        put(key, &s, 0);
    }
    assert(hits == sizeof s);
    for (unsigned i = 1; i <= 100000; i++) {
        unsigned v = (i * 7897u) % (PC_N * 3);
        memcpy(s.b, &v, sizeof v);
        unsigned k = pc_hash(&s);
        put(k, &s, v);
        put(pc_hash(&s), &s, v);
    }
    assert(hits >= 100000 + sizeof s);
    printf("pipeline state cache passed at %u bytes, %u slots, %u ways\n", BYTES, PC_N, PC_WAYS);
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default=shutil.which("clang") or "cc")
    args = parser.parse_args()
    draw = (ROOT / "runtime/vk_exec_draw.c").read_text(encoding="utf-8")
    hmap = (ROOT / "runtime/nvn_hmap.h").read_text(encoding="utf-8")
    cache = draw[draw.index("static inline unsigned pc_hash("):draw.index("// TOTK_PIPE_WAYS:")]
    fallback = hmap[hmap.index("static inline uint64_t nvn_hm_hash("):hmap.index("static inline void nvn_hm_init(")]
    source = HARNESS.replace("HASH", fallback).replace("CACHE", cache)
    modes = [["-U__SSE4_2__"]]
    if platform.machine().lower() in ("amd64", "x86_64"):
        modes.append(["-march=native"])
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="pipe-", dir=ROOT / "build") as directory:
        c = Path(directory) / "test.c"
        c.write_text(source, encoding="utf-8")
        for flags in modes:
            for size in (352, 365):
                subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Werror", *flags, f"-DBYTES={size}",
                                str(c), "-o", str(c.with_suffix(".exe"))], check=True)
                subprocess.run([c.with_suffix(".exe")], check=True)


if __name__ == "__main__":
    main()
