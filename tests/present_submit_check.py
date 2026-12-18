"""Check the presentation submit retry policy with a fake queue and fence."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r"""
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
enum { VK_SUCCESS, VK_ERROR_OUT_OF_HOST_MEMORY, VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_ERROR_DEVICE_LOST };
typedef int VkResult, VkFence;
enum { VK_STRUCTURE_TYPE_SUBMIT_INFO_2 = 7 };
typedef struct { int sType, waitSemaphoreInfoCount, pWaitSemaphoreInfos, commandBufferInfoCount; } VkSubmitInfo2;
typedef struct { int device, gfx_queue; } VkCtx;
static VkSubmitInfo2 work = {7, 1, 42, 1};
static int drain, drains;
static jmp_buf stop;
static int reset, first, second, locked, submits, resets, reported, recovered;

static int vkResetFences(int dev, int n, const int *f) {
    assert(dev == 1 && n == 1 && *f == 3);
    resets++;
    return reset;
}
static void vk_queue_lock(void) { assert(!locked); locked = 1; }
static void vk_queue_unlock(void) { assert(locked); locked = 0; }
static int vkQueueSubmit2(int queue, int count, const VkSubmitInfo2 *si, int fence) {
    assert(locked && queue == 2 && count == 1 && fence == 3);
    if (si != &work) {
        assert(si->sType == 7 && si->waitSemaphoreInfoCount == 1 && si->pWaitSemaphoreInfos == 42);
        assert(!si->commandBufferInfoCount);
        drains++;
        return drain;
    }
    assert(resets == 1 && submits < 2);
    return submits++ ? second : first;
}
static void vk_device_fault_report(int result) { assert(!locked); reported = result; }
static void rt_fatal(const char *fmt, int result) { assert(result == reported && !locked); longjmp(stop, 1); }
static void rt_log(const char *fmt, int result) { assert(!locked); if (!drains) { assert(result == first); recovered++; } }

PRODUCTION

static void check(int fence, int a, int b, int calls, int error) {
    VkCtx c = {1, 2};
    reset = fence; first = a; second = b;
    drains = submits = resets = reported = recovered = 0;
    if (!setjmp(stop)) {
        assert(submit_present(&c, &work, 3) == error);
        assert(!fence && !drain);
    } else assert(fence || drain);
    assert(drains == (error && !fence));
    assert(reported == error && !locked && submits == calls && resets == 1);
    assert(recovered == (calls == 2 && !error));
}
int main(void) {
    check(0, 0, 0, 1, 0);
    check(0, VK_ERROR_OUT_OF_HOST_MEMORY, 0, 2, 0);
    check(0, VK_ERROR_OUT_OF_DEVICE_MEMORY, 0, 2, 0);
    check(0, VK_ERROR_DEVICE_LOST, 0, 1, VK_ERROR_DEVICE_LOST);
    check(0, VK_ERROR_OUT_OF_HOST_MEMORY, VK_ERROR_DEVICE_LOST, 2, VK_ERROR_DEVICE_LOST);
    check(0, VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_ERROR_OUT_OF_DEVICE_MEMORY, 2, VK_ERROR_OUT_OF_DEVICE_MEMORY);
    check(VK_ERROR_DEVICE_LOST, 0, 0, 0, VK_ERROR_DEVICE_LOST);
    drain = VK_ERROR_DEVICE_LOST;
    check(0, VK_ERROR_OUT_OF_HOST_MEMORY, VK_ERROR_OUT_OF_HOST_MEMORY, 2, VK_ERROR_DEVICE_LOST);
    puts("present submit: reset, retry, queue ownership and terminal errors passed");
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang")
    args = parser.parse_args()
    source = (ROOT / "runtime/gfx_present.c").read_text(encoding="utf-8")
    start = source.index("static VkResult submit_present(")
    end = source.index("\n}", start) + 2
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "check.c"
        exe = path.with_suffix(".exe")
        path.write_text(HARNESS.replace("PRODUCTION", source[start:end]), encoding="utf-8")
        subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Werror", str(path), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
