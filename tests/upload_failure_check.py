"""Inject failures in the upload batch lifecycle without a Vulkan device."""
import argparse
from pathlib import Path
import subprocess
import tempfile

STUBS = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
typedef int VkCommandBuffer, VkResult;
typedef struct { int device, gfx_family, gfx_queue, vma; } VkCtx;
typedef struct { int sType, flags, queueFamilyIndex, commandPool, level, commandBufferCount;
                 int *pCommandBuffers; } Info;
typedef Info VkCommandPoolCreateInfo, VkCommandBufferAllocateInfo, VkFenceCreateInfo,
             VkCommandBufferBeginInfo, VkSubmitInfo;
typedef struct { int alloc; } Stage;
typedef struct { int cb, fence, cap, nstg; Stage *stg; uint64_t seq; } Batch;
static Batch open_b, spare[1], inflight[1], upload_ring[1];
static VkCtx ctx;
static int nspare, ninflight, cap_inflight=1, open_active, cmd_pool=1, reaper_on, upload_ring_n;
static uint64_t next_seq, done_seq;
static int fail, submits, faults, begins, marks;
static jmp_buf trap;
enum { VK_SUCCESS, VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
       VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, VK_COMMAND_BUFFER_LEVEL_PRIMARY,
       VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
       VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, VK_STRUCTURE_TYPE_SUBMIT_INFO, UPLOAD_RING=1 };
#define plat_once(...) ((void)0)
#define plat_rmutex_trylock(...) 1
#define plat_rmutex_lock(...) ((void)0)
#define plat_rmutex_unlock(...) ((void)0)
#define plat_now_ns() 0
#define vk_wait_note(...) ((void)0)
#define vk_ctx() (&ctx)
#define rt_fatal(...) longjmp(trap,1)
#define vkCreateCommandPool(...) 0
#define retire(...) ((void)0)
#define vkResetCommandBuffer(...) (fail==1?-1:0)
#define vkResetFences(...) (fail==2?-1:0)
#define vkAllocateCommandBuffers(...) 0
#define vkCreateFence(...) 0
#define vkBeginCommandBuffer(...) (++begins,fail==3?-1:0)
#define vk_crumb(...) (++marks)
#define vk_texture_jobs_wait() ((void)0)
#define vmaFlushAllocation(...) (fail==4?-1:0)
#define vkEndCommandBuffer(...) (fail==5?-1:0)
#define vk_queue_lock() ((void)0)
#define vk_queue_unlock() ((void)0)
#define vkQueueSubmit(...) (++submits,fail==6?-4:0)
#define vk_device_fault_report(r) do { assert((r)==(fail==6?-4:-1)); faults++; } while(0)
#define grow(...) abort()
#define PERF_FENCE 0
#define perf_begin() 0ull
#define perf_end(...) ((void)0)
#define vkWaitForFences(...) 0
#define collect_locked(...) ((void)0)
"""

CHECK = r"""
int main(void) {
    volatile int errors = 0;
    for (fail=0; fail<=6; fail++) {
        nspare=1;
        spare[0]=(Batch){.cb=7,.fence=8};
        submits=faults=begins=marks=upload_ring_n=ninflight=open_active=0;
        next_seq=0;
        if (!setjmp(trap)) {
            assert(vk_upload_begin()==7);
            assert(vk_upload_begin()==7 && begins==1);
            open_b.nstg=1;
            vk_upload_flush(0);
            if (fail) { printf("failure %d ignored, submits %d\n",fail,submits); errors++; }
            else assert(submits==1 && ninflight==1 && upload_ring_n==1 && !open_active);
        } else {
            assert(fail && faults==1 && !ninflight && !upload_ring_n);
            assert(submits==(fail==6));
            if (fail<=3) assert(!marks && !open_active && !next_seq);
            if (fail<=2) assert(!begins);
        }
    }
    return errors;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    src = (Path(__file__).resolve().parents[1] / 'runtime/vk_memory.c').read_text()
    start = src.find('static void upload_check(')
    if start < 0:
        start = src.index('VkCommandBuffer vk_upload_begin(void)')
    begin = src[start:src.index('void vk_upload_end(void)')]
    flush = src[src.index('uint64_t vk_upload_flush(int wait)'):src.index('static void defer(int kind')]
    with tempfile.TemporaryDirectory() as tmp:
        c = Path(tmp) / 'upload.c'
        exe = Path(tmp) / 'upload.exe'
        c.write_text(STUBS + begin + flush + CHECK)
        subprocess.run([args.cc, '-O2', str(c), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print('upload batch reuse and six failure paths passed')


if __name__ == '__main__':
    main()
