"""Exercise swapchain setup and partial teardown with fake Vulkan handles, without a GPU."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#define MAX_IMAGES 4
#define VK_SUCCESS 0
#define VK_NULL_HANDLE 0
#define VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO 1
#define VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO 2
#define VK_IMAGE_VIEW_TYPE_2D 3
#define VK_IMAGE_ASPECT_COLOR_BIT 1
#define rt_log(...) ((void)0)
typedef int VkResult, VkFormat, VkSemaphore, VkSwapchainKHR, VkImage, VkImageView;
typedef struct { int device; } VkCtx;
typedef struct { int sType; } VkSemaphoreCreateInfo;
typedef struct { int sType, image, viewType, format, subresourceRange[5]; } VkImageViewCreateInfo;
static VkSwapchainKHR g_sc;
static VkImage g_sc_img[MAX_IMAGES];
static VkImageView g_sc_view[MAX_IMAGES];
static VkSemaphore g_render_done[MAX_IMAGES];
static uint32_t g_sc_n, g_sc_min;
static int g_reflex_mode, g_present_imm;
static const char *g_present_got;
static int result, length, fail_at, calls, sems, views, destroyed;

static int vkGetSwapchainImagesKHR(int device, int sc, uint32_t *n, int *img) {
    assert(sc && *n == MAX_IMAGES);
    *n = length;
    for (int i = 0; i < length; i++) img[i] = i + 1;
    return result;
}
static int vkCreateSemaphore(int device, const void *info, void *alloc, int *out) {
    if (++calls == fail_at) { *out = -1; return -1; }
    *out = ++sems;
    return 0;
}
static int vkCreateImageView(int device, const VkImageViewCreateInfo *info, void *alloc, int *out) {
    assert(info->image == calls && info->format == 42);
    *out = ++views;
    return 0;
}
static void vkDestroySemaphore(int device, int sem, void *alloc) {
    assert(sem > 0 && sem <= calls);
    --sems;
}
static void vkDestroyImageView(int device, int view, void *alloc) { assert(view > 0); --views; }
static void vkDestroySwapchainKHR(int device, int sc, void *alloc) { assert(sc); destroyed++; }

PRODUCTION

static void check(int status, int count, int fail, int prefix) {
    VkCtx ctx = {1};
    result = status; length = count; fail_at = fail; calls = destroyed = 0;
    g_sc = 1;
    int ok = setup_swapchain_images(&ctx, 42);
    assert(ok == (!status && count && !fail));
    assert(g_sc_n == (uint32_t)prefix && sems == prefix && views == prefix);
    assert(calls == prefix + !!fail);
    destroy_swapchain_locked(&ctx);
    assert(!g_sc && !g_sc_n && !g_sc_min && !sems && !views && destroyed == 1);
}
int main(void) {
    check(5, MAX_IMAGES, 0, 0);  // VK_INCOMPLETE
    check(-1, 3, 0, 0);
    check(0, 0, 0, 0);
    for (int i = 1; i <= MAX_IMAGES; i++) {
        check(0, MAX_IMAGES, i, i - 1);
        check(0, MAX_IMAGES, 0, MAX_IMAGES);
    }
    puts("swapchain image enumeration, partial cleanup and retry passed");
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang")
    args = parser.parse_args()
    source = (ROOT / "runtime/gfx_present.c").read_text(encoding="utf-8")
    start = source.index("static void destroy_swapchain_locked(")
    end = source.index("static int build_swapchain(", start)
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "check.c"
        exe = path.with_suffix(".exe")
        path.write_text(HARNESS.replace("PRODUCTION", source[start:end]), encoding="utf-8")
        subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Werror", str(path), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
