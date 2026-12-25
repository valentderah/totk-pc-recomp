"""Test the Vulkan device-loss reporter with a mock driver. Requires Vulkan headers, no GPU or loader."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r"""
#include <vulkan/vulkan_core.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

static int scenario, calls, allocations, live, locked;
static void *allocate(size_t count, size_t size) {
    if (++allocations == scenario) return NULL;
    void *p = calloc(count, size);
    assert(p);
    live++;
    return p;
}
static void release(void *p) { if (p) live--; free(p); }
#define calloc allocate
#define free release
typedef int PlatMutex;
#define PLAT_MUTEX_INIT 0
#define plat_mutex_lock(p) (++locked)
#define plat_mutex_unlock(p) (--locked)
#define vk_crumbs_report()
#define vk_pass_marks_report()
#define vk_sync_stall_log()
#define vk_present_fault_log()
#define vk_mem_fault_log()
#define vk_exec_pool_journal_log()
#define ab_report(a, b)
#define rt_log(...) do { printf(__VA_ARGS__); puts(""); } while (0)
typedef struct { VkDevice device; int has_device_fault; } VkCtx;
static VkCtx ctx = {VK_NULL_HANDLE, 1};
#define vk_ctx() (&ctx)
#define vkGetDeviceProcAddr(device, name) query
static VKAPI_ATTR VkResult VKAPI_CALL query(VkDevice device, VkDeviceFaultCountsEXT *n, VkDeviceFaultInfoEXT *info) {
    calls++;
    if (!info) {
        n->addressInfoCount = n->vendorInfoCount = scenario == 4 ? 0 : 1;
        return scenario == 3 ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS;
    }
    if (scenario == 6) return VK_ERROR_OUT_OF_HOST_MEMORY;
    if (n->addressInfoCount) info->pAddressInfos[0].reportedAddress = 0x1234;
    if (n->vendorInfoCount) strcpy(info->pVendorInfos[0].description, "driver detail");
    return scenario == 5 ? VK_INCOMPLETE : VK_SUCCESS;
}
"""
MAIN = r"""
int main(int argc, char **argv) {
    scenario = atoi(argv[1]);
    vk_device_fault_report(VK_ERROR_DEVICE_LOST);
    vk_device_fault_report(VK_ERROR_DEVICE_LOST);
    assert(!locked && !live);
    assert(calls == ((scenario >= 1 && scenario <= 3) ? 1 : 2));
    if (scenario == 3) assert(!allocations);
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    source = (ROOT / 'runtime/vk_device.c').read_text(encoding='utf-8')
    start = source.index('static const char *fault_address_type(')
    end = source.index('\n}', source.index('void vk_device_fault_report(')) + 2
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / 'report.c'
        path.write_text(HARNESS + source[start:end] + MAIN, encoding='utf-8')
        exe = path.with_suffix('.exe')
        subprocess.run([args.cc, '-std=c11', str(path), '-o', str(exe)], check=True)
        for case, expected in enumerate(('driver detail', 'cannot allocate', 'cannot allocate',
                                         'counts failed', '0 address infos', 'driver detail', 'failed (')):
            log = subprocess.check_output([str(exe), str(case)], text=True)
            if expected not in log or (('0x1234' in log) != (case in (0, 5))):
                raise AssertionError((case, log))


if __name__ == '__main__':
    main()
