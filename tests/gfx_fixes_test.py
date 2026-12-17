"""Unit tests for spirv_nan_minmax."""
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


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cc", default=shutil.which("clang") or r"C:\msys64\ucrt64\bin\clang.exe")
    args = ap.parse_args()

    pipe_src = (ROOT / "runtime/vk_pipeline.c").read_text(encoding="utf-8")
    nan_i = pipe_src.index("static uint64_t nan_minmax_mods")
    nan_end = pipe_src.index("static VkShaderModule make_module", nan_i)
    nan_fn = pipe_src[nan_i:nan_end]

    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="gfx-fixes-test-", dir=ROOT / "build") as tmp:
        d = Path(tmp)
        src, exe = d / "nan_minmax.c", d / "nan_minmax.exe"
        src.write_text(NAN_MINMAX_HARNESS.replace("NAN_FN", nan_fn), encoding="utf-8")
        subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
