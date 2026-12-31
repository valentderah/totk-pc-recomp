"""Exercise HDR10 metadata sends with a fake Vulkan callback, without a GPU or SDK."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VK_STRUCTURE_TYPE_HDR_METADATA_EXT 1
typedef int VkDevice, VkSwapchainKHR;
typedef struct { float x, y; } VkXYColorEXT;
typedef struct {
    int sType;
    VkXYColorEXT displayPrimaryRed, displayPrimaryGreen, displayPrimaryBlue, whitePoint;
    float maxLuminance, minLuminance, maxContentLightLevel, maxFrameAverageLightLevel;
} VkHdrMetadataEXT;
typedef void (*PFN_vkSetHdrMetadataEXT)(VkDevice, uint32_t, const VkSwapchainKHR *, const VkHdrMetadataEXT *);
typedef void (*PFN_vkVoidFunction)(void);
typedef struct { VkDevice device; int has_hdr_metadata; } VkCtx;
typedef struct { float peak, game, ui, hue; } Nits;

static VkCtx ctx = {7, 0};
static Nits lights = {1000, 200, 200, 0};
static unsigned version, sends;
static int menu_open;
static VkSwapchainKHR last_chain;
static VkHdrMetadataEXT last_metadata;

static VkCtx *vk_ctx(void) { return &ctx; }
static unsigned cfg_version(void) { return version; }
static Nits nits(void) { return lights; }
int menu_is_open(void) { return menu_open; }
size_t plat_getenv(const char *name, char *out, size_t cap) {
    const char *value = getenv(name);
    if (!value || strlen(value) >= cap) return 0;
    strcpy(out, value);
    return strlen(out);
}

static void set_metadata(VkDevice device, uint32_t count, const VkSwapchainKHR *chain, const VkHdrMetadataEXT *metadata) {
    assert(device == ctx.device && count == 1);
    sends++;
    last_chain = *chain;
    last_metadata = *metadata;
}

static PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice device, const char *name) {
    assert(ctx.has_hdr_metadata && device == ctx.device && strcmp(name, "vkSetHdrMetadataEXT") == 0);
    return (PFN_vkVoidFunction)set_metadata;
}

PRODUCTION

static void check(const char *step, VkSwapchainKHR chain, int new_chain, unsigned expected) {
    unsigned before = sends;
    vk_hdr_metadata(chain, new_chain);
    if (sends - before != expected) {
        fprintf(stderr, "%s: got %u metadata sends, expected %u\n", step, sends - before, expected);
        exit(1);
    }
    if (expected) {
        assert(last_chain == chain && last_metadata.sType == VK_STRUCTURE_TYPE_HDR_METADATA_EXT);
        assert(last_metadata.maxLuminance == lights.peak && last_metadata.maxContentLightLevel == lights.peak);
        assert(last_metadata.maxFrameAverageLightLevel == lights.game && last_metadata.minLuminance == 0);
    }
}

int main(int argc, char **argv) {
    assert(argc == 2);
    int defer = atoi(argv[1]);
    check("missing extension", 1, 1, 0);
    ctx.has_hdr_metadata = 1;
    check("first swapchain", 1, 1, 1);
    check("unchanged settings", 1, 0, 0);

    menu_open = 1;
    lights.peak = 1200;
    version++;
    check("open menu, peak edit", 1, 0, !defer);
    lights.game = 240;
    version++;
    check("open menu, scene white edit", 1, 0, !defer);
    menu_open = 0;
    check("menu closed, send the final values", 1, 0, defer);
    check("next frame", 1, 0, 0);

    menu_open = 1;
    lights.peak = 900;
    version++;
    check("open menu, temporary peak", 1, 0, !defer);
    lights.peak = 1200;
    version++;
    check("open menu, restored peak", 1, 0, !defer);
    menu_open = 0;
    check("menu closed, no net change", 1, 0, 0);
    lights.ui = 250;
    lights.hue = 0.25f;
    version++;
    check("HUD and hue settings only", 1, 0, !defer);
    lights.game = 270;
    version++;
    check("scene white changed outside the menu", 1, 0, 1);

    menu_open = 1;
    lights.peak = 1350;
    version++;
    check("open menu, pending peak", 1, 0, !defer);
    check("replacement swapchain while the menu is open", 2, 1, 1);
    menu_open = 0;
    check("replacement swapchain already has the final values", 2, 0, 0);
    check("replacement swapchain with unchanged settings", 3, 1, 1);
    lights.peak = 1400;
    version++;
    check("peak changed outside the menu", 3, 0, 1);
    puts("HDR metadata checks passed");
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang")
    args = parser.parse_args()
    source = (ROOT / "runtime/vk_hdr.c").read_text(encoding="utf-8")
    start = source.index("\nvoid vk_hdr_metadata(")
    end = source.index("\n// ---- 3. present passes", start)
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "check.c"
        exe = path.with_suffix(".exe")
        path.write_text(HARNESS.replace("PRODUCTION", source[start:end]), encoding="utf-8")
        subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Werror", str(path), "-o", str(exe)], check=True)
        env = os.environ.copy()
        env.pop("TOTK_HDR_DEFER_METADATA", None)
        for value, expected in ((None, 1), ("0", 0), ("1", 1), ("00", 1), ("invalid", 1)):
            if value is not None:
                env["TOTK_HDR_DEFER_METADATA"] = value
            print(f"TOTK_HDR_DEFER_METADATA={value or '(unset)'}", flush=True)
            subprocess.run([str(exe), str(expected)], env=env, check=True)


if __name__ == "__main__":
    main()
