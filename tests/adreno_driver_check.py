"""Check warn_adreno_driver's too-old decision in runtime/vk_device.c.

The threshold is the Vulkan driverVersion 0.840.0 (Windows driver 31.0.121.0). The decision must depend only on the
major and minor fields, not on the variant bits of driverVersion, which are driver-specific: the old raw threshold
0x80348000 treated every encoding with a smaller variant as too old, including 0.840.0 itself.

    python tests/adreno_driver_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent

HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

// Same encoding as vulkan_core.h: variant in bits 29-31, major in 22-28, minor in 12-21, patch in 0-11.
#define VK_MAKE_API_VERSION(variant, major, minor, patch) \
    ((((uint32_t)(variant)) << 29U) | (((uint32_t)(major)) << 22U) | (((uint32_t)(minor)) << 12U) | ((uint32_t)(patch)))
#define VK_API_VERSION_MAJOR(version) (((uint32_t)(version) >> 22U) & 0x7FU)
#define VK_API_VERSION_MINOR(version) (((uint32_t)(version) >> 12U) & 0x3FFU)

PRODUCTION

static void check_variant(uint32_t variant) {
    // Windows driver -> Vulkan driverVersion, from the comment in warn_adreno_driver.
    assert(adreno_driver_too_old(VK_MAKE_API_VERSION(variant, 0, 827, 0)));   // 112.0
    assert(adreno_driver_too_old(VK_MAKE_API_VERSION(variant, 0, 834, 0)));   // 117.0
    assert(adreno_driver_too_old(VK_MAKE_API_VERSION(variant, 0, 839, 999)));
    assert(!adreno_driver_too_old(VK_MAKE_API_VERSION(variant, 0, 840, 0)));  // 121.0, the first good one
    assert(!adreno_driver_too_old(VK_MAKE_API_VERSION(variant, 0, 840, 1)));
    assert(!adreno_driver_too_old(VK_MAKE_API_VERSION(variant, 0, 843, 0)));  // 128.0
    assert(!adreno_driver_too_old(VK_MAKE_API_VERSION(variant, 0, 893, 0)));  // 178.0
    assert(!adreno_driver_too_old(VK_MAKE_API_VERSION(variant, 1, 0, 0)));
}

int main(void) {
    for (uint32_t variant = 0; variant < 8; variant++) check_variant(variant);
    puts("Adreno driver too-old check passed");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cc", default=shutil.which("clang") or r"C:\msys64\ucrt64\bin\clang.exe")
    args = parser.parse_args()
    source = (ROOT / "runtime/vk_device.c").read_text(encoding="utf-8")
    i = source.index("static int adreno_driver_too_old(")
    production = source[i:source.index("\n}\n", i) + 3]
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="adreno-driver-", dir=ROOT / "build") as directory:
        path, exe = Path(directory) / "check.c", Path(directory) / "check.exe"
        path.write_text(HARNESS.replace("PRODUCTION", production))
        subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", str(path), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
