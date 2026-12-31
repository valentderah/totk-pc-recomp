"""Exercise Intel's restart dependency and the cases that need the full barrier."""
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

enum { VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT = 1, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT = 2 };
typedef struct { int image; } Image;
typedef struct { int image, blocks, is3d; const Image *img; } VkExecTarget;
typedef struct {
    int in_pass, bmerge, pass_storage, pass_merged, nfbl, chunked, mark, oq_counting, oq_open, pending;
    int pass_ncolor, recorded, barrier_at;
    VkExecTarget color[8];
} VkExec;

static int restart_access, phase, hdr, vk_dump_armed, ended, barriers;
static uint64_t restart_count;
#define RT_KNOB_ON(mode) ((mode) == 2 ? phase : (mode))
static int vk_hdr_wanted(void) { return hdr; }
static int vk_exec_ub_pending(const VkExec *ex) { return ex->pending; }
static void vk_exec_pass_end(VkExec *ex) {
    ex->in_pass = 0;
    ex->recorded++;
    ended++;
}
static void barrier_to(VkExec *ex, const void *want, const void *aspects, int n, unsigned writes) {
    assert(!want && !aspects && !n);
    assert(writes == (VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT));
    vk_exec_pass_end(ex);
    ex->barrier_at = ++ex->recorded;
    barriers++;
}
PRODUCTION

static void verify(VkExec ex, int narrow) {
    uint64_t old = restart_count;
    ended = barriers = 0;
    vk_exec_feedback_end(&ex);
    assert(!ex.in_pass && ended == 1);
    assert(barriers == narrow && restart_count == old + narrow);
    assert((ex.recorded == ex.barrier_at) == narrow);
}

int main(void) {
    Image img = {7};
    VkExec clean = {.in_pass = 1, .bmerge = 1, .oq_open = -1, .pass_ncolor = 8};
    clean.color[7] = (VkExecTarget){.image = 7, .img = &img};
    verify(clean, 0);
    restart_access = 2;
    verify(clean, 0);
    phase = 1;
    verify(clean, 1);
    restart_access = 1;
    for (unsigned mask = 0; mask < 4096; mask++) {
        VkExec ex = clean;
        ex.chunked = mask & 1;
        vk_dump_armed = mask & 2;
        hdr = mask & 4;
        ex.bmerge = !(mask & 8);
        ex.pass_storage = mask & 16;
        ex.pass_merged = mask & 32;
        ex.nfbl = mask & 64;
        ex.mark = mask & 128;
        ex.oq_counting = mask & 256;
        ex.oq_open = mask & 512 ? 0 : -1;
        ex.pending = mask & 1024;
        ex.color[7].image += !!(mask & 2048);
        verify(ex, !mask);
    }
    hdr = vk_dump_armed = 0;
    clean.color[7].is3d = 1;
    verify(clean, 0);
    clean.color[7].is3d = 0;
    clean.color[7].blocks = 1;
    verify(clean, 0);
    clean.color[7].blocks = 0;
    clean.color[7].img = NULL;
    verify(clean, 0);
    clean.in_pass = 0;
    assert(!feedback_attachment_writes(&clean));
    puts("Feedback restart guards passed");
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=shutil.which("clang") or "cc")
    args = parser.parse_args()
    src = (ROOT / "runtime/vk_exec.c").read_text(encoding="utf-8")
    functions = []
    for name in ("static int pass_changes(", "static int feedback_attachment_writes(", "void vk_exec_feedback_end("):
        start = src.index(name)
        functions.append(src[start:src.index("\n}", start) + 2])
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="feedback-restart-", dir=ROOT / "build") as tmp:
        path = Path(tmp) / "check.c"
        path.write_text(HARNESS.replace("PRODUCTION", "\n".join(functions)), encoding="utf-8")
        output = path.with_suffix(".exe")
        subprocess.run([args.cc, "-std=c11", "-Wall", "-Werror", "-O2", str(path), "-o", str(output)], check=True)
        subprocess.run([output], check=True)


if __name__ == "__main__":
    main()
