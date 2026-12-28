"""Check vk_mem_sparse_flush groups pending binds by buffer.

mirror_touch appends to sp_binds in touch order, so one buffer's pages can be
interleaved with another buffer's. Check that each buffer gets a single
entry even when its pages arrive out of order.

    python tests/sparse_bind_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent

HARNESS = r'''
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uintptr_t VkBuffer;
typedef uintptr_t VkDeviceMemory;
typedef uintptr_t VkDevice;
typedef uintptr_t VkQueue;
typedef uintptr_t VkSemaphore;
typedef uint64_t VkDeviceSize;
typedef int VkResult;
#define VK_NULL_HANDLE 0
#define VK_SUCCESS 0
#define VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO 1000
#define VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO 1001
#define VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO 1002
#define VK_STRUCTURE_TYPE_BIND_SPARSE_INFO 1003
#define VK_SEMAPHORE_TYPE_TIMELINE 1

typedef struct { int sType; int semaphoreType; uint64_t initialValue; } VkSemaphoreTypeCreateInfo;
typedef struct { int sType; const void *pNext; } VkSemaphoreCreateInfo;
typedef struct { VkDeviceSize resourceOffset; VkDeviceSize size; VkDeviceMemory memory;
                 VkDeviceSize memoryOffset; } VkSparseMemoryBind;
typedef struct { VkBuffer buffer; uint32_t bindCount; const VkSparseMemoryBind *pBinds; }
    VkSparseBufferMemoryBindInfo;
typedef struct { int sType; uint32_t signalSemaphoreValueCount; const uint64_t *pSignalSemaphoreValues; }
    VkTimelineSemaphoreSubmitInfo;
typedef struct { int sType; const void *pNext; uint32_t bufferBindCount;
                 const VkSparseBufferMemoryBindInfo *pBufferBinds; uint32_t signalSemaphoreCount;
                 const VkSemaphore *pSignalSemaphores; } VkBindSparseInfo;

typedef struct { VkDevice device; VkQueue gfx_queue; } VkCtx;
static VkCtx ctx_stub = {0xde, 0x7e};
static VkCtx *vk_ctx(void) { return &ctx_stub; }

typedef struct { int unused; } PlatMutex;
#define PLAT_MUTEX_INIT {0}
static PlatMutex sparse_lock = PLAT_MUTEX_INIT;
static void plat_mutex_lock(PlatMutex *p) { (void)p; }
static void plat_mutex_unlock(PlatMutex *p) { (void)p; }

static VkResult vkCreateSemaphore(VkDevice device, const VkSemaphoreCreateInfo *pCreateInfo,
                                  const void *pAllocator, VkSemaphore *pSemaphore) {
    (void)device; (void)pCreateInfo; (void)pAllocator;
    *pSemaphore = 0x5e;
    return VK_SUCCESS;
}
static void vk_queue_lock(void) {}
static void vk_queue_unlock(void) {}
static void vk_device_fault_report(VkResult r) { (void)r; }
static void rt_fatal(const char *fmt, ...) { (void)fmt; abort(); }

SPARSE_BIND

static SparseBind *sp_binds;
static int sp_nbinds, sp_cbinds;
static int sp_pending;
static VkSemaphore sp_sem;
static uint64_t sp_val;
static int vk_mem_sparse_pending(void) { return __atomic_load_n(&sp_pending, __ATOMIC_ACQUIRE); }

static int cap_calls, cap_nbi, cap_nbinds;
static VkBuffer cap_buf[16];
static uint32_t cap_count[16];
static VkSparseMemoryBind cap_binds[32];
static VkSemaphore cap_sem;
static uint64_t cap_sig;

static VkResult vkQueueBindSparse(VkQueue queue, uint32_t bindInfoCount,
                                  const VkBindSparseInfo *pBindInfo, const void *pFence) {
    (void)queue; (void)pFence;
    assert(bindInfoCount == 1);
    assert(pBindInfo->signalSemaphoreCount == 1);
    cap_calls++;
    cap_nbi = (int)pBindInfo->bufferBindCount;
    cap_nbinds = 0;
    for (int i = 0; i < cap_nbi; i++) {
        cap_buf[i] = pBindInfo->pBufferBinds[i].buffer;
        cap_count[i] = pBindInfo->pBufferBinds[i].bindCount;
        for (uint32_t j = 0; j < pBindInfo->pBufferBinds[i].bindCount; j++)
            cap_binds[cap_nbinds++] = pBindInfo->pBufferBinds[i].pBinds[j];
    }
    cap_sem = pBindInfo->pSignalSemaphores[0];
    cap_sig = ((const VkTimelineSemaphoreSubmitInfo *)pBindInfo->pNext)->pSignalSemaphoreValues[0];
    return VK_SUCCESS;
}

PRODUCTION

static SparseBind pool[32];
static void reset(void) {
    sp_binds = pool; sp_nbinds = 0; sp_cbinds = 32;
    sp_pending = 0; sp_sem = VK_NULL_HANDLE; sp_val = 0;
    cap_calls = cap_nbi = cap_nbinds = 0; cap_sem = 0; cap_sig = 0;
}
static void push(VkBuffer buf, uint64_t off, VkDeviceMemory mem, uint64_t mem_off) {
    assert(sp_nbinds < sp_cbinds);
    sp_binds[sp_nbinds++] = (SparseBind){buf, off, 0x10000ull, mem, mem_off};
    __atomic_store_n(&sp_pending, 1, __ATOMIC_RELEASE);
}
static void check_grouped(void) {
    for (int i = 0; i < cap_nbi; i++) {
        assert(cap_count[i] > 0);
        for (int j = i + 1; j < cap_nbi; j++) assert(cap_buf[i] != cap_buf[j]);
    }
    int k = 0;
    for (int i = 0; i < cap_nbi; i++)
        for (uint32_t j = 0; j < cap_count[i]; j++, k++) {
            assert(cap_binds[k].size == 0x10000ull);
            int found = 0;
            for (int m = 0; m < cap_nbinds; m++) {
                if (pool[m].buf != cap_buf[i] || pool[m].off != cap_binds[k].resourceOffset) continue;
                assert(pool[m].mem == cap_binds[k].memory);
                assert(pool[m].mem_off == cap_binds[k].memoryOffset);
                found++;
            }
            assert(found == 1);
            if (j) assert(cap_binds[k].resourceOffset > cap_binds[k - 1].resourceOffset);
        }
    assert(k == cap_nbinds);
}
static uint32_t count_for(VkBuffer buf) {
    for (int i = 0; i < cap_nbi; i++) if (cap_buf[i] == buf) return cap_count[i];
    return 0;
}

int main(void) {
    VkSemaphore out_sem;
    uint64_t out_val;
    // Interleaved touches: A, B, A, B, A, C.
    reset();
    push(11, 0x30000, 104, 0x50000);
    push(22, 0x00000, 102, 0x00000);
    push(11, 0x10000, 101, 0x10000);
    push(22, 0x10000, 102, 0x10000);
    push(11, 0x20000, 101, 0x20000);
    push(33, 0x00000, 103, 0x00000);
    assert(vk_mem_sparse_flush(&out_sem, &out_val) == 1);
    assert(cap_calls == 1 && cap_nbi == 3 && cap_nbinds == 6);
    assert(count_for(11) == 3 && count_for(22) == 2 && count_for(33) == 1);
    check_grouped();
    assert(out_sem == cap_sem && out_val == cap_sig && out_val == 1);
    assert(sp_nbinds == 0 && !vk_mem_sparse_pending());
    assert(vk_mem_sparse_flush(&out_sem, &out_val) == 0 && cap_calls == 1);
    // Consecutive touches of one buffer still flush as one entry.
    reset();
    push(11, 0x00000, 101, 0x00000);
    push(11, 0x10000, 101, 0x10000);
    assert(vk_mem_sparse_flush(&out_sem, &out_val) == 1);
    assert(cap_nbi == 1 && count_for(11) == 2);
    check_grouped();
    // A second flush signals the next timeline value.
    push(22, 0x00000, 102, 0x00000);
    push(11, 0x20000, 101, 0x20000);
    push(22, 0x10000, 102, 0x10000);
    assert(vk_mem_sparse_flush(&out_sem, &out_val) == 1);
    assert(out_val == 2 && cap_nbi == 2 && count_for(22) == 2 && count_for(11) == 1);
    check_grouped();
    puts("Sparse bind grouping passed");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cc", default=shutil.which("clang") or r"C:\msys64\ucrt64\bin\clang.exe")
    args = parser.parse_args()
    source = (ROOT / "runtime/vk_memory.c").read_text(encoding="utf-8")

    def extract_function(start):
        i = source.index(start)
        return source[i:source.index("\n}\n", i) + 3]

    i = source.index("typedef struct { VkBuffer buf;")
    sparse_bind = source[i:source.index("} SparseBind;", i) + len("} SparseBind;")]
    try:
        comparator = extract_function("static int sp_bind_cmp")
    except ValueError:
        comparator = ""
    production = comparator + "\n" + extract_function("int vk_mem_sparse_flush(")
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="sparse-bind-", dir=ROOT / "build") as directory:
        path, exe = Path(directory) / "check.c", Path(directory) / "check.exe"
        path.write_text(HARNESS.replace("SPARSE_BIND", sparse_bind).replace("PRODUCTION", production))
        subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Werror", str(path), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
