// Vulkan memory of the graphics layer: NVN memory pools as Vulkan
// buffers, the virtual-pool page table, GPU address resolution, page write generations for re-uploads, and the
// upload batch (command buffer, staging buffers, deferred destruction) that vk_texture.c records into.
//
// Behaviour ported from MacNativeGames games/totk/third_party/d2r_gfx/gfx/nvn/totk_vpool.c (request checks, unmap
// semantics, 64 KiB pages) and nvn_dirty.c (generation stamps: a texture is stale when a covered page carries a
// generation newer than its upload), @ b75be8cf (MIT, Copyright (c) 2026 jhaizhou; origin d2r-mobile); and from LAS
// Recomp runtime/nvn/vulkan/exec.c:2094-2131 (vk_pages_changed: every write-watch query resets the OS bits, so each
// query stamps the pages it saw with a new generation shared by all users) and textures.c:240-270 (deferred
// destruction) @ da35b83a (MIT, Copyright (c) 2026 Peiikai). MNG aliases host VM (mach_vm_remap) and protects pages
// (fault handler); here virtual pools are a GPU-side page table over device-local memory and dirty pages come from
// GetWriteWatch (mem_written_pages), so neither is needed.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "nvn_pool_index.h"
#include "vk.h"
#include "vk_exec.h"
#include "wb_merge_spv.h"
#include "platform/platform.h"

// Timestamps for the tracking cost, in ns; qpc_ms converts.
static uint64_t qpc(void) { return plat_now_ns(); }

static double qpc_ms(uint64_t ticks) { return (double)ticks / 1e6; }

// ---------------------------------------------------------------- pools
enum { POOL_IMPORT = 1, POOL_PHYS, POOL_VIRT };
enum { MS_NONE, MS_ON, MS_REFUSED };

typedef struct { struct PoolRec *phys; uint64_t off; } VPage;   // virtual page -> physical pool and offset

#define FLUSH_RANGES 32                // flush ranges a mirrored pool keeps between two syncs (flush_add)
typedef struct { uint64_t lo, hi; } FlushRange;
#define MASK_SLOTS 4                   // change-mask slots of a mirrored pool (PoolRec.kbuf)

typedef struct PoolRec {
    uint64_t id;                       // unique nonzero id assigned at vk_pool_init
    const pool_t *key;
    int kind;
    uint32_t flags;
    uint64_t lo, size;                 // GPU address range of the pool
    uint64_t import_lo, import_hi;     // POOL_IMPORT: the imported host range (aligned outwards)
    VkBuffer buf;
    VkDeviceMemory mem;                // POOL_IMPORT
    VmaAllocation alloc;               // POOL_PHYS
    VPage *pt;                         // POOL_VIRT: size / 64 KiB entries
    uint64_t npages;
    volatile int32_t used;                // resolved at least once: the GPU may still read it at finalize
    uint8_t dying;                     // pool_lock: its teardown is queued for the replay thread (vk_pool_fini_begin)
    // TOTK_TRACE=perf dirty census (vk_mem_dirty_submit), replay thread under the submit lock only:
    uint32_t bound_sub;                // last submit that bound it as a buffer (dirty_sub), 0 never
    uint32_t synced_gen;               // page generation its lazy-mirror count covers; DIRTY_UNSYNCED until scanned
    uint8_t gpu_written;               // TOTK_FEEDBACK_BOUNDS: gpu_wrote saw a GPU write in this pool's lifetime
    uint8_t bufbound;                  // ever bound as a vertex, index, uniform, storage or indirect buffer
    uint8_t untracked;                 // the last dirty scan found no write watch over it
    uint8_t readback;                  // small ahead_read / shadow_read waits on this pool (up to RB_SPLIT_MIN_WAITS)
    // VRAM mirror (POOL_IMPORT, "VRAM mirror" below). mstate and mbuf change on the replay thread only.
    uint64_t import_write;             // last fence writing the imported buffer before mirror creation
    uint8_t mstate;                    // MS_NONE until the first safe buffer use, then MS_ON or MS_REFUSED (refused for
                                       // room: MS_ON later from mirror_retry_pass, at a submission's start)
    uint8_t rwhy;                      // MS_REFUSED for room (MR_BUDGET, MR_ALLOC): the reason, while on the retry list
    uint8_t rlisted;                   // pool_lock: on the retry list (rlist)
    uint8_t rearmed;                   // replay: mirror_create called by mirror_retry_pass
    uint8_t rfails;                    // replay: refusals for room so far, for the retry backoff
    uint64_t rafter;                   // replay: the frame before which no retry
    VkBuffer mbuf;                     // MS_ON: device-local copy of [import_lo, import_hi), same offsets as buf
    VmaAllocation malloc_;
    uint32_t acc_sub;                  // replay: the last submission that synced the mirror (mirror_sync)
    uint32_t wb_sub;                   // replay: the last submission that wrote mirror bytes back to guest memory
    uint32_t mk_sub;                   // replay: the submission that made the mirror (written before mstate turns MS_ON)
    uint32_t mgen;                     // gen_lock: every page write stamped up to this generation is in the mirror
                                       // (or in a copy queued before its next use)
    // Lazy granules (TOTK_MIRROR_LAZY, "lazy granules" below): one bit per 64 KiB granule of [import_lo, import_hi), set
    // under mirror_lock at the granule's first use as a buffer and read without it (bits only turn on). gleft: the
    // granules not used yet (0: the whole mirror is kept); gbytes: the bytes of those used. gsub, verify mode only: the
    // submission of each granule's first use.
    uint64_t *gmap;
    uint32_t *gsub;
    uint32_t *spages;                  // sparse mirror: 0 unbound, else ((slab_idx+1)<<16)|page_idx (64 KiB pages)
    uint8_t sparse;                    // mbuf uses VK_BUFFER_CREATE_SPARSE_{BINDING,RESIDENCY}_BIT
    uint32_t ngran, gleft;
    uint64_t gbytes;
    FlushRange fl[FLUSH_RANGES + 1];   // flush_lock: nvnMemoryPoolFlushMappedRange pages not copied yet (flush_add)
    int fl_n;                          // flush_lock: ranges in fl; read without the lock to skip an empty list
    uint64_t fl_calls, fl_sum;         // flush_lock: the calls and bytes behind fl, for mirror_sync's statistics
    // Change masks of the write-back merges (replay thread, "change masks" below): MASK_SLOTS slots of one bit per
    // word of the mirror, slot = value % MASK_SLOTS; kstamp: the value whose merges set the slot's bits, 0 none.
    VkBuffer kbuf;
    VmaAllocation kalloc;
    uint64_t kslot;                    // bytes of one slot, aligned for a storage binding
    uint64_t kstamp[MASK_SLOTS];
    uint8_t kfail;                     // the allocation failed: merges of this pool stay unmasked
    // Shadow storage (POOL_IMPORT in shadow mode, "shadow storage" below): buf is a host-visible copy of the guest pages.
    VmaAllocation salloc;
    uint8_t *smap;                     // its mapping; offsets as in buf (from import_lo)
    uint32_t sgen;                     // gen_lock: every page write stamped up to this generation is in the shadow
    volatile uint8_t stouched;         // on the touched list: the GPU may use it in the submission being recorded
    uint64_t suse;                     // shadow_lock: the newest timeline value whose submission reads the shadow
    uint64_t sdefer;                   // shadow_lock: the newest value whose prologue carries a deferred copy into the
                                       // shadow (TOTK_SHADOW_DEFER); 0 never
} PoolRec;

static void mirror_forget(PoolRec *r);   // pool_lock exclusive: off the mirrored list
static void retry_forget(PoolRec *r);    // pool_lock exclusive: off the retry list
static int shadow_on;                    // shadow mode: imported pools get shadow storage instead (vk_mem_class_log)
static int shadow_is_on(void) { return __atomic_load_n(&shadow_on, __ATOMIC_RELAXED); }
static int shadow_pool(VkCtx *c, PoolRec *r, uint64_t addr, uint64_t size);
static void shadow_touch(PoolRec *r);
static void shadow_forget(PoolRec *r);
static void pool_retiring(PoolRec *r);  // vk_pool_fini: kept until pool_retire (or vk_mem_shutdown)
static void pool_retire(void *arg);    // completion thread: destroys a finalized pool's record
static uint64_t retire_value(void);    // the timeline value after which a finalized pool's record may go
static void grow(void **arr, int *cap, size_t elem);

static PlatMutex pool_lock = PLAT_MUTEX_INIT;
// Bumped under pool_lock (exclusive) by every change to the index or a page table: vk_mem_resolve's per-thread hits
// stay valid while it is unchanged.
static uint64_t pool_gen = 1;
static uint64_t next_pool_id;
// TOTK_DRAWPLAN_CHECK=1 (vk_exec_draw.c drawplan_check): counts of vk_mem_resolve over the run.
static int rc_check_on(void) {
    static int on = -1;
    int v = __atomic_load_n(&on, __ATOMIC_RELAXED);
    if (v < 0) __atomic_store_n(&on, v = rt_knob("DRAWPLAN_CHECK", "0") != 0, __ATOMIC_RELAXED);
    return v;
}
static uint64_t rc_lookups, rc_hits, rc_bad;
static uint64_t gen_bumps[5];   // check mode: pool_gen bumps by cause (index_put, pool_fini, fini_begin, map, shutdown)
#define GEN_BUMP(cause) (rc_check_on() ? (void)__atomic_add_fetch(&gen_bumps[cause], 1, __ATOMIC_RELAXED) : (void)0)
// Bumped when a buffer use may get another buffer for the same span (a mirror created, refused or forgotten) and at
// every submission's start (mirror syncs are per submission). vk_mem_gen: both together.
static uint64_t mirror_gen;
static pidx pool_index;                // POOL_IMPORT, POOL_PHYS and POOL_VIRT records by GPU address
static volatile int64_t n_dying_resolves;   // lookups that found a record whose teardown is queued (vk_mem_dying_resolves)
static PoolRec **phys_list;            // physical pools by key, for MapVirtual requests
static int nphys, cap_phys;
static int32_t n_imports, n_import_failures;
static PFN_vkGetMemoryHostPointerPropertiesEXT p_host_props;

static VkBufferUsageFlags pool_usage(const VkCtx *c) {
    VkBufferUsageFlags u = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                           VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT |
                           VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                           VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                           VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    if (c->has_transform_feedback)
        u |= VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT | VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_COUNTER_BUFFER_BIT_EXT;
    if (c->has_conditional_rendering) u |= VK_BUFFER_USAGE_CONDITIONAL_RENDERING_BIT_EXT;
    return u;
}

static int memory_type(const VkCtx *c, uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < c->mem_props.memoryTypeCount; i++)
        if ((bits >> i & 1) && (c->mem_props.memoryTypes[i].propertyFlags & want) == want) return (int)i;
    for (uint32_t i = 0; i < c->mem_props.memoryTypeCount; i++)
        if (bits >> i & 1) return (int)i;
    return -1;
}

// The memory types a host pointer can be imported as (vkGetMemoryHostPointerPropertiesEXT) are asked once and kept:
// every pool lies in guest memory reserved the same way (memory.c), so the answer is the same for each, and on the
// NVIDIA driver the query cost as much as the import itself (Metroid Prime 4 Recomp 1542a37: about 25 ms per pool
// through a save load). A pool whose import fails with the kept types asks again. Pools are created on several game
// threads without a common lock: the kept answer is one word, read and written atomically.
static uint32_t host_bits;   // memory types of the last successful query; 0: not asked yet
static int import_pool_q(VkCtx *c, PoolRec *r, uint64_t addr, uint64_t size, uint32_t kept);

// CPU-visible storage: the guest pages themselves become the buffer's memory (VK_EXT_external_memory_host).
static int import_pool(VkCtx *c, PoolRec *r, uint64_t addr, uint64_t size) {
    if (shadow_is_on()) return shadow_pool(c, r, addr, size);
    uint32_t kept = __atomic_load_n(&host_bits, __ATOMIC_RELAXED);
    if (import_pool_q(c, r, addr, size, kept)) return 1;
    return kept && import_pool_q(c, r, addr, size, 0);
}

// kept: the memory types to import as without asking the driver, failing quietly (import_pool asks again); 0 asks,
// and keeps the answer on success.
static int import_pool_q(VkCtx *c, PoolRec *r, uint64_t addr, uint64_t size, uint32_t kept) {
    if (!p_host_props)
        p_host_props = (PFN_vkGetMemoryHostPointerPropertiesEXT)vkGetDeviceProcAddr(c->device, "vkGetMemoryHostPointerPropertiesEXT");
    uint64_t al = c->min_imported_host_alignment ? c->min_imported_host_alignment : 0x1000;
    r->import_lo = addr & ~(al - 1);
    r->import_hi = (addr + size + al - 1) & ~(al - 1);
    uint64_t n = r->import_hi - r->import_lo;
    // TOTK_HEAP_LAZY: the caller's mem_thaw committed the pool's own chunks; an alignment above 4 KiB can widen the
    // import into a neighbouring chunk the game never touched, and the driver refuses reserved pages.
    mem_heap_commit(r->import_lo, n);
    VkMemoryHostPointerPropertiesEXT hp = {.sType = VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT,
                                           .memoryTypeBits = kept};
    VkResult res = kept ? VK_SUCCESS
                 : p_host_props ? p_host_props(c->device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
                                               (void *)(uintptr_t)r->import_lo, &hp)
                                : VK_ERROR_EXTENSION_NOT_PRESENT;
    if (res != VK_SUCCESS || !hp.memoryTypeBits) {
        rt_log("vk: pool %#llx+%#llx: host pointer not importable (%d)", (unsigned long long)addr, (unsigned long long)size, (int)res);
        return 0;
    }
    VkExternalMemoryBufferCreateInfo eb = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
                                           .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT};
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .pNext = &eb, .size = n,
                             .usage = pool_usage(c), .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    if ((res = vkCreateBuffer(c->device, &bi, NULL, &r->buf)) != VK_SUCCESS) {
        if (!kept) rt_log("vk: pool %#llx: vkCreateBuffer for the import failed (%d)", (unsigned long long)addr, (int)res);
        return 0;
    }
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(c->device, r->buf, &req);
    int type = memory_type(c, req.memoryTypeBits & hp.memoryTypeBits,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (type < 0 || req.size > n) {
        if (!kept)
            rt_log("vk: pool %#llx: no memory type for the import (buffer %#x, host %#x, size %#llx of %#llx)",
               (unsigned long long)addr, req.memoryTypeBits, hp.memoryTypeBits, (unsigned long long)req.size,
               (unsigned long long)n);
        vkDestroyBuffer(c->device, r->buf, NULL);
        r->buf = VK_NULL_HANDLE;
        return 0;
    }
    VkImportMemoryHostPointerInfoEXT im = {.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT,
                                           .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
                                           .pHostPointer = (void *)(uintptr_t)r->import_lo};
    VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &im, .allocationSize = n,
                               .memoryTypeIndex = (uint32_t)type};
    if ((res = vkAllocateMemory(c->device, &ai, NULL, &r->mem)) != VK_SUCCESS ||
        (res = vkBindBufferMemory(c->device, r->buf, r->mem, 0)) != VK_SUCCESS) {
        if (!kept) rt_log("vk: pool %#llx+%#llx: host memory import failed (%d)", (unsigned long long)addr, (unsigned long long)size, (int)res);
        if (r->mem) vkFreeMemory(c->device, r->mem, NULL);
        vkDestroyBuffer(c->device, r->buf, NULL);
        r->buf = VK_NULL_HANDLE;
        r->mem = VK_NULL_HANDLE;
        return 0;
    }
    if (!kept) __atomic_store_n(&host_bits, hp.memoryTypeBits, __ATOMIC_RELAXED);
    plat_inc32(&n_imports);
    return 1;
}

// Physical pool: device-local memory of the pool size that both buffers and optimal-tiling images can be bound to.
static int alloc_physical(VkCtx *c, PoolRec *r) {
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = r->size, .usage = pool_usage(c),
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VkResult res = vkCreateBuffer(c->device, &bi, NULL, &r->buf);
    if (res != VK_SUCCESS) { rt_log("vk: physical pool: vkCreateBuffer failed (%d)", (int)res); return 0; }
    VkMemoryRequirements rb;
    vkGetBufferMemoryRequirements(c->device, r->buf, &rb);
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {256, 256, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT};
    VkDeviceImageMemoryRequirements di = {.sType = VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS, .pCreateInfo = &ii};
    VkMemoryRequirements2 ri = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    vkGetDeviceImageMemoryRequirements(c->device, &di, &ri);
    uint32_t bits = rb.memoryTypeBits & ri.memoryRequirements.memoryTypeBits;
    if (!bits) bits = rb.memoryTypeBits;
    VkDeviceSize align = NVN_VPOOL_PAGE;
    if (rb.alignment > align) align = rb.alignment;
    if (ri.memoryRequirements.alignment > align) align = ri.memoryRequirements.alignment;
    VkMemoryRequirements req = {.size = (rb.size + align - 1) & ~(align - 1), .alignment = align, .memoryTypeBits = bits};
    VmaAllocationCreateInfo aci = {.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT,
                                   .requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT};
    if ((res = vmaAllocateMemory(c->vma, &req, &aci, &r->alloc, NULL)) != VK_SUCCESS ||
        (res = vmaBindBufferMemory(c->vma, r->alloc, r->buf)) != VK_SUCCESS) {
        rt_log("vk: physical pool of %#llx bytes: device-local allocation failed (%d)", (unsigned long long)r->size, (int)res);
        if (r->alloc) vmaFreeMemory(c->vma, r->alloc);
        vkDestroyBuffer(c->device, r->buf, NULL);
        r->buf = VK_NULL_HANDLE;
        r->alloc = NULL;
        return 0;
    }
    if (vk_fix_zero()) {   // Switch pool memory starts zeroed; once per pool, not per image placed in it
        VkCommandBuffer cb = vk_upload_begin();
        vk_cmd_fill(cb, r->buf, 0, r->size & ~3ull, 0);
        VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                               .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                               .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
        VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
        vkCmdPipelineBarrier2(cb, &di);
        vk_upload_end();
    }
    return 1;
}

int vk_fix_zero(void) {
    static int on = -1;
    if (on < 0) {
        on = cfg_bool("TOTK_FIX_ZERO");
    }
    return on;
}

static void index_put(PoolRec *r) {
    __atomic_add_fetch(&pool_gen, 1, __ATOMIC_RELEASE);
    vk_bind_epoch_bump();
    GEN_BUMP(0);
    pidx_ent e = {.lo = r->lo, .hi = r->lo + r->size, .base = r->lo, .buf = r, .gpu = r->lo, .key = r->key};
    pidx_remove(&pool_index, r->key, NULL);   // an object initialized again without Finalize
    if (!pidx_insert(&pool_index, &e)) rt_fatal("vk: out of memory for the pool index");
}

static PoolRec *phys_find(const pool_t *key) {
    for (int i = 0; i < nphys; i++) if (phys_list[i]->key == key) return phys_list[i];
    return NULL;
}

static int mirror_sparse;
static PlatMutex sparse_lock = PLAT_MUTEX_INIT;
#define SPARSE_SLAB_PAGES 256u   // 256 * 64 KiB = 16 MiB per slab
#define SPARSE_SLAB_BYTES ((VkDeviceSize)SPARSE_SLAB_PAGES << 16)
static VkDeviceMemory *sp_slabs;
static int sp_nslabs, sp_cslabs;
static uint32_t sp_mem_type = UINT32_MAX;
static uint32_t *sp_free;   // encoded ((slab_idx+1)<<16)|page_idx
static int sp_nfree, sp_cfree;
static int64_t sp_bound_pages, sp_virtual_bytes;
typedef struct { VkBuffer buf; VkDeviceSize off, size; VkDeviceMemory mem; VkDeviceSize mem_off; } SparseBind;
static SparseBind *sp_binds;
static int sp_nbinds, sp_cbinds;
static int sp_pending;
static VkSemaphore sp_sem;
static uint64_t sp_val;

static void sp_drop_buf_and_free(VkBuffer buf, uint32_t *spages, uint32_t ngran) {
    plat_mutex_lock(&sparse_lock);
    int k = 0;
    for (int i = 0; i < sp_nbinds; i++)
        if (sp_binds[i].buf != buf) sp_binds[k++] = sp_binds[i];
    sp_nbinds = k;
    if (!sp_nbinds) __atomic_store_n(&sp_pending, 0, __ATOMIC_RELEASE);
    for (uint32_t g = 0; spages && g < ngran; g++) {
        uint32_t enc = spages[g];
        if (!enc) continue;
        if (sp_nfree == sp_cfree) {
            sp_cfree = sp_cfree ? sp_cfree * 2 : 256;
            sp_free = realloc(sp_free, (size_t)sp_cfree * sizeof *sp_free);
        }
        sp_free[sp_nfree++] = enc;
        sp_bound_pages--;
        spages[g] = 0;
    }
    plat_mutex_unlock(&sparse_lock);
}

int vk_mem_sparse_pending(void) { return __atomic_load_n(&sp_pending, __ATOMIC_ACQUIRE); }

// mirror_touch appends binds in touch order, so one buffer's pages can be interleaved with another
// buffer's. Sort by buffer (then offset) so the flush's consecutive-run grouping below emits one
// VkSparseBufferMemoryBindInfo per buffer. Compare integer keys since handles can be opaque pointers.
static int sp_bind_cmp(const void *a, const void *b) {
    const SparseBind *x = a, *y = b;
    if (x->buf != y->buf) return (uint64_t)x->buf < (uint64_t)y->buf ? -1 : 1;
    if (x->off != y->off) return x->off < y->off ? -1 : 1;
    return 0;
}

int vk_mem_sparse_flush(VkSemaphore *out_sem, uint64_t *out_val) {
    if (!vk_mem_sparse_pending()) return 0;
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&sparse_lock);
    int n = sp_nbinds;
    if (!n) {
        __atomic_store_n(&sp_pending, 0, __ATOMIC_RELEASE);
        plat_mutex_unlock(&sparse_lock);
        return 0;
    }
    if (!sp_sem) {
        VkSemaphoreTypeCreateInfo st = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE, .initialValue = 0};
        VkSemaphoreCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &st};
        if (vkCreateSemaphore(c->device, &sci, NULL, &sp_sem) != VK_SUCCESS)
            rt_fatal("vk: cannot create sparse-bind timeline semaphore");
    }
    uint64_t sig_val = ++sp_val;
    VkSemaphore sem = sp_sem;
    SparseBind *list = malloc((size_t)n * sizeof *list);
    if (!list) rt_fatal("vk: out of memory (sparse binds)");
    memcpy(list, sp_binds, (size_t)n * sizeof *list);
    sp_nbinds = 0;
    __atomic_store_n(&sp_pending, 0, __ATOMIC_RELEASE);
    plat_mutex_unlock(&sparse_lock);

    if (n > 1) qsort(list, (size_t)n, sizeof *list, sp_bind_cmp);
    VkSparseMemoryBind *mb = calloc((size_t)n, sizeof *mb);
    VkSparseBufferMemoryBindInfo *bi = calloc((size_t)n, sizeof *bi);
    if (!mb || !bi) rt_fatal("vk: out of memory (sparse bind info)");
    int nbi = 0;
    for (int i = 0; i < n; ) {
        VkBuffer buf = list[i].buf;
        int start = i;
        while (i < n && list[i].buf == buf) {
            mb[i] = (VkSparseMemoryBind){.resourceOffset = list[i].off, .size = list[i].size,
                                         .memory = list[i].mem, .memoryOffset = list[i].mem_off};
            i++;
        }
        bi[nbi++] = (VkSparseBufferMemoryBindInfo){.buffer = buf, .bindCount = (uint32_t)(i - start),
                                                   .pBinds = &mb[start]};
    }
    // Signal sp_sem so the following vkQueueSubmit2 waits for sparse page bindings to finish on the GPU.
    VkTimelineSemaphoreSubmitInfo tsi = {.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
                                         .signalSemaphoreValueCount = 1, .pSignalSemaphoreValues = &sig_val};
    VkBindSparseInfo bsi = {.sType = VK_STRUCTURE_TYPE_BIND_SPARSE_INFO, .pNext = &tsi,
                            .bufferBindCount = (uint32_t)nbi, .pBufferBinds = bi,
                            .signalSemaphoreCount = 1, .pSignalSemaphores = &sem};
    vk_queue_lock();
    VkResult r = vkQueueBindSparse(c->gfx_queue, 1, &bsi, VK_NULL_HANDLE);
    vk_queue_unlock();
    free(mb), free(bi), free(list);
    if (r != VK_SUCCESS) {
        vk_device_fault_report(r);
        rt_fatal("vk: vkQueueBindSparse failed (%d)", (int)r);
    }
    *out_sem = sem;
    *out_val = sig_val;
    return 1;
}

void vk_mem_sparse_release(void) {
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&sparse_lock);
    if (c && sp_sem) vkDestroySemaphore(c->device, sp_sem, NULL);
    sp_sem = VK_NULL_HANDLE;
    sp_val = 0;
    for (int i = 0; c && i < sp_nslabs; i++)
        if (sp_slabs[i]) vkFreeMemory(c->device, sp_slabs[i], NULL);
    free(sp_slabs), free(sp_free), free(sp_binds);
    sp_slabs = NULL, sp_free = NULL, sp_binds = NULL;
    sp_nslabs = sp_cslabs = sp_nfree = sp_cfree = sp_nbinds = sp_cbinds = 0;
    sp_bound_pages = sp_virtual_bytes = 0;
    sp_mem_type = UINT32_MAX;
    __atomic_store_n(&sp_pending, 0, __ATOMIC_RELEASE);
    plat_mutex_unlock(&sparse_lock);
}

static void destroy_rec(VkCtx *c, PoolRec *r) {
    if (r->sparse) {
        sp_drop_buf_and_free(r->mbuf, r->spages, r->ngran);
        if (r->mbuf) vkDestroyBuffer(c->device, r->mbuf, NULL);
        free(r->spages), r->spages = NULL;
        plat_mutex_lock(&sparse_lock);
        sp_virtual_bytes -= (int64_t)(r->import_hi - r->import_lo);
        plat_mutex_unlock(&sparse_lock);
    } else if (r->mbuf) {
        vmaDestroyBuffer(c->vma, r->mbuf, r->malloc_);
    }
    if (r->kbuf) vmaDestroyBuffer(c->vma, r->kbuf, r->kalloc);
    if (r->salloc) vmaDestroyBuffer(c->vma, r->buf, r->salloc), r->buf = VK_NULL_HANDLE;
    if (r->buf) vkDestroyBuffer(c->device, r->buf, NULL);
    if (r->mem) vkFreeMemory(c->device, r->mem, NULL);
    if (r->alloc) vmaFreeMemory(c->vma, r->alloc);
    free(r->pt);
    free(r->gmap);
    free(r->gsub);
    free(r);
}

int vk_pool_init(pool_t *p) {
    VkCtx *c = vk_ctx();
    if (!c) { rt_log("vk: MemoryPoolInitialize before vk_init"); return 0; }
    // The GPU never sees a GPU_NO_ACCESS pool, except a physical one (0x189; 1.4.3 also 0x18c, CPU-visible) through the
    // virtual pools that map it. Either gets device-local memory: 1.4.3's CPU never writes its 0x18c pool's storage
    // (unchanged over 3600 frames of the intro), so the guest storage and the GPU copy need no sync.
    if ((p->flags & NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS) && !(p->flags & NVN_MEMORY_POOL_FLAGS_PHYSICAL)) return 1;
    // A pool of zero bytes (TotK makes some now and then) holds no address the GPU can use: it gets no record. A record
    // would import 0 bytes (invalid usage; the driver refuses the memory) and put an empty range into the index at the
    // pool's address, where a lookup of the pool that starts there found the empty one first. vk_pool_fini finds no
    // record for it and does nothing.
    if (!p->size) return 1;
    PoolRec *r = calloc(1, sizeof *r);
    if (!r) rt_fatal("vk: out of memory for a pool record");
    r->id = __atomic_add_fetch(&next_pool_id, 1, __ATOMIC_RELAXED);
    r->key = p;
    r->flags = p->flags;
    r->lo = (uintptr_t)p->mem;
    r->size = p->size;
    int ok;
    if (p->flags & NVN_MEMORY_POOL_FLAGS_VIRTUAL) {
        r->kind = POOL_VIRT;
        r->npages = p->size / NVN_VPOOL_PAGE;
        r->pt = calloc(r->npages ? r->npages : 1, sizeof *r->pt);
        ok = r->pt != NULL;
    } else if (p->flags & NVN_MEMORY_POOL_FLAGS_PHYSICAL) {
        r->kind = POOL_PHYS;
        ok = alloc_physical(c, r);
    } else {
        r->kind = POOL_IMPORT;
        mem_thaw((uintptr_t)p->mem, p->size);   // the import may need write access to the pages
        ok = import_pool(c, r, (uintptr_t)p->mem, p->size);
        if (!ok) {
            // Not fatal for the game: the pool works for the CPU, and vk_mem_resolve reports its addresses as unbacked.
            long n = plat_inc32(&n_import_failures);
            if (n <= 8) rt_log("vk: pool %p (flags %#x, %#llx bytes) has no GPU buffer (%ld so far)", (void *)p->mem,
                               p->flags, (unsigned long long)p->size, n);
            r->buf = VK_NULL_HANDLE;
            ok = 1;
        }
    }
    if (!ok) { free(r->pt); free(r); return 0; }
    plat_mutex_lock(&pool_lock);
    index_put(r);
    if (r->kind == POOL_PHYS) {
        if (nphys == cap_phys) {
            cap_phys = cap_phys ? cap_phys * 2 : 16;
            phys_list = realloc(phys_list, (size_t)cap_phys * sizeof *phys_list);
            if (!phys_list) rt_fatal("vk: out of memory for the physical pool list");
        }
        phys_list[nphys++] = r;
    }
    plat_mutex_unlock(&pool_lock);
    return 1;
}

static uint32_t msub;                  // the VRAM mirror section's submission number (defined there)
static PlatMutex shadow_lock;          // the shadow storage section's lock (defined there)

// queued: the replay thread's half of a teardown vk_pool_fini_begin queued (vk_backend.c vk_be_pool_fini).
static void pool_fini(const pool_t *p, int queued) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    pidx_ent e;
    plat_mutex_lock(&pool_lock);
    int had = pidx_remove(&pool_index, p, &e);
    __atomic_add_fetch(&pool_gen, 1, __ATOMIC_RELEASE);
    vk_bind_epoch_bump();
    GEN_BUMP(1);
    PoolRec *r = had ? e.buf : NULL;
    if (r && r->mstate == MS_ON) mirror_forget(r);
    if (r && r->rlisted) retry_forget(r);
    if (r && r->kind == POOL_PHYS) {
        for (int i = 0; i < nphys; i++)
            if (phys_list[i] == r) { phys_list[i] = phys_list[--nphys]; break; }
        for (int i = 0; i < pool_index.n; i++) {   // virtual pages that still map it become unmapped
            PoolRec *v = pool_index.e[i].buf;
            if (v->kind != POOL_VIRT) continue;
            for (uint64_t k = 0; k < v->npages; k++)
                if (v->pt[k].phys == r) v->pt[k].phys = NULL;
        }
    }
    plat_mutex_unlock(&pool_lock);
    if (!r) return;
    const char *store = r->mstate == MS_ON ? "VRAM mirror" : r->smap ? "shadow" : "no copy";   // the slow-drain line
    // A shadow's newest reader: the value of the last submission that synced it or carries a deferred copy into it;
    // touched since the last sync, the submission being recorded may read it too (no value yet).
    uint64_t s_last = 0;
    int s_touched = 0;
    if (r->smap) {
        plat_mutex_lock(&shadow_lock);
        s_last = r->suse > r->sdefer ? r->suse : r->sdefer;
        s_touched = r->stouched;
        plat_mutex_unlock(&shadow_lock);
        shadow_forget(r);
    }
    if (r->kind == POOL_IMPORT) mem_thaw(r->lo, r->size);   // the storage goes back to the guest writable
    // Images cut from this range go first; a used buffer or memory waits until the GPU is done with it, since the
    // guest gets the storage back when this returns.
    vk_texture_range_gone(r->lo, r->size, r->alloc);
    // Queued, the guest got the storage back when vk_pool_fini_begin returned, so a wait here protects nothing and
    // would hold the replay behind the GPU. The record goes by completion below; the open upload batch (a texture
    // upload may read the import buffer) is submitted first, so the retire value's signal covers it in queue order.
    // Not queued, a used buffer or memory is waited for here: TOTK_POOL_FINI_MARKER=1 (default) submits the open
    // upload batch and waits for a queue marker (vk_sync.c vk_queue_marker_wait) with the queue lock released, so the
    // recorder, the present thread and other uploads keep queueing work during the drain; 0 waits for the batch's
    // fence and then vkQueueWaitIdle under the queue lock, as before. Both cover every command submitted before them.
    // Shadow storage (TOTK_POOL_FINI_LAST=1, default): the GPU reads and writes the shadow, a buffer of ours that
    // pool_retire frees after the retire value below, never the guest storage; the fence's copy back into guest memory
    // (vk_gpu_written) finds the pool in the index, which it left above under pool_lock. So the drain of every command
    // submitted waited for work that cannot touch what the guest gets back: on the 7900X iGPU with shadow storage
    // (the #1768 path) 4-8 ms a teardown, up to 66 ms, and 4273 teardowns took 11.7 s of one #1768 session. Such a pool
    // now waits only until `done` passed its newest reader (s_last, callbacks included), most often already the case.
    // A shadow touched by the recording in progress, or whose reader is not submitted yet, keeps the drain.
    static int per_pool = -1;
    if (per_pool < 0) {
        int m = rt_knob("POOL_FINI_LAST", "1") != 0;
        rt_log("mem: teardowns of pools with shadow storage wait for %s (TOTK_POOL_FINI_LAST=%d)",
               m ? "their newest reader only" : "every command submitted", m);
        __atomic_store_n(&per_pool, m, __ATOMIC_RELAXED);
    }
    if (queued) vk_upload_flush(0);
    else if (r->used && r->kind != POOL_VIRT && r->smap && per_pool && !s_touched && s_last <= vk_sync_issued()) {
        if (s_last > vk_sync_fence_done()) {
            uint64_t t0 = plat_now_ns();
            vk_sync_fence_wait(s_last, UINT64_MAX);
            vk_wait_note(VKW_FINI, plat_now_ns() - t0);
        } else {
            vk_wait_note(VKW_FINI, 0);
        }
    } else if (r->used && r->kind != POOL_VIRT) {
        static int marker = -1;
        if (marker < 0) {
            int m = rt_knob("POOL_FINI_MARKER", "1") != 0;
            rt_log("mem: pool teardowns wait for %s (TOTK_POOL_FINI_MARKER=%d)",
                   m ? "a queue marker outside the queue lock" : "the idle queue under the queue lock", m);
            __atomic_store_n(&marker, m, __ATOMIC_RELAXED);
        }
        uint64_t t0 = plat_now_ns(), iss0 = vk_sync_issued(), done0 = vk_sync_fence_done();
        if (marker) {
            vk_upload_flush(0);
            vk_queue_marker_wait();
        } else {
            vk_upload_flush(1);
            vk_queue_lock();
            vk_queue_fini_hold(1);
            vkQueueWaitIdle(c->gfx_queue);
            vk_queue_fini_hold(0);
            vk_queue_unlock();
        }
        uint64_t dt = plat_now_ns() - t0;
        vk_wait_note(VKW_FINI, dt);
        // The slow drains, for sizing what a per-pool wait would save: the pool's kind and storage, how far the GPU was
        // behind the submissions then, and when the replay last synced its mirror (submissions before the current one).
        static volatile int32_t slow_logged;
        if (dt >= 2000000 && plat_inc32(&slow_logged) <= 32)
            rt_log("mem: pool teardown drain %.2f ms: %s pool %#llx bytes, %s; submitted %llu, done %llu at the start%s%u",
                   dt / 1e6, r->kind == POOL_IMPORT ? "import" : "physical", (unsigned long long)r->size,
                   store, (unsigned long long)iss0,
                   (unsigned long long)done0, r->mstate == MS_ON ? "; mirror last synced submissions ago: " : "; -",
                   r->mstate == MS_ON ? __atomic_load_n(&msub, __ATOMIC_RELAXED) - __atomic_load_n(&r->acc_sub, __ATOMIC_RELAXED) : 0u);
    }
    vk_mem_collect();
    // The record, its buffers and its memory outlive the submission being recorded, of any pool kind. The wait above
    // covers submitted work only. With the synchronous replay another game thread may be recording right now, and that
    // recording may already name this pool: a mirrored pool's sync copies and write-backs, an import pool's buffer
    // through a texture upload or a released cache entry (vk_texture.c slot_resolve), a physical pool's memory under
    // the images vk_texture_range_gone just deferred to that submission. The game frees a pool only once its own GPU
    // work is done, so only the port's work can name it. Freed here, the submission ran with freed memory. A shadow
    // with a deferred copy (TOTK_SHADOW_DEFER) is named by the queue (dq) until the prologue of that submission.
    pool_retiring(r);
    vk_completion_add_free(retire_value(), pool_retire, r);
}

void vk_pool_fini(pool_t *p) { pool_fini(p, 0); }

// Asynchronous replay, game thread (vk_backend.c vk_be_pool_fini): the record stays in the index for the items queued
// before the teardown, marked dying, and the replay thread finishes it with vk_pool_fini_queued in queue order. The
// generation bump drops every thread's cached hits (vk_mem_resolve), and resolve_locked never caches a dying record, so
// each later lookup of it is counted. Returns 0 when the pool has no record (nothing to queue), else its range and
// whether it is physical (virtual pools' textures may sit on its memory: vk_texture_range_gone's alloc test).
int vk_pool_fini_begin(const pool_t *p, uint64_t *lo, uint64_t *size, int *phys) {
    if (!vk_ctx()) return 0;
    PoolRec *r = NULL;
    plat_mutex_lock(&pool_lock);
    for (int i = 0; i < pool_index.n && !r; i++)
        if (pool_index.e[i].key == p) r = pool_index.e[i].buf;
    if (r) {
        r->dying = 1;
        __atomic_add_fetch(&pool_gen, 1, __ATOMIC_RELEASE);
        vk_bind_epoch_bump();
        GEN_BUMP(2);
        *lo = r->lo, *size = r->size, *phys = r->kind == POOL_PHYS;
    }
    int import = r && r->kind == POOL_IMPORT;
    plat_mutex_unlock(&pool_lock);
    if (import) mem_thaw(*lo, *size);   // as vk_pool_fini: the storage goes back to the guest writable now
    return r != NULL;
}

// Replay thread: the rest of the teardown, keyed by the pool object's address, which is never dereferenced (the game
// may have reused the object).
void vk_pool_fini_queued(const pool_t *key) { pool_fini(key, 1); }

uint64_t vk_mem_dying_resolves(void) { return (uint64_t)__atomic_load_n(&n_dying_resolves, __ATOMIC_RELAXED); }

// Requests were checked by the front end (nvn_api_core.c, MNG totk_vpool.c); apply them in order.
int vk_pool_map_virtual(pool_t *v, int n, const void *requests) {
    const nvn_mapping_t *rq = requests;
    plat_mutex_lock(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, (uintptr_t)v->mem, 0);
    PoolRec *r = e && e->key == v ? e->buf : NULL;
    int ok = r && r->kind == POOL_VIRT;
    __atomic_add_fetch(&pool_gen, 1, __ATOMIC_RELEASE);
    vk_bind_epoch_bump();
    GEN_BUMP(3);
    for (int i = 0; ok && i < n; i++) {
        PoolRec *ph = rq[i].physical_pool ? phys_find((const pool_t *)(const void *)rq[i].physical_pool) : NULL;
        if (rq[i].physical_pool && !ph) {
            rt_log("vk: MapVirtual request %d names physical pool %p that has no Vulkan memory", i,
                   (const void *)rq[i].physical_pool);
            ok = 0;
            break;
        }
        uint64_t first = (uint64_t)rq[i].virtual_offset / NVN_VPOOL_PAGE, count = rq[i].size / NVN_VPOOL_PAGE;
        if (first + count > r->npages) { ok = 0; break; }
        for (uint64_t k = 0; k < count; k++)
            r->pt[first + k] = (VPage){ph, ph ? (uint64_t)rq[i].physical_offset + k * NVN_VPOOL_PAGE : 0};
    }
    plat_mutex_unlock(&pool_lock);
    if (!ok) rt_log("vk: MapVirtual on pool %p failed", (void *)v->mem);
    return ok;
}

// Per-thread copies of resolved import and physical pools that overlap no other index entry (so pidx_find picks them for
// any range inside), valid while pool_gen is unchanged: the replay resolves a few dozen pools thousands of times per
// frame (16 vertex streams and every buffer binding of each draw). A copy holds a whole pool, so one serves every
// address of that pool: the cache is set-associative by the 1 MiB region of the address (a pool larger than a region
// gets a copy per region it is resolved in), with the four ranges of a set in one cache line and the copies in one line
// each. The 512 slots by 4 KiB page this replaced needed a slot per page and missed about a quarter of a frame's
// lookups, two thirds of them vertex streams, each miss a binary search over ~2,800 index entries and a cold pool
// record. TOTK_RESOLVE_CHECK=1 compares every hit with the locked lookup and stops on a difference; TOTK_DRAWPLAN_CHECK=1
// compares them too and counts lookups, hits and differences for the exit log (vk_mem_resolve_check_counts).
static int rec_class(const PoolRec *r) {
    if (r->kind != POOL_IMPORT) return VK_MCLS_DEVICE;
    return r->flags & NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS ? VK_MCLS_HOST_NOACC
         : r->flags & NVN_MEMORY_POOL_FLAGS_CPU_CACHED ? VK_MCLS_HOST_CACHED : VK_MCLS_HOST_UNC;
}

#define RC_SETS 2048
#define RC_WAYS 4
#define RC_REGION_SHIFT 20
#define RC_MAX 32   // caches made at most (a thread never frees its own): later threads resolve without one
typedef struct { uint64_t lo[RC_WAYS], hi[RC_WAYS]; } RcTags;   // empty way: lo ~0, hi 0 (contains nothing)
typedef struct {
    uint64_t gen, base, end;
    VkBuffer buf;
    VmaAllocation alloc;
    void *pool;
    int cls;
} __attribute__((aligned(64))) RcEnt;
typedef struct {
    RcTags tag[RC_SETS];
    RcEnt ent[RC_SETS][RC_WAYS];
    uint8_t next[RC_SETS];   // FIFO victim of a set with no way to reuse
} RCache;
static _Thread_local RCache *rc_mine;   // NULL until the thread's first lookup; RC_NONE past RC_MAX
#define RC_NONE ((RCache *)(uintptr_t)1)
static int32_t rc_made;

static RCache *rc_get(void) {
    RCache *c = rc_mine;
    if (__builtin_expect(c != NULL, 1)) return c == RC_NONE ? NULL : c;
    c = NULL;
    if (__atomic_add_fetch(&rc_made, 1, __ATOMIC_RELAXED) <= RC_MAX && (c = plat_aligned_alloc(sizeof *c, 64))) {
        memset(c->next, 0, sizeof c->next);   // the copies are read only behind a matching range
        for (int s = 0; s < RC_SETS; s++)
            for (int w = 0; w < RC_WAYS; w++) c->tag[s].lo[w] = ~0ull;
    }
    rc_mine = c ? c : RC_NONE;
    return c;
}

_Static_assert(RC_SETS == 1 << 11, "rc_set keeps 11 bits");
static uint32_t rc_set(uint64_t addr) { return (uint32_t)(((addr >> RC_REGION_SHIFT) * 0x9E3779B97F4A7C15ull) >> (64 - 11)); }

// resolve_locked, pool_lock held: a copy of the alone pool record r (index entry e) for the region of addr. A way whose
// range holds addr (a stale copy) is reused first, so a set never holds two ranges over one address.
static void rc_fill(uint64_t addr, const pidx_ent *e, const PoolRec *r) {
    RCache *c = rc_get();
    if (!c) return;
    uint32_t s = rc_set(addr);
    RcTags *t = &c->tag[s];
    int w = -1;
    for (int k = 0; k < RC_WAYS && w < 0; k++)
        if (addr >= t->lo[k] && addr <= t->hi[k]) w = k;
    if (w < 0) w = c->next[s]++ & (RC_WAYS - 1);
    RcEnt *h = &c->ent[s][w];
    h->gen = __atomic_load_n(&pool_gen, __ATOMIC_RELAXED);   // stable: changed only under the exclusive lock
    h->buf = r->buf, h->cls = rec_class(r);
    if (r->kind == POOL_IMPORT) h->base = r->import_lo, h->end = r->import_hi, h->alloc = NULL, h->pool = (void *)r;
    else h->base = r->lo, h->end = r->lo + r->size, h->alloc = r->alloc, h->pool = NULL;
    t->lo[w] = e->lo, t->hi[w] = e->hi;
}

// TOTK_DRAWREST off (vk_drawrest 0): the cache this one replaced, one copy per slot by the 4 KiB page of the address.
typedef struct { uint64_t gen, lo, hi, base, end; VkBuffer buf; VmaAllocation alloc; int cls; void *pool; } ResolveHit;
#define RHIT_SLOTS 512
static _Thread_local ResolveHit rhit[RHIT_SLOTS];

static ResolveHit *rhit_slot(uint64_t addr) { return &rhit[(addr >> 12 ^ addr >> 21) & (RHIT_SLOTS - 1)]; }

static int resolve_check_on(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = cfg_get("TOTK_RESOLVE_CHECK");
        on = e && *e && strcmp(e, "0");
    }
    return on;
}


void vk_mem_resolve_check_counts(uint64_t *lookups, uint64_t *hits, uint64_t *bad, uint64_t bumps[5]) {
    *lookups = __atomic_load_n(&rc_lookups, __ATOMIC_RELAXED);
    *hits = __atomic_load_n(&rc_hits, __ATOMIC_RELAXED);
    *bad = __atomic_load_n(&rc_bad, __ATOMIC_RELAXED);
    for (int i = 0; i < 5; i++) bumps[i] = __atomic_load_n(&gen_bumps[i], __ATOMIC_RELAXED);
}

static int resolve_locked(uint64_t addr, uint64_t size, VkMemSpan *out, int fill);

// The answer of a cached pool copy (range [lo, hi), pool span [base, end)) for [addr, addr+size), with the checks every
// hit gets: TOTK_RESOLVE_CHECK stops on a difference from the locked lookup, TOTK_DRAWPLAN_CHECK counts it.
static int rc_answer(uint64_t addr, uint64_t size, VkMemSpan *out, uint64_t base, uint64_t end, VkBuffer buf,
                     VmaAllocation alloc, int cls, void *pool) {
    out->buffer = buf;
    out->offset = addr - base;
    out->avail = end - addr;
    out->alloc = alloc;
    out->cls = cls;
    out->pool = pool;
    if (alloc) out->alloc_offset = out->offset;
    if (shadow_is_on() && pool && !((PoolRec *)pool)->stouched) shadow_touch(pool);
    if (resolve_check_on()) {
        VkMemSpan sp;
        if (!resolve_locked(addr, size, &sp, 0) || memcmp(&sp, out, sizeof sp))
            rt_fatal("vk: resolve cache of 0x%llx differs from the pool index", (unsigned long long)addr);
    }
    if (rc_check_on()) {
        VkMemSpan sp;
        int bad = !resolve_locked(addr, size, &sp, 0) || memcmp(&sp, out, sizeof sp);
        __atomic_add_fetch(&rc_lookups, 1, __ATOMIC_RELAXED), __atomic_add_fetch(&rc_hits, 1, __ATOMIC_RELAXED);
        if (bad) __atomic_add_fetch(&rc_bad, 1, __ATOMIC_RELAXED);
    }
    return 1;
}

// The way of the thread's cache c whose range holds [addr, end) at pool generation g, or -1; *set gets the set.
static int rc_find(const RCache *c, uint64_t g, uint64_t addr, uint64_t end, uint32_t *set) {
    uint32_t s = *set = rc_set(addr);
    const RcTags *t = &c->tag[s];
    for (int w = 0; w < RC_WAYS; w++)
        if (addr >= t->lo[w] && end <= t->hi[w] && c->ent[s][w].gen == g) return w;
    return -1;
}

int vk_mem_resolve(uint64_t addr, uint64_t size, VkMemSpan *out) {
    memset(out, 0, sizeof *out);
    uint64_t g = __atomic_load_n(&pool_gen, __ATOMIC_ACQUIRE), end = addr + size;
    if (!__atomic_load_n(&vk_drawrest, __ATOMIC_RELAXED)) {
        const ResolveHit *h = rhit_slot(addr);
        if (end >= addr && h->gen == g && addr >= h->lo && end <= h->hi)
            return rc_answer(addr, size, out, h->base, h->end, h->buf, h->alloc, h->cls, h->pool);
        if (rc_check_on()) __atomic_add_fetch(&rc_lookups, 1, __ATOMIC_RELAXED);
        return resolve_locked(addr, size, out, 1);
    }
    RCache *c = rc_get();
    uint32_t s;
    int w = c && end >= addr ? rc_find(c, g, addr, end, &s) : -1;
    if (w >= 0) {
        const RcEnt *h = &c->ent[s][w];
        return rc_answer(addr, size, out, h->base, h->end, h->buf, h->alloc, h->cls, h->pool);
    }
    if (rc_check_on()) __atomic_add_fetch(&rc_lookups, 1, __ATOMIC_RELAXED);
    return resolve_locked(addr, size, out, 1);
}

// The memo holds one pool copy of the thread's cache, taken from it on a hit or after the locked lookup filled it; it
// counts only at the pool generation the copy was made at, like the cache's own entries. A thread past RC_MAX has no
// cache and its memo stays empty (every call resolves as vk_mem_resolve does).
int vk_mem_resolve_memo(uint64_t addr, uint64_t size, VkMemSpan *out, VkResolveMemo *m) {
    memset(out, 0, sizeof *out);
    uint64_t g = __atomic_load_n(&pool_gen, __ATOMIC_ACQUIRE), end = addr + size;
    if (end >= addr && m->gen == g && addr >= m->lo && end <= m->hi)
        return rc_answer(addr, size, out, m->base, m->end, m->buf, m->alloc, m->cls, m->pool);
    RCache *c = rc_get();
    uint32_t s;
    int w = c && end >= addr ? rc_find(c, g, addr, end, &s) : -1, ok;
    if (w >= 0) {
        const RcEnt *h = &c->ent[s][w];
        ok = rc_answer(addr, size, out, h->base, h->end, h->buf, h->alloc, h->cls, h->pool);
    } else {
        if (rc_check_on()) __atomic_add_fetch(&rc_lookups, 1, __ATOMIC_RELAXED);
        ok = resolve_locked(addr, size, out, 1);
        // A way that holds the range at g now was filled by this lookup from the same index entry (before it no way
        // did, and a set never holds two ranges over one address): its answer is the lookup's.
        if (!ok || !c || end < addr || (w = rc_find(c, g, addr, end, &s)) < 0) return ok;
    }
    const RcEnt *h = &c->ent[s][w];
    *m = (VkResolveMemo){.gen = h->gen, .lo = c->tag[s].lo[w], .hi = c->tag[s].hi[w], .base = h->base, .end = h->end,
                         .buf = h->buf, .alloc = h->alloc, .cls = h->cls, .pool = h->pool};
    return ok;
}

int vk_mem_span_live(const VkMemSpan *sp) {
    return sp->buffer && sp->pool && !sp->alloc && !shadow_is_on() && ((const PoolRec *)sp->pool)->kind == POOL_IMPORT;
}

// The pool index lookup under the lock; with fill, a non-overlapped import or physical pool goes into the thread's cache
// (TOTK_DRAWREST off: the address's page slot).
static int resolve_locked(uint64_t addr, uint64_t size, VkMemSpan *out, int fill) {
    memset(out, 0, sizeof *out);
    plat_mutex_lock_shared(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, (uintptr_t)addr, size);
    PoolRec *r = e ? e->buf : NULL;
    int ok = 0;
    if (r && r->dying) plat_inc64(&n_dying_resolves);
    if (fill && r && !r->dying && (r->kind == POOL_IMPORT ? r->buf != VK_NULL_HANDLE : r->kind == POOL_PHYS)) {
        int i = (int)(e - pool_index.e);
        if ((i == 0 || pool_index.maxhi[i - 1] <= e->lo) && (i + 1 == pool_index.n || pool_index.e[i + 1].lo >= e->hi)) {
            if (__atomic_load_n(&vk_drawrest, __ATOMIC_RELAXED)) {
                rc_fill(addr, e, r);
            } else {
                ResolveHit *h = rhit_slot(addr);
                h->gen = __atomic_load_n(&pool_gen, __ATOMIC_RELAXED);   // stable: changed only under the exclusive lock
                h->lo = e->lo, h->hi = e->hi, h->buf = r->buf, h->cls = rec_class(r);
                if (r->kind == POOL_IMPORT) h->base = r->import_lo, h->end = r->import_hi, h->alloc = NULL, h->pool = r;
                else h->base = r->lo, h->end = r->lo + r->size, h->alloc = r->alloc, h->pool = NULL;
            }
        }
    }
    if (r && r->kind == POOL_IMPORT && r->buf) {
        out->cls = rec_class(r);
        out->pool = r;
        out->buffer = r->buf;
        out->offset = addr - r->import_lo;
        out->avail = r->import_hi - addr;
        if (r->smap && !r->stouched) shadow_touch(r);
        ok = 1;
    } else if (r && r->kind == POOL_PHYS) {
        out->buffer = r->buf;
        out->offset = out->alloc_offset = addr - r->lo;
        out->avail = r->size - out->offset;
        out->alloc = r->alloc;
        out->cls = VK_MCLS_DEVICE;
        ok = 1;
    } else if (r && r->kind == POOL_VIRT) {
        uint64_t rel = addr - r->lo, k = rel / NVN_VPOOL_PAGE;
        if (k < r->npages && r->pt[k].phys) {
            PoolRec *ph = r->pt[k].phys;
            if (ph->dying) plat_inc64(&n_dying_resolves);
            uint64_t off = r->pt[k].off + rel % NVN_VPOOL_PAGE, end = r->pt[k].off + NVN_VPOOL_PAGE;
            for (uint64_t j = k + 1; j < r->npages && r->pt[j].phys == ph && r->pt[j].off == end; j++) end += NVN_VPOOL_PAGE;
            out->buffer = ph->buf;
            out->offset = out->alloc_offset = off;
            out->avail = end - off;
            out->alloc = ph->alloc;
            out->cls = VK_MCLS_DEVICE;
            ok = out->avail >= size;
            if (ok && !ph->used) plat_xchg32(&ph->used, 1);   // read first: the flag is only ever set
        }
    }
    if (ok && !r->used) plat_xchg32(&r->used, 1);
    plat_mutex_unlock_shared(&pool_lock);
    if (!ok) memset(out, 0, sizeof *out);
    return ok;
}

uint64_t vk_mem_gen(void) {
    return __atomic_load_n(&pool_gen, __ATOMIC_ACQUIRE) + __atomic_load_n(&mirror_gen, __ATOMIC_ACQUIRE);
}

int vk_mem_class_of(uint64_t addr) {
    VkMemSpan m;
    return vk_mem_resolve(addr, 1, &m) ? m.cls : VK_MCLS_NONE;
}

// ---------------------------------------------------------------- census
static volatile int64_t traffic[VK_MCLS_N][VK_MUSE_N];

static _Thread_local int64_t (*count_to)[VK_MUSE_N];

// Every caller is the replay (vk_exec*, under vk_sync_submit's lock), about ten adds per draw: one writer at a time, so
// a plain add, not a locked one. An add racing the census's reset may be lost. Threads recording chunks in parallel
// count into their own arrays (vk_mem_count_local), added with atomics once per chunk.
int vk_mem_counting = 1;

void vk_mem_count_add(int cls, int use, uint64_t bytes) {
    if ((unsigned)cls >= VK_MCLS_N || (unsigned)use >= VK_MUSE_N) return;
    if (count_to) count_to[cls][use] += (int64_t)bytes;
    else __atomic_store_n(&traffic[cls][use], __atomic_load_n(&traffic[cls][use], __ATOMIC_RELAXED) + (int64_t)bytes,
                          __ATOMIC_RELAXED);
}

void vk_mem_count_local(int64_t (*acc)[VK_MUSE_N]) { count_to = acc; }

void vk_mem_count_flush(int64_t (*acc)[VK_MUSE_N]) {
    for (int c = 0; c < VK_MCLS_N; c++)
        for (int u = 0; u < VK_MUSE_N; u++)
            if (acc[c][u]) __atomic_fetch_add(&traffic[c][u], acc[c][u], __ATOMIC_RELAXED), acc[c][u] = 0;
}

static void flag_names(uint32_t f, char *buf, size_t n) {
    static const char *const names[] = {"CPU_NO_ACCESS", "CPU_UNCACHED", "CPU_CACHED", "GPU_NO_ACCESS", "GPU_UNCACHED",
                                        "GPU_CACHED", "SHADER_CODE", "COMPRESSIBLE", "PHYSICAL", "VIRTUAL"};
    size_t k = 0;
    buf[0] = 0;
    for (int i = 0; i < 10; i++)
        if (f >> i & 1) k += (size_t)snprintf(buf + k, k < n ? n - k : 0, "%s%s", k ? "|" : "", names[i]);
    if (!k) snprintf(buf, n, "none");
}

// One line per (kind, flags) group of the live pools, then the bytes the replay bound or copied per frame by pool
// class since the previous census (the first one: since frame 1200). Logged at frame 1800 (in the world from the
// run-game saves), at frame 600, and with TOTK_TRACE=perf every 1800 frames.
static void dirty_frame(uint64_t frame);

static void mirror_log(uint64_t frame);
static void shadow_log(uint64_t frame);
static int dead_pending(void);
// Deferrals made off the recording thread while another thread recorded a submission (cmd_lock, defer), the newest
// one's stamp: the case the stamp from the recording start covers. In the census line and the device fault report.
static uint64_t n_cross_defer, cross_defer_tl;

static void vram_log(uint64_t frame);

static volatile uint64_t mirror_frame;   // the frame vk_mem_census last saw, for mirror_sync's log lines

void vk_mem_census(uint64_t frame) {
    mirror_frame = frame;
    static uint64_t window_start;
    if ((rt_trace & RT_TRACE_PERF) && frame % 600 == 0) vram_log(frame);
    if (vk_mem_census_on) dirty_frame(frame);
    if ((rt_trace & RT_TRACE_PERF) ? frame % 60 == 0 : frame == 600 || frame == 1800)
        mirror_log(frame), shadow_log(frame);   // mirror_log also logs the write-watch line
    if (frame == 1200) {   // loading is over: the first window starts here
        for (int c = 0; c < VK_MCLS_N; c++)
            for (int u = 0; u < VK_MUSE_N; u++) plat_xchg64(&traffic[c][u], 0);
        window_start = frame;
        return;
    }
    // Frame 600 as well: runs on slow machines end before 1800.
    if (frame != 600 && (frame % 1800 || !(frame == 1800 || (rt_trace & RT_TRACE_PERF)))) return;
    typedef struct { int kind; uint32_t flags; uint64_t n, bytes; } Group;
    Group g[64];
    int ng = 0;
    uint64_t total[4] = {0}, count[4] = {0};
    plat_mutex_lock_shared(&pool_lock);
    for (int i = 0; i < pool_index.n; i++) {
        const PoolRec *r = pool_index.e[i].buf;
        int j = 0;
        while (j < ng && (g[j].kind != r->kind || g[j].flags != r->flags)) j++;
        if (j == ng && ng < 64) g[ng++] = (Group){r->kind, r->flags, 0, 0};
        if (j < ng) g[j].n++, g[j].bytes += r->size;
        total[r->kind] += r->size, count[r->kind]++;
    }
    plat_mutex_unlock_shared(&pool_lock);
    rt_log("mem: census at frame %llu: import %llu pools %.1f MiB (%d without a GPU buffer), physical %llu pools %.1f MiB, "
           "virtual %llu pools %.1f MiB of address space; %llu objects deferred off the recording thread during a recording",
           (unsigned long long)frame, (unsigned long long)count[POOL_IMPORT], total[POOL_IMPORT] / 1048576.0,
           n_import_failures, (unsigned long long)count[POOL_PHYS], total[POOL_PHYS] / 1048576.0,
           (unsigned long long)count[POOL_VIRT], total[POOL_VIRT] / 1048576.0,
           (unsigned long long)__atomic_load_n(&n_cross_defer, __ATOMIC_RELAXED));
    // The baseline for the commit a crash report prints: a crash far above it points at growth during play.
    double proc, used, limit;
    plat_commit_info(&proc, &used, &limit);
    uint64_t room = vk_mem_host_room();
    rt_log("mem: commit at frame %llu: this process %.0f MB, the system %.0f of %.0f MB; room for device memory %s%.0f MiB",
           (unsigned long long)frame, proc, used, limit, room == UINT64_MAX ? "not counted " : "",
           room == UINT64_MAX ? 0.0 : room / 1048576.0);
    if (mem_heap_lazy()) {   // what the heap's first-use commits (memory.c heap_fault) cost and saved so far
        uint64_t nf, ns, hc, hs;
        mem_heap_lazy_stats(&nf, &ns, &hc, &hs);
        rt_log("mem: heap at frame %llu: %llu of %llu MiB committed, %llu first-use faults, %.1f ms in all",
               (unsigned long long)frame, (unsigned long long)(hc >> 20), (unsigned long long)(hs >> 20),
               (unsigned long long)nf, ns / 1e6);
    }
    // Per heap, what VMA holds (blocks, and the allocations inside them) beside what the driver counts for the process:
    // usage above VMA's blocks is the driver's own memory (pipelines, command buffers, descriptor pools).
    VkCtx *vc = vk_ctx();
    if (vc && vc->vma) {
        VmaBudget vb[VK_MAX_MEMORY_HEAPS];
        vmaGetHeapBudgets(vc->vma, vb);
        for (uint32_t h = 0; h < vc->mem_props.memoryHeapCount && h < VK_MAX_MEMORY_HEAPS; h++)
            rt_log("mem: heap %u (flags %#x) at frame %llu: vma %u blocks %.0f MiB, %u allocations %.0f MiB; driver usage "
                   "%.0f of %.0f MiB", h, vc->mem_props.memoryHeaps[h].flags, (unsigned long long)frame,
                   vb[h].statistics.blockCount, vb[h].statistics.blockBytes / 1048576.0, vb[h].statistics.allocationCount,
                   vb[h].statistics.allocationBytes / 1048576.0, vb[h].usage / 1048576.0, vb[h].budget / 1048576.0);
    }
    static const char *const kinds[] = {"", "import", "physical", "virtual"};
    for (int j = 0; j < ng; j++) {
        char f[160];
        flag_names(g[j].flags, f, sizeof f);
        rt_log("mem:   %s %#x %s: %llu pools, %.1f MiB", kinds[g[j].kind], g[j].flags, f, (unsigned long long)g[j].n,
               g[j].bytes / 1048576.0);
    }
    uint64_t frames = window_start && frame > window_start ? frame - window_start : frame;
    if (!vk_mem_counting) {   // TOTK_DRAWCUT on: the table holds nothing worth a line
        for (int c = 0; c < VK_MCLS_N; c++)
            for (int u = 0; u < VK_MUSE_N; u++) plat_xchg64(&traffic[c][u], 0);
        rt_log("mem: traffic not counted (TOTK_DRAWCUT on; =0 counts it)");
        window_start = frame;
        return;
    }
    static const char *const cls[] = {"", "host CPU_NO_ACCESS", "host CPU_UNCACHED", "host CPU_CACHED", "device", "scratch"};
    rt_log("mem: traffic per frame over %llu frames, MiB (bound ranges, not bytes read): class: vertex index uniform "
           "storage indirect copy-src gpu-write cpu-read", (unsigned long long)frames);
    for (int c = 1; c < VK_MCLS_N; c++) {
        double v[VK_MUSE_N];
        for (int u = 0; u < VK_MUSE_N; u++) v[u] = plat_xchg64(&traffic[c][u], 0) / 1048576.0 / (double)(frames ? frames : 1);
        rt_log("mem:   %s: %.2f %.2f %.2f %.2f %.3f %.2f %.2f %.3f", cls[c], v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
    }
    window_start = frame;
}

// TOTK_VRAM_LIMIT_MIB: pretend the device-local budget is at most this many MiB, so the paths that react to the budget
// can be driven on a card larger than the one a report came from. The driver knows nothing of it.
// TOTK_VRAM_LIMIT_FRAMES: the limit holds for this many frames only (vk_mem_census's count; 0: the whole run), so that
// the room the pools refused a mirror wait for comes back mid-session (mirror_retry_pass).
static uint64_t vram_limit(void) {
    static int64_t limit = -1;
    static uint64_t frames;
    if (limit < 0) {
        const char *s = cfg_get("TOTK_VRAM_LIMIT_MIB"), *f = cfg_get("TOTK_VRAM_LIMIT_FRAMES");
        frames = f && *f ? strtoull(f, NULL, 10) : 0;
        limit = s && *s ? (int64_t)strtoull(s, NULL, 10) << 20 : 0;
        if (limit) rt_log("mem: device-local budget limited to %lld MiB (TOTK_VRAM_LIMIT_MIB)%s", (long long)(limit >> 20),
                          frames ? " for the first frames (TOTK_VRAM_LIMIT_FRAMES)" : "");
    }
    return frames && mirror_frame >= frames ? 0 : (uint64_t)limit;
}

// Device memory that takes host memory. A UMA GPU's memory is the machine's RAM. On Windows the AMD driver charges
// device-local allocations to the process commit one to one (RX 9070: VRAM use and private bytes grew by the same
// 1164, 256 and 256 MiB), so on a 16 GB machine the commit limit is reached while the VRAM budget shows gigabytes free,
// and the driver then fails inside a call (#285: std::bad_alloc in amdvlk64.dll under gpl_link). Whether a discrete
// GPU's driver does so is measured once (vk_mem_host_probe), not assumed per vendor: an RTX 5080 log (#398) showed
// 10.4 GB of process commit at frame 1200, about what the RX 9070 holds with its VRAM counted. Linux overcommits, so
// there only a UMA GPU's physical memory counts (plat_mem_room).
enum { HB_NONE, HB_COMMIT, HB_UMA, HB_PROBE };
static int host_backed;
// Two lines in what the system can still give. The optional users of device memory (the headroom block, released
// textures) give way at room_reserve. Pool mirrors give way only at mirror_floor, below it: a mirror is the most
// valuable of them (a pool left imported is read over PCIe by every draw; #1525, 131 pools of 391 MiB refused, put
// the GPU frame at 126 ms on an RTX 4060 Laptop), the mirrors together are bounded by the imported pools, and a failed
// mirror allocation leaves the pool imported (mirror_create). Textures and the other allocations check no budget at
// all, so refusing mirrors at the full reserve saved nothing: #1525's system commit still grew by 452 MB.
// On a UMA GPU a mirror is physical RAM taken from the system, so there mirrors stop at the reserve as well.
static uint64_t room_reserve, mirror_floor;
static volatile uint64_t room_cached, room_ms;
// Mirror bytes allocated since room_cached was read: the room is queried at most every 250 ms and the first uses of a
// load make dozens of mirrors in that time, each of which would otherwise see the same room (mirror_create).
static uint64_t mirror_since;

// What the system can still give, before any reserve; UINT64_MAX when device memory takes no host memory.
static uint64_t host_room_raw(void) {
    if (!host_backed) return UINT64_MAX;
    uint64_t now = plat_now_ms(), at = __atomic_load_n(&room_ms, __ATOMIC_ACQUIRE);
    if (at && now - at < 250) return __atomic_load_n(&room_cached, __ATOMIC_RELAXED);   // a query costs a system call
    uint64_t commit, phys;
    plat_mem_room(&commit, &phys);
    // The game's heap commits on first use (memory.c, heap_fault): the part it has not touched yet is commit it can
    // still claim, which an eagerly committed heap had already taken. Its physical memory was never taken either way.
    uint64_t later = mem_heap_uncommitted();
    if (commit != UINT64_MAX) commit = commit > later ? commit - later : 0;
    uint64_t r = host_backed == HB_UMA && phys < commit ? phys : commit;
    __atomic_store_n(&mirror_since, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&room_cached, r, __ATOMIC_RELAXED);
    __atomic_store_n(&room_ms, now | 1, __ATOMIC_RELEASE);
    return r;
}

uint64_t vk_mem_host_room(void) {
    uint64_t r = host_room_raw();
    return r == UINT64_MAX ? r : r > room_reserve ? r - room_reserve : 0;
}

int vk_mem_uma(void) { return host_backed == HB_UMA; }

// A discrete GPU: one device-local allocation of HB_PROBE_SIZE, and the process commit before and after it. The driver
// charges it at allocation or not at all as far as this sees; one that charged only at first use would read as not
// counted, as before the probe. Another thread's allocation in between could only add, and half the size is the line.
#define HB_PROBE_SIZE (128ull << 20)
void vk_mem_host_probe(void) {
    VkCtx *c = vk_ctx();
    if (!c || host_backed != HB_PROBE) return;
    host_backed = HB_NONE;
    uint64_t commit, phys;
    plat_mem_room(&commit, &phys);
    if (commit == UINT64_MAX) return;   // no commit limit (Linux)
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < c->mem_props.memoryTypeCount && type == UINT32_MAX; i++)
        if ((c->mem_props.memoryTypes[i].propertyFlags & (VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) ==
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
            type = i;
    VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = HB_PROBE_SIZE,
                               .memoryTypeIndex = type};
    uint64_t r0, p0, r1, p1;
    VkDeviceMemory m;
    plat_process_memory(&r0, &p0);
    if (type == UINT32_MAX || !p0 || vkAllocateMemory(c->device, &ai, NULL, &m) != VK_SUCCESS) {
        rt_log("mem: device memory against system memory: not measured (no device-local type or allocation failed): not counted");
        return;
    }
    plat_process_memory(&r1, &p1);
    vkFreeMemory(c->device, m, NULL);
    int64_t d = (int64_t)(p1 - p0);
    host_backed = d >= (int64_t)HB_PROBE_SIZE / 2 ? HB_COMMIT : HB_NONE;
    rt_log("mem: device memory against system memory: %s (a %llu MiB device-local allocation took %.0f MiB of process "
           "commit), reserve %llu MiB (TOTK_MEM_RESERVE_MIB), pool mirrors down to %llu MiB (TOTK_MEM_MIRROR_FLOOR_MIB)",
           host_backed == HB_COMMIT ? "commit" : "not counted", (unsigned long long)(HB_PROBE_SIZE >> 20), d / 1048576.0,
           (unsigned long long)(room_reserve >> 20), (unsigned long long)(mirror_floor >> 20));
}

// The budget is at most the use plus what the system can still give beyond room_reserve, so the paths that react to
// VRAM pressure (released textures, the headroom block) react to a system short of memory too. The mirror refusal
// reads the device budget and the system's room apart (mirror_create).
static void host_cap(uint64_t used, uint64_t *budget) {
    uint64_t room = vk_mem_host_room();
    if (room == UINT64_MAX || used + room >= *budget) return;
    *budget = used + room ? used + room : 1;
    static volatile int32_t logged;
    if (!plat_xchg32(&logged, 1))
        rt_log("mem: system memory limits the device-local budget: %.0f MiB in use, %.0f MiB more beyond a reserve of "
               "%.0f MiB (logged once)", used / 1048576.0, room / 1048576.0, room_reserve / 1048576.0);
}

// The device-local use and budget as the driver (or the heap sizes) give them, TOTK_VRAM_LIMIT_MIB applied, the
// system's memory not counted.
static int vram_device(uint64_t *used, uint64_t *budget, int *exact) {
    VkCtx *c = vk_ctx();
    *used = *budget = 0, *exact = 0;
    if (!c) return 0;
    uint64_t limit = vram_limit();
    const VkPhysicalDeviceMemoryProperties *mp = &c->mem_props;
    if (c->has_memory_budget) {
        VkPhysicalDeviceMemoryBudgetPropertiesEXT b = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
        VkPhysicalDeviceMemoryProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2, .pNext = &b};
        vkGetPhysicalDeviceMemoryProperties2(c->phys, &p2);
        for (uint32_t h = 0; h < p2.memoryProperties.memoryHeapCount && h < VK_MAX_MEMORY_HEAPS; h++)
            if (p2.memoryProperties.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                *used += b.heapUsage[h], *budget += b.heapBudget[h];
        *exact = 1;
    } else {
        VmaBudget vb[VK_MAX_MEMORY_HEAPS];
        vmaGetHeapBudgets(c->vma, vb);
        for (uint32_t h = 0; h < mp->memoryHeapCount && h < VK_MAX_MEMORY_HEAPS; h++)
            if (mp->memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                *used += vb[h].statistics.blockBytes, *budget += mp->memoryHeaps[h].size;
    }
    if (limit && *budget > limit) *budget = limit;
    return *budget != 0;
}

int vk_mem_vram(uint64_t *used, uint64_t *budget, int *exact) {
    if (!vram_device(used, budget, exact)) return 0;
    host_cap(*used, budget);
    return 1;
}

// ---------------------------------------------------------------- page write generations
// Two-level table over the guest address space (below 2^39): 256 MiB chunks of 65,536 page generations, allocated
// when a page of the chunk is first stamped. 0 = never stamped.
#define GEN_CHUNK_SHIFT 28
#define GEN_PAGE_SHIFT 12
#define GEN_CHUNKS (RT_ADDRESS_LIMIT >> GEN_CHUNK_SHIFT)
#define GEN_PER_CHUNK (1u << (GEN_CHUNK_SHIFT - GEN_PAGE_SHIFT))
static uint32_t *gen_chunk[GEN_CHUNKS];
static uint32_t gen_now;                 // last generation handed out
static PlatMutex gen_lock = PLAT_MUTEX_INIT;
static uint64_t gen_pages[1024];
// The newest generation stamped on any page of each 2 MiB region (the write-watch snapshot regions below): the mirror
// sync skips regions with nothing newer than its pool's mirror.
#define REG_SHIFT 21
static uint32_t reg_max[RT_ADDRESS_LIMIT >> REG_SHIFT];

// Every write-watch query of the generation table (gen_lock held exclusively): calls, bytes and time since the last
// mirror summary, all consumers together; the queries that found written pages (they also flush TLBs) apart.
static uint64_t ww_calls, ww_bytes, ww_ticks, ww_dirty_calls, ww_dirty_ticks, ww_pages;

// A full answer (all of gen_pages) may have left written pages: the loops below ask again from just past the last
// page reported, not from the start of the range. GetWriteWatch and PAGEMAP_SCAN list pages in address order and the
// reset clears only those listed (gfx_abi_probe.c check_write_watch, "max 2"), so every page before the last one
// reported is either stamped or was written after the query, which keeps its OS bit for the next query, as any write
// landing after the loop does. Asking from the start again rescanned the whole range once per 1024 pages: quadratic on
// a large freshly written range.
static int ww_next(uint64_t n, uint64_t *lo) {
    if (n < sizeof gen_pages / sizeof *gen_pages) return 0;
    *lo = gen_pages[n - 1] + (1ull << GEN_PAGE_SHIFT);
    return 1;
}

static uint64_t ww_query(uint64_t addr, uint64_t size, int *complete) {
    uint64_t t0 = qpc();
    uint64_t n = mem_written_pages_ex(addr, size, gen_pages, sizeof gen_pages / sizeof *gen_pages, complete);
    uint64_t dt = qpc() - t0;
    ww_ticks += dt, ww_calls++, ww_bytes += size;
    if (n && n != UINT64_MAX) ww_dirty_calls++, ww_dirty_ticks += dt, ww_pages += n;
    return n;
}

// Frozen regions: a 2 MiB region whose pages nothing wrote for freeze_idle submissions is made read-only
// (memory.c mem_freeze), and write-watch queries skip it until a write or a file read thaws it. Most of the pool memory
// the mirror and the texture checks cover is static (meshes, textures), and a query costs about 1 us per MiB (4-5 on an
// 8th-gen i7), so this keeps the queries to the regions the CPU writes. The region need not lie wholly in pools: NVN
// pools are small and not 2 MiB aligned, so most regions also hold other guest memory, and a rule that refused those
// left 340 of 436 queried MiB a frame unfrozen in town although nothing had written them for 300 submissions. The
// other memory is safe to freeze for the same reason pools are: the only kernel writes into guest memory are file
// reads, which thaw their buffer first (fs_host.c, romfs.c), and every user-mode write faults and thaws.
#define FREEZE_PER_SUB 32
static int freeze_idle;                       // 0: off
static uint32_t ww_ep = 1;                    // gen_lock: the submission being recorded (vk_mem_mirror_begin)
static uint32_t reg_last[RT_ADDRESS_LIMIT >> REG_SHIFT];    // gen_lock: ww_ep of the region's last stamp
static uint32_t reg_tried[RT_ADDRESS_LIMIT >> REG_SHIFT];   // gen_lock: ww_ep of its last freeze candidacy
static uint32_t *fcand;                       // gen_lock: regions to try at the next freeze pass
static int nfcand, cfcand;
static uint64_t n_frz_refused;                // gen_lock: candidates mem_freeze refused
// Regions the GPU writes. Storage-buffer stores, buffer copies and fills land in imported guest memory, directly (import
// mode) or through a pool's mirror that vk_mem_mirror_end copies or merges into the imported buffer. They are not CPU
// writes: no fault thaws the region and no write-watch bit is set, so a region only the GPU writes looked idle, was
// frozen, and the GPU went on writing pages the CPU side had made read-only. LAS Recomp never changes the protection of
// imported memory: on NVIDIA, VirtualProtect on pages imported with VK_EXT_external_memory_host left the GPU reading
// wrong data (runtime/nvn/vulkan/exec.c, the comment on its write watch); a GPU write there is the likely cause of the
// device faults "write invalid" at a page of guest memory on NVIDIA (#788, #802). reg_gpu holds the timeline value of
// the newest submission that writes into the region (gpu_writes): freeze_pass leaves the region alone until the GPU is
// past that value, and a frozen region is thawed when a write into it is recorded.
static uint64_t reg_gpu[RT_ADDRESS_LIMIT >> REG_SHIFT];   // replay thread
static volatile int64_t n_frz_gpu, n_thaw_gpu;   // freeze candidates kept for a GPU write; thaws for one (mirror_log)

static uint32_t *gen_slot(uint64_t page_addr, int create) {
    uint64_t ci = page_addr >> GEN_CHUNK_SHIFT;
    if (ci >= GEN_CHUNKS) return NULL;
    if (!gen_chunk[ci]) {
        if (!create) return NULL;
        gen_chunk[ci] = calloc(GEN_PER_CHUNK, sizeof(uint32_t));
        if (!gen_chunk[ci]) rt_fatal("vk: out of memory for page generations");
    }
    return &gen_chunk[ci][(page_addr >> GEN_PAGE_SHIFT) & (GEN_PER_CHUNK - 1)];
}

// gen_lock held exclusively; g is the newest generation handed out.
static void stamp_page(uint64_t a, uint32_t g) {
    uint32_t *s = gen_slot(a, 1);
    if (!s) return;
    *s = g;
    reg_max[a >> REG_SHIFT] = g;
    reg_last[a >> REG_SHIFT] = ww_ep;
}

static void stamp_range(uint64_t lo, uint64_t hi, uint32_t g) {
    for (uint64_t a = lo; a < hi; a += 1ull << GEN_PAGE_SHIFT) stamp_page(a, g);
}

typedef struct { uint64_t lo, hi; } GStamp;
static GStamp *gstamp, *gdrain;
static int ngstamp, cgstamp, cgdrain;
static volatile int32_t gstamp_n;
static PlatMutex gstamp_lock = PLAT_MUTEX_INIT;   // taken after gen_lock

static void gen_drain(void) {   // gen_lock held exclusively
    if (!__atomic_load_n(&gstamp_n, __ATOMIC_ACQUIRE)) return;
    // Double-buffered swap under gstamp_lock so vk_guest_written never waits behind stamp_range loops.
    plat_mutex_lock(&gstamp_lock);
    GStamp *a = gstamp;
    int n = ngstamp, cap = cgstamp;
    gstamp = gdrain, cgstamp = cgdrain, ngstamp = 0;
    gdrain = a, cgdrain = cap;
    __atomic_store_n(&gstamp_n, 0, __ATOMIC_RELEASE);
    plat_mutex_unlock(&gstamp_lock);
    for (int i = 0; i < n; i++) stamp_range(a[i].lo, a[i].hi, ++gen_now);
}

static void gen_lock_x(void) {
    plat_mutex_lock(&gen_lock);
    gen_drain();
}

static void gen_lock_s(void) {
    for (;;) {
        plat_mutex_lock_shared(&gen_lock);
        if (!__atomic_load_n(&gstamp_n, __ATOMIC_ACQUIRE)) return;
        plat_mutex_unlock_shared(&gen_lock);
        gen_lock_x();
        plat_mutex_unlock(&gen_lock);
    }
}

void vk_guest_written(uint64_t addr, uint64_t size) {
    if (!size || nvn_gpu_only(addr)) return;
    uint64_t lo = addr & ~0xfffull, hi = (addr + size + 0xfff) & ~0xfffull;
    if (plat_mutex_trylock(&gen_lock)) {
        gen_drain();
        stamp_range(lo, hi, ++gen_now);
        plat_mutex_unlock(&gen_lock);
        return;
    }
    plat_mutex_lock(&gstamp_lock);
    if (ngstamp && gstamp[ngstamp - 1].lo == lo && gstamp[ngstamp - 1].hi == hi) {
        plat_mutex_unlock(&gstamp_lock);
        return;
    }
    if (ngstamp == cgstamp) grow((void **)&gstamp, &cgstamp, sizeof *gstamp);
    gstamp[ngstamp++] = (GStamp){lo, hi};
    __atomic_store_n(&gstamp_n, ngstamp, __ATOMIC_RELEASE);
    plat_mutex_unlock(&gstamp_lock);
}

// gen_lock held (shared or exclusive). Both direct queries and snapshots stamp pages through stamp_page. Skip a clean
// 2 MiB region in one read; a newer neighbour outside the query only triggers a scan of the pages inside [lo, hi).
// Adapted from xc2-recomp 81f8adc (MIT).
static int pages_changed(uint64_t lo, uint64_t hi, uint32_t since) {
    if (hi > RT_ADDRESS_LIMIT) hi = RT_ADDRESS_LIMIT;   // gen_slot is NULL beyond this point
    while (lo < hi) {
        uint64_t r = lo >> REG_SHIFT, end = (r + 1) << REG_SHIFT;
        if (end > hi) end = hi;
        if (reg_max[r] > since) {
            for (uint64_t a = lo; a < end; a += 1ull << GEN_PAGE_SHIFT) {
                const uint32_t *s = gen_slot(a, 0);
                if (s && *s > since) return 1;
            }
        }
        lo = end;
    }
    return 0;
}

int vk_mem_changed(uint64_t addr, uint64_t size, uint32_t since, uint32_t *now) {
    if (!size) { *now = since; return 0; }
    uint64_t lo = addr & ~0xfffull, hi = (addr + size + 0xfff) & ~0xfffull;
    gen_lock_x();
    uint32_t g = ++gen_now;
    int tracked = 1, frozen = 1;
    for (uint64_t a = lo & ~((1ull << REG_SHIFT) - 1); a < hi && frozen; a += 1ull << REG_SHIFT) frozen = mem_frozen(a);
    for (uint64_t q = lo; !frozen && q < hi;) {
        int complete;
        uint64_t n = ww_query(q, hi - q, &complete);
        if (n == UINT64_MAX) { tracked = 0; break; }
        for (uint64_t k = 0; k < n; k++) stamp_page(gen_pages[k], g);
        if (!complete) { tracked = 0; break; }
        if (!ww_next(n, &q)) break;   // a full answer may have left pages for the next call
    }
    int changed = tracked && pages_changed(lo, hi, since);
    plat_mutex_unlock(&gen_lock);
    *now = g;
    return tracked ? changed : -1;
}

// Write-watch snapshots per submission: the guest address space in 2 MiB regions, each queried at most once per epoch
// (a guest submission), at the first check that covers it. A query costs about 1.3 us plus 0.55 us per MiB, so one per
// region instead of one per texture. The snapshot only adds observations to the generation table: a page written
// before it carries a generation newer than any check before it, and a page written after it keeps its OS bit until
// the next query over it (at the latest the next epoch's snapshot).
#define SNAP_SHIFT 21
#define SNAP_REGIONS (RT_ADDRESS_LIMIT >> SNAP_SHIFT)
static uint32_t snap_at[SNAP_REGIONS];      // epoch of the region's last snapshot; 0 never
static uint8_t snap_untracked[SNAP_REGIONS];
static uint64_t n_snap_checks, n_snap_calls, n_snap_untracked;

// gen_lock held exclusively. Queries the regions r0..r1 that were not snapped in epoch, one query per run of them;
// returns the number of queries.
static uint64_t snap_regions(uint64_t r0, uint64_t r1, uint32_t epoch) {
    uint32_t g = 0;
    uint64_t calls = 0;
    for (uint64_t r = r0; r <= r1;) {
        if (snap_at[r] == epoch) { r++; continue; }
        if (mem_frozen(r << SNAP_SHIFT)) {   // nothing in it changed since its freeze
            snap_untracked[r] = 0;
            __atomic_store_n(&snap_at[r], epoch, __ATOMIC_RELEASE);   // last: vk_mem_snap_clean
            r++;
            continue;
        }
        uint64_t k = r;   // one query over a run of regions not seen in this epoch
        while (k + 1 <= r1 && snap_at[k + 1] != epoch && !mem_frozen((k + 1) << SNAP_SHIFT)) k++;
        uint64_t a = r << SNAP_SHIFT, b = (k + 1) << SNAP_SHIFT;
        int tracked = 1;
        if (!g) g = ++gen_now;
        for (uint64_t q = a; q < b;) {
            int complete;
            uint64_t n = ww_query(q, b - q, &complete);
            if (n == UINT64_MAX) { tracked = 0; break; }
            for (uint64_t j = 0; j < n; j++) stamp_page(gen_pages[j], g);
            if (!complete) { tracked = 0; break; }
            if (!ww_next(n, &q)) break;
        }
        calls++;
        for (uint64_t j = r; j <= k; j++) {
            snap_untracked[j] = (uint8_t)!tracked;
            __atomic_store_n(&snap_at[j], epoch, __ATOMIC_RELEASE);   // after the stamps: vk_mem_snap_clean
            if (tracked && freeze_idle && ww_ep - reg_last[j] >= (uint32_t)freeze_idle &&
                ww_ep - reg_tried[j] >= (uint32_t)freeze_idle) {
                reg_tried[j] = ww_ep;
                if (nfcand == cfcand) grow((void **)&fcand, &cfcand, sizeof *fcand);
                fcand[nfcand++] = (uint32_t)j;
            }
        }
        r = k + 1;
    }
    return calls;
}

int vk_mem_changed_snap(uint64_t addr, uint64_t size, uint32_t since, uint32_t epoch, uint32_t *now) {
    if (!size) { *now = since; return 0; }
    uint64_t lo = addr & ~0xfffull, hi = (addr + size + 0xfff) & ~0xfffull;
    uint64_t r0 = lo >> SNAP_SHIFT, r1 = (hi - 1) >> SNAP_SHIFT;
    if (!epoch || r1 >= SNAP_REGIONS) return vk_mem_changed(addr, size, since, now);
    int excl = 0;
    gen_lock_s();
    for (uint64_t r = r0; r <= r1; r++)
        if (snap_at[r] != epoch) { excl = 1; break; }
    if (excl) {
        plat_mutex_unlock_shared(&gen_lock);
        gen_lock_x();
        n_snap_calls += snap_regions(r0, r1, epoch);
    }
    int untracked = 0;
    for (uint64_t r = r0; r <= r1; r++) untracked |= snap_untracked[r];
    int changed = !untracked && pages_changed(lo, hi, since);
    *now = gen_now;   // every observation so far is in the table
    __atomic_add_fetch(&n_snap_checks, 1, __ATOMIC_RELAXED);
    if (untracked) __atomic_add_fetch(&n_snap_untracked, 1, __ATOMIC_RELAXED);
    if (excl) plat_mutex_unlock(&gen_lock);
    else plat_mutex_unlock_shared(&gen_lock);
    return untracked ? -1 : changed;
}

// TOTK_TEXCHK_PUSH (vk_exec_draw.c tex_info_lookup): whether the 2 MiB regions r0 .. r0+n-1 were snapped in epoch,
// are write-watched and carry no page stamped after since, without the lock. A stamp is written under gen_lock before
// snap_regions publishes the region's snap_at with release, so a reader that loads snap_at == epoch with acquire sees
// every stamp of that snapshot in reg_max; reg_max only grows (every stamp is the newest generation). A stamp racing
// this read lands after it, as it would after a locked check made at this moment, and the next submission sees it.
// Returns VK_SNAP_CLEAN or the first reason a check is needed.
int vk_mem_snap_clean(uint32_t r0, uint32_t n, uint32_t since, uint32_t epoch) {
    if ((uint64_t)r0 + n > SNAP_REGIONS) return VK_SNAP_UNSNAPPED;
    if (__atomic_load_n(&gstamp_n, __ATOMIC_ACQUIRE)) return VK_SNAP_WRITTEN;
    for (uint32_t r = r0; r < r0 + n; r++) {
        if (__atomic_load_n(&snap_at[r], __ATOMIC_ACQUIRE) != epoch) return VK_SNAP_UNSNAPPED;
        if (__atomic_load_n(&snap_untracked[r], __ATOMIC_RELAXED)) return VK_SNAP_UNTRACKED;
        if (__atomic_load_n(&reg_max[r], __ATOMIC_RELAXED) > since) return VK_SNAP_WRITTEN;
    }
    return VK_SNAP_CLEAN;
}

uint32_t vk_mem_gen_now(void) { return __atomic_load_n(&gen_now, __ATOMIC_ACQUIRE); }

uint32_t vk_mem_newest(uint64_t addr, uint64_t size) {
    uint64_t lo = addr & ~0xfffull, hi = (addr + size + 0xfff) & ~0xfffull;
    uint32_t m = 0;
    gen_lock_s();
    for (uint64_t a = lo; a < hi && a < RT_ADDRESS_LIMIT; a += 1ull << GEN_PAGE_SHIFT) {
        const uint32_t *s = gen_slot(a, 0);
        if (s && *s > m) m = *s;
    }
    plat_mutex_unlock_shared(&gen_lock);
    return m;
}

void vk_mem_snap_stats(uint64_t *checks, uint64_t *calls, uint64_t *untracked) {
    *checks = __atomic_exchange_n(&n_snap_checks, 0, __ATOMIC_RELAXED);
    *calls = __atomic_exchange_n(&n_snap_calls, 0, __ATOMIC_RELAXED);
    *untracked = __atomic_exchange_n(&n_snap_untracked, 0, __ATOMIC_RELAXED);
}

// ---------------------------------------------------------------- dirty census (TOTK_TRACE=perf)
// What a device-local mirror of the buffer-bound pools would upload. The replay notes every
// imported pool it binds as a vertex, index, uniform, storage or indirect buffer (vk_mem_bound_note). At the start of
// each submit one write-watch query per run of such pools stamps the pages written since with a new generation, in the
// shared generation table (no second consumer of the OS bits: texture checks see the stamps), and the pages of those
// pools are counted:
// - eager: pages stamped after the previous submit's scan, in every buffer-bound pool (upload at every submit);
// - lazy: pages stamped after the pool's previous count, in pools the previous submit bound (upload when bound);
// - first use: the size of a pool the first time it is bound (a mirror copies the whole pool then).
// Classes: CPU_CACHED, CPU_UNCACHED, other (CPU_NO_ACCESS). Logged as `mem: dirty` every 60 frames.
#define DIRTY_UNSYNCED UINT32_MAX
#define DIRTY_GAP 0x100000ull   // pools closer than this share one query (the gap's pages are stamped too)
#define DIRTY_WIN 60
enum { DC_CACHED, DC_UNC, DC_OTHER, DC_N };
typedef struct {
    uint64_t eager[DC_N], lazy[DC_N], first[DC_N];
    uint64_t submits, queries, scan_ns, sub_max, frames;
} DirtyAcc;
static uint32_t dirty_sub = 1, dirty_gen;   // submit lock: the current submit number, generation of the last scan
static uint64_t first_pending[DC_N], ever_n[DC_N], ever_bytes[DC_N];   // submit lock
static PoolRec **dlist;                     // submit lock: the buffer-bound pools of a scan
static int dcap;
static PlatMutex dirty_lock = PLAT_MUTEX_INIT;   // everything below
static DirtyAcc dfr, dwin;                  // this frame, this window
static uint32_t dwin_kib[DIRTY_WIN][DC_N];  // eager KiB of each frame of the window
static uint64_t live_n[DC_N], live_bytes[DC_N], live_untracked, ever_snap_n[DC_N], ever_snap_bytes[DC_N];

static int dc_class(const PoolRec *r) {
    int c = rec_class(r);
    return c == VK_MCLS_HOST_CACHED ? DC_CACHED : c == VK_MCLS_HOST_UNC ? DC_UNC : DC_OTHER;
}

void vk_mem_bound_note(void *pool) {
    PoolRec *r = pool;
    if (r->bound_sub == dirty_sub) return;
    r->bound_sub = dirty_sub;
    if (r->bufbound) return;
    r->bufbound = 1, r->synced_gen = DIRTY_UNSYNCED;
    int k = dc_class(r);
    ever_n[k]++, ever_bytes[k] += r->size, first_pending[k] += r->size;
}

static uint64_t page_lo(const PoolRec *r) { return r->lo & ~0xfffull; }
static uint64_t page_hi(const PoolRec *r) { return (r->lo + r->size + 0xfff) & ~0xfffull; }

// gen_lock held exclusively. 0: the range is not write-watched.
static int query_stamp(uint64_t lo, uint64_t hi, uint32_t g) {
    for (uint64_t q = lo; q < hi;) {
        int complete;
        uint64_t n = ww_query(q, hi - q, &complete);
        if (n == UINT64_MAX) return 0;
        for (uint64_t k = 0; k < n; k++) stamp_page(gen_pages[k], g);
        if (!complete) return 0;   // stamped pages count; unscanned rest falls back as untracked
        if (!ww_next(n, &q)) return 1;
    }
    return 1;
}

// ---------------------------------------------------------------- TOTK_SYNC_AHEAD=check (vk_ahead.c)
int vk_mem_span_inplace(const VkMemSpan *sp) {
    const PoolRec *r = sp->pool;
    if (!r || sp->alloc || r->kind != POOL_IMPORT || r->smap) return 0;
    return sp->buffer == r->buf ? 1 : r->mbuf && sp->buffer == r->mbuf ? 2 : 0;
}

uint32_t vk_mem_ahead_observe(const uint64_t (*iv)[2], int n, uint8_t *untracked) {
    gen_lock_x();
    uint32_t g = ++gen_now;
    for (int i = 0; i < n; i++) {
        uint64_t lo = iv[i][0] & ~0xfffull, hi = (iv[i][1] + 0xfff) & ~0xfffull;
        int frozen = hi > lo && hi <= RT_ADDRESS_LIMIT;   // a frozen region changed in no page since its freeze
        for (uint64_t a = lo & ~((1ull << REG_SHIFT) - 1); a < hi && frozen; a += 1ull << REG_SHIFT) frozen = mem_frozen(a);
        untracked[i] = (uint8_t)(!frozen && (hi <= lo || hi > RT_ADDRESS_LIMIT || !query_stamp(lo, hi, g)));
    }
    g = gen_now;
    plat_mutex_unlock(&gen_lock);
    return g;
}

uint64_t vk_mem_ahead_written(uint64_t lo, uint64_t hi, uint32_t since, void (*fn)(uint64_t, uint64_t, void *),
                              void *arg) {
    uint64_t bytes = 0;
    if (hi <= lo || hi > RT_ADDRESS_LIMIT) return 0;
    gen_lock_s();
    for (uint64_t r = lo >> REG_SHIFT; r <= (hi - 1) >> REG_SHIFT; r++) {
        if (reg_max[r] <= since) continue;
        uint64_t a = r << REG_SHIFT > lo ? r << REG_SHIFT : lo & ~0xfffull;
        uint64_t b = (r + 1) << REG_SHIFT < hi ? (r + 1) << REG_SHIFT : hi;
        const uint32_t *ch = gen_chunk[a >> GEN_CHUNK_SHIFT];   // a 2 MiB region lies in one chunk
        if (!ch) continue;
        for (uint64_t x = a; x < b; x += 1ull << GEN_PAGE_SHIFT) {
            if (ch[(x >> GEN_PAGE_SHIFT) & (GEN_PER_CHUNK - 1)] <= since) continue;
            uint64_t s = x > lo ? x : lo, e = x + (1ull << GEN_PAGE_SHIFT) < hi ? x + (1ull << GEN_PAGE_SHIFT) : hi;
            if (fn) fn(s, e, arg);
            bytes += e - s;
        }
    }
    plat_mutex_unlock_shared(&gen_lock);
    return bytes;
}

int vk_mem_pool_info(uint64_t addr, uint64_t *lo, uint64_t *size, uint32_t *flags, int *mirrored) {
    plat_mutex_lock_shared(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, (uintptr_t)addr, 1);
    const PoolRec *r = e ? e->buf : NULL;
    if (r) *lo = r->lo, *size = r->size, *flags = r->flags, *mirrored = r->mstate == MS_ON;
    plat_mutex_unlock_shared(&pool_lock);
    return r != NULL;
}

// ---------------------------------------------------------------- shadow storage
// Where importing guest memory costs too much (Linux: re-protecting pages that amdgpu imported as a userptr
// invalidates the buffer, about 1.3 ms per 16 MiB at the next submit, and the import's write pinning clears the
// write watch), a CPU-visible pool gets a host-visible buffer of its own instead, at the offsets the import would have:
// - CPU -> shadow: right before each submit (vk_mem_shadow_sync), the pools the replay resolved since the last one are
//   queried for written pages; pages stamped after a pool's sgen are copied in by the CPU.
// - GPU -> guest: the replay notes each GPU write into CPU-visible memory at record time (vk_mem_gpu_pending).
//   The fence callback (vk_gpu_written) copies the changed words back unless the game's invalidate already
//   took them after the writing part finished (shadow_read_part).
// Both directions go word by word while a write is pending, as the write-back merge does for imported pools: TotK's
// particle emitters write a new particle's whole record into a free slot of a buffer the simulation shaders update
// every frame, so that buffer is always pending. A whole-range copy back put the shadow's stale words over the fresh
// spawns, and a CPU copy that skipped pending ranges never let them reach the GPU: falling rain showed only its
// splashes. Each pending range keeps a base, the words guest memory and the shadow last agreed on (the shadow's bytes
// when the range became pending). The CPU copy takes the words where guest memory differs from the base; the fence
// copy back takes the words where the shadow differs from it. A word both changed takes the GPU's. TOTK_WB_MERGE=0
// skips the pending ranges in the CPU copy and copies them back whole, as before.
// TOTK_SHADOW=1/0 (shadow in totk.ini) forces the mode on or off; the default is on for Linux and Wine.
typedef struct {
    uint64_t lo, hi;
    uint8_t *base;
    int refs, published;    // published: the first callback's result has already reached guest memory
    uint64_t fence, part;   // part 0: only the submission fence can publish it
    PoolRec *pool;
} SRange;
static int shadow_parts;
static PlatMutex shadow_lock = PLAT_MUTEX_INIT;   // after mirror_lock and pool_lock; before gen_lock
static uint64_t shadow_sync_part;                 // shadow_lock: part_sem value the active vk_mem_shadow_sync precedes (0 outside)
static PoolRec **stouch;                          // shadow_lock: pools resolved since the last sync
static int nstouch, cstouch;
static SRange *spend;                             // shadow_lock: distinct GPU writes recorded and not copied back yet
static int nspend, cspend;
static int64_t s_live_n, s_live_bytes;            // shadow_lock
static uint64_t s_syncs, s_copied, s_queries, s_untracked, s_wb_bytes, s_ticks;   // shadow_lock: since the last log

// TOTK_SHADOW_DEFER (with TOTK_SYNC_AHEAD): a shadow update the CPU must not write yet is queued instead and executed
// by the GPU, in queue order, at the start of the prologue of the part submitted next (vk_mem_shadow_prologue).
// defer_on: the switch is on. sdefer_now: the pool being synced is deferred, and sdefer_fence the value its copies
// belong to. Replay thread (sub_lock): the queue.
typedef struct { PoolRec *r; uint64_t addr, len; } DRange;
static int defer_on;
static int sdefer_now;
static uint64_t sdefer_fence;
static DRange *dq;                                // guest ranges to copy into their pools' shadows
static int ndq, cdq;
static uint64_t s_defer_pools, s_defer_bytes, s_defer_copies, s_wait_ticks, s_waits;   // shadow_lock: since the last log

static int shadow_pool(VkCtx *c, PoolRec *r, uint64_t addr, uint64_t size) {
    r->import_lo = addr & ~0xfffull;
    r->import_hi = (addr + size + 0xfff) & ~0xfffull;
    uint64_t n = r->import_hi - r->import_lo;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = pool_usage(c),
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    // Cached where the device has it: the fence copies read it back on the CPU.
    VmaAllocationCreateInfo ai = {.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT,
                                  .requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                  .preferredFlags = VK_MEMORY_PROPERTY_HOST_CACHED_BIT};
    VmaAllocationInfo info;
    VkResult res = vmaCreateBuffer(c->vma, &bi, &ai, &r->buf, &r->salloc, &info);
    if (res != VK_SUCCESS) {
        rt_log("vk: pool %#llx+%#llx: shadow allocation failed (%d)", (unsigned long long)addr, (unsigned long long)size,
               (int)res);
        r->buf = VK_NULL_HANDLE, r->salloc = NULL;
        return 0;
    }
    r->smap = info.pMappedData;
    gen_lock_x();
    r->sgen = gen_now;   // the copy below holds every write stamped so far; later stamps are copied again
    plat_mutex_unlock(&gen_lock);
    memcpy(r->smap, (const void *)(uintptr_t)r->import_lo, n);
    plat_mutex_lock(&shadow_lock);
    s_live_n++, s_live_bytes += (int64_t)n;
    plat_mutex_unlock(&shadow_lock);
    plat_inc32(&n_imports);
    return 1;
}

static void shadow_touch(PoolRec *r) {
    plat_mutex_lock(&shadow_lock);
    if (!r->stouched) {
        if (nstouch == cstouch) grow((void **)&stouch, &cstouch, sizeof *stouch);
        stouch[nstouch++] = r;
        r->stouched = 1;
    }
    plat_mutex_unlock(&shadow_lock);
}

// vk_pool_fini, after the pool left the index: off the touched list before its record goes.
static void shadow_forget(PoolRec *r) {
    plat_mutex_lock(&shadow_lock);
    for (int i = 0; i < nstouch; i++)
        if (stouch[i] == r) { stouch[i] = stouch[--nstouch]; break; }
    s_live_n--, s_live_bytes -= (int64_t)(r->import_hi - r->import_lo);
    plat_mutex_unlock(&shadow_lock);
}

// TOTK_WB_MERGE: the write-back merge of mirrors (wb_merge_record) and the word merge of the shadow's pending ranges.
static int merge_on = -1;
static int merge_wanted(void) {
    if (merge_on < 0) {
        merge_on = cfg_bool("TOTK_WB_MERGE");
        rt_log("mem: write-back merge %s (TOTK_WB_MERGE)", merge_on ? "on" : "off");
    }
    return merge_on;
}

// The word at byte offset i of p's n bytes; a last word shorter than 4 bytes reads as zero-extended. The common case
// is a fixed 4-byte load: a memcpy of variable size is a library call per word.
static uint32_t word_at(const uint8_t *p, uint64_t i, uint64_t n) {
    uint32_t v = 0;
    if (n - i >= 4) memcpy(&v, p + i, 4);
    else memcpy(&v, p + i, n - i);
    return v;
}

// A run of differing words from *at on, as byte offsets [*at, *end) of x and y (n bytes, the last word may be shorter);
// 0 when none is left.
static int diff_run(const uint8_t *x, const uint8_t *y, uint64_t n, uint64_t *at, uint64_t *end) {
    uint64_t i = *at;
    while (i + 64 <= n && !memcmp(x + i, y + i, 64)) i += 64;   // most words are equal: skip them a block at a time
    while (i < n && word_at(x, i, n) == word_at(y, i, n)) i += 4;
    if (i >= n) return 0;
    uint64_t j = i + 4;
    while (j < n && word_at(x, j, n) != word_at(y, j, n)) j += 4;
    *at = i, *end = j < n ? j : n;
    return 1;
}

// The pending ranges with a base over a guest range, found once per merge rather than once per differing run: the
// game's particle buffers differ in many short runs, and about a hundred ranges are pending at a time. n < 0: more than
// BASES_NEAR, every range is checked.
#define BASES_NEAR 16
typedef struct { int n, at[BASES_NEAR]; } BaseSet;

// shadow_lock held: the pending ranges with a base over guest [a, b). Valid while spend is unchanged.
static void bases_over(uint64_t a, uint64_t b, BaseSet *s) {
    s->n = 0;
    for (int i = 0; i < nspend; i++) {
        if (!spend[i].base || spend[i].lo >= b || spend[i].hi <= a) continue;
        if (s->n == BASES_NEAR) { s->n = -1; return; }
        s->at[s->n++] = i;
    }
}

// shadow_lock held: src's bytes become guest [a, b) in p's base, where they overlap.
static void base_put(SRange *p, uint64_t a, uint64_t b, const uint8_t *src) {
    if (!p->base || p->lo >= b || p->hi <= a) return;
    // Keep p->part when this CPU update runs in the prologue before p's own part (shadow_sync_part <= p->part):
    // that copy lands in the shadow before p executes on the GPU, so p->base still matches pre-write state.
    if (!shadow_sync_part || p->part < shadow_sync_part) p->part = 0;
    uint64_t x = a > p->lo ? a : p->lo, y = b < p->hi ? b : p->hi;
    memcpy(p->base + (x - p->lo), src + (x - a), y - x);
}

// shadow_lock held: src's bytes become guest [a, b) in the base of every pending range over them; s holds those
// ranges for a span that contains [a, b).
static void base_set(const BaseSet *s, uint64_t a, uint64_t b, const uint8_t *src) {
    if (s->n < 0) {
        for (int i = 0; i < nspend; i++) base_put(&spend[i], a, b, src);
        return;
    }
    for (int k = 0; k < s->n; k++) base_put(&spend[s->at[k]], a, b, src);
}

static void shadow_put(PoolRec *r, uint64_t a, uint64_t b);

// shadow_lock held: the words of guest [a, b), inside pending range p, that differ from p's base go into the shadow.
static void shadow_merge(PoolRec *r, uint64_t a, uint64_t b, const SRange *p) {
    const uint8_t *g = (const uint8_t *)(uintptr_t)a;
    uint64_t x = 0, y;
    BaseSet bs;
    bases_over(a, b, &bs);
    while (diff_run(g, p->base + (a - p->lo), b - a, &x, &y)) {
        base_set(&bs, a + x, a + y, g + x);
        shadow_put(r, a + x, a + y);
        x = y;
    }
}

// shadow_lock held: copies guest [a, b) into the shadow; the bytes of GPU writes not copied back yet (spend from index
// i on) only where the CPU changed them.
static void shadow_copy(PoolRec *r, uint64_t a, uint64_t b, int i) {
    for (; i < nspend; i++)
        if (spend[i].lo < b && spend[i].hi > a) {
            if (spend[i].lo > a) shadow_copy(r, a, spend[i].lo, i + 1);
            if (spend[i].hi < b) shadow_copy(r, spend[i].hi, b, i + 1);
            if (spend[i].base)
                shadow_merge(r, a > spend[i].lo ? a : spend[i].lo, b < spend[i].hi ? b : spend[i].hi, &spend[i]);
            return;
        }
    shadow_put(r, a, b);
}

// shadow_lock held: guest [a, b) into the shadow.
static void shadow_put(PoolRec *r, uint64_t a, uint64_t b) {
    if (sdefer_now) {   // the GPU copies it later: the bytes are read from guest memory when the prologue is recorded
        if (ndq == cdq) grow((void **)&dq, &cdq, sizeof *dq);
        dq[ndq++] = (DRange){r, a, b - a};
        r->sdefer = sdefer_fence;
        s_defer_bytes += b - a;
        return;
    }
    memcpy(r->smap + (a - r->import_lo), (const void *)(uintptr_t)a, b - a);
    s_copied += b - a;
}

// TOTK_SHADOW_SNAP (default 1 on a native host, 0 under Wine, where it has not been measured): a pool's sync takes its written pages from the per-submission write-watch snapshots
// (snap_regions, shared with the texture checks): each 2 MiB region is queried at most once per guest submission, however
// many pools share it and however many parts of the submission touch them. The GPU then reads a pool as of the first
// part that syncs it, nearer the submit call, the moment the game means (vk_usnap.c). 0 queries each pool at every
// sync, as before. Measured on a Steam Deck at Lookout Landing: 716 pool syncs and 729 queries a frame took 4.8 ms of
// the replay thread to copy 2.3 MiB, the query walk costing about 4 us per MiB there; with the snapshots, about 58
// queries and 1.7 ms for the same bytes.
static int shadow_snap = -1;
static void shadow_copy_newer(PoolRec *r, uint32_t since);

// shadow_lock and gen_lock held: stamps the pool's written pages and copies those newer than its shadow.
static void shadow_sync_pool(PoolRec *r) {
    uint64_t lo = r->import_lo, hi = r->import_hi;
    if (shadow_snap < 0) {
        shadow_snap = rt_knob("SHADOW_SNAP", plat_is_wine() ? "0" : "1");
        rt_log("mem: shadow sync: %s (TOTK_SHADOW_SNAP%s)",
               shadow_snap ? "per-submission region snapshots" : "a query per pool at every part",
               plat_is_wine() ? "; off by default under Wine" : "");
    }
    uint32_t epoch = shadow_snap ? vk_texture_epoch() : 0;
    uint64_t r0 = lo >> SNAP_SHIFT, r1 = (hi - 1) >> SNAP_SHIFT;
    if (epoch && r1 < SNAP_REGIONS) {
        s_queries += snap_regions(r0, r1, epoch);   // stamps what the snapshot found, if the region was not seen yet
        int untracked = 0;
        for (uint64_t k = r0; k <= r1; k++) untracked |= snap_untracked[k];
        uint32_t since = r->sgen;
        r->sgen = gen_now;
        if (untracked) {   // nothing tells which pages changed: all of them
            s_untracked++;
            shadow_copy(r, lo, hi, 0);
            return;
        }
        shadow_copy_newer(r, since);
        return;
    }
    uint32_t g = ++gen_now;
    int tracked = 1;
    for (uint64_t a = lo; a < hi;) {   // one query per run of regions that are not frozen
        uint64_t b = (a | ((1ull << REG_SHIFT) - 1)) + 1;
        if (b > hi) b = hi;
        if (mem_frozen(a)) { a = b; continue; }
        while (b < hi && !mem_frozen(b)) b = b + (1ull << REG_SHIFT) < hi ? b + (1ull << REG_SHIFT) : hi;
        s_queries++;
        if (!query_stamp(a, b, g)) tracked = 0;
        a = b;
    }
    uint32_t since = r->sgen;
    r->sgen = gen_now;
    if (!tracked) {   // nothing tells which pages changed: all of them
        s_untracked++;
        shadow_copy(r, lo, hi, 0);
        return;
    }
    shadow_copy_newer(r, since);
}

// shadow_lock and gen_lock held: copies the pool's pages stamped after since into its shadow, in runs.
static void shadow_copy_newer(PoolRec *r, uint32_t since) {
    uint64_t lo = r->import_lo, hi = r->import_hi;
    uint64_t run = 0;
    for (uint64_t k = lo >> REG_SHIFT; k <= (hi - 1) >> REG_SHIFT; k++) {
        uint64_t a = k << REG_SHIFT, b = a + (1ull << REG_SHIFT);
        if (a < lo) a = lo;
        if (b > hi) b = hi;
        const uint32_t *ch = gen_chunk[a >> GEN_CHUNK_SHIFT];   // a 2 MiB region lies in one chunk
        if (reg_max[k] <= since || !ch) {
            if (run) shadow_copy(r, run, a, 0), run = 0;
            continue;
        }
        for (uint64_t x = a; x < b; x += 1ull << GEN_PAGE_SHIFT) {
            int dirty = ch[(x >> GEN_PAGE_SHIFT) & (GEN_PER_CHUNK - 1)] > since;
            if (dirty && !run) run = x;
            else if (!dirty && run) shadow_copy(r, run, x, 0), run = 0;
        }
    }
    if (run) shadow_copy(r, run, hi, 0);
}

// TOTK_SYNC_AHEAD (nvn_api_core.c): the game may have been told a value is done (at most the guard) that the GPU still
// runs, and then write memory that value reads. The CPU copies its writes into a shadow, so while the guard is not done
// a shadow with any reader in flight must not be written by the CPU: that reader may be the guarded value or an older
// one (the parts of one submission share a value), and a pool records only its newest reader. A shadow with no reader
// in flight is copied at once.
// With TOTK_SHADOW_DEFER the update of such a shadow is queued instead (this function). Without it the replay thread
// waits (shadow_wait_guard).

// shadow_lock held: whether a shadow this sync is about to update has a reader in flight.
static int shadow_reader_busy(uint64_t done) {
    for (int i = 0; i < nstouch; i++)
        if (stouch[i]->suse > done) return 1;
    return 0;
}

// shadow_lock held (released while waiting), no TOTK_SHADOW_DEFER: waits until the guard is done when a shadow to
// update has a reader in flight, then re-reads the guard under the lock, since the game may have raised it meanwhile. The wait
// runs without shadow_lock: the completion thread needs it for the fence callbacks (vk_gpu_written). *g and *done are
// current on return.
static void shadow_wait_guard(uint64_t fence, uint64_t *g, uint64_t *done) {
    while (*g > *done && (!fence || *g < fence) && shadow_reader_busy(*done)) {
        uint64_t want = *g;
        plat_mutex_unlock(&shadow_lock);
        uint64_t t0 = qpc();
        vk_sync_fence_wait(want, UINT64_MAX);
        uint64_t dt = qpc() - t0;
        plat_mutex_lock(&shadow_lock);
        s_wait_ticks += dt, s_waits++;
        *g = nvn_sync_ahead_guard();
        *done = vk_sync_fence_done();
    }
}

// shadow_lock held, TOTK_SHADOW_DEFER: the pool's update goes through the queue when a reader of it is in flight while
// the guard is (see above), or when an earlier deferred copy into it has not executed yet: a direct memcpy must never
// land before it, or the queued copy would overwrite newer bytes with older ones.
static int shadow_defers(const PoolRec *r, uint64_t g, uint64_t done) {
    if (r->sdefer > done) return 1;
    return g > done && r->suse > done;
}

// nvnSyncWait raised the guard: a sync that read the old guard holds shadow_lock until its copies are made, so taking
// the lock once here makes the game return from the wait only after such a sync finished. Later syncs see the new
// guard.
void vk_mem_shadow_fence(void) {
    plat_mutex_lock(&shadow_lock);
    plat_mutex_unlock(&shadow_lock);
}

// TOTK_SYNC_AHEAD, nvnMemoryPoolInvalidateMappedRange: the game is about to read [addr, addr+size) of what the GPU
// writes into pool storage. While the guard is not done, a write into the range that is still pending can belong to a
// value the game was told is done, and its bytes come back only with that value's fence (vk_gpu_written). A range the
// game reads again and again (its depth queries and visibility maps: one buffer written every frame or every few)
// then still holds the result of the write before, and the game gets that one, a sample late: what the switch trades
// for the frame in flight. A range it has not read lately holds no such result. TotK reads single pixels back
// (main+0x407ed8 on 1.4.3) through a 64-byte buffer per request, taken in turn from rings of 64 to 256 and read once,
// right after the frame wait: read early, the pixel is 0 0 0 0 in a buffer never used, and the answer to another
// request, about 27 s old, once the ring came round. In the Depths the zeros put Link in gloom where there is none.
// An unknown range waits for its writing part when that part alone can supply the result (shadow_read_part),
// otherwise for the whole guard. Known: the game invalidated this very range within the last SREAD_AGE
// fence values (about 30 frames), when it held a result or was waited for.
#define SREAD_N 64
#define SREAD_AGE 64
typedef struct { uint64_t addr, size, at; } SRead;
static SRead sread[SREAD_N];                  // shadow_lock: the ranges the game invalidated last, with the value issued then
static uint64_t s_read_waits, s_read_ticks;   // shadow_lock: since the last log
static uint64_t r_read_waits, r_read_ticks, r_read_max;   // shadow_lock: over the run (vk_mem_shadow_read_log)
static uint64_t r_read_early;

// ---------------------------------------------------------------- TOTK_SYNC_AHEAD=1 in place (vk_ahead.h)
// Without shadow storage a GPU write into CPU-visible memory lands in guest memory on the GPU timeline: directly, or
// through the mirror's write-back at the end of the part that wrote it (vk_mem_mirror_part_end) or of its submission
// (vk_mem_mirror_end). Once the frame wait returns a frame early those bytes can still be on their way. aw: the writes
// recorded and not known done, {lo, hi, fence, seq}; pruned when a value completes (aw_prune), bounded: a full list
// joins a new write with its nearest entry (wider, never narrower, so a reader waits for at least what it must). Used
// by the invalidates below and the staged mirror syncs.
// seq: the part (vk_sync_part_seq) whose signal says the bytes are in guest memory: the part a write into an imported
// pool was recorded in, the part whose end merged or copied a mirror's range back. A reader waits for that part, not
// the whole value, as MacNativeGames' glue readback waits for its writer's chunk (nvnMemoryPoolInvalidateMappedRange,
// TOTK_SYNC_LAG). 0: not known (a chunked submission, TOTK_SYNC_AHEAD_PARTS=0): the whole value. Parts are numbered in
// queue order across values, so the larger of two numbers covers both writes (seq_join).
// k: AK_PLAIN when a write of the entry reaches guest memory past the value's change mask: a plain write-back, a merge
// without a mask, a GPU write into a pool without a mirror. Not plain: a word merge that set the mask (wb_merge_record,
// mode 1), and the note of a GPU write into a mirrored pool (vk_mem_gpu_pending), whose bytes reach guest memory by
// the merge or the write-back, which have entries of their own. AK_MULTI when the entry also stands for an earlier
// value still in flight (the same range again, or a join), whose writes no single mask holds.
#define AW_N 2048
enum { AK_PLAIN = 1, AK_MULTI = 2 };
typedef struct { uint64_t lo, hi, fence, seq; int k; } AWrite;
static PlatMutex aw_lock = PLAT_MUTEX_INIT;   // after every other lock of this file
static AWrite aw[AW_N];
static int naw, aw_peak;
static uint64_t aw_min = UINT64_MAX, aw_max;
static uint64_t aw_joined;
// Run totals (aw_lock): invalidate waits, staged sync bytes and calls, CPU time of the copies, waits for an earlier
// write-back into a synced range; of the waits, those for a part before the writer's last (early), and the staged
// syncs that waited for a write-back of an earlier part of their own value (self)
static uint64_t ah_rd_waits, ah_rd_ns, ah_rd_max, ah_stage_bytes, ah_stage_n, ah_stage_ns, ah_ov_waits, ah_ov_ns, ah_ov_max;
static uint64_t ah_rd_early_n, ah_rd_early_ns, ah_ov_early_n, ah_ov_early_ns, ah_self_n, ah_self_ns, ah_part_merges,
    ah_part_barriers;
static uint64_t ah_inplace_bytes;   // mirror sync bytes still copied from guest memory on the GPU (TOTK_SYNC_AHEAD_MSYNC=0)
// Change masks (TOTK_SYNC_AHEAD_MASK): staged syncs with a masked range, their ranges and words; of the ranges, those
// an earlier value also wrote, and the waits for that value (older); ranges queued again once their writer completed;
// the ranges that waited for their writer instead, by reason (MF_*); masks made and failed, their bytes.
enum { MF_PLAIN, MF_NOMASK, MF_REUSED, MF_SIZE, MF_FULL, MF_N };
static const char *const mf_name[MF_N] = {"plain write-back", "no mask", "slot reused", "size", "resync queue full"};
static int mask_wanted(void);
static uint64_t ah_mask_n, ah_mask_ranges, ah_mask_words, ah_mask_older, ah_older_n, ah_older_ns, ah_resync_n, ah_landed,
    ah_mask_fb[MF_N], ah_mask_pools, ah_mask_fail, ah_mask_bytes;
// Replay thread: the parts of the submission being recorded take part numbers (latched per part, so A/B blocks of
// TOTK_SYNC_AHEAD_PARTS switch between parts), and whether the part noted a GPU write into CPU-visible memory.
static int part_on, part_direct;

static uint64_t part_seq_now(void) { return part_on ? vk_exec_part_seq() : 0; }
int vk_mem_parts_on(void) { return part_seq_now() != 0; }
static uint64_t seq_join(uint64_t a, uint64_t b) { return !a || !b ? 0 : a > b ? a : b; }

static void aw_reset(void) {   // aw_lock
    naw = 0;
    aw_min = UINT64_MAX;
    aw_max = 0;
}

static void aw_prune(uint64_t done) {   // aw_lock
    int k = 0;
    uint64_t mn = UINT64_MAX, mx = 0;
    for (int i = 0; i < naw; i++)
        if (aw[i].fence > done) {
            aw[k++] = aw[i];
            if (aw[i].lo < mn) mn = aw[i].lo;
            if (aw[i].hi > mx) mx = aw[i].hi;
        }
    naw = k;
    aw_min = k ? mn : UINT64_MAX;
    aw_max = k ? mx : 0;
}

static void aw_put(uint64_t lo, uint64_t hi, uint64_t fence, uint64_t seq, int k) {
    if (hi <= lo) return;
    plat_mutex_lock(&aw_lock);
    for (int i = naw; i-- > 0 && i >= naw - 16;)   // the same range again, as the replay notes it draw after draw
        if (aw[i].lo == lo && aw[i].hi == hi) {
            if (fence > aw[i].fence) {
                int multi = aw[i].fence > vk_sync_fence_done();   // the replaced value still writes it
                aw[i].fence = fence, aw[i].seq = seq, aw[i].k = multi ? AK_MULTI : k;
            } else if (fence == aw[i].fence) aw[i].seq = seq_join(aw[i].seq, seq), aw[i].k |= k;
            else aw[i].k |= AK_MULTI;
            plat_mutex_unlock(&aw_lock);
            return;
        }
    if (naw == AW_N) aw_prune(vk_sync_fence_done());
    if (naw == AW_N) {
        int m = 0;
        uint64_t best = UINT64_MAX;
        for (int i = 0; i < naw; i++) {
            uint64_t d = aw[i].hi < lo ? lo - aw[i].hi : aw[i].lo > hi ? aw[i].lo - hi : 0;
            if (d < best) best = d, m = i;
        }
        if (lo < aw[m].lo) aw[m].lo = lo;
        if (hi > aw[m].hi) aw[m].hi = hi;
        if (lo < aw_min) aw_min = lo;
        if (hi > aw_max) aw_max = hi;
        if (fence > aw[m].fence) aw[m].fence = fence;
        aw[m].seq = seq_join(aw[m].seq, seq);
        aw[m].k = AK_MULTI | AK_PLAIN;
        aw_joined++;
    } else {
        if (!naw) aw_min = lo, aw_max = hi;
        else {
            if (lo < aw_min) aw_min = lo;
            if (hi > aw_max) aw_max = hi;
        }
        aw[naw++] = (AWrite){lo, hi, fence, seq, k};
        if (naw > aw_peak) aw_peak = naw;
    }
    plat_mutex_unlock(&aw_lock);
}

static void aw_add(uint64_t lo, uint64_t hi, uint64_t fence, uint64_t seq) { aw_put(lo, hi, fence, seq, AK_PLAIN); }

// aw_lock: the newest value in (done, below) that writes into [lo, hi), 0: none
static uint64_t aw_writer(uint64_t lo, uint64_t hi, uint64_t done, uint64_t below) {
    if (!naw || hi <= aw_min || lo >= aw_max) return 0;
    uint64_t w = 0;
    for (int i = 0; i < naw; i++)
        if (aw[i].fence > done && aw[i].fence < below && aw[i].fence > w && aw[i].lo < hi && aw[i].hi > lo) w = aw[i].fence;
    return w;
}

// aw_lock: the part to wait for so that value w's writes into [lo, hi) are in guest memory, 0: the whole value
static uint64_t aw_seq(uint64_t lo, uint64_t hi, uint64_t w) {
    uint64_t q = UINT64_MAX;
    for (int i = 0; i < naw; i++)
        if (aw[i].fence == w && aw[i].lo < hi && aw[i].hi > lo) q = q == UINT64_MAX ? aw[i].seq : seq_join(q, aw[i].seq);
    return q == UINT64_MAX ? 0 : q;
}

static void ah_time(uint64_t *n, uint64_t *ns, uint64_t *mx, uint64_t dt) {
    plat_mutex_lock(&aw_lock);
    (*n)++, *ns += dt;
    if (mx && dt > *mx) *mx = dt;
    plat_mutex_unlock(&aw_lock);
}

// The in-place form's vk_mem_shadow_read: the rule of the shadow form (below), with the writer's own value waited for
// instead of the guard, which the writer may be far behind of. Only values up to the guard: a write of a value the game
// was not told is done is the game reading ahead of its own wait.
static void ahead_read(uint64_t addr, uint64_t size);

// shadow_lock held. Only one pending writer, lying within the invalidated bytes, may finish early.
// Overlapping, repeated, wider or untracked writes keep the submission wait.
static SRange *shadow_writer(uint64_t lo, uint64_t hi) {
    SRange *writer = NULL;
    for (int i = 0; i < nspend; i++) {
        SRange *p = &spend[i];
        if (p->lo >= hi || p->hi <= lo) continue;
        if (writer || !p->part || p->lo < lo || p->hi > hi) return NULL;
        writer = p;
    }
    return writer;
}

// pool_lock and shadow_lock held. Keep CPU edits to words the GPU did not change, and advance
// the common base so later shadow syncs see only guest writes made after this merge.
static void shadow_pull(const uint8_t *s, SRange *p) {
    uint64_t addr = p->lo, size = p->hi - addr;
    uint64_t x = 0, y;
    BaseSet bs;
    bases_over(addr, p->hi, &bs);
    while (diff_run(s, p->base, size, &x, &y)) {
        memcpy((void *)(uintptr_t)(addr + x), s + x, y - x);
        base_set(&bs, addr + x, addr + y, (const uint8_t *)(uintptr_t)(addr + x));
        s_wb_bytes += y - x;
        x = y;
    }
}

// The part's host barrier and timeline signal cover the GPU write, not the fence callback that
// normally copies it into guest memory. Re-find both the range and pool after dropping the locks:
// completion, a newer write or a pool teardown can have changed either while the CPU waited.
static int shadow_read_part(uint64_t addr, uint64_t size, uint64_t part, uint64_t fence) {
    if (part >= vk_sync_last_part(fence) || !vk_sync_part_wait(part, fence)) return 0;
    plat_mutex_lock_shared(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, addr, size);
    plat_mutex_lock(&shadow_lock);
    SRange *p = shadow_writer(addr, addr + size);
    uint64_t plo = 0, psize = 0;
    int ok = p && p->part == part && p->fence == fence && e && e->buf == p->pool;
    if (ok) {
        plo = p->lo, psize = p->hi - p->lo;
        mem_thaw(plo, psize);
        shadow_pull(p->pool->smap + (plo - p->pool->import_lo), p);
        p->part = 0;
        p->published = 1;
        r_read_early++;
    }
    plat_mutex_unlock(&shadow_lock);
    plat_mutex_unlock_shared(&pool_lock);
    if (ok) vk_guest_written(plo, psize);
    return ok;
}

// Marked when ahead_read or shadow_read waits on a small GPU write into a pool (such as TotK's 64-byte single-pixel
// readback rings in main+0x407ed8): vk_mem_gpu_pending reports subsequent small writes into that pool so replay can
// split once after the readback batch before heavy rendering passes begin (vk_exec_readback_split).
#define RB_SPLIT_MAX_SIZE 256u
#define RB_SPLIT_MIN_WAITS 4u
#define RB_ACTIVE_WINDOW 16u   // fence values (~8 frames) after a small readback read
static int32_t rb_pools_any;
static uint64_t rb_read_at;    // latest issued fence when ahead_read or shadow_read saw a pending small readback

static uint64_t readback_frame_seq(uint64_t fence, uint64_t *rfence) {
    if (!vk_exec_split_readback_on() || (!vk_ahead_g.reads && !(shadow_is_on() && RT_KNOB_ON(shadow_parts))) || !fence)
        return 0;
    uint64_t at = __atomic_load_n(&rb_read_at, __ATOMIC_ACQUIRE);
    if (!at || vk_sync_issued() > at + RB_ACTIVE_WINDOW) return 0;
    uint64_t seq = vk_sync_readback_part(fence);
    if (seq) {
        *rfence = fence;
        return seq;
    }
    if (fence > 1 && (seq = vk_sync_readback_part(fence - 1))) {
        *rfence = fence - 1;
        return seq;
    }
    return 0;
}

int vk_mem_is_readback_pool(uint64_t addr, uint64_t size) {
    if (!size || size > RB_SPLIT_MAX_SIZE || !__atomic_load_n(&rb_pools_any, __ATOMIC_ACQUIRE)) return 0;
    int hit = 0;
    plat_mutex_lock_shared(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, addr, size);
    const PoolRec *r = e ? e->buf : NULL;
    if (r && __atomic_load_n(&r->readback, __ATOMIC_RELAXED) >= RB_SPLIT_MIN_WAITS) hit = 1;
    plat_mutex_unlock_shared(&pool_lock);
    return hit;
}

int vk_mem_readback_frame_ready(uint64_t fence) {
    uint64_t rfence = 0, seq = readback_frame_seq(fence, &rfence);
    return !seq || vk_sync_part_reached(seq, rfence);
}

int vk_mem_readback_frame_wait(uint64_t fence) {
    uint64_t rfence = 0, seq = readback_frame_seq(fence, &rfence);
    if (!seq || vk_sync_part_reached(seq, rfence)) return 1;
    return vk_sync_part_wait(seq, rfence);
}

static void mark_readback_pool(uint64_t addr, uint64_t size) {
    if (!size || size > RB_SPLIT_MAX_SIZE) return;
    plat_mutex_lock_shared(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, addr, size);
    PoolRec *r = e ? e->buf : NULL;
    if (r) {
        uint8_t cur = __atomic_load_n(&r->readback, __ATOMIC_RELAXED);
        if (cur < RB_SPLIT_MIN_WAITS) {
            uint8_t next = (uint8_t)(cur + 1);
            __atomic_store_n(&r->readback, next, __ATOMIC_RELAXED);
            if (next >= RB_SPLIT_MIN_WAITS) __atomic_store_n(&rb_pools_any, 1, __ATOMIC_RELEASE);
        }
    }
    plat_mutex_unlock_shared(&pool_lock);
}

void vk_mem_shadow_read(uint64_t addr, uint64_t size) {
    if (vk_ahead_g.reads && size) ahead_read(addr, size);
    if (vk_ahead_on) vk_ahead_invalidate(addr, size);
    if (!shadow_is_on() || !size || !nvn_sync_ahead_guard()) return;
    plat_mutex_lock(&shadow_lock);
    uint64_t now = vk_sync_issued();
    SRead *e = &sread[0];   // the range's entry, else the oldest
    for (int i = 0; i < SREAD_N; i++) {
        if (sread[i].addr == addr && sread[i].size == size) { e = &sread[i]; break; }
        if (sread[i].at < e->at) e = &sread[i];
    }
    int known = e->addr == addr && e->size == size && e->at + SREAD_AGE >= now, pending = 0;
    for (int i = 0; i < nspend && !pending; i++) pending = spend[i].lo < addr + size && spend[i].hi > addr;
    uint64_t g = nvn_sync_ahead_guard(), wait = pending && !known && g > vk_sync_fence_done() ? g : 0;
    SRange *writer = wait && RT_KNOB_ON(shadow_parts) ? shadow_writer(addr, addr + size) : NULL;
    uint64_t wfence = writer && writer->fence && writer->fence <= wait ? writer->fence : 0;
    uint64_t part = wfence ? writer->part : 0;
    // A pending write of a value the game was not told is done, in a range not known: the game reads ahead of its own
    // wait and the range stays unknown.
    if (known || !pending || wait) *e = (SRead){addr, size, now};
    plat_mutex_unlock(&shadow_lock);
    if (!wait) return;
    mark_readback_pool(addr, size);
    if (size <= RB_SPLIT_MAX_SIZE) __atomic_store_n(&rb_read_at, now, __ATOMIC_RELEASE);
    if (part && vk_sync_part_reached(part, wfence) && shadow_read_part(addr, size, part, wfence)) return;
    uint64_t t0 = qpc();
    {
        NVN_BLOCKING();
        if (!part || !shadow_read_part(addr, size, part, wfence)) vk_sync_fence_wait(wait, UINT64_MAX);
    }
    uint64_t dt = qpc() - t0;
    plat_mutex_lock(&shadow_lock);
    s_read_waits++, s_read_ticks += dt;
    r_read_waits++, r_read_ticks += dt;
    if (dt > r_read_max) r_read_max = dt;
    plat_mutex_unlock(&shadow_lock);
}

static void ahead_read(uint64_t addr, uint64_t size) {
    uint64_t g = nvn_sync_ahead_guard();
    if (!g) return;
    uint64_t done = vk_sync_fence_done();
    plat_mutex_lock(&shadow_lock);   // sread: the shadow form's table, unused without shadow storage
    uint64_t now = vk_sync_issued();
    SRead *e = &sread[0];
    for (int i = 0; i < SREAD_N; i++) {
        if (sread[i].addr == addr && sread[i].size == size) { e = &sread[i]; break; }
        if (sread[i].at < e->at) e = &sread[i];
    }
    int known = e->addr == addr && e->size == size && e->at + SREAD_AGE >= now;
    plat_mutex_lock(&aw_lock);
    aw_prune(done);
    uint64_t w = aw_writer(addr, addr + size, done, UINT64_MAX), wait = !known && w && w <= g ? w : 0;
    uint64_t seq = wait ? aw_seq(addr, addr + size, wait) : 0;
    plat_mutex_unlock(&aw_lock);
    if (known || !w || wait) *e = (SRead){addr, size, now};
    plat_mutex_unlock(&shadow_lock);
    if (!wait) return;
    mark_readback_pool(addr, size);
    if (size <= RB_SPLIT_MAX_SIZE) __atomic_store_n(&rb_read_at, now, __ATOMIC_RELEASE);
    if (vk_sync_part_reached(seq, wait)) return;
    uint64_t t0 = qpc();
    {
        NVN_BLOCKING();
        vk_sync_part_wait(seq, wait);
    }
    uint64_t dt = qpc() - t0, last = seq ? vk_sync_last_part(wait) : 0;
    ah_time(&ah_rd_waits, &ah_rd_ns, &ah_rd_max, dt);
    if (seq && seq < last) ah_time(&ah_rd_early_n, &ah_rd_early_ns, NULL, dt);
}

// --probe-vkmem: the pending-write list with values no submission has: the newest overlapping writer below a bound,
// pruning at completion, and a full list joining a write into its nearest entry, which still covers it. The list is
// restored after. 0: passed, else the failed check.
int vk_mem_ahead_selftest(void) {
    static AWrite saved[AW_N];
    plat_mutex_lock(&aw_lock);
    int n0 = naw, peak0 = aw_peak, bad = 0;
    uint64_t min0 = aw_min, max0 = aw_max;
    uint64_t joined0 = aw_joined, f = vk_sync_issued() + 1000000, a = 0x10000000;
    memcpy(saved, aw, sizeof aw);
    aw_reset();
    plat_mutex_unlock(&aw_lock);
    // part numbers: the same range of one value keeps the later part, one write of an unknown part makes the value's
    // whole wait, a newer value's write replaces the part
    aw_add(a, a + 0x100, f, 5);
    aw_add(a, a + 0x100, f, 7);
    aw_add(a + 0x200, a + 0x300, f, 0);
    aw_add(a + 0x400, a + 0x500, f, 3);
    aw_add(a + 0x400, a + 0x500, f + 1, 9);
    plat_mutex_lock(&aw_lock);
    if (aw_seq(a, a + 0x10, f) != 7) bad = 8;
    else if (aw_seq(a, a + 0x300, f) != 0) bad = 9;
    else if (aw_seq(a + 0x400, a + 0x410, f + 1) != 9 || aw_seq(a + 0x400, a + 0x410, f) != 0) bad = 10;
    aw_reset();
    plat_mutex_unlock(&aw_lock);
    // change-mask flags: a range merged twice by one value stays masked, a plain write of it clears that, a newer
    // value's merge of a range an unfinished one wrote stands for both (AK_MULTI)
    aw_put(a, a + 0x100, f, 1, 0);
    aw_put(a, a + 0x100, f, 2, 0);
    aw_put(a + 0x200, a + 0x300, f, 1, 0);
    aw_put(a + 0x200, a + 0x300, f, 2, AK_PLAIN);
    aw_put(a + 0x400, a + 0x500, f, 1, 0);
    aw_put(a + 0x400, a + 0x500, f + 1, 2, 0);
    plat_mutex_lock(&aw_lock);
    if (bad) {
    } else if (naw != 3 || aw[0].k != 0) bad = 11;
    else if (aw[1].k != AK_PLAIN) bad = 12;
    else if (aw[2].k != AK_MULTI || aw[2].fence != f + 1) bad = 13;
    aw_reset();
    plat_mutex_unlock(&aw_lock);
    aw_add(a, a + 0x100, f, 0);
    aw_add(a + 0x80, a + 0x200, f + 1, 0);
    aw_add(a, a + 0x100, f, 0);   // the same range again: no new entry
    plat_mutex_lock(&aw_lock);
    if (bad) {
    } else if (naw != 2) bad = 1;
    else if (aw_writer(a, a + 0x40, 0, UINT64_MAX) != f) bad = 2;
    else if (aw_writer(a + 0xc0, a + 0xd0, 0, UINT64_MAX) != f + 1) bad = 3;
    else if (aw_writer(a + 0xc0, a + 0xd0, 0, f + 1) != f) bad = 4;   // below the value being recorded
    else if (aw_writer(a + 0x200, a + 0x300, 0, UINT64_MAX)) bad = 5;   // touching, not overlapping
    if (!bad) {
        aw_prune(f);
        if (naw != 1 || aw_writer(a, a + 0x40, f, UINT64_MAX)) bad = 6;
    }
    int fill = AW_N - naw;   // the entry check 6 left stays: fill up to exactly AW_N, so only the next add joins
    plat_mutex_unlock(&aw_lock);
    for (int i = 0; !bad && i < fill; i++)
        aw_add(a + 0x1000 * (uint64_t)(i + 1), a + 0x1000 * (uint64_t)(i + 1) + 0x10, f + 2, 0);
    uint64_t lo = a + 0x1000 * (AW_N + 8);
    if (!bad) aw_add(lo, lo + 0x10, f + 3, 0);   // full: joined with the nearest
    plat_mutex_lock(&aw_lock);
    if (!bad && (naw != AW_N || aw_joined != joined0 + 1 || aw_writer(lo, lo + 0x10, 0, UINT64_MAX) != f + 3)) bad = 7;
    memcpy(aw, saved, sizeof aw);
    naw = n0, aw_peak = peak0, aw_joined = joined0;
    aw_min = min0, aw_max = max0;
    plat_mutex_unlock(&aw_lock);
    return bad;
}

void vk_mem_ahead_log(void) {
    plat_mutex_lock(&aw_lock);
    rt_log("mem: sync-ahead in place: the game waited for a GPU write it reads %llu times, %.1f ms in all, longest "
           "%.2f ms; mirror syncs staged on the CPU %.1f MiB in %llu prologues, %.1f ms, waited for an earlier "
           "write-back %llu times, %.1f ms, longest %.2f ms; synced in place %.1f MiB; pending writes at most %d, %llu "
           "joined", (unsigned long long)ah_rd_waits, qpc_ms(ah_rd_ns), qpc_ms(ah_rd_max), ah_stage_bytes / 1048576.0,
           (unsigned long long)ah_stage_n, qpc_ms(ah_stage_ns), (unsigned long long)ah_ov_waits, qpc_ms(ah_ov_ns),
           qpc_ms(ah_ov_max), ah_inplace_bytes / 1048576.0, aw_peak, (unsigned long long)aw_joined);
    rt_log("mem: sync-ahead waits for the writing part: game reads %llu (%.1f ms) and staged syncs %llu (%.1f ms) "
           "waited for a part before their writer's last; staged syncs waited for an earlier part of their own value "
           "%llu times, %.1f ms; parts that merged mirrors back %llu, made GPU writes visible to the CPU %llu",
           (unsigned long long)ah_rd_early_n, qpc_ms(ah_rd_early_ns), (unsigned long long)ah_ov_early_n,
           qpc_ms(ah_ov_early_ns), (unsigned long long)ah_self_n, qpc_ms(ah_self_ns), (unsigned long long)ah_part_merges,
           (unsigned long long)ah_part_barriers);
    if (mask_wanted()) {
        char fbs[256];
        int o = 0;
        for (int k = 0; k < MF_N; k++)
            o += snprintf(fbs + o, sizeof fbs - (size_t)o, "%s%s %llu", k ? ", " : "", mf_name[k],
                          (unsigned long long)ah_mask_fb[k]);
        rt_log("mem: sync-ahead masked syncs %llu (ranges %llu, words %llu; %llu ranges an earlier value also wrote, "
               "waited for it %llu times, %.1f ms), resynced %llu, copied plainly as their writer's part had landed %llu, "
               "fallbacks to the writer's wait by reason %s; masks "
               "%llu (%.1f MiB), failed %llu", (unsigned long long)ah_mask_n, (unsigned long long)ah_mask_ranges,
               (unsigned long long)ah_mask_words, (unsigned long long)ah_mask_older, (unsigned long long)ah_older_n,
               qpc_ms(ah_older_ns), (unsigned long long)ah_resync_n, (unsigned long long)ah_landed, fbs,
               (unsigned long long)ah_mask_pools, ah_mask_bytes / 1048576.0, (unsigned long long)ah_mask_fail);
    }
    plat_mutex_unlock(&aw_lock);
}

// The run total of the waits above, once at exit, while frame-ahead is in effect: without TOTK_TRACE=perf the shadow
// log lines come only at frames 600 and 1800.
void vk_mem_shadow_read_log(void) {
    static int32_t done;
    if (!shadow_is_on() || !nvn_sync_ahead_on() || plat_xchg32(&done, 1)) return;
    plat_mutex_lock(&shadow_lock);
    rt_log("mem: the game waited for a GPU write it reads %llu times, %.1f ms in all, longest %.2f ms",
           (unsigned long long)r_read_waits, qpc_ms(r_read_ticks), qpc_ms(r_read_max));
    if (shadow_parts) rt_log("mem: %llu shadow reads used the writing part instead of the full submission",
                             (unsigned long long)r_read_early);
    plat_mutex_unlock(&shadow_lock);
}

int vk_mem_shadow_on(void) { return shadow_is_on(); }
int vk_mem_mirror_on(void) { return vk_mirror_on; }

void vk_mem_shadow_sync(uint64_t fence) {
    if (!shadow_is_on()) return;
    plat_mutex_lock(&shadow_lock);
    // The guard is read under the lock: see vk_mem_shadow_fence.
    uint64_t g = nvn_sync_ahead_guard(), done = g ? vk_sync_fence_done() : 0;
    if (!defer_on && nstouch) shadow_wait_guard(fence, &g, &done);
    uint64_t t0 = qpc();
    if (nstouch) {
        shadow_sync_part = shadow_parts ? vk_sync_part_base() : 0;
        gen_lock_x();
        for (int i = 0; i < nstouch; i++) {
            PoolRec *r = stouch[i];
            sdefer_now = defer_on && fence && shadow_defers(r, g, done);
            sdefer_fence = fence;
            int before = ndq;
            shadow_sync_pool(r), r->stouched = 0;
            if (ndq > before) s_defer_pools++;
            sdefer_now = 0;
            if (fence > r->suse) r->suse = fence;
        }
        plat_mutex_unlock(&gen_lock);
        shadow_sync_part = 0;
        s_syncs += (uint64_t)nstouch;
        nstouch = 0;
    }
    s_ticks += qpc() - t0;
    plat_mutex_unlock(&shadow_lock);
}

int vk_mem_shadow_deferred(void) { return ndq; }
static uint32_t msub;   // the submission being recorded (VRAM mirror section)

// Record time: the range's base is the shadow's bytes, except where an overlapping pending range has one: the GPU may
// have written those shadow bytes since. Returns 1 when this small GPU write lands in a pool that ahead_read or
// shadow_read previously waited on, so replay can end its part before heavy rendering begins.
int vk_mem_gpu_pending(uint64_t addr, uint64_t size) {
    int rb_hit = 0;
    int check_rb = size > 0 && size <= RB_SPLIT_MAX_SIZE && __atomic_load_n(&rb_pools_any, __ATOMIC_ACQUIRE);
    if (vk_ahead_on) vk_ahead_gpu_write(addr, size, AHW_WRITE, 0);
    if (vk_ahead_g.lag && size) {
        uint64_t f = vk_exec_recording_fence(), seq = f ? part_seq_now() : 0;
        if (seq) {
            if (vk_exec_current_chunk() >= 0) vk_exec_note_part_direct();
            else part_direct = 1;   // the part's end makes it visible to the CPU (vk_mem_mirror_part_end)
        }
        int k = AK_PLAIN;
        if (mask_wanted() || check_rb) {   // into a mirror: the merge's or the write-back's entry says how it reaches guest memory
            plat_mutex_lock_shared(&pool_lock);
            const pidx_ent *e = pidx_find(&pool_index, addr, size);
            const PoolRec *r = e ? e->buf : NULL;
            // Not when the mirror was made in this submission: a parallel chunk worker (TOTK_REPLAY_WORKERS) may have
            // recorded this write against the imported buffer before another one's first use made the mirror.
            if (mask_wanted() && r && r->kind == POOL_IMPORT && __atomic_load_n(&r->mstate, __ATOMIC_ACQUIRE) == MS_ON &&
                __atomic_load_n(&r->mk_sub, __ATOMIC_RELAXED) != __atomic_load_n(&msub, __ATOMIC_RELAXED))
                k = 0;
            if (check_rb && r && __atomic_load_n(&r->readback, __ATOMIC_RELAXED) >= RB_SPLIT_MIN_WAITS) rb_hit = 1;
            plat_mutex_unlock_shared(&pool_lock);
        }
        aw_put(addr, addr + size, f ? f : vk_sync_issued() + 1, seq, k);
    }
    if (!shadow_is_on() || !size) return rb_hit;
    uint64_t lo = addr, hi = addr + size;
    plat_mutex_lock_shared(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, addr, size);
    PoolRec *r = e ? e->buf : NULL;
    if (check_rb && r && __atomic_load_n(&r->readback, __ATOMIC_RELAXED) >= RB_SPLIT_MIN_WAITS) rb_hit = 1;
    plat_mutex_lock(&shadow_lock);
    int i = 0;
    while (i < nspend && (spend[i].lo != lo || spend[i].hi != hi)) i++;
    if (i < nspend) {
        spend[i].refs++;
        spend[i].part = 0;
    } else {
        uint8_t *base = NULL;
        if (r && r->smap && lo >= r->import_lo && hi <= r->import_hi && merge_wanted() && (base = malloc(size))) {
            memcpy(base, r->smap + (lo - r->import_lo), size);
            for (int k = 0; k < nspend; k++) {
                const SRange *p = &spend[k];
                if (!p->base || p->lo >= hi || p->hi <= lo) continue;
                uint64_t x = lo > p->lo ? lo : p->lo, y = hi < p->hi ? hi : p->hi;
                memcpy(base + (x - lo), p->base + (x - p->lo), y - x);
            }
        }
        if (nspend == cspend) grow((void **)&spend, &cspend, sizeof *spend);
        uint64_t fence = base && shadow_parts ? vk_exec_recording_fence() : 0;
        uint64_t part = fence ? part_seq_now() : 0;
        if (part) {
            if (vk_exec_current_chunk() >= 0) vk_exec_note_part_direct();
            else part_direct = 1;   // vk_mem_mirror_part_end makes the shadow visible to the host
        }
        spend[nspend++] = (SRange){.lo = lo, .hi = hi, .base = base, .refs = 1, .fence = fence, .part = part, .pool = r};
    }
    plat_mutex_unlock(&shadow_lock);
    plat_mutex_unlock_shared(&pool_lock);
    return rb_hit;
}

void vk_gpu_written(uint64_t addr, uint64_t size) {
    if (shadow_is_on() && size) {
        plat_mutex_lock_shared(&pool_lock);
        const pidx_ent *e = pidx_find(&pool_index, addr, size);
        PoolRec *r = e ? e->buf : NULL;
        plat_mutex_lock(&shadow_lock);
        int k = 0;
        while (k < nspend && (spend[k].lo != addr || spend[k].hi != addr + size)) k++;
        // An early read leaves the ref for its callback. Don't pull again: the CPU may have reused
        // the range already. A later writer has its own ref and callback, in submission order.
        int published = k < nspend && spend[k].published;
        if (published) spend[k].published = 0;
        else if (r && r->smap && addr >= r->import_lo && addr + size <= r->import_hi) {
            mem_thaw(addr, size);
            const uint8_t *s = r->smap + (addr - r->import_lo);
            if (k < nspend && spend[k].base) {
                shadow_pull(s, &spend[k]);
            } else {
                memcpy((void *)(uintptr_t)addr, s, size);
                s_wb_bytes += size;
            }
        }
        if (k < nspend && !--spend[k].refs) free(spend[k].base), spend[k] = spend[--nspend];
        plat_mutex_unlock(&shadow_lock);
        plat_mutex_unlock_shared(&pool_lock);
        if (published) return;
    }
    vk_guest_written(addr, size);
}

static void shadow_log(uint64_t frame) {
    if (!shadow_is_on()) return;
    plat_mutex_lock(&shadow_lock);
    rt_log("mem: shadow at frame %llu: %lld pools %.1f MiB; since the last: %llu pool syncs, %llu queries, %.1f MiB "
           "copied in (%llu untracked), %.1f MiB written back, %.2f ms, %d GPU writes pending",
           (unsigned long long)frame, (long long)s_live_n, s_live_bytes / 1048576.0, (unsigned long long)s_syncs,
           (unsigned long long)s_queries, s_copied / 1048576.0, (unsigned long long)s_untracked, s_wb_bytes / 1048576.0,
           qpc_ms(s_ticks), nspend);
    if (defer_on || s_waits)   // only with TOTK_SYNC_AHEAD: the shadow log of everyone else stays as it was
        rt_log("mem: shadow deferred (%s): %llu pools, %.1f MiB in %llu copies; replay waited for a reader %llu times, "
               "%.2f ms; the game waited for a GPU write it reads %llu times, %.2f ms", defer_on ? "on" : "off",
               (unsigned long long)s_defer_pools, s_defer_bytes / 1048576.0, (unsigned long long)s_defer_copies,
               (unsigned long long)s_waits, qpc_ms(s_wait_ticks), (unsigned long long)s_read_waits, qpc_ms(s_read_ticks));
    s_syncs = s_queries = s_copied = s_untracked = s_wb_bytes = s_ticks = 0;
    s_defer_pools = s_defer_bytes = s_defer_copies = s_wait_ticks = s_waits = s_read_waits = s_read_ticks = 0;
    plat_mutex_unlock(&shadow_lock);
}

void vk_mem_dirty_submit(void) {
    if (!vk_mem_census_on) return;   // tracing off, TOTK_PERF_CENSUS=0, or a mirror (its own line replaces the census)
    uint64_t t0 = kern_now_ns();
    uint32_t prev = dirty_sub;   // the submit whose replay noted the bindings
    dirty_sub = prev + 1 ? prev + 1 : 1;
    uint64_t eager[DC_N] = {0}, lazy[DC_N] = {0}, ln[DC_N] = {0}, lb[DC_N] = {0}, untracked = 0, queries = 0;
    plat_mutex_lock_shared(&pool_lock);
    if (dcap < pool_index.n) {
        dcap = pool_index.n * 2;
        dlist = realloc(dlist, (size_t)dcap * sizeof *dlist);
        if (!dlist) rt_fatal("vk: out of memory for the dirty census");
    }
    int n = 0;
    for (int i = 0; i < pool_index.n; i++) {
        PoolRec *r = pool_index.e[i].buf;
        if (r->kind == POOL_IMPORT && r->bufbound) dlist[n++] = r;
    }
    gen_lock_x();
    uint32_t g = ++gen_now, since = dirty_gen;
    dirty_gen = g;
    for (int i = 0; i < n;) {   // one query per run of pools (sorted by address)
        uint64_t lo = page_lo(dlist[i]), hi = page_hi(dlist[i]);
        int j = i + 1;
        for (; j < n && page_lo(dlist[j]) <= hi + DIRTY_GAP; j++)
            if (page_hi(dlist[j]) > hi) hi = page_hi(dlist[j]);
        queries++;
        int ok = query_stamp(lo, hi, g);
        for (int k = i; k < j; k++) {
            dlist[k]->untracked = 0;
            if (!ok) queries++, dlist[k]->untracked = (uint8_t)!query_stamp(page_lo(dlist[k]), page_hi(dlist[k]), g);
        }
        i = j;
    }
    uint64_t covered = 0;
    for (int i = 0; i < n; i++) {
        PoolRec *r = dlist[i];
        int k = dc_class(r);
        ln[k]++, lb[k] += r->size;
        int fresh = r->synced_gen == DIRTY_UNSYNCED, lz = !fresh && r->bound_sub == prev;
        uint32_t ls = r->synced_gen;
        if (fresh || r->bound_sub == prev) r->synced_gen = g;
        if (r->untracked) { untracked += r->size; continue; }
        if (fresh) continue;   // counted as first use
        uint64_t lo = page_lo(r), hi = page_hi(r), ne = 0, nl = 0;
        if (lo < covered) lo = covered;   // overlapping pools: each page once
        if (lo >= hi) continue;
        covered = hi;
        for (uint64_t a = lo; a < hi;) {
            uint64_t ci = a >> GEN_CHUNK_SHIFT, ce = (ci + 1) << GEN_CHUNK_SHIFT;
            if (ce > hi) ce = hi;
            const uint32_t *ch = ci < GEN_CHUNKS ? gen_chunk[ci] : NULL;
            if (ch)
                for (uint64_t x = a; x < ce; x += 1ull << GEN_PAGE_SHIFT) {
                    uint32_t v = ch[(x >> GEN_PAGE_SHIFT) & (GEN_PER_CHUNK - 1)];
                    ne += v > since;
                    nl += lz && v > ls;
                }
            a = ce;
        }
        eager[k] += ne << GEN_PAGE_SHIFT, lazy[k] += nl << GEN_PAGE_SHIFT;
    }
    plat_mutex_unlock(&gen_lock);
    plat_mutex_unlock_shared(&pool_lock);
    uint64_t tot = 0;
    for (int k = 0; k < DC_N; k++) tot += eager[k];
    plat_mutex_lock(&dirty_lock);
    for (int k = 0; k < DC_N; k++) {
        dfr.eager[k] += eager[k], dfr.lazy[k] += lazy[k], dfr.first[k] += first_pending[k];
        first_pending[k] = 0;
        live_n[k] = ln[k], live_bytes[k] = lb[k], ever_snap_n[k] = ever_n[k], ever_snap_bytes[k] = ever_bytes[k];
    }
    live_untracked = untracked;
    dfr.submits++, dfr.queries += queries;
    if (tot > dfr.sub_max) dfr.sub_max = tot;
    dfr.scan_ns += kern_now_ns() - t0;
    plat_mutex_unlock(&dirty_lock);
}

static void dirty_frame(uint64_t frame) {
    plat_mutex_lock(&dirty_lock);
    if (dwin.frames < DIRTY_WIN)
        for (int k = 0; k < DC_N; k++) dwin_kib[dwin.frames][k] = (uint32_t)(dfr.eager[k] >> 10);
    for (int k = 0; k < DC_N; k++) dwin.eager[k] += dfr.eager[k], dwin.lazy[k] += dfr.lazy[k], dwin.first[k] += dfr.first[k];
    dwin.submits += dfr.submits, dwin.queries += dfr.queries, dwin.scan_ns += dfr.scan_ns, dwin.frames++;
    if (dfr.sub_max > dwin.sub_max) dwin.sub_max = dfr.sub_max;
    memset(&dfr, 0, sizeof dfr);
    if (frame % DIRTY_WIN) { plat_mutex_unlock(&dirty_lock); return; }
    DirtyAcc w = dwin;
    uint32_t kib[DIRTY_WIN][DC_N];
    memcpy(kib, dwin_kib, sizeof kib);
    uint64_t lv[DC_N], lvb[DC_N], ev[DC_N], evb[DC_N], unt = live_untracked;
    for (int k = 0; k < DC_N; k++) lv[k] = live_n[k], lvb[k] = live_bytes[k], ev[k] = ever_snap_n[k], evb[k] = ever_snap_bytes[k];
    memset(&dwin, 0, sizeof dwin);
    plat_mutex_unlock(&dirty_lock);
    if (!w.frames) return;
    uint64_t fl[2][3][2];
    nvn_flush_stats(fl);
    double f = (double)w.frames, M = 1048576.0;
    uint64_t sub_tot = 0;
    for (int k = 0; k < DC_N; k++) sub_tot += w.eager[k];
#define C3(a, d) (a)[0] / (d), (a)[1] / (d), (a)[2] / (d)
    rt_log("mem: dirty frame %llu: frames %llu submits_per_frame %.2f; per frame, cached/uncached/other: eager_mib "
           "%.3f/%.3f/%.3f lazy_mib %.3f/%.3f/%.3f first_mib %.3f/%.3f/%.3f flush_pool_calls %.1f/%.1f/%.1f "
           "flush_pool_mib %.3f/%.3f/%.3f flush_buf_calls %.1f/%.1f/%.1f flush_buf_mib %.3f/%.3f/%.3f; per submit: "
           "avg_mib %.3f max_mib %.3f; mirror: live_pools %llu/%llu/%llu live_mib %.1f/%.1f/%.1f ever_pools %llu/%llu/%llu "
           "ever_mib %.1f/%.1f/%.1f untracked_mib %.1f; cost: queries_per_frame %.1f scan_ms_per_frame %.3f",
           (unsigned long long)frame, (unsigned long long)w.frames, w.submits / f,
           C3(w.eager, f * M), C3(w.lazy, f * M), C3(w.first, f * M),
           fl[0][0][0] / f, fl[0][1][0] / f, fl[0][2][0] / f, fl[0][0][1] / f / M, fl[0][1][1] / f / M, fl[0][2][1] / f / M,
           fl[1][0][0] / f, fl[1][1][0] / f, fl[1][2][0] / f, fl[1][0][1] / f / M, fl[1][1][1] / f / M, fl[1][2][1] / f / M,
           w.submits ? sub_tot / (double)w.submits / M : 0.0, w.sub_max / M,
           (unsigned long long)lv[0], (unsigned long long)lv[1], (unsigned long long)lv[2], C3(lvb, M),
           (unsigned long long)ev[0], (unsigned long long)ev[1], (unsigned long long)ev[2], C3(evb, M), unt / M,
           w.queries / f, w.scan_ns / 1e6 / f);
#undef C3
    char line[DIRTY_WIN * 36 + 64];
    size_t k = (size_t)snprintf(line, sizeof line, "mem: dirty frames KiB cached/uncached/other:");
    for (uint64_t i = 0; i < w.frames && i < DIRTY_WIN; i++)
        k += (size_t)snprintf(line + k, k < sizeof line ? sizeof line - k : 0, " %u/%u/%u", kib[i][0], kib[i][1], kib[i][2]);
    rt_log("%s", line);
}

// ---------------------------------------------------------------- VRAM mirror of buffer-bound pools
// An imported pool keeps vertices, indices, constants
// and storage buffers in system memory, so a discrete GPU reads them over PCIe on every draw (GTX 1050 Ti and RTX
// 3090 Ti: about 110 ms of GPU time per frame in the field). In mirror mode (device class discrete, TOTK_MEMORY) an
// imported pool gets a device-local buffer over its imported range the first time the replay uses it as a vertex,
// index, uniform, storage or indirect buffer (vk_mem_use). From then on those bindings, and the buffer copies, fills
// and uniform updates that touch the pool (vk_mem_pick), use the mirror at the same offsets. Guest memory stays what
// the CPU reads and writes; textures and every host path that reads or writes pool bytes keep using it.
// - CPU -> mirror: the first access of a submission to a mirror syncs it (mirror_sync): the 2 MiB write-watch
//   snapshots of its regions for this epoch (snap_regions, shared with the texture checks: the OS bits keep one
//   consumer, the shared page generations) and every page stamped after the mirror's mgen goes into a copy; so do the
//   nvnMemoryPoolFlushMappedRange ranges, each on its own: one span from the lowest to the highest flush of a 252 MiB
//   pool copied up to the whole pool for a few MiB flushed, 30-50 ms of GPU time over PCIe 3.0 x8 in crowded towns
//   (TOTK_FLUSH_SPAN=1 restores it). Writes between the ranges need no copy: the write watch sees them. The first use
//   copies the whole range. The copies run in a prologue command
//   buffer that vk_sync.c submits right before the part that accessed the mirror first, between full barriers.
//   vk_mem_mirror_begin snaps the regions of the pools the previous submission accessed in a few merged queries.
// - GPU -> guest: what the replay writes into a mirror (storage buffers its shaders write, buffer copies, fills,
//   uniform updates, texture-to-buffer copies: vk_mem_gpu_wrote) goes back into the imported buffer at the end of the
//   submission, exact byte ranges, before the fence signals (vk_mem_mirror_end).
// - TOTK_MEMORY=verify: every submission also copies up to VERIFY_BYTES of mirror pages, round robin, into host memory;
//   at its fence the pages the CPU has not written since their sync are compared with guest memory.
// A pool stays imported when its mirror would not fit the VRAM budget or the system memory left above mirror_floor, its
// range is not write-watched, it overlaps another pool or the allocation fails. The first two and a failed allocation
// are room that can come back (textures released, other pools freed): those pools get another try later
// (mirror_retry_pass).
// - Lazy granules (TOTK_MIRROR_LAZY=1, default 0; xc2-recomp's XC2_MIRROR_LAZY, MIT): a mirror keeps only the 64 KiB
//   granules the replay has used as a buffer (PoolRec.gmap). Much of what the CPU writes into a mirrored pool is never
//   read by the GPU as a buffer (streaming staging areas, texture storage, which textures upload from guest memory),
//   yet the first use copied the whole pool: about 380 new mirrors after a load, staged on the CPU at 5 GB/s. Now a
//   pool's first use copies nothing by itself; each granule's first use as a binding, copy source or destination, fill
//   or update (mirror_touch, from vk_mem_use and vk_mem_pick with the bytes the command touches) queues a copy of the
//   whole granule into the next prologue, the same copy the whole-range one was, with the same ordering after earlier
//   GPU writes and the same shadow touch; mirror_sync copies the written pages and flush ranges of used granules only.
//   A write mirror_sync skipped lay in a granule not used then, and that granule's first-use copy, which reads guest
//   memory later, holds it. The mirror's allocation stays the whole pool, so the room checks are unchanged.
//   TOTK_MIRROR_LAZY=0: whole-range mirrors; count: granules tracked and logged, copies as with 0. A GPU write into a
//   granule its binding did not mark (vk_mem_gpu_wrote: the write-back would copy stale mirror bytes over guest memory)
//   marks it there and counts as missed; verify mode logs the count with the run totals.
//   Off by default: a reader that declares fewer bytes than the GPU reads gets stale VRAM, which verify mode cannot
//   see (it skips granules not kept). TOTK_MIRROR_LAZY=poison, for tests: lazy, and the prologue fills every new mirror
//   with MIRROR_POISON before any granule copy into it, so such a read shows as broken geometry or colours instead of
//   plausible old bytes.
#define GRAN_SHIFT 16
#define MIRROR_POISON 0x7f7f7f7fu   // a huge float, an index out of every range
#define VERIFY_BYTES (4u << 20)
#define VERIFY_SAMPLES 64
#define VERIFY_LOG 16
enum { MR_BUDGET, MR_UNTRACKED, MR_OVERLAP, MR_ALLOC, MR_N };

int vk_mirror_on;
int vk_mem_census_on;   // vk.h: the TOTK_TRACE=perf dirty census runs (mirror_mode)
static int mirror_verify;
static int mirror_lazy;                // TOTK_MIRROR_LAZY: 0 whole-range mirrors, 1 lazy granules, 2 count only
static int mirror_poison;              // TOTK_MIRROR_LAZY=poison: lazy, new mirrors filled with MIRROR_POISON first

void vk_mem_sparse_configure(void) {
    mirror_sparse = vk_mirror_on && rt_knob("MIRROR_SPARSE", "0") && vk_caps.sparse_buf;
    if (mirror_sparse) {
        mirror_lazy = 1;
        rt_log("mem: sparse VRAM mirrors on (TOTK_MIRROR_SPARSE=1, 64 KiB pages, 16 MiB slabs)");
    }
}
static PoolRec **pois;                 // mirror_lock: new mirrors the next prologue fills (mirror_poison)
static int npois, cpois, pois_seal;
static volatile int64_t m_gran_live, m_gran_run, m_mirror_run, m_gran_missed;   // granule bytes kept: live, over the run;
                                                                                 // mirror bytes made over the run
static int mirror_gap = 2;             // pre-snap: hot pools at most this many 2 MiB regions apart share one query
static PoolRec **mlist;                // pool_lock: mirrored pools by import_lo
static int nm, mcap;
static uint32_t msub;                  // replay: number of the submission being recorded
static uint32_t mepoch;                // replay: its write-watch snapshot epoch (vk_texture_epoch)
typedef struct { PoolRec *r; uint64_t off, size; int owner; } MRange;
static MRange *pend, *wbl;             // replay: copies for the next prologue; GPU writes into mirrors this submission
static int npend, cpend, nwbl, cwbl;
static int pend_seal, snl_seal;        // mirror_lock: the copies the next prologue takes (vk_mem_mirror_seal)
static VkBufferCopy *mregions;         // replay: vkCmdCopyBuffer regions
static int cregions;
static PlatMutex flush_lock = PLAT_MUTEX_INIT;
static int flush_cap = FLUSH_RANGES;   // ranges a pool keeps; 1 with TOTK_FLUSH_SPAN=1
// The first uses of a submission's mirrors, the copies they queue, the GPU writes noted and their snapshots (pend, wbl, snl, mrep): threads
// recording chunks of one submission take it. A mirror synced in this submission is read without it (vk_mem_use): its
// acc_sub is stored last. Before pool_lock, shadow_lock (mirror_sync and mirror_create touch the shadow), gen_lock and
// flush_lock.
static PlatMutex mirror_lock = PLAT_MUTEX_INIT;

typedef struct {
    uint64_t subs, syncs, upload_bytes, upload_copies, first_n, first_bytes, wb_bytes, wb_copies, wb_ranges;
    uint64_t presnap_queries, sync_queries, presnap_t, sync_t, prologues, presnap_bytes;
    uint64_t snap_bytes, merge_bytes, merge_dispatches, snap_allocs;   // write-back merge
    uint64_t page_bytes, flush_n, flush_bytes, flush_calls, flush_sum;   // what mirror_sync queues, by source
} MirrorAcc;
static MirrorAcc mrep;                 // replay: this submission
static MirrorAcc macc;                 // mirror_stat_lock: since the last summary
static PlatMutex mirror_stat_lock = PLAT_MUTEX_INIT;
static volatile int64_t m_live_n, m_live_bytes, m_refused_n[MR_N], m_refused_bytes[MR_N];
static volatile int32_t m_refused_logged[MR_N];

// Pools refused for room (MR_BUDGET, MR_ALLOC) wait on rlist for another try (mirror_retry_pass): paced to
// RETRY_PACE_PER_PASS / RETRY_PACE_PASS_BYTES every RETRY_PASS_FRAMES when mirror_retry_pace is on (backing off
// RETRY_IDLE_FRAMES when no pool is made), or every RETRY_BACKOFF_FRAMES at most RETRY_PER_PASS / RETRY_PASS_BYTES
// when off (one pool at least; pools are small, #1525's 131 refused held 391 MiB, so a pass's whole-range copies stay
// a few ms over PCIe and a slow game, 8 fps, gets them back in tens of seconds, not minutes); a pool refused again
// waits RETRY_BACKOFF_FRAMES << min(refusals - 1, RETRY_BACKOFF_MAX) frames (0.5 s up to 32 s at 60 fps). The list
// holds live records only (pool_fini takes them off), so it is bounded by the pools, not by the session's length. While
// a pool is listed its bytes count in m_refused_n and m_refused_bytes, so the budget and failed counts are the pools
// imported for room now.
#define RETRY_BACKOFF_FRAMES 30
#define RETRY_PASS_FRAMES 1
#define RETRY_IDLE_FRAMES 30
#define RETRY_PER_PASS 32
#define RETRY_PASS_BYTES (64ull << 20)
#define RETRY_PACE_PER_PASS 2
#define RETRY_PACE_PASS_BYTES (4ull << 20)
#define RETRY_BACKOFF_MAX 6
static int mirror_retry;               // TOTK_MEM_MIRROR_RETRY (mirror_mode)
static int mirror_retry_pace;          // TOTK_MIRROR_RETRY_PACE (mirror_mode)
static PoolRec **rlist;                // pool_lock
static int nrl, crl;                   // nrl: stored atomically, read without the lock to skip an empty list
static uint64_t retry_frame;           // replay: the frame of the last pass
static uint64_t retry_next;            // replay: next frame a paced retry pass may run
static volatile int64_t m_retry_n, m_retry_made;   // pools given another try, mirrors made by one
static volatile int64_t m_flush_calls, m_flush_bytes, v_pages, v_skipped, v_mismatch;
static volatile int64_t vt_pages, vt_skipped, vt_mismatch, vt_race, vt_late_wb;   // verify: over the run (vk_mem_verify_log)

static void mirror_mode(int discrete, int host_import) {
    const char *e = cfg_value("TOTK_MEMORY");
    // AMD integrated GPUs on native Windows with at least 12 GiB of memory get the mirrors too: with them the game's
    // frame wait can run a frame ahead (nvn_api_core.c sync_mode refuses that on imported memory). A Radeon 680M gained
    // 5-27% at 1080p, render scale 50, for 560-700 MiB more of the process's memory. Below 12 GiB they stay on import:
    // a pool refused a mirror for room (mirror_fits) stays imported while the frame wait still runs ahead, and nothing
    // guards the GPU's vertex, index and storage reads of imported memory; with the old path such a machine never gets
    // there. Intel integrated GPUs stay on import: the mirror uploads cost 4-6 ms of replay a frame there and brought
    // hundreds of long frames (UHD 770, UHD 750). Linux is left out: there shadow storage already lets the frame wait
    // run ahead, and the mirrors gained nothing on the same 680M under RADV (Mesa 26.2.4, -3 to +1%).
    int amd_uma = 0;
#ifdef _WIN32
    if (!discrete && vk_caps.amd && !plat_is_wine()) {
        float used_mb, total_mb, proc_mb;
        plat_mem_info(&used_mb, &total_mb, &proc_mb);
        amd_uma = total_mb >= 12 * 1024.f;
        if (!amd_uma && strcmp(e, "auto") == 0)
            rt_log("mem: AMD integrated GPU with %.0f MiB of memory, below 12 GiB: import (memory = mirror forces mirrors)",
                   total_mb);
    }
#endif
    int mode = discrete || amd_uma ? 1 : 0;   // 0 import, 1 mirror, 2 verify
    const char *why = discrete ? "auto, discrete gpu" : amd_uma ? "auto, amd integrated gpu on windows" : "auto, uma";
    if (strcmp(e, "auto")) {
        if (!strcmp(e, "import")) mode = 0, why = "TOTK_MEMORY=import";
        else if (!strcmp(e, "mirror")) mode = 1, why = "TOTK_MEMORY=mirror";
        else if (!strcmp(e, "verify")) mode = 2, why = "TOTK_MEMORY=verify";
        else rt_log("mem: TOTK_MEMORY=%s is not import, mirror, verify or auto: auto", e);
    }
    vk_mirror_on = mode > 0;
    mirror_verify = mode == 2;
    // The dirty census is a measurement of its own (what a mirror would upload), not part of the frame: with
    // TOTK_PERF_CENSUS=0 a perf trace measures the frame without its write-watch queries.
    vk_mem_census_on = (rt_trace & RT_TRACE_PERF) && !vk_mirror_on && rt_knob("PERF_CENSUS", "1");
    if ((rt_trace & RT_TRACE_PERF) && !vk_mirror_on && !vk_mem_census_on)
        rt_log("mem: dirty census off (TOTK_PERF_CENSUS=0): no `mem: dirty` lines, no write-watch queries for them");
    const char *g = cfg_get("TOTK_MIRROR_GAP");
    mirror_gap = g && *g ? atoi(g) : 2;
    if (mirror_gap < 0) mirror_gap = 0;
    // Submissions a region stays unwritten before it is frozen. 60 rather than 300: in a fight 100 of the 257 MiB
    // queried a frame lay in regions idle for 30-299 submissions, and a thaw by a write costs about 60 us.
    if (rt_knob("FLUSH_SPAN", "0")) {
        flush_cap = 1;
        rt_log("mem: a pool's flushes copy one span from the lowest to the highest (TOTK_FLUSH_SPAN=1)");
    }
    const char *lz = cfg_value("TOTK_MIRROR_LAZY");
    mirror_poison = !strcmp(lz, "poison");
    mirror_lazy = !strcmp(lz, "count") ? 2 : strcmp(lz, "0") != 0;
    if (mode && mirror_lazy == 1)
        rt_log("mem: mirrors keep only the 64 KiB granules bindings and copies use (TOTK_MIRROR_LAZY=%s)%s", lz,
               mirror_poison ? "; new mirrors are filled with 0x7f7f7f7f before their first granule copy (tests)" : "");
    else if (mode && mirror_lazy == 2)
        rt_log("mem: mirrors copy their whole range on first use; the granules bindings and copies touch are counted "
               "(TOTK_MIRROR_LAZY=count)");
    mirror_retry = rt_knob("MEM_MIRROR_RETRY", "1");
    mirror_retry_pace = rt_knob("MIRROR_RETRY_PACE", "1") != 0;
    if (!mirror_retry && mode)
        rt_log("mem: pools refused a mirror for room stay imported for the session (TOTK_MEM_MIRROR_RETRY=0)");
    const char *fi = cfg_get("TOTK_FREEZE_IDLE");
    freeze_idle = fi && *fi ? atoi(fi) : 60;
    if (freeze_idle < 0) freeze_idle = 0;
    const char *sh = cfg_get("TOTK_SHADOW");
#ifdef _WIN32
    int sh_init = sh && *sh ? strcmp(sh, "0") != 0 : plat_is_wine();
#else
    int sh_init = !sh || !*sh || strcmp(sh, "0");
#endif
    __atomic_store_n(&shadow_on, sh_init, __ATOMIC_RELAXED);
    // Without VK_EXT_external_memory_host (some mobile and older drivers), with it disabled (Qualcomm's Windows driver,
    // vk_device.c create_device) or with TOTK_VK_NO_HOST_IMPORT=1, guest memory is not imported: every CPU-visible pool
    // gets shadow storage, the path Wine already takes (import_pool -> shadow_pool), whatever TOTK_SHADOW says.
    if (!host_import) {
        if (!shadow_is_on()) rt_log("mem: no host import (VK_EXT_external_memory_host): shadow storage%s",
                               sh && *sh ? ", TOTK_SHADOW=0 overridden" : "");
        __atomic_store_n(&shadow_on, 1, __ATOMIC_RELAXED);
    }
    defer_on = shadow_is_on() && cfg_bool("TOTK_SYNC_AHEAD") && strcmp(cfg_value("TOTK_SYNC_AHEAD"), "check") &&
               cfg_bool("TOTK_SHADOW_DEFER");   // check: the wait stays exact, nothing is deferred
    if (defer_on) rt_log("mem: TOTK_SHADOW_DEFER: shadow updates that wait for a reader are queued for the GPU instead");
    // TOTK_SYNC_AHEAD_PARTS on shadow storage: a one-off pixel read waits for the part of the submission that wrote
    // the pixel, as the in-place guards do (vk_ahead.c), instead of the whole submission (shadow_read_part). When
    // mirrors are active, each part's write-back (vk_mem_mirror_part_end / vk_mem_mirror_chunk_end) flushes its writes
    // into the shadow before the part semaphore signals.
    int sh_ahead = shadow_is_on() && cfg_bool("TOTK_SYNC_AHEAD") && strcmp(cfg_value("TOTK_SYNC_AHEAD"), "check");
    shadow_parts = sh_ahead ? rt_knob("SYNC_AHEAD_PARTS", "1") : 0;
    if (shadow_parts) rt_log("mem: shadow reads wait for the part that wrote them (TOTK_SYNC_AHEAD_PARTS)");
    if (shadow_is_on()) rt_log("mem: shadow storage: CPU-visible pools are host-visible copies of guest memory, not imports%s",
                          sh && *sh ? " (TOTK_SHADOW)" : "");
    rt_log("mem: mode %s (%s): %s", mode == 2 ? "verify" : mode ? "mirror" : "import", why,
           mode ? "pools used as buffers get a device-local mirror" :
           shadow_is_on() ? "every CPU-visible pool uses shadow storage" : "every CPU-visible pool is imported host memory");
    vk_ahead_init();
    // Import is the integrated-GPU mode. On a discrete card every draw reads the pools over PCIe (the comment above
    // this section has the measurements), which is the difference between playable and 5 fps when it is not intended.
    if (!mode && discrete)
        rt_log("mem: warning: import on a discrete GPU: the GPU reads the game's pools over PCIe on every draw, far "
               "slower than mirror (the auto default on a discrete GPU); use memory = auto unless testing");
}

// keep: the entries before it are sealed and do not grow.
static void range_add(MRange **a, int *n, int *cap, int keep, PoolRec *r, uint64_t off, uint64_t size) {
    if (*n > keep && (*a)[*n - 1].r == r && (*a)[*n - 1].owner == -1 && (*a)[*n - 1].off + (*a)[*n - 1].size == off) {
        (*a)[*n - 1].size += size;
        return;
    }
    if (*n == *cap) grow((void **)a, cap, sizeof **a);
    (*a)[(*n)++] = (MRange){r, off, size, -1};
}

static void wbl_add(PoolRec *r, uint64_t off, uint64_t size, int owner) {
    if (nwbl > 0 && wbl[nwbl - 1].r == r && wbl[nwbl - 1].owner == owner && wbl[nwbl - 1].off + wbl[nwbl - 1].size == off) {
        wbl[nwbl - 1].size += size;
        return;
    }
    if (nwbl == cwbl) grow((void **)&wbl, &cwbl, sizeof *wbl);
    wbl[nwbl++] = (MRange){r, off, size, owner};
}

static int range_cmp(const void *x, const void *y) {
    const MRange *a = x, *b = y;
    if (a->r != b->r) return (uintptr_t)a->r < (uintptr_t)b->r ? -1 : 1;
    return a->off < b->off ? -1 : a->off > b->off;
}

// Records the ranges as one vkCmdCopyBuffer per pool, overlapping and adjacent ranges merged; to_mirror: buf -> mbuf,
// else mbuf -> buf. Returns the commands recorded; adds what they move to *bytes and *copies.
static int copy_ranges(VkCommandBuffer cb, MRange *a, int n, int to_mirror, uint64_t *bytes, uint64_t *copies) {
    qsort(a, (size_t)n, sizeof *a, range_cmp);
    int rec = 0;
    for (int i = 0; i < n;) {
        PoolRec *r = a[i].r;
        uint64_t lim = r->import_hi - r->import_lo;
        int k = 0;
        for (; i < n && a[i].r == r; i++) {
            uint64_t lo = a[i].off, hi = a[i].off + a[i].size;
            if (hi > lim) hi = lim;
            if (lo >= hi) continue;
            if (k && lo <= mregions[k - 1].srcOffset + mregions[k - 1].size) {
                uint64_t end = mregions[k - 1].srcOffset + mregions[k - 1].size;
                if (hi > end) mregions[k - 1].size += hi - end;
                continue;
            }
            if (k == cregions) grow((void **)&mregions, &cregions, sizeof *mregions);
            mregions[k++] = (VkBufferCopy){lo, lo, hi - lo};
        }
        if (!k) continue;
        if (to_mirror) vkCmdCopyBuffer(cb, r->buf, r->mbuf, (uint32_t)k, mregions);
        else vkCmdCopyBuffer(cb, r->mbuf, r->buf, (uint32_t)k, mregions);
        rec++;
        for (int j = 0; j < k; j++) *bytes += mregions[j].size;
        *copies += (uint64_t)k;
    }
    return rec;
}

static void mbarrier(VkCommandBuffer cb, VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds,
                     VkAccessFlags2 da) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = ss, .srcAccessMask = sa,
                           .dstStageMask = ds, .dstAccessMask = da};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &di);
}

// ---- fills past vk_caps.fill_limit (vk_caps.c vk_caps_driver says which drivers have one)
// The part of a fill at or past the limit is copied from fill_src, which a fill below the limit sets to the value first.
// fill_src serves every command buffer of the one queue the runtime submits to: the barrier before its refill waits
// for the copies out of it that earlier commands in submission order made, from this command buffer or another.
#define FILL_SRC_SIZE ((VkDeviceSize)16 << 20)
static VkBuffer fill_src;
static VmaAllocation fill_src_alloc;
static PlatOnce fill_once = PLAT_ONCE_INIT;

static void fill_src_init(void *arg) {
    (void)arg;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = FILL_SRC_SIZE,
                             .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VkResult r = vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &fill_src, &fill_src_alloc, NULL);
    if (r != VK_SUCCESS) rt_fatal("vk: fill source buffer of %llu MiB: vmaCreateBuffer failed (%d)",
                                  (unsigned long long)(FILL_SRC_SIZE >> 20), (int)r);
    rt_log("vk: fills past %llu MiB of a buffer are copies from a %llu MiB source (TOTK_VK_FILL_LIMIT_MIB)",
           (unsigned long long)(vk_caps.fill_limit >> 20), (unsigned long long)(FILL_SRC_SIZE >> 20));
}

void vk_cmd_fill(VkCommandBuffer cb, VkBuffer b, VkDeviceSize off, VkDeviceSize size, uint32_t value) {
    VkDeviceSize lim = vk_caps.fill_limit;
    if (!lim || off + size <= lim) {
        vkCmdFillBuffer(cb, b, off, size, value);
        return;
    }
    if (off < lim) {
        vkCmdFillBuffer(cb, b, off, lim - off, value);
        size -= lim - off;
        off = lim;
    }
    plat_once(&fill_once, fill_src_init, NULL);
    mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
             VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdFillBuffer(cb, fill_src, 0, size < FILL_SRC_SIZE ? size : FILL_SRC_SIZE, value);
    mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
             VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferCopy rg[64];
    uint32_t k = 0;
    for (VkDeviceSize o = 0; o < size; o += FILL_SRC_SIZE) {
        rg[k++] = (VkBufferCopy){0, off + o, size - o < FILL_SRC_SIZE ? size - o : FILL_SRC_SIZE};
        if (k == sizeof rg / sizeof *rg) vkCmdCopyBuffer(cb, fill_src, b, k, rg), k = 0;
    }
    if (k) vkCmdCopyBuffer(cb, fill_src, b, k, rg);
}

// pool_lock: r's position in pool_index, -1 when it is not there (finalized).
static int index_of(const PoolRec *r) {
    int i = pidx_upper(&pool_index, r->lo) - 1;
    while (i >= 0 && pool_index.e[i].buf != r) i--;
    return i;
}

// mirror_lock: a pool refused for room goes on the retry list, with its backoff. A record that left the index meanwhile
// stays off: pool_fini takes listed records off under pool_lock, so one listed after it would outlive its record.
static void retry_add(PoolRec *r, int why) {
    if (r->rfails < 255) r->rfails++;
    int sh = r->rfails - 1 < RETRY_BACKOFF_MAX ? r->rfails - 1 : RETRY_BACKOFF_MAX;
    r->rafter = mirror_frame + ((uint64_t)RETRY_BACKOFF_FRAMES << sh);
    r->rwhy = (uint8_t)why;
    plat_mutex_lock(&pool_lock);
    if (!r->rlisted && index_of(r) >= 0) {
        if (nrl == crl) grow((void **)&rlist, &crl, sizeof *rlist);
        rlist[nrl] = r;
        __atomic_store_n(&nrl, nrl + 1, __ATOMIC_RELAXED);
        r->rlisted = 1;
    } else if (!r->rlisted) {   // finalized: no longer imported for room
        plat_dec64(&m_refused_n[why]);
        plat_add64(&m_refused_bytes[why], -(int64_t)(r->import_hi - r->import_lo));
    }
    plat_mutex_unlock(&pool_lock);
}

// pool_lock exclusive: r off the retry list, its bytes no longer counted as refused.
static void retry_forget(PoolRec *r) {
    for (int i = 0; i < nrl; i++)
        if (rlist[i] == r) {
            rlist[i] = rlist[nrl - 1];
            __atomic_store_n(&nrl, nrl - 1, __ATOMIC_RELAXED);
            break;
        }
    r->rlisted = 0;
    plat_dec64(&m_refused_n[r->rwhy]);
    plat_add64(&m_refused_bytes[r->rwhy], -(int64_t)(r->import_hi - r->import_lo));
}

static void refuse(PoolRec *r, int why, const char *what) {
    __atomic_store_n(&r->mstate, MS_REFUSED, __ATOMIC_RELEASE);
    uint64_t n = r->import_hi - r->import_lo;
    int again = r->rearmed;
    r->rearmed = 0;
    plat_inc64(&m_refused_n[why]);
    plat_add64(&m_refused_bytes[why], (int64_t)n);
    if (plat_inc32(&m_refused_logged[why]) <= 4) {
        char f[160];
        flag_names(r->flags, f, sizeof f);
        rt_log("mem: pool %#llx+%#llx (%s) stays imported%s: %s", (unsigned long long)r->lo, (unsigned long long)r->size,
               f, again ? " after another try" : "", what);
    }
    if (mirror_retry && (why == MR_BUDGET || why == MR_ALLOC)) retry_add(r, why);
}

// Bytes of device memory VMA holds in blocks and dedicated allocations, over every heap.
static uint64_t vma_block_bytes(VkCtx *c) {
    VmaBudget vb[VK_MAX_MEMORY_HEAPS];
    vmaGetHeapBudgets(c->vma, vb);
    uint64_t s = 0;
    for (uint32_t h = 0; h < c->mem_props.memoryHeapCount && h < VK_MAX_MEMORY_HEAPS; h++) s += vb[h].statistics.blockBytes;
    return s;
}

// Bytes inside VMA's device-local blocks that no allocation holds, the texture pool's blocks included
// (tex_pool_free_bytes gives those apart): a heap's statistics cover every block of the heap, custom pools too
// (VmaBudget::statistics).
static uint64_t tex_pool_free_bytes(void);
static uint64_t vma_free_in_blocks(const VkCtx *c) {
    VmaBudget vb[VK_MAX_MEMORY_HEAPS];
    vmaGetHeapBudgets(c->vma, vb);
    uint64_t s = 0;
    for (uint32_t h = 0; h < c->mem_props.memoryHeapCount && h < VK_MAX_MEMORY_HEAPS; h++)
        if (c->mem_props.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT &&
            vb[h].statistics.blockBytes > vb[h].statistics.allocationBytes)
            s += vb[h].statistics.blockBytes - vb[h].statistics.allocationBytes;
    return s;
}

// The room mirrors may take, read once for mirror_fits: the device-local use and budget (vram: read), the part of the
// use that is free space inside VMA's blocks (free), the system's room before any reserve (host_room_raw).
typedef struct { uint64_t used, budget, free, room; int vram; } MirrorRoom;

static void mirror_room(MirrorRoom *m, uint64_t need) {
    int exact;
    m->room = host_room_raw();
    m->vram = vram_device(&m->used, &m->budget, &exact);
    // Query VMA free-in-blocks here (outside pool_lock); skip it while VRAM has headroom for need.
    uint64_t reserve = m->budget / 8;
    int tight = m->vram && (m->used + reserve >= m->budget || need >= m->budget - m->used - reserve);
    m->free = tight ? vma_free_in_blocks(vk_ctx()) : 0;
    if (m->free > m->used) m->free = m->used;
}

// Mirrors that passed the VRAM test because they fit free space in a block VMA already held (mirror_fits), since start.
static volatile int64_t m_inblock_n, m_inblock_bytes;

// Whether mirror_create's allocation of a mirror of n bytes will take free space in a device-local block VMA already
// holds rather than new device memory: a trial allocation of the same buffer that may not allocate
// (VMA_ALLOCATION_CREATE_NEVER_ALLOCATE_BIT). When out_b/out_a are non-NULL the trial buffer is returned directly for
// mirror_create() to reuse (avoiding a second VMA allocation and any TOCTOU gap); otherwise it is freed at once. VMA
// places it only in one free range large enough for it, so free space split into smaller ranges does not count. The
// trial is held to the memory type mirror_create's allocation tries first, where VMA tries the existing blocks before a
// new one (VmaBlockVector::Allocate); a buffer VMA gives memory of its own (over half a block, or one the driver
// prefers dedicated memory for: VmaAllocator_T::AllocateMemoryOfType) never fits.
// After mkw-recomp (MIT) @ 7f826d2c243b42e3dab671b81b1c0ab7eb2bd308, runtime/gfx/vk/mem/vk_mem_mirror.c
// mirror_in_free_space, which places the mirror itself this way (and in the texture pool's blocks): their 3.5 GB card
// mirrored 372 MiB of pools it refused before and its GPU frame went from 13.5-17.5 ms to 10.5-11.3.
static int mirror_in_block(const VkCtx *c, uint64_t n, VkBuffer *out_b, VmaAllocation *out_a) {
    if (out_b) *out_b = VK_NULL_HANDLE;
    if (out_a) *out_a = NULL;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = pool_usage(c),
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
                                  .requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT};
    uint32_t type;
    if (vmaFindMemoryTypeIndexForBufferInfo(c->vma, &bi, &ai, &type) != VK_SUCCESS) return 0;
    VkDeviceSize heap = c->mem_props.memoryHeaps[c->mem_props.memoryTypes[type].heapIndex].size;
    VkDeviceSize block = heap <= (1ull << 30) ? heap / 8 : c->vma_block;   // VmaAllocator_T::CalcPreferredBlockSize
    if (n > block / 2) return 0;
    VkDeviceBufferMemoryRequirements q = {.sType = VK_STRUCTURE_TYPE_DEVICE_BUFFER_MEMORY_REQUIREMENTS,
                                          .pCreateInfo = &bi};
    VkMemoryDedicatedRequirements dr = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 mr = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &dr};
    vkGetDeviceBufferMemoryRequirements(c->device, &q, &mr);
    if (dr.prefersDedicatedAllocation || dr.requiresDedicatedAllocation) return 0;
    ai.flags = VMA_ALLOCATION_CREATE_NEVER_ALLOCATE_BIT, ai.memoryTypeBits = 1u << type;
    VkBuffer b;
    VmaAllocation a;
    if (vmaCreateBuffer(c->vma, &bi, &ai, &b, &a, NULL) != VK_SUCCESS) return 0;
    if (out_b && out_a) *out_b = b, *out_a = a;
    else vmaDestroyBuffer(c->vma, b, a);
    return 1;
}

// Whether a mirror of n bytes fits m, with taken bytes already promised to other pools (mirror_retry_pass); why, when
// not NULL, gets the reason it does not. An eighth of the driver's VRAM budget stays free for textures and render
// targets; the system's memory has a line of its own, mirror_floor, below the reserve the optional users stop at
// (host_room_raw).
// The driver's use (heapUsage) and VMA's blockBytes count whole blocks with their free space: on a full card that
// refused every mirror, even a 0.0 MiB one ("6503 of 7368 MiB in use" on an 8 GB card), while the blocks held room for
// it. A mirror that fits free space in a block (mirror_in_block, tried for mirror_create: create) adds no device
// memory, so the VRAM test counts the allocations instead: the free space inside the blocks is taken off the use, and
// the eighth stays reserved against what the allocations hold. A mirror that needs a new block is tested against the
// whole blocks, as before. The retry pass (create 0) counts the allocations for every pool and leaves the trial to
// mirror_create, which tests again.
static int mirror_fits(const VkCtx *c, const MirrorRoom *m, uint64_t n, uint64_t taken, int create, char *why,
                       size_t wn, VkBuffer *out_b, VmaAllocation *out_a) {
    if (out_b) *out_b = VK_NULL_HANDLE;
    if (out_a) *out_a = NULL;
    // A mirror that finds no space in VMA's blocks makes a new one (vk_device.c: TOTK_VMA_BLOCK_MIB, 256), and the
    // block's whole size is what the commit grows by, so a whole block has to fit above the floor.
    uint64_t since = __atomic_load_n(&mirror_since, __ATOMIC_RELAXED) + taken, grow_by = n > c->vma_block ? n : c->vma_block;
    uint64_t room = m->room;
    if (room != UINT64_MAX) room = room > since ? room - since : 0;
    if (room != UINT64_MAX && room < mirror_floor + grow_by) {
        if (why)
            snprintf(why, wn, "its %.1f MiB mirror does not fit the system memory left (%.0f MiB, floor %.0f MiB)",
                     n / 1048576.0, room / 1048576.0, mirror_floor / 1048576.0);
        return 0;
    }
    int inblock = 0;
    if (m->vram && m->used + taken + n + m->budget / 8 > m->budget) {
        if (m->used - m->free + taken + n + m->budget / 8 > m->budget) {
            if (why)
                snprintf(why, wn, "its %.1f MiB mirror does not fit the VRAM budget (%.0f of %.0f MiB in use, %.0f "
                         "MiB of it free inside VMA's blocks, %.0f of that in the texture pool's; %s)", n / 1048576.0,
                         m->used / 1048576.0, m->budget / 1048576.0, m->free / 1048576.0,
                         tex_pool_free_bytes() / 1048576.0, "even counting only allocated bytes");
            return 0;
        }
        inblock = !create || mirror_in_block(c, n, out_b, out_a);
        if (!inblock) {
            if (why)
                snprintf(why, wn, "its %.1f MiB mirror does not fit the VRAM budget (%.0f of %.0f MiB in use, %.0f "
                         "MiB of it free inside VMA's blocks, %.0f of that in the texture pool's; %s)", n / 1048576.0,
                         m->used / 1048576.0, m->budget / 1048576.0, m->free / 1048576.0,
                         tex_pool_free_bytes() / 1048576.0, "no free range of a block takes the mirror");
            return 0;
        }
    }
    if (inblock && create) plat_inc64(&m_inblock_n), plat_add64(&m_inblock_bytes, (int64_t)n);
    return 1;
}

// Replay thread, mirror_lock: the pool's mirror on its first buffer use, or from mirror_retry_pass.
static int sp_alloc_page(uint32_t mem_bits, uint32_t *out_enc, VkDeviceMemory *out_mem, VkDeviceSize *out_off) {
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&sparse_lock);
    if (!sp_nfree) {
        if (sp_mem_type == UINT32_MAX) {
            uint32_t best = UINT32_MAX;
            for (uint32_t i = 0; i < c->mem_props.memoryTypeCount; i++) {
                if (!(mem_bits & (1u << i))) continue;
                VkMemoryPropertyFlags f = c->mem_props.memoryTypes[i].propertyFlags;
                if ((f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) && !(f & VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD)) {
                    best = i;
                    break;
                }
            }
            if (best == UINT32_MAX)
                for (uint32_t i = 0; i < c->mem_props.memoryTypeCount; i++)
                    if ((mem_bits & (1u << i)) &&
                        (c->mem_props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
                        best = i;
                        break;
                    }
            if (best == UINT32_MAX) {
                plat_mutex_unlock(&sparse_lock);
                return 0;
            }
            sp_mem_type = best;
        }
        uint32_t mt = sp_mem_type;
        plat_mutex_unlock(&sparse_lock);
        // Check VRAM/system budget before allocating a new 16 MiB slab; on budget miss disable sparse for new pools
        // and still attempt one direct allocation so already-sparse pools can back touched granules.
        MirrorRoom room;
        mirror_room(&room, SPARSE_SLAB_BYTES);
        if (!mirror_fits(c, &room, SPARSE_SLAB_BYTES, 0, 0, NULL, 0, NULL, NULL)) {
            static int logged_budget;
            if (!logged_budget) {
                logged_budget = 1;
                rt_log("mem: sparse VRAM mirror slab limit reached; disabling sparse mirrors for new pools");
            }
            __atomic_store_n(&mirror_sparse, 0, __ATOMIC_RELEASE);
        }
        VkDeviceMemory mem = VK_NULL_HANDLE;
        VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                    .allocationSize = SPARSE_SLAB_BYTES, .memoryTypeIndex = mt};
        if (vkAllocateMemory(c->device, &mai, NULL, &mem) != VK_SUCCESS)
            return 0;
        plat_mutex_lock(&sparse_lock);
        if (sp_nfree) {
            vkFreeMemory(c->device, mem, NULL);   // another thread added a slab meanwhile
        } else {
            if (sp_nslabs == sp_cslabs) {
                sp_cslabs = sp_cslabs ? sp_cslabs * 2 : 8;
                sp_slabs = realloc(sp_slabs, (size_t)sp_cslabs * sizeof *sp_slabs);
            }
            int si = sp_nslabs++;
            sp_slabs[si] = mem;
            if (sp_nfree + (int)SPARSE_SLAB_PAGES > sp_cfree) {
                sp_cfree = sp_nfree + (int)SPARSE_SLAB_PAGES + 256;
                sp_free = realloc(sp_free, (size_t)sp_cfree * sizeof *sp_free);
            }
            for (int p = (int)SPARSE_SLAB_PAGES - 1; p >= 0; p--)
                sp_free[sp_nfree++] = ((uint32_t)(si + 1) << 16) | (uint32_t)p;
        }
    }
    uint32_t enc = sp_free[--sp_nfree];
    int si = (int)(enc >> 16) - 1;
    uint32_t pi = enc & 0xffffu;
    sp_bound_pages++;
    *out_enc = enc;
    *out_mem = sp_slabs[si];
    *out_off = (VkDeviceSize)pi << 16;
    plat_mutex_unlock(&sparse_lock);
    return 1;
}

static void mirror_create(PoolRec *r) {
    VkCtx *c = vk_ctx();
    uint64_t n = r->import_hi - r->import_lo;
    __atomic_add_fetch(&mirror_gen, 1, __ATOMIC_RELEASE);
    vk_bind_epoch_bump();
    if (r->kind != POOL_IMPORT || !r->buf || !n) {
        __atomic_store_n(&r->mstate, MS_REFUSED, __ATOMIC_RELEASE);
        return;
    }
    plat_mutex_lock_shared(&pool_lock);
    int i = index_of(r);
    int alone = i >= 0 && (i == 0 || pool_index.maxhi[i - 1] <= pool_index.e[i].lo) &&
                (i + 1 == pool_index.n || pool_index.e[i + 1].lo >= pool_index.e[i].hi);
    plat_mutex_unlock_shared(&pool_lock);
    if (i < 0) {   // finalized meanwhile
        __atomic_store_n(&r->mstate, MS_REFUSED, __ATOMIC_RELEASE);
        return;
    }
    if (!alone) return refuse(r, MR_OVERLAP, "it overlaps another pool");
    uint64_t r0 = r->import_lo >> SNAP_SHIFT, r1 = (r->import_hi - 1) >> SNAP_SHIFT;
    if (r1 >= SNAP_REGIONS) return refuse(r, MR_UNTRACKED, "outside the write-watched address space");
    MirrorRoom room;
    mirror_room(&room, n);
    char why[256];
    VkBuffer trial_b = VK_NULL_HANDLE;
    VmaAllocation trial_a = NULL;
    int try_sparse = __atomic_load_n(&mirror_sparse, __ATOMIC_ACQUIRE) && n >= (256u << 10);
    if (try_sparse) {
        plat_mutex_lock(&sparse_lock);
        int need_slab = sp_nfree == 0;
        plat_mutex_unlock(&sparse_lock);
        if (need_slab && !mirror_fits(c, &room, SPARSE_SLAB_BYTES, 0, 0, why, sizeof why, NULL, NULL))
            try_sparse = 0;
    }
    if (!try_sparse && !mirror_fits(c, &room, n, 0, 1, why, sizeof why, &trial_b, &trial_a))
        return refuse(r, MR_BUDGET, why);
    gen_lock_x();
    mrep.sync_queries += snap_regions(r0, r1, mepoch);
    int untracked = 0;
    for (uint64_t k = r0; k <= r1; k++) untracked |= snap_untracked[k];
    r->mgen = gen_now;   // the whole-range copy below holds every write observed so far
    plat_mutex_unlock(&gen_lock);
    if (untracked) {
        if (trial_b != VK_NULL_HANDLE) vmaDestroyBuffer(c->vma, trial_b, trial_a);
        return refuse(r, MR_UNTRACKED, "its range is not write-watched");
    }
    if (try_sparse) {
        VkDeviceSize gran = 1ull << GRAN_SHIFT;
        VkDeviceSize ssize = (n + gran - 1) & ~(gran - 1);
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                 .flags = VK_BUFFER_CREATE_SPARSE_BINDING_BIT | VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT,
                                 .size = ssize, .usage = pool_usage(c), .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
        VkBuffer sb = VK_NULL_HANDLE;
        if (vkCreateBuffer(c->device, &bi, NULL, &sb) == VK_SUCCESS) {
            VkMemoryRequirements req;
            vkGetBufferMemoryRequirements(c->device, sb, &req);
            if (req.alignment <= gran) {
                r->mbuf = sb, r->malloc_ = NULL, r->sparse = 1;
                r->ngran = (uint32_t)((n + gran - 1) >> GRAN_SHIFT);
                r->spages = calloc(r->ngran, sizeof *r->spages);
                if (!r->spages) rt_fatal("vk: out of memory (sparse mirror pages)");
                plat_mutex_lock(&sparse_lock);
                sp_virtual_bytes += (int64_t)n;
                plat_mutex_unlock(&sparse_lock);
            } else {
                vkDestroyBuffer(c->device, sb, NULL);
                try_sparse = 0;
            }
        } else {
            try_sparse = 0;
        }
    }
    if (!r->sparse && trial_b != VK_NULL_HANDLE) {
        r->mbuf = trial_b, r->malloc_ = trial_a;
    } else if (!r->sparse) {
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = pool_usage(c),
                                 .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
                                      .requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT};
        uint64_t blocks0 = host_backed != HB_NONE ? vma_block_bytes(c) : 0;
        VkResult res = vmaCreateBuffer(c->vma, &bi, &ai, &r->mbuf, &r->malloc_, NULL);
        if (res != VK_SUCCESS) {
            r->mbuf = VK_NULL_HANDLE, r->malloc_ = NULL;
            snprintf(why, sizeof why, "device-local allocation of %.1f MiB failed (%d)", n / 1048576.0, (int)res);
            return refuse(r, MR_ALLOC, why);
        }
        // What the commit grew by: a new block or a dedicated allocation, 0 when the mirror fit a block already made.
        // Other threads' blocks made meanwhile count too, which only makes the next mirror more careful.
        if (host_backed != HB_NONE) {
            uint64_t blocks1 = vma_block_bytes(c);
            __atomic_add_fetch(&mirror_since, blocks1 > blocks0 ? blocks1 - blocks0 : 0, __ATOMIC_RELAXED);
        }
    }
    plat_mutex_lock(&pool_lock);
    if (nm == mcap) grow((void **)&mlist, &mcap, sizeof *mlist);
    int at = nm;
    while (at > 0 && mlist[at - 1]->import_lo > r->import_lo) at--;
    memmove(mlist + at + 1, mlist + at, (size_t)(nm - at) * sizeof *mlist);
    mlist[at] = r;
    nm++;
    plat_mutex_unlock(&pool_lock);
    if (mirror_lazy) {   // before MS_ON: vk_mem_use reads gmap without mirror_lock from then on
        free(r->gmap), free(r->gsub), r->gsub = NULL;
        r->ngran = r->gleft = (uint32_t)((n + (1ull << GRAN_SHIFT) - 1) >> GRAN_SHIFT);
        r->gbytes = 0;
        r->gmap = calloc((r->ngran + 63) / 64, sizeof *r->gmap);
        if (mirror_verify && mirror_lazy == 1) r->gsub = calloc(r->ngran, sizeof *r->gsub);
        if (!r->gmap || (mirror_verify && mirror_lazy == 1 && !r->gsub)) rt_fatal("vk: out of memory (mirror granules)");
        if (mirror_poison) {   // sealed with or before the first granule copy it precedes (vk_mem_mirror_seal)
            if (npois == cpois) grow((void **)&pois, &cpois, sizeof *pois);
            pois[npois++] = r;
        }
    }
    if (mirror_lazy != 1) {   // lazy: each granule's copy on its first use (mirror_touch)
        range_add(&pend, &npend, &cpend, pend_seal, r, 0, n);
        if (r->smap) shadow_touch(r);   // the copy reads the shadow: see vk_mem_mirror_seal
        mrep.first_bytes += n;
    }
    __atomic_store_n(&r->acc_sub, msub, __ATOMIC_RELEASE);
    __atomic_store_n(&r->mk_sub, msub, __ATOMIC_RELAXED);   // vk_mem_gpu_pending: published by the MS_ON store
    __atomic_store_n(&r->mstate, MS_ON, __ATOMIC_RELEASE);
    mrep.first_n++;
    plat_add64(&m_mirror_run, (int64_t)n);
    plat_inc64(&m_live_n);
    plat_add64(&m_live_bytes, (int64_t)n);
    if (r->rearmed) {
        r->rearmed = 0;
        if (plat_inc64(&m_retry_made) <= 4)
            rt_log("mem: pool %#llx+%#llx got its %.1f MiB mirror on another try (frame %llu)", (unsigned long long)r->lo,
                   (unsigned long long)r->size, n / 1048576.0, (unsigned long long)mirror_frame);
    }
}

static void mirror_forget(PoolRec *r) {
    __atomic_add_fetch(&mirror_gen, 1, __ATOMIC_RELEASE);
    vk_bind_epoch_bump();
    for (int i = 0; i < nm; i++)
        if (mlist[i] == r) {
            memmove(mlist + i, mlist + i + 1, (size_t)(nm - i - 1) * sizeof *mlist);
            nm--;
            plat_dec64(&m_live_n);
            plat_add64(&m_live_bytes, -(int64_t)(r->import_hi - r->import_lo));
            plat_add64(&m_gran_live, -(int64_t)r->gbytes);
            break;
        }
}

// Finalized pools waiting for pool_retire; vk_mem_shutdown destroys those whose callback never ran.
static PoolRec **retiring;
static int nretiring, cretiring;
static PlatMutex retire_lock = PLAT_MUTEX_INIT;

static void pool_retiring(PoolRec *r) {
    plat_mutex_lock(&retire_lock);
    if (nretiring == cretiring) grow((void **)&retiring, &cretiring, sizeof *retiring);
    retiring[nretiring++] = r;
    plat_mutex_unlock(&retire_lock);
}

static void pool_retire(void *arg) {
    plat_mutex_lock(&retire_lock);
    for (int i = 0; i < nretiring; i++)
        if (retiring[i] == arg) { retiring[i] = retiring[--nretiring]; break; }
    plat_mutex_unlock(&retire_lock);
    destroy_rec(vk_ctx(), arg);
}

// Lazy granules: 1 when every granule of [off, off + n) of r's import range is kept (or r keeps all of them). No lock:
// a bit only turns on, after the granule's copy is queued.
static int gran_all(const PoolRec *r, uint64_t off, uint64_t n) {
    uint64_t lim = r->import_hi - r->import_lo;
    if (!r->gmap || !__atomic_load_n(&r->gleft, __ATOMIC_RELAXED) || off >= lim || !n) return 1;
    uint64_t g0 = off >> GRAN_SHIFT, g1 = ((n > lim - off ? lim : off + n) - 1) >> GRAN_SHIFT;
    for (uint64_t w = g0 >> 6; w <= g1 >> 6; w++) {
        uint64_t m = ~0ull;
        if (w == g0 >> 6) m &= ~0ull << (g0 & 63);
        if (w == g1 >> 6) m &= ~0ull >> (63 - (g1 & 63));
        if ((__atomic_load_n(&r->gmap[w], __ATOMIC_ACQUIRE) & m) != m) return 0;
    }
    return 1;
}

// mirror_lock: whether the granule at offset off of r's import range is kept; always with whole-range mirrors.
static int gran_kept(const PoolRec *r, uint64_t off) {
    if (mirror_lazy != 1 || !r->gleft) return 1;
    uint64_t g = off >> GRAN_SHIFT;
    return (r->gmap[g >> 6] >> (g & 63)) & 1;
}

// mirror_lock: queues [off, off + size) of r for the next prologue, without the granules a lazy mirror does not keep.
// Returns the bytes queued.
static uint64_t sync_add(PoolRec *r, uint64_t off, uint64_t size) {
    if (mirror_lazy != 1 || !r->gleft) {
        range_add(&pend, &npend, &cpend, pend_seal, r, off, size);
        return size;
    }
    uint64_t q = 0;
    for (uint64_t a = off, end = off + size, b; a < end; a = b) {
        b = ((a >> GRAN_SHIFT) + 1) << GRAN_SHIFT;
        if (b > end) b = end;
        if (gran_kept(r, a)) range_add(&pend, &npend, &cpend, pend_seal, r, a, b - a), q += b - a;
    }
    return q;
}

// mirror_lock, r mirrored: [off, off + n) of r is used as a buffer by the submission being recorded. Each granule of it
// not used before gets its bit, and (lazy) a copy of the whole granule queued for the next prologue first, as the
// whole range was on a pool's first use: vk_mem_mirror_prologue orders it after every earlier GPU write into guest
// memory (stage_ranges waits for them), and the bit is set after the copy is queued, so a thread that sees the bit
// without the lock records its use behind that copy.
static void mirror_touch(PoolRec *r, uint64_t off, uint64_t n) {
    uint64_t lim = r->import_hi - r->import_lo;
    if (!r->gmap || !r->gleft || off >= lim || !n) return;
    uint64_t end = n > lim - off ? lim : off + n, added = 0;
    for (uint64_t g = off >> GRAN_SHIFT, g1 = (end - 1) >> GRAN_SHIFT; g <= g1; g++) {
        uint64_t bit = 1ull << (g & 63);
        if (r->gmap[g >> 6] & bit) continue;
        uint64_t a = g << GRAN_SHIFT, b = a + (1ull << GRAN_SHIFT) < lim ? a + (1ull << GRAN_SHIFT) : lim;
        if (r->sparse && !r->spages[g]) {
            VkMemoryRequirements req;
            vkGetBufferMemoryRequirements(vk_ctx()->device, r->mbuf, &req);
            uint32_t enc = 0;
            VkDeviceMemory smem = VK_NULL_HANDLE;
            VkDeviceSize soff = 0;
            if (!sp_alloc_page(req.memoryTypeBits, &enc, &smem, &soff)) {
                static int logged_oom;
                if (!logged_oom) {
                    logged_oom = 1;
                    rt_log("mem: out of memory allocating sparse mirror page; disabling sparse mirrors and leaving granule unbound");
                }
                __atomic_store_n(&mirror_sparse, 0, __ATOMIC_RELEASE);
                continue;
            }
            r->spages[g] = enc;
            plat_mutex_lock(&sparse_lock);
            if (sp_nbinds == sp_cbinds) {
                sp_cbinds = sp_cbinds ? sp_cbinds * 2 : 128;
                sp_binds = realloc(sp_binds, (size_t)sp_cbinds * sizeof *sp_binds);
            }
            sp_binds[sp_nbinds++] = (SparseBind){r->mbuf, a, 1ull << GRAN_SHIFT, smem, soff};
            __atomic_store_n(&sp_pending, 1, __ATOMIC_RELEASE);
            plat_mutex_unlock(&sparse_lock);
        }
        if (mirror_lazy == 1) range_add(&pend, &npend, &cpend, pend_seal, r, a, b - a), mrep.first_bytes += b - a;
        if (r->gsub) __atomic_store_n(&r->gsub[g], msub ? msub : 1, __ATOMIC_RELAXED);
        __atomic_store_n(&r->gmap[g >> 6], r->gmap[g >> 6] | bit, __ATOMIC_RELEASE);
        __atomic_store_n(&r->gleft, r->gleft - 1, __ATOMIC_RELAXED);
        added += b - a;
    }
    if (!added) return;
    r->gbytes += added;
    plat_add64(&m_gran_live, (int64_t)added);
    plat_add64(&m_gran_run, (int64_t)added);
    if (mirror_lazy == 1 && r->smap) shadow_touch(r);   // the copies read the shadow: see vk_mem_mirror_seal
}

// Replay thread, the first access of this submission: queues the copies of the pages written since the last sync.
static void mirror_sync(PoolRec *r) {
    uint64_t t0 = qpc();
    uint64_t lo = r->import_lo, hi = r->import_hi;
    uint64_t r0 = lo >> SNAP_SHIFT, r1 = (hi - 1) >> SNAP_SHIFT;
    int excl = 0;
    gen_lock_s();
    for (uint64_t k = r0; k <= r1; k++)
        if (snap_at[k] != mepoch) { excl = 1; break; }
    if (excl) {
        plat_mutex_unlock_shared(&gen_lock);
        gen_lock_x();
        mrep.sync_queries += snap_regions(r0, r1, mepoch);
    }
    uint32_t since = r->mgen;
    for (uint64_t k = r0; k <= r1; k++) {
        if (reg_max[k] <= since) continue;
        uint64_t a = k << SNAP_SHIFT, b = a + (1ull << SNAP_SHIFT);
        if (a < lo) a = lo;
        if (b > hi) b = hi;
        const uint32_t *ch = gen_chunk[a >> GEN_CHUNK_SHIFT];   // a 2 MiB region lies in one chunk
        if (!ch) continue;
        for (uint64_t x = a; x < b; x += 1ull << GEN_PAGE_SHIFT)
            if (ch[(x >> GEN_PAGE_SHIFT) & (GEN_PER_CHUNK - 1)] > since && gran_kept(r, x - lo))
                range_add(&pend, &npend, &cpend, pend_seal, r, x - lo, 1ull << GEN_PAGE_SHIFT), mrep.page_bytes += 1ull << GEN_PAGE_SHIFT;
    }
    r->mgen = gen_now;
    if (excl) plat_mutex_unlock(&gen_lock);
    else plat_mutex_unlock_shared(&gen_lock);
    if (__atomic_load_n(&r->fl_n, __ATOMIC_ACQUIRE)) {
        FlushRange fl[FLUSH_RANGES + 1];
        plat_mutex_lock(&flush_lock);
        int n = r->fl_n;
        memcpy(fl, r->fl, (size_t)n * sizeof *fl);
        uint64_t calls = r->fl_calls, sum = r->fl_sum;
        r->fl_n = 0, r->fl_calls = r->fl_sum = 0;
        plat_mutex_unlock(&flush_lock);
        mrep.flush_calls += calls, mrep.flush_sum += sum;
        for (int i = 0; i < n; i++) {
            uint64_t a = fl[i].lo > lo ? fl[i].lo : lo, b = fl[i].hi < hi ? fl[i].hi : hi;
            if (a >= b) continue;
            uint64_t q = sync_add(r, a - lo, b - a);
            if (!q) continue;
            mrep.flush_n++, mrep.flush_bytes += q;
            if ((rt_trace & RT_TRACE_PERF) && b - a >= 16u << 20)
                rt_log("mem: mirror frame %llu: flush range %.1f MiB at +%.1f MiB of a %.1f MiB pool (%d ranges from %llu "
                       "flushes of %.3f MiB)", (unsigned long long)mirror_frame, (b - a) / 1048576.0, (a - lo) / 1048576.0,
                       (hi - lo) / 1048576.0, n, (unsigned long long)calls, sum / 1048576.0);
        }
    }
    if (r->smap) shadow_touch(r);   // the copies read the shadow: see vk_mem_mirror_seal
    mrep.syncs++;
    mrep.sync_t += qpc() - t0;
    __atomic_store_n(&r->acc_sub, msub, __ATOMIC_RELEASE);
}

// 1 when r is settled for this submission without mirror_lock: refused, or mirrored and synced (*on).
static int mirror_settled(PoolRec *r, int *on) {
    int st = __atomic_load_n(&r->mstate, __ATOMIC_ACQUIRE);
    *on = st == MS_ON;
    return st == MS_REFUSED || (st == MS_ON && __atomic_load_n(&r->acc_sub, __ATOMIC_ACQUIRE) == msub);
}

void vk_mem_use(VkMemSpan *sp, uint64_t n) {
    PoolRec *r = sp->pool;
    int on;
    if (!mirror_settled(r, &on) || (on && !gran_all(r, sp->offset, n))) {
        plat_mutex_lock(&mirror_lock);
        if (r->mstate == MS_NONE) {
            // A transfer can write the imported buffer before its first binding. Wait for that fence to complete
            // before taking the mirror's initial CPU snapshot (adapted from xcx-recomp runtime/vk_memory.c, MIT).
            uint64_t iw = __atomic_load_n(&r->import_write, __ATOMIC_ACQUIRE);
            if (iw && iw > vk_sync_fence_done()) {
                plat_mutex_unlock(&mirror_lock);
                return;
            }
            mirror_create(r);
        }
        on = r->mstate == MS_ON;
        if (on && r->acc_sub != msub) mirror_sync(r);
        if (on) mirror_touch(r, sp->offset, n);
        plat_mutex_unlock(&mirror_lock);
    }
    if (on) sp->buffer = r->mbuf;
}

// The bounds test uses the resolved vertex and index bindings on the sequential replay thread. Only a previously
// populated mirror of a write-watched import can use the page stamps from mirror_sync. Never read a GPU-written
// pool, a virtual mapping, a shadow or a newly created mirror. mk_sub distinguishes successive mirrors.
uint32_t vk_mem_geometry_source(void *pool, VkBuffer buf, uint64_t off, uint64_t addr, uint64_t size) {
    const PoolRec *r = pool;
    if (!r || r->kind != POOL_IMPORT || r->smap || r->mstate != MS_ON || r->mbuf != buf || r->acc_sub != msub ||
        r->mk_sub == msub || r->wb_sub || __atomic_load_n(&r->gpu_written, __ATOMIC_RELAXED) ||
        addr < r->import_lo || addr - r->import_lo != off || addr >= r->import_hi || size > r->import_hi - addr ||
        !gran_all(r, off, size)) return 0;
    return r->mk_sub;
}

// Host-readable geometry source for feedback_split: allows POOL_IMPORT in mirror, import, and non-shadowed shadow modes,
// while rejecting POOL_PHYS, POOL_VIRT, shadowed pools, and any pool written back or written by the GPU.
// Returns the pool's unique nonzero id, or 0 if not eligible.
uint64_t vk_mem_host_source(void *pool, uint64_t addr, uint64_t size) {
    const PoolRec *r = pool;
    return r && r->kind == POOL_IMPORT && !r->smap && !r->wb_sub &&
           !__atomic_load_n(&r->gpu_written, __ATOMIC_RELAXED) &&
           addr >= r->import_lo && addr < r->import_hi && size <= r->import_hi - addr ? r->id : 0;
}

void vk_mem_pick(VkMemSpan *sp, uint64_t n) {
    PoolRec *r = sp->pool;
    int on;
    if (!r) return;
    if (!mirror_settled(r, &on) || (on && !gran_all(r, sp->offset, n))) {
        plat_mutex_lock(&mirror_lock);
        on = r->mstate == MS_ON;
        if (on && r->acc_sub != msub) mirror_sync(r);
        if (on) mirror_touch(r, sp->offset, n);
        plat_mutex_unlock(&mirror_lock);
    }
    if (on) sp->buffer = r->mbuf;
}

int vk_mem_mirror_probe(uint64_t addr, uint64_t n) {
    VkMemSpan sp;
    if (!vk_mirror_on || !vk_mem_resolve(addr, 1, &sp) || !sp.pool) return 0;
    mepoch = vk_texture_epoch();
    vk_mem_use(&sp, n ? n : sp.avail);
    return ((PoolRec *)sp.pool)->mstate == MS_ON;
}

int vk_mem_mirror_lazy(void) { return vk_mirror_on && mirror_lazy == 1; }

// ---- write-back merge
// A storage buffer a shader writes whole records of does not
// go back to guest memory as a plain copy. The CPU may write fields of the same records while the GPU runs: TotK's
// particle emitters write a new particle's whole record into a free slot of a buffer that the simulation shaders update
// (the waterfall splashes and mist, 2026-11-02), and a plain copy puts the mirror's stale copy of those words back over
// them. Instead:
// - record time (gpu_wrote from vk_mem_gpu_wrote_shader): each distinct range of the submission gets room in a snapshot
//   chunk (snap_add);
// - each part's prologue, after the CPU -> mirror copies: the mirror's words of the ranges the part added are copied
//   into their snapshots (snap_copies), the state before the part's GPU work. Words of an earlier part's writes that a
//   later range overlaps are covered by the earlier range's own snapshot;
// - vk_mem_mirror_end: shaders/wb_merge.comp writes each 32-bit word that differs between the mirror and the snapshot
//   into the pool's imported buffer (wb_merge_record), one dispatch per pool and group of ranges.
// Words the GPU left unchanged keep the CPU's value; a word both changed takes the GPU's, as a plain copy would.
// TOTK_WB_MERGE=0 restores the plain copies; so does a pipeline or allocation failure.
#define SNAP_CHUNK (1u << 20)
#define MERGE_SPAN (64ull << 20)   // the bytes of one pool a merge dispatch binds at most
#define MERGE_WORDS (65535u * 64u) // the words one merge dispatch covers at most
#define MERGE_MAX (4ull << 20)     // larger written ranges stay plain copies
typedef struct { PoolRec *r; uint64_t off, size, soff; int chunk, owner; uint8_t snapped, merged; } SnapRange;
typedef struct { VkBuffer buf; VmaAllocation alloc; uint64_t size, used; int host; } SnapChunk;
typedef struct { int n; SnapChunk c[]; } SnapFree;   // a submission's chunks and range lists, pooled at its fence
static SnapRange *snl;              // replay: this submission's merged ranges
static int nsnl, csnl;
static int list_k = -1;             // replay: the chunk the merge range lists of this submission go in, -1 none yet
static uint64_t list_used;
static SnapChunk *chunks;           // replay: this submission's snapshot chunks and merge range lists
static int nchunks, cchunks;
// Chunks a finished submission used (snap_free) wait here for chunk_new, so a frame with merges creates no buffer once
// the pool holds the frames in flight: a VMA allocation that needs a new memory block costs 8-11 ms on the replay
// thread. Chunk sizes are powers of two so that one fits the next request; what the pool cannot hold is destroyed.
#define SNAP_LIST_MIN (64u << 10)
#define SNAP_POOL_N 32
#define SNAP_POOL_BYTES (16ull << 20)
static PlatMutex snap_pool_lock = PLAT_MUTEX_INIT;
static SnapChunk snap_pool[SNAP_POOL_N];
static int nsnap_pool;
static uint64_t snap_pool_bytes;
static struct {
    int tried, ok;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
} WM;

// The write-back merge and staged mirror sync share this pipeline. Only destroy
// handles created successfully, then forget the device entry point as well.
static void merge_release(VkCtx *c) {
    if (WM.pipe) vkDestroyPipeline(c->device, WM.pipe, NULL);
    if (WM.layout) vkDestroyPipelineLayout(c->device, WM.layout, NULL);
    if (WM.dsl) vkDestroyDescriptorSetLayout(c->device, WM.dsl, NULL);
    memset(&WM, 0, sizeof WM);
}

static int merge_init(VkCtx *c) {
    WM.tried = 1;
    WM.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[5];
    for (int i = 0; i < 5; i++)
        b[i] = (VkDescriptorSetLayoutBinding){.binding = (uint32_t)i, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                              .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 5, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof wb_merge_spv,
                                   .pCode = wb_merge_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    if (!WM.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &dsl) != VK_SUCCESS) goto fail;
    WM.dsl = dsl;
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &WM.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    if (vkCreatePipelineLayout(c->device, &li, NULL, &layout) != VK_SUCCESS) goto fail;
    WM.layout = layout;
    if (vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) goto fail;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = WM.layout};
    VkPipeline pipe;
    VkResult res = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    if (res != VK_SUCCESS) goto fail;
    WM.pipe = pipe;
    return WM.ok = 1;
fail:
    merge_release(c);
    WM.tried = 1;   // keep the fallback for this device
    rt_log("mem: write-back merge off: its pipeline could not be created");
    return 0;
}

static int merging(void) {
    if (!merge_wanted()) return 0;
    if (!WM.tried) merge_init(vk_ctx());
    return WM.ok;
}

// A chunk of at least size bytes in chunks[]: the smallest fitting one of the pool, else a new buffer; -1 when the
// allocation fails.
static int chunk_new(uint64_t size, int host) {
    uint64_t want = host ? SNAP_LIST_MIN : SNAP_CHUNK;
    while (want < size) want <<= 1;
    if (nchunks == cchunks) grow((void **)&chunks, &cchunks, sizeof *chunks);
    SnapChunk *ch = &chunks[nchunks];
    int best = -1;
    plat_mutex_lock(&snap_pool_lock);
    for (int i = 0; i < nsnap_pool; i++)
        if (snap_pool[i].host == host && snap_pool[i].size >= want && (best < 0 || snap_pool[i].size < snap_pool[best].size))
            best = i;
    if (best >= 0) {
        *ch = snap_pool[best];
        snap_pool[best] = snap_pool[--nsnap_pool];
        snap_pool_bytes -= ch->size;
    }
    plat_mutex_unlock(&snap_pool_lock);
    if (best < 0) {
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = want,
                                 .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
        VmaAllocationCreateInfo ai = {.usage = host ? VMA_MEMORY_USAGE_AUTO_PREFER_HOST : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
                                      .flags = host ? VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                                          VMA_ALLOCATION_CREATE_MAPPED_BIT : 0};
        if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &ch->buf, &ch->alloc, NULL) != VK_SUCCESS) return -1;
        ch->size = want, ch->host = host;
        mrep.snap_allocs++;
    }
    ch->used = 0;
    return nchunks++;
}

// Record time: room in a snapshot chunk for [off, off+size) of r's mirror, once per open part/chunk. 0: plain copy instead.
static int snap_add(PoolRec *r, uint64_t off, uint64_t size, int owner) {
    for (int i = nsnl; i-- > 0;)
        if (!snl[i].merged && snl[i].owner == owner && snl[i].r == r && snl[i].off == off && snl[i].size == size) return 1;
    int k = -1;
    for (int i = nchunks; i-- > 0;)   // the newest snapshot chunk, if the range fits
        if (chunks[i].used != UINT64_MAX && chunks[i].size - chunks[i].used >= size) { k = i; break; }
    if (k < 0 && (k = chunk_new(size > SNAP_CHUNK ? size : SNAP_CHUNK, 0)) < 0) return 0;
    if (nsnl == csnl) grow((void **)&snl, &csnl, sizeof *snl);
    snl[nsnl++] = (SnapRange){r, off, size, chunks[k].used, k, owner, 0, 0};
    chunks[k].used += (size + 15) & ~15ull;
    return 1;
}

static int snl_has_unsnapped(int chunk) {
    for (int i = 0; i < snl_seal; i++)
        if (!snl[i].snapped && !snl[i].merged && (chunk < 0 || snl[i].owner == chunk)) return 1;
    return 0;
}

// Prologue: the snapshot copies of the sealed ranges belonging to chunk (< 0: all unsnapped).
static void snap_copies(VkCommandBuffer cb, int chunk) {
    for (int i = 0; i < snl_seal; i++) {
        if (snl[i].snapped || snl[i].merged || (chunk >= 0 && snl[i].owner != chunk)) continue;
        VkBufferCopy cp = {snl[i].off, snl[i].soff, snl[i].size};
        vkCmdCopyBuffer(cb, snl[i].r->mbuf, chunks[snl[i].chunk].buf, 1, &cp);
        mrep.snap_bytes += snl[i].size;
        snl[i].snapped = 1;
    }
}

static int snap_cmp(const void *x, const void *y) {
    const SnapRange *a = x, *b = y;
    if (a->r != b->r) return (uintptr_t)a->r < (uintptr_t)b->r ? -1 : 1;
    if (a->chunk != b->chunk) return a->chunk < b->chunk ? -1 : 1;
    return a->off < b->off ? -1 : a->off > b->off;
}

// One dispatch of shaders/wb_merge.comp over n ranges of total words: bindings Post, Pre, Dst, Ranges, Mask; mode 0
// merge, 1 merge that sets the change mask, 2 staged sync that skips the mask's words; wbase: the pool word at Dst's
// offset (the mask's bit index of x = 0). The pipeline is bound.
static void wm_dispatch(VkCommandBuffer cb, const VkDescriptorBufferInfo bi[5], uint32_t n, uint32_t total,
                        uint32_t mode, uint32_t wbase) {
    VkWriteDescriptorSet w[5];
    for (int i = 0; i < 5; i++)
        w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = (uint32_t)i,
                                      .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                      .pBufferInfo = &bi[i]};
    rec_push(WM.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, WM.layout, 0, 5, w);   // in call order (vk_rec.h)
    uint32_t pc[4] = {n, total, mode, wbase};
    vkCmdPushConstants(cb, WM.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cb, (total + 63) / 64, 1, 1);
}

// ---- change masks (TOTK_SYNC_AHEAD_MASK)
// A staged sync of value V (stage_ranges) copies guest memory on the CPU at submit. A range an earlier value W still
// merges back into held W's GPU words only in the mirror then, so V waited for W's merge to land in guest memory before
// it copied. Instead W's merges (mode 1) set a bit per word they wrote into W's slot of the pool's change mask, and V's
// prologue copies the staged words of such a range with the merge shader (mode 2), skipping the words W's bit marks:
// the mirror already holds those, and guest memory gets them from W's merge. A word the CPU wrote after W's merge landed
// but before V's copy keeps the GPU's value in the mirror while guest memory has the CPU's: those ranges are synced
// again once W completes (rs_add, vk_mem_mirror_begin). The slot of a value is cleared by its first merge into the
// pool, in queue order after every earlier reader of the slot (the prologue ends with a barrier to all commands); V
// reads W's slot only while no later value took it (kstamp). One bit per 4 bytes: a pool's 4 slots cost 1/8 of its
// mirror, made on its first masked merge.
static int mask_wanted(void) { return vk_ahead_g.lag && vk_ahead_g.msync && vk_ahead_g.mask; }

static uint64_t storage_align(void) {
    uint64_t a = vk_ctx()->props.limits.minStorageBufferOffsetAlignment;
    return a < 16 ? 16 : a;
}

// Replay thread: value fence's slot of r's change mask, cleared by a fill recorded into cb if fence did not take it yet
// (before the merge's barrier, which makes the fill visible to the merge). 0: no mask (its allocation failed once).
static int mask_take(VkCommandBuffer cb, PoolRec *r, uint64_t fence) {
    if (r->kfail || !fence) return 0;
    if (!r->kbuf) {
        uint64_t al = storage_align(), words = (r->import_hi - r->import_lo + 3) / 4;
        r->kslot = ((words + 31) / 32 * 4 + al - 1) & ~(al - 1);
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = r->kslot * MASK_SLOTS,
                                 .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &r->kbuf, &r->kalloc, NULL) != VK_SUCCESS) {
            r->kbuf = VK_NULL_HANDLE, r->kalloc = NULL, r->kfail = 1;
            plat_mutex_lock(&aw_lock);
            ah_mask_fail++;
            plat_mutex_unlock(&aw_lock);
            return 0;
        }
        memset(r->kstamp, 0, sizeof r->kstamp);
        plat_mutex_lock(&aw_lock);
        ah_mask_pools++, ah_mask_bytes += r->kslot * MASK_SLOTS;
        plat_mutex_unlock(&aw_lock);
    }
    int k = (int)(fence % MASK_SLOTS);
    if (r->kstamp[k] != fence) {
        vk_cmd_fill(cb, r->kbuf, r->kslot * (uint64_t)k, r->kslot, 0);
        r->kstamp[k] = fence;
    }
    return 1;
}

static int mask_held(const PoolRec *r, uint64_t fence) {
    return r->kbuf && fence && r->kstamp[fence % MASK_SLOTS] == fence;
}

// --probe-vkmem: modes 1 and 2 of the merge shader on known words in one host-visible buffer. A cleared mask, a merge
// of two ranges that writes the words differing from their snapshot and sets their bits past wbase, then a staged copy
// from another offset that skips the marked words. 0: passed, -1: no merge pipeline, else the failed check.
int vk_mem_merge_selftest(void) {
    VkCtx *c = vk_ctx();
    if (!WM.tried) merge_init(c);
    if (!WM.ok) return -1;
    enum { NW = 256, WB = 40 };                                 // words per section; the pool word at x = 0
    enum { POST, PRE, DST, STG, DST2, R1, R2, MASK, NSEC };     // sections of the buffer
    uint64_t al = storage_align(), sec = (NW * 4 + al - 1) & ~(al - 1), off[NSEC];
    for (int k = 0; k < NSEC; k++) off[k] = (uint64_t)k * sec;
    uint64_t mbytes = (WB + NW + 31) / 32 * 4;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = off[MASK] + sec,
                             .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VkBuffer b;
    VmaAllocation a;
    VmaAllocationInfo info;
    if (vmaCreateBuffer(c->vma, &bi, &ai, &b, &a, &info) != VK_SUCCESS) return 5;
    uint8_t *m = info.pMappedData;
    uint32_t *post = (uint32_t *)(m + off[POST]), *pre = (uint32_t *)(m + off[PRE]), *dst = (uint32_t *)(m + off[DST]);
    uint32_t *stg = (uint32_t *)(m + off[STG]), *dst2 = (uint32_t *)(m + off[DST2]), *mask = (uint32_t *)(m + off[MASK]);
    uint32_t *r1 = (uint32_t *)(m + off[R1]), *r2 = (uint32_t *)(m + off[R2]);
    for (uint32_t i = 0; i < NW; i++) {
        post[i] = 0x1000 + i * 7;
        pre[i] = i % 5 ? post[i] : post[i] ^ 0xff;   // every fifth word changed on the GPU
        dst[i] = 0xaa000000u | i, stg[i] = 0x55000000u | i, dst2[i] = 0x77000000u | i;
    }
    memset(mask, 0xff, mbytes);   // the fill clears it
    const uint32_t l1[8] = {0, 0, 64, 0, 128, 128, 64, 64}, l2[4] = {0, 8, 200, 0};
    memcpy(r1, l1, sizeof l1);
    memcpy(r2, l2, sizeof l2);
    vmaFlushAllocation(c->vma, a, 0, VK_WHOLE_SIZE);
    VkCommandBuffer cb = vk_upload_begin();
    vk_cmd_fill(cb, b, off[MASK], sec, 0);
    mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
             VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, WM.pipe);
    VkDescriptorBufferInfo d1[5] = {{b, off[POST], NW * 4}, {b, off[PRE], NW * 4}, {b, off[DST], NW * 4},
                                    {b, off[R1], sizeof l1}, {b, off[MASK], sec}};
    wm_dispatch(cb, d1, 2, 128, 1, WB);
    mbarrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
             VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    VkDescriptorBufferInfo d2[5] = {{b, off[STG], NW * 4}, {b, off[STG], NW * 4}, {b, off[DST2], NW * 4},
                                    {b, off[R2], sizeof l2}, {b, off[MASK], sec}};
    wm_dispatch(cb, d2, 1, 200, 2, WB);
    mbarrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
             VK_ACCESS_2_HOST_READ_BIT);
    vk_upload_end();
    vk_upload_flush(1);
    vmaInvalidateAllocation(c->vma, a, 0, VK_WHOLE_SIZE);
    int bad = 0;
    for (uint32_t i = 0; i < NW && !bad; i++) {
        int in = i < 64 || (i >= 128 && i < 192), changed = in && i % 5 == 0;
        uint32_t bit = (mask[(WB + i) / 32] >> ((WB + i) % 32)) & 1;
        if (dst[i] != (changed ? post[i] : (0xaa000000u | i))) bad = 1;
        else if (bit != (uint32_t)changed) bad = 2;
        else if (dst2[i] != (i < 200 && !changed ? stg[8 + i] : (0x77000000u | i))) bad = 4;
    }
    for (uint32_t i = 0; i < WB && !bad; i++)
        if ((mask[i / 32] >> (i % 32)) & 1) bad = 3;
    vmaDestroyBuffer(c->vma, b, a);
    return bad;
}

// merge_back: the merge dispatches of the ranges snl[from, nsnl). Returns the commands recorded; 0 when the range list
// cannot be allocated (the caller copies them plainly).
static SnapRange *wb_tmp;
static int cwb_tmp;

static int wb_merge_record_list(VkCommandBuffer cb, SnapRange *s, int n, uint64_t fence) {
    VkCtx *c = vk_ctx();
    uint64_t align = storage_align();
    qsort(s, (size_t)n, sizeof *s, snap_cmp);
    // the range lists: at most one 16-byte entry per range, each dispatch's list at an aligned offset; the merges of a
    // submission's parts share one chunk while it has room
    uint64_t need = (uint64_t)n * 16 + (uint64_t)n * align;
    int list = list_k;
    if (list < 0 || chunks[list].size - list_used < need) {
        if ((list = chunk_new(need, 1)) < 0) return 0;
        chunks[list].used = UINT64_MAX;   // not a snapshot chunk
        list_k = list, list_used = 0;
    }
    VmaAllocationInfo li;
    vmaGetAllocationInfo(c->vma, chunks[list].alloc, &li);
    uint32_t *lm = li.pMappedData;
    uint64_t lo = list_used;
    int rec = 0;
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, WM.pipe);
    for (int i = 0; i < n;) {
        uint64_t base = s[i].off & ~(align - 1), end = s[i].off + s[i].size;
        uint32_t total = 0;
        int j = i;
        lo = (lo + align - 1) & ~(align - 1);
        uint64_t l0 = lo;
        for (; j < n && s[j].r == s[i].r && s[j].chunk == s[i].chunk; j++) {
            uint64_t e = s[j].off + s[j].size > end ? s[j].off + s[j].size : end;
            if (j > i && (e - base > MERGE_SPAN || total + s[j].size / 4 > MERGE_WORDS)) break;
            end = e;
            uint32_t *q = lm + lo / 4;
            q[0] = (uint32_t)((s[j].off - base) / 4), q[1] = (uint32_t)(s[j].soff / 4), q[2] = (uint32_t)(s[j].size / 4);
            q[3] = total;
            total += (uint32_t)(s[j].size / 4);
            lo += 16;
            mrep.merge_bytes += s[j].size;
        }
        PoolRec *r = s[i].r;
        int mk = mask_wanted() && mask_held(r, fence);   // merge_back took the masks before its barrier
        VkDescriptorBufferInfo lb = {chunks[list].buf, l0, (uint64_t)(j - i) * 16};
        VkDescriptorBufferInfo bi[5] = {{r->mbuf, base, end - base}, {chunks[s[i].chunk].buf, 0, chunks[s[i].chunk].size},
                                        {r->buf, base, end - base}, lb,
                                        mk ? (VkDescriptorBufferInfo){r->kbuf, r->kslot * (fence % MASK_SLOTS), r->kslot}
                                           : lb};   // mode 0 reads no mask
        wm_dispatch(cb, bi, (uint32_t)(j - i), total, mk ? 1 : 0, (uint32_t)(base / 4));
        mrep.merge_dispatches++;
        rec += 3;
        i = j;
    }
    vmaFlushAllocation(c->vma, chunks[list].alloc, 0, VK_WHOLE_SIZE);
    list_used = lo;
    for (int i = 0; i < n; i++) s[i].r->wb_sub = msub;
    return rec;
}

// The word merge of the open ranges belonging to chunk (< 0: all open ranges) into guest/shadow memory, noted as
// landing with part seq (0: the value); a range list that cannot be allocated leaves them to plain copies. Closes them.
static int merge_back_sel(VkCommandBuffer cb, uint64_t fence, uint64_t seq, int chunk) {
    int n = 0;
    for (int i = 0; i < nsnl; i++)
        if (!snl[i].merged && (chunk < 0 || snl[i].owner == chunk)) n++;
    if (!n) return 0;
    while (cwb_tmp < n) grow((void **)&wb_tmp, &cwb_tmp, sizeof *wb_tmp);
    int k = 0;
    for (int i = 0; i < nsnl; i++)
        if (!snl[i].merged && (chunk < 0 || snl[i].owner == chunk)) {
            wb_tmp[k++] = snl[i];
            snl[i].merged = 1;
        }
    int masks = mask_wanted();
    for (int i = 0; masks && i < n; i++) mask_take(cb, wb_tmp[i].r, fence);
    // the merge reads the mirror the submission's shaders wrote, writes the imported/shadow buffers and sets bits in the
    // masks the fills above cleared
    mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
             VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    int m = wb_merge_record_list(cb, wb_tmp, n, fence);
    if (m && vk_ahead_g.lag)
        for (int i = 0; i < n; i++)
            aw_put(wb_tmp[i].r->import_lo + wb_tmp[i].off, wb_tmp[i].r->import_lo + wb_tmp[i].off + wb_tmp[i].size,
                   fence, seq, masks && mask_held(wb_tmp[i].r, fence) ? 0 : AK_PLAIN);
    if (m && vk_ahead_on)   // the merge writes guest memory when the GPU runs it
        for (int i = 0; i < n; i++) vk_ahead_read(wb_tmp[i].r->import_lo + wb_tmp[i].off, wb_tmp[i].size, AH_WBM, fence);
    if (!m) {   // no range list: copy them plainly
        for (int i = 0; i < n; i++) wbl_add(wb_tmp[i].r, wb_tmp[i].off, wb_tmp[i].size, chunk);
    }
    mbarrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
             VK_PIPELINE_STAGE_2_HOST_BIT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
             VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    return m + 1;
}

static MRange *wbl_tmp;
static int cwbl_tmp;

static int wbl_match(const MRange *m, int chunk, int small_only) {
    if (chunk >= 0 && m->owner != chunk) return 0;
    if (small_only && m->size > RB_SPLIT_MAX_SIZE) return 0;
    return 1;
}

static int copy_wbl_sel(VkCommandBuffer cb, uint64_t fence, uint64_t seq, int chunk, int small_only) {
    int n = 0;
    for (int i = 0; i < nwbl; i++)
        if (wbl_match(&wbl[i], chunk, small_only)) n++;
    if (!n) return 0;
    while (cwbl_tmp < n) grow((void **)&wbl_tmp, &cwbl_tmp, sizeof *wbl_tmp);
    int k = 0, keep = 0;
    for (int i = 0; i < nwbl; i++)
        if (wbl_match(&wbl[i], chunk, small_only)) wbl_tmp[k++] = wbl[i];
        else wbl[keep++] = wbl[i];
    nwbl = keep;
    mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
             VK_ACCESS_2_TRANSFER_READ_BIT);
    for (int i = 0; i < n; i++) wbl_tmp[i].r->wb_sub = msub;
    if (vk_ahead_g.lag)
        for (int i = 0; i < n; i++)
            aw_add(wbl_tmp[i].r->import_lo + wbl_tmp[i].off, wbl_tmp[i].r->import_lo + wbl_tmp[i].off + wbl_tmp[i].size,
                   fence, seq);
    if (vk_ahead_on)
        for (int i = 0; i < n; i++) vk_ahead_read(wbl_tmp[i].r->import_lo + wbl_tmp[i].off, wbl_tmp[i].size, AH_WB, fence);
    mrep.wb_ranges += (uint64_t)n;
    int rec = copy_ranges(cb, wbl_tmp, n, 0, &mrep.wb_bytes, &mrep.wb_copies) + 2;
    mbarrier(cb, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
             VK_PIPELINE_STAGE_2_HOST_BIT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
             VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    return rec;
}

static void snap_free(void *arg) {   // completion thread: the submission is done with its chunks
    SnapFree *f = arg;
    plat_mutex_lock(&snap_pool_lock);
    for (int i = 0; i < f->n; i++) {
        SnapChunk *ch = &f->c[i];
        if (nsnap_pool == SNAP_POOL_N || snap_pool_bytes + ch->size > SNAP_POOL_BYTES) continue;
        snap_pool[nsnap_pool++] = *ch;
        snap_pool_bytes += ch->size;
        ch->buf = VK_NULL_HANDLE;
    }
    plat_mutex_unlock(&snap_pool_lock);
    for (int i = 0; i < f->n; i++)
        if (f->c[i].buf) vmaDestroyBuffer(vk_ctx()->vma, f->c[i].buf, f->c[i].alloc);
    free(f);
}

// Record time: the submission being recorded writes [off, off+size) of r's guest range, directly into the imported
// buffer or into the mirror whose bytes go back at its end. Keeps the regions unfrozen until the GPU is past it
// (reg_gpu). Shadow storage needs nothing: the GPU writes the shadow and the CPU copies it back, thawing as it goes.
static void gpu_writes(const PoolRec *r, uint64_t off, uint64_t size) {
    if (!freeze_idle || r->smap) return;
    uint64_t a = r->import_lo + off, b = a + size;
    if (b <= a || b > RT_ADDRESS_LIMIT) return;
    uint64_t f = vk_exec_recording_fence();
    if (!f) f = vk_sync_issued() + 1;
    int frozen = 0;
    for (uint64_t j = a >> REG_SHIFT; j <= (b - 1) >> REG_SHIFT; j++) {
        if (__atomic_load_n(&reg_gpu[j], __ATOMIC_RELAXED) < f) __atomic_store_n(&reg_gpu[j], f, __ATOMIC_RELAXED);
        frozen |= mem_frozen(j << REG_SHIFT);
    }
    if (frozen) mem_thaw(a, b - a), plat_inc64(&n_thaw_gpu);
}

static void gpu_wrote(const VkMemSpan *sp, uint64_t size, int shader) {
    PoolRec *r = sp->pool;
    if (r && size) {
        if (!__atomic_load_n(&r->gpu_written, __ATOMIC_RELAXED)) __atomic_store_n(&r->gpu_written, 1, __ATOMIC_RELAXED);
        gpu_writes(r, sp->offset, size);
    }
    if (!r || !size) return;
    if (vk_mirror_on && r->mstate == MS_NONE && sp->buffer == r->buf) {
        // vk_sync_submit publishes the next fence value only after recording all parts of this submission.
        __atomic_store_n(&r->import_write, vk_sync_issued() + 1, __ATOMIC_RELEASE);
        return;
    }
    if (r->mstate != MS_ON || sp->buffer != r->mbuf) return;
    plat_mutex_lock(&mirror_lock);
    if (!gran_all(r, sp->offset, size)) {   // the caller's VK_MEM_USE / VK_MEM_PICK covered less than it writes
        static volatile int32_t logged;
        plat_inc64(&m_gran_missed);
        if (plat_inc32(&logged) <= 4)
            rt_log("mem: a GPU write at pool %#llx offset %#llx (%llu bytes) reaches mirror granules its binding did not "
                   "mark: marked now", (unsigned long long)r->lo, (unsigned long long)sp->offset, (unsigned long long)size);
        mirror_touch(r, sp->offset, size);
    }
    // A binding to the end of its pool (no size) can span hundreds of MiB: those stay copies. TOTK_SYNC_AHEAD=1 in place
    // (vk_ahead_g.wbmerge): the copies' and updates' writes merge too. A plain copy back lands when the GPU runs it, after
    // the game, told the value is done a frame early, may have written other words of the range for the next frame,
    // and would put the older words back; the merge writes only the words this value changed.
    int owner = vk_exec_current_chunk();
    if ((shader || vk_ahead_g.wbmerge) && !(sp->offset & 3) && !(size & 3) && size <= MERGE_MAX && merging() && snap_add(r, sp->offset, size, owner)) {
        plat_mutex_unlock(&mirror_lock);
        return;
    }
    wbl_add(r, sp->offset, size, owner);
    // Non-shadow part/chunk write-backs only copy small wbl entries (<= RB_SPLIT_MAX_SIZE).
    // Clear part tracking in aw[] so larger deferred copies wait for the full submission fence.
    if (!shadow_is_on() && size > RB_SPLIT_MAX_SIZE && vk_ahead_g.lag) {
        uint64_t f = vk_exec_recording_fence();
        aw_add(r->import_lo + sp->offset, r->import_lo + sp->offset + size, f ? f : vk_sync_issued() + 1, 0);
    }
    plat_mutex_unlock(&mirror_lock);
}
void vk_mem_gpu_wrote(const VkMemSpan *sp, uint64_t size) { gpu_wrote(sp, size, 0); }
void vk_mem_gpu_wrote_shader(const VkMemSpan *sp, uint64_t size) { gpu_wrote(sp, size, 1); }

// Adds [a, b) to l, n sorted ranges that do not touch; returns the new count. Above cap ranges (l holds cap + 1) the two
// nearest merge, so a full list copies the fewest bytes that were not flushed; cap 1 keeps one span over all flushes.
static int flush_add(FlushRange *l, int n, uint64_t a, uint64_t b, int cap) {
    int i = 0;
    while (i < n && l[i].hi < a) i++;
    int j = i;
    for (; j < n && l[j].lo <= b; j++) {
        if (l[j].lo < a) a = l[j].lo;
        if (l[j].hi > b) b = l[j].hi;
    }
    memmove(l + i + 1, l + j, (size_t)(n - j) * sizeof *l);
    l[i] = (FlushRange){a, b};
    n += 1 - (j - i);
    if (n > cap) {
        int k = 0;
        for (int x = 1; x + 1 < n; x++)
            if (l[x + 1].lo - l[x].hi < l[k + 1].lo - l[k].hi) k = x;
        l[k].hi = l[k + 1].hi;
        memmove(l + k + 1, l + k + 2, (size_t)(n - k - 2) * sizeof *l);
        n--;
    }
    return n;
}

int vk_mem_flush_add_probe(void) {
    FlushRange l[5];
    int n = 0;
    n = flush_add(l, n, 0x8000, 0x9000, 4);
    n = flush_add(l, n, 0x1000, 0x2000, 4);
    n = flush_add(l, n, 0x4000, 0x5000, 4);
    if (n != 3 || l[0].lo != 0x1000 || l[1].lo != 0x4000 || l[2].hi != 0x9000) return 1;   // kept apart, sorted
    n = flush_add(l, n, 0x2000, 0x3000, 4);
    if (n != 3 || l[0].hi != 0x3000) return 2;                                             // touching ranges join
    n = flush_add(l, n, 0x800, 0x8800, 4);
    if (n != 1 || l[0].lo != 0x800 || l[0].hi != 0x9000) return 3;                         // one covers several
    n = 0;
    n = flush_add(l, n, 0x10000, 0x11000, 2);
    n = flush_add(l, n, 0x40000, 0x41000, 2);
    n = flush_add(l, n, 0x12000, 0x13000, 2);                                              // over the cap: nearest merge
    if (n != 2 || l[0].lo != 0x10000 || l[0].hi != 0x13000 || l[1].lo != 0x40000) return 4;
    n = 0;
    n = flush_add(l, n, 0x10000, 0x11000, 1);
    n = flush_add(l, n, 0x40000, 0x41000, 1);
    if (n != 1 || l[0].lo != 0x10000 || l[0].hi != 0x41000) return 5;                      // TOTK_FLUSH_SPAN=1
    return 0;
}

uint64_t vk_mem_mirror_uploaded(void) {
    plat_mutex_lock(&mirror_stat_lock);
    uint64_t n = macc.upload_bytes;
    plat_mutex_unlock(&mirror_stat_lock);
    return n;
}

void nvn_pool_flushed(const pool_t *p, uint64_t off, uint64_t size) {
    if (!vk_mirror_on || !size || !p->mem) return;
    plat_inc64(&m_flush_calls);
    plat_add64(&m_flush_bytes, (int64_t)size);
    plat_mutex_lock_shared(&pool_lock);
    const pidx_ent *e = pidx_find(&pool_index, (uintptr_t)p->mem, 0);
    PoolRec *r = e && e->key == p ? e->buf : NULL;
    if (r && r->mstate == MS_ON) {
        uint64_t a = ((uintptr_t)p->mem + off) & ~0xfffull, b = ((uintptr_t)p->mem + off + size + 0xfff) & ~0xfffull;
        plat_mutex_lock(&flush_lock);
        __atomic_store_n(&r->fl_n, flush_add(r->fl, r->fl_n, a, b, flush_cap), __ATOMIC_RELEASE);
        r->fl_calls++, r->fl_sum += size;
        plat_mutex_unlock(&flush_lock);
    }
    plat_mutex_unlock_shared(&pool_lock);
}

// Masked staged syncs (change masks): smk[i], the value whose mask compacted range i of a stage_ranges call is copied
// past (0: a plain copy); the ranges to sync again once that value completed (bounded: a full queue makes the range
// wait instead). Replay thread, mirror_lock.
#define RS_MAX 256
#define STG_LIST (64u << 10)   // room for a masked staging buffer's range lists
typedef struct { uint64_t lo, hi, w; } RSync;
static RSync rsq[RS_MAX];
static int nrsq;
static uint64_t *smk;
static int csmk;
typedef struct { MRange m; uint64_t w; } MaskedR;
static MaskedR *mtmp;
static int cmtmp;

static int rs_add(uint64_t lo, uint64_t hi, uint64_t w) {
    if (hi <= lo) return 1;
    for (int i = 0; i < nrsq; i++)
        if (rsq[i].lo == lo && rsq[i].hi == hi) {
            if (w > rsq[i].w) rsq[i].w = w;
            return 1;
        }
    if (nrsq == RS_MAX) return 0;
    rsq[nrsq++] = (RSync){lo, hi, w};
    return 1;
}

// vk_mem_mirror_begin, mirror_lock held: the queued ranges whose writer completed go into this submission's syncs, by
// guest address: the pool may have gone or lost its mirror meanwhile.
static void rs_take(void) {
    if (!nrsq) return;
    uint64_t done = vk_sync_fence_done();
    int k = 0, took = 0;
    plat_mutex_lock_shared(&pool_lock);
    for (int i = 0; i < nrsq; i++) {
        if (rsq[i].w > done) { rsq[k++] = rsq[i]; continue; }
        const pidx_ent *e = pidx_find(&pool_index, rsq[i].lo, rsq[i].hi - rsq[i].lo);
        PoolRec *r = e ? e->buf : NULL;
        if (!r || r->kind != POOL_IMPORT || r->mstate != MS_ON || rsq[i].lo < r->import_lo || rsq[i].hi > r->import_hi)
            continue;
        range_add(&pend, &npend, &cpend, pend_seal, r, rsq[i].lo - r->import_lo, rsq[i].hi - rsq[i].lo);
        if (r->smap) shadow_touch(r);
        took++;
    }
    nrsq = k;
    plat_mutex_unlock_shared(&pool_lock);
    if (!took) return;
    plat_mutex_lock(&aw_lock);
    ah_resync_n += (uint64_t)took;
    plat_mutex_unlock(&aw_lock);
}

// gen_lock exclusive: freezes up to FREEZE_PER_SUB candidate regions still idle. The query after the
// protection collects the writes made before it took effect.
static void freeze_pass(void) {
    uint64_t gpu_done = vk_sync_fence_done();
    for (int done = 0; nfcand && done < FREEZE_PER_SUB;) {
        uint64_t j = fcand[--nfcand], a = j << REG_SHIFT;
        if (ww_ep - reg_last[j] < (uint32_t)freeze_idle || mem_frozen(a)) continue;
        if (__atomic_load_n(&reg_gpu[j], __ATOMIC_RELAXED) > gpu_done) { plat_inc64(&n_frz_gpu); continue; }   // gpu_writes
        done++;
        if (!mem_freeze(a)) { n_frz_refused++; continue; }
        query_stamp(a, a + (1ull << REG_SHIFT), ++gen_now);
    }
}

// Submission start, before any part of it is recorded (vk_mem_mirror_begin): paced every RETRY_PASS_FRAMES (or every
// RETRY_BACKOFF_FRAMES when mirror_retry_pace is off), up to RETRY_PACE_PER_PASS / RETRY_PER_PASS pools of the retry
// list whose backoff is over and whose mirror fits the room now (one MirrorRoom for the pass, the pools let through
// before it counted) get their mirror here, from mirror_create, which reads the room again and may refuse once more.
// Draws pay nothing: a refused pool is settled without a lock (mirror_settled), over live records only.
// The switch happens only at this boundary, so a submission records every use of the pool against one buffer: the
// imported one in the submissions before, the mirror from this one on. A GPU write recorded into the imported buffer
// is noted (vk_mem_gpu_pending, at record time) while the pool is still refused, never after the mirror exists.
// The mirror starts from guest memory after every GPU write that landed there while the pool was imported:
// - the whole-range copy into the mirror runs in the prologue of this submission's first part, on the graphics queue
//   after every earlier submission, behind a barrier from all commands' memory writes (vk_mem_mirror_prologue):
//   in-place storage writes, copies and fills into the imported buffer are done and visible when the copy reads it;
// - TOTK_SYNC_AHEAD=1 in place copies the range on the CPU instead (stage_ranges), after waiting for the newest earlier
//   value that writes into it (aw, which lists in-place GPU writes into guest memory as well as write-backs);
// - mirror_create stamps mgen after the snapshot of the pool's regions, so CPU writes from then on are synced again;
// - its generation bump drops every binding resolved to the imported buffer (vk_mem_gen); none outlives a submission
//   anyway, as vk_mem_mirror_begin bumps it too.
static void mirror_retry_pass(void) {
    if (!__atomic_load_n(&nrl, __ATOMIC_RELAXED)) return;
    uint64_t frame = mirror_frame;
    if (mirror_retry_pace) {
        if (frame < retry_next) return;
    } else {
        if (frame - retry_frame < RETRY_BACKOFF_FRAMES) return;
    }
    retry_frame = frame;
    int per_pass = mirror_retry_pace ? RETRY_PACE_PER_PASS : RETRY_PER_PASS;
    uint64_t pass_bytes = mirror_retry_pace ? RETRY_PACE_PASS_BYTES : RETRY_PASS_BYTES;
    VkCtx *c = vk_ctx();
    MirrorRoom room;
    mirror_room(&room, UINT64_MAX);
    uint64_t taken = 0;
    PoolRec *pick[RETRY_PER_PASS];
    int given = 0, made = 0;
    plat_mutex_lock(&mirror_lock);
    plat_mutex_lock(&pool_lock);
    for (int i = 0; i < nrl && given < per_pass;) {
        PoolRec *r = rlist[i];
        uint64_t n = r->import_hi - r->import_lo;
        if (r->dying || frame < r->rafter || (given && taken + n > pass_bytes) ||
            !mirror_fits(c, &room, n, taken, 0, NULL, 0, NULL, NULL)) {
            i++;
            continue;
        }
        retry_forget(r);   // the last entry moves to i
        pick[given++] = r;
        taken += n;
    }
    plat_mutex_unlock(&pool_lock);
    for (int i = 0; i < given; i++) {   // mirror_create takes pool_lock itself
        pick[i]->rearmed = 1;
        __atomic_store_n(&pick[i]->mstate, MS_NONE, __ATOMIC_RELEASE);
        mirror_create(pick[i]);
        if (pick[i]->mstate == MS_ON) made++;
    }
    plat_mutex_unlock(&mirror_lock);
    retry_next = frame + (uint64_t)(made ? RETRY_PASS_FRAMES : RETRY_IDLE_FRAMES);
    if (given && plat_add64(&m_retry_n, given) == given)
        rt_log("mem: frame %llu: %d pools refused a mirror for room get another try (%.1f MiB)", (unsigned long long)frame,
               given, taken / 1048576.0);
}

int vk_mem_mirror_retry_probe(uint64_t addr, int stage) {
    VkMemSpan sp;
    if (!vk_mirror_on || !mirror_retry || !vk_mem_resolve(addr, 1, &sp) || !sp.pool) return 0;
    PoolRec *r = sp.pool;
    if (stage == 0) {
        plat_mutex_lock(&mirror_lock);
        if (r->mstate == MS_NONE) refuse(r, MR_BUDGET, "refused by --probe-vkexec");
        plat_mutex_unlock(&mirror_lock);
    } else {
        r->rafter = 0;
        retry_next = 0;
        retry_frame = mirror_frame - RETRY_BACKOFF_FRAMES;   // a pass is due
        mirror_retry_pass();
    }
    return r->mstate == MS_REFUSED && r->rlisted ? 1 : stage && r->mstate == MS_ON ? 2 : 0;
}

void vk_mem_mirror_begin(void) {
    part_on = RT_KNOB_ON(shadow_parts) || (vk_ahead_g.lag && RT_KNOB_ON(vk_ahead_g.parts)), part_direct = 0;
    if (!vk_mirror_on) {   // import mode: the texture checks' snapshots still skip frozen regions
        // TOTK_SYNC_AHEAD=check notes in-place bindings where the replay resolves them: a new generation per submission
        // makes it resolve them again in each, as mirror mode does.
        if (vk_ahead_on) __atomic_add_fetch(&mirror_gen, 1, __ATOMIC_RELEASE), vk_bind_epoch_bump();
        if (!freeze_idle) return;
        gen_lock_x();
        ww_ep++;
        freeze_pass();
        plat_mutex_unlock(&gen_lock);
        return;
    }
    uint64_t t0 = qpc();
    if (nrsq) {
        plat_mutex_lock(&mirror_lock);
        rs_take();
        plat_mutex_unlock(&mirror_lock);
    }
    nsnl = snl_seal = nchunks = 0;   // the previous submission handed its chunks to snap_free
    list_k = -1, list_used = 0;
    uint32_t prev = msub;
    msub = msub + 1 ? msub + 1 : 1;
    __atomic_add_fetch(&mirror_gen, 1, __ATOMIC_RELEASE);
    vk_bind_epoch_bump();
    mepoch = vk_texture_epoch();
    uint64_t q = 0, run0 = 0, run1 = 0;
    int have = 0;
    plat_mutex_lock_shared(&pool_lock);
    gen_lock_x();
    ww_ep++;
    uint64_t b0 = ww_bytes;
    for (int i = 0; i < nm; i++) {
        const PoolRec *r = mlist[i];
        if (r->acc_sub != prev) continue;
        uint64_t a = r->import_lo >> SNAP_SHIFT, b = (r->import_hi - 1) >> SNAP_SHIFT;
        if (have && a <= run1 + 1 + (uint64_t)mirror_gap) {
            if (b > run1) run1 = b;
            continue;
        }
        if (have) q += snap_regions(run0, run1, mepoch);
        run0 = a, run1 = b, have = 1;
    }
    if (have) q += snap_regions(run0, run1, mepoch);
    mrep.presnap_bytes += ww_bytes - b0;
    if (freeze_idle) freeze_pass();
    plat_mutex_unlock(&gen_lock);
    plat_mutex_unlock_shared(&pool_lock);
    if (mirror_retry) mirror_retry_pass();
    mrep.subs++;
    mrep.presnap_queries += q;
    mrep.presnap_t += qpc() - t0;
}

// With shadow storage a mirror copies from the shadow, which vk_mem_shadow_sync brings up to date only for the pools
// touched before it runs; mirror_sync and mirror_create touch theirs after queuing the copies. In a chunked replay the
// recording threads queue copies while the replay thread runs a part's prologue: a copy queued after that prologue's
// shadow sync read the shadow before the CPU's write reached it (with TOTK_SHADOW_DEFER the write is a GPU copy of
// the next prologue, so always), and the mirror, marked synced, kept the old bytes until the CPU wrote the page again.
// In the Depths, terrain loaded with those pages stood as stretched slabs over the ground for the rest of the session.
// So the prologue seals the queues before the shadow sync and copies only what was sealed; the rest waits for the next
// prologue, whose shadow sync comes first.
void vk_mem_mirror_seal(int chunk) {
    (void)chunk;
    plat_mutex_lock(&mirror_lock);
    pend_seal = npend, snl_seal = nsnl, pois_seal = npois;
    plat_mutex_unlock(&mirror_lock);
}

int vk_mem_mirror_pending(int chunk) {
    plat_mutex_lock(&mirror_lock);
    int n = pend_seal || pois_seal || snl_has_unsnapped(chunk);
    plat_mutex_unlock(&mirror_lock);
    return n;
}

#define STG_BLOCK (64ull << 20)   // staging pool blocks (vk_staging)
#define STG_RECYCLE_MIN (64ull << 10)
#define STG_RECYCLE_MAX (4ull << 20)
#define STG_RECYCLE_N 16
#define STG_RECYCLE_BYTES (16ull << 20)

typedef struct { VkBuffer b; VmaAllocation a; void *map; uint64_t size; } StgChunk;
typedef struct { VkBuffer b; VmaAllocation a; void *map; uint64_t cap; } StgFree;

// Leaf mutex: never held across vk_staging() or vmaDestroyBuffer().
static PlatMutex stg_recycle_lock = PLAT_MUTEX_INIT;
static StgChunk stg_recycle[STG_RECYCLE_N];
static int stg_recycle_n;
static uint64_t stg_recycle_bytes;

static int stg_pool_mode(void) {
    static int v = -1;
    int m = __atomic_load_n(&v, __ATOMIC_ACQUIRE);
    if (m < 0) {
        m = rt_knob("MIRROR_STG_POOL", "1");
        __atomic_store_n(&v, m, __ATOMIC_RELEASE);
    }
    return m;
}

static void prologue_stg_get(uint64_t need, VkBuffer *b, VmaAllocation *a, void **map, uint64_t *cap) {
    if (RT_KNOB_ON(stg_pool_mode()) && need <= STG_RECYCLE_MAX) {
        uint64_t want = STG_RECYCLE_MIN;
        while (want < need) want <<= 1;
        int best = -1;
        plat_mutex_lock(&stg_recycle_lock);
        for (int i = 0; i < stg_recycle_n; i++) {
            uint64_t sz = stg_recycle[i].size;
            if (sz >= want && sz <= want * 4 && (best < 0 || sz < stg_recycle[best].size)) best = i;
        }
        if (best >= 0) {
            StgChunk ch = stg_recycle[best];
            stg_recycle[best] = stg_recycle[--stg_recycle_n];
            stg_recycle_bytes -= ch.size;
            plat_mutex_unlock(&stg_recycle_lock);
            *b = ch.b, *a = ch.a, *map = ch.map, *cap = ch.size;
            return;
        }
        plat_mutex_unlock(&stg_recycle_lock);
        *map = vk_staging(want, b, a);
        *cap = want;
        return;
    }
    *map = vk_staging(need, b, a);
    *cap = 0;
}

static void free_shadow_stg(void *arg) {
    StgFree *f = arg;
    if (f->cap) {
        int kept = 0;
        plat_mutex_lock(&stg_recycle_lock);
        if (stg_recycle_n < STG_RECYCLE_N && stg_recycle_bytes + f->cap <= STG_RECYCLE_BYTES) {
            stg_recycle[stg_recycle_n++] = (StgChunk){f->b, f->a, f->map, f->cap};
            stg_recycle_bytes += f->cap;
            kept = 1;
        }
        plat_mutex_unlock(&stg_recycle_lock);
        if (kept) {
            free(f);
            return;
        }
    }
    vmaDestroyBuffer(vk_ctx()->vma, f->b, f->a);
    free(f);
}

static void stg_recycle_drain(VkCtx *c) {
    StgChunk tmp[STG_RECYCLE_N];
    plat_mutex_lock(&stg_recycle_lock);
    int n = stg_recycle_n;
    for (int i = 0; i < n; i++) tmp[i] = stg_recycle[i];
    stg_recycle_n = 0;
    stg_recycle_bytes = 0;
    plat_mutex_unlock(&stg_recycle_lock);
    for (int i = 0; i < n; i++) vmaDestroyBuffer(c->vma, tmp[i].b, tmp[i].a);
}

// TOTK_SYNC_AHEAD=1 in place (vk_ahead_g.msync): the sealed sync ranges a[0..n) are copied out of guest memory into
// staging now, on the replay thread, and the GPU copies the staging into the mirrors: the frame wait returns only after
// the replay submitted the value (nvn_api_core.c gfx_replay_wait_value), so the GPU gets this frame's bytes even when
// it runs the copy after the game wrote the next frame's. A range an earlier value still writes back into (aw) would
// lose those GPU words, which a copy on the GPU timeline would have read after them. When that value's writes there are
// all word merges that set its change mask, the range is copied with the merge shader past the words the mask marks
// (mode 2, change masks above); otherwise the part that wrote them back is waited for first (mirror_lock released
// meanwhile; the sealed entries stay, as only the prologue takes them). That part may be an earlier one of this value
// (vk_mem_mirror_part_end), already submitted: waited for too. Staging buffers of at most STG_BLOCK / 2, freed when
// fence completes. Replay thread, mirror_lock held.
static void stage_ranges(VkCommandBuffer cb, MRange *a, int n, uint64_t fence) {
    uint64_t done = vk_sync_fence_done(), w = 0, wseq = 0, self = 0, cur = vk_sync_part_seq();
    qsort(a, (size_t)n, sizeof *a, range_cmp);
    // Several consumers may request the same dirty pages. Stage their union once: two regions of one
    // vkCmdCopyBuffer must not write the same destination bytes. Only the sealed prefix may be compacted.
    int used = 0;
    for (int j = 0; j < n; j++) {
        MRange cur = a[j];
        uint64_t pool_size = cur.r->import_hi - cur.r->import_lo;
        if (cur.off >= pool_size || !cur.size) continue;
        if (cur.size > pool_size - cur.off) cur.size = pool_size - cur.off;
        MRange *prev = used ? &a[used - 1] : NULL;
        if (prev && prev->r == cur.r && cur.off <= prev->off + prev->size) {
            uint64_t end = cur.off + cur.size;
            if (end > prev->off + prev->size) prev->size = end - prev->off;
        } else a[used++] = cur;
    }
    n = used;
    while (csmk < n) grow((void **)&smk, &csmk, sizeof *smk);
    int masks = mask_wanted() && WM.ok, nmask = 0, nolder = 0, pq = 0;
    uint64_t fb[MF_N] = {0}, mwords = 0, wold = 0, pdone = 0, landed = 0;
    plat_mutex_lock(&aw_lock);
    aw_prune(done);
    for (int i = 0; i < n; i++) {
        smk[i] = 0;
        if (!naw) continue;
        PoolRec *r = a[i].r;
        uint64_t lo = r->import_lo + a[i].off, hi = lo + a[i].size;
        if (hi <= aw_min || lo >= aw_max) continue;
        uint64_t x = 0, q = 0;
        int older = 0, plain = 0;
        for (int j = 0; j < naw; j++) {
            if (aw[j].lo >= hi || aw[j].hi <= lo) continue;
            uint64_t f = aw[j].fence;
            // this value's earlier parts: a part number below the part this prologue precedes, so already submitted
            if (f == fence && cur && aw[j].seq && aw[j].seq < cur && aw[j].seq > self) self = aw[j].seq;
            if (f <= done || f >= fence) continue;
            if (f > x) {
                // Only the newest writer x's words can be masked; any older writer or AK_MULTI must be waited for.
                older = (x != 0) || ((aw[j].k & AK_MULTI) != 0);
                x = f;
                q = aw[j].seq;
                plain = (aw[j].k & AK_PLAIN) != 0;
            } else if (f == x) {
                q = seq_join(q, aw[j].seq);
                older |= (aw[j].k & AK_MULTI) != 0;
                plain |= (aw[j].k & AK_PLAIN) != 0;
            } else {
                older = 1;
            }
        }
        if (!x) continue;
        // Every part of x that wrote the range is past on the GPU (its merges landed in guest memory; earlier values
        // finished before x's first part): the copy below reads their words, a plain copy is exact, and the CPU's
        // writes after a merge landed reach the mirror too, which a masked copy would leave to the resync.
        if (q) {
            if (!pq) pdone = vk_sync_part_done(), pq = 1;
            if (q <= pdone) {
                landed++;
                continue;
            }
        }
        int why = -1;
        if (!masks) why = MF_N;   // not counted
        else if (plain) why = MF_PLAIN;
        else if (!r->kbuf) why = MF_NOMASK;
        else if (!mask_held(r, x)) why = MF_REUSED;
        else if (((a[i].off | a[i].size) & 3) || a[i].size > MERGE_MAX) why = MF_SIZE;
        else {
            uint64_t plo = lo > r->lo ? lo : r->lo, phi = hi < r->lo + r->size ? hi : r->lo + r->size;
            if (!rs_add(plo, phi, x)) why = MF_FULL;
        }
        if (why < 0) {
            smk[i] = x, nmask++, mwords += a[i].size / 4;
            if (older && x - 1 > wold) wold = x - 1;
            nolder += older;
            continue;
        }
        if (why < MF_N) fb[why]++;
        if (x > w) w = x, wseq = q;
        else if (x == w) wseq = seq_join(wseq, q);
    }
    if (nmask) ah_mask_n++, ah_mask_ranges += (uint64_t)nmask, ah_mask_words += mwords, ah_mask_older += (uint64_t)nolder;
    for (int k = 0; k < MF_N; k++) ah_mask_fb[k] += fb[k];
    ah_landed += landed;
    plat_mutex_unlock(&aw_lock);
    if (wold && wold <= done) wold = 0;
    if (w || self || wold) {
        plat_mutex_unlock(&mirror_lock);
        uint64_t t0 = qpc();
        if (self) vk_sync_part_wait(self, 0);   // after every earlier value's part too
        else if (w) vk_sync_part_wait(wseq, w);
        uint64_t dt = qpc() - t0;
        if (self) ah_time(&ah_self_n, &ah_self_ns, NULL, dt);
        else if (w) {
            ah_time(&ah_ov_waits, &ah_ov_ns, &ah_ov_max, dt);
            if (wseq && wseq < vk_sync_last_part(w)) ah_time(&ah_ov_early_n, &ah_ov_early_ns, NULL, dt);
        }
        if (!self && wold && wold > vk_sync_fence_done()) {   // the masked ranges' earlier writers
            t0 = qpc();
            vk_sync_fence_wait(wold, UINT64_MAX);
            ah_time(&ah_older_n, &ah_older_ns, NULL, qpc() - t0);
        }
        plat_mutex_lock(&mirror_lock);
        a = pend;   // the list may have grown meanwhile
        // a masked range whose writer completed during the wait is in guest memory whole: a plain copy is exact
        uint64_t now = vk_sync_fence_done();
        for (int i = 0; i < n; i++)
            if (smk[i] && smk[i] <= now) smk[i] = 0;
    }
    // plain ranges first, masked ones after them, both in their sorted order
    int np = 0;
    if (nmask) {
        int nm2 = 0;
        while (cmtmp < n) grow((void **)&mtmp, &cmtmp, sizeof *mtmp);
        for (int i = 0; i < n; i++)
            if (smk[i]) mtmp[nm2++] = (MaskedR){a[i], smk[i]};
            else a[np] = a[i], smk[np++] = 0;
        for (int k = 0; k < nm2; k++) a[np + k] = mtmp[k].m, smk[np + k] = mtmp[k].w;
        n = np + nm2;
    } else np = n;
    uint64_t t0 = qpc(), bytes = 0;
    const uint64_t lim = STG_BLOCK / 2;
    int i = 0;
    uint64_t at_i = 0;   // bytes of a[i] already staged
    while (i < np) {
        uint64_t total = 0, jo = at_i;
        for (int j = i; j < np && total < lim;) {
            uint64_t sz = a[j].size;
            uint64_t left = sz - jo, take = left < lim - total ? left : lim - total;
            total += take;
            if (take == left) j++, jo = 0;
            else jo += take;
        }
        if (!total) break;
        VkBuffer sb;
        VmaAllocation sa;
        void *mp;
        uint64_t cap;
        prologue_stg_get(total, &sb, &sa, &mp, &cap);
        uint8_t *p = mp;
        int k = 0;
        PoolRec *kr = NULL;
        for (uint64_t at = 0; at < total;) {
            PoolRec *r = a[i].r;
            uint64_t sz = a[i].size;
            uint64_t left = sz - at_i, take = left < total - at ? left : total - at;
            if (take) {
                if (kr != r && k) vkCmdCopyBuffer(cb, sb, kr->mbuf, (uint32_t)k, mregions), mrep.upload_copies += (uint64_t)k, k = 0;
                kr = r;
                memcpy(p + at, (const void *)(uintptr_t)(r->import_lo + a[i].off + at_i), take);
                if (k == cregions) grow((void **)&mregions, &cregions, sizeof *mregions);
                mregions[k++] = (VkBufferCopy){at, a[i].off + at_i, take};
            }
            at += take, at_i += take;
            if (at_i == sz) i++, at_i = 0;
        }
        if (k) vkCmdCopyBuffer(cb, sb, kr->mbuf, (uint32_t)k, mregions), mrep.upload_copies += (uint64_t)k;
        vmaFlushAllocation(vk_ctx()->vma, sa, 0, cap ? total : VK_WHOLE_SIZE);
        StgFree *f = malloc(sizeof *f);
        if (!f) rt_fatal("vk: out of memory");
        f->b = sb, f->a = sa, f->map = mp, f->cap = cap;
        vk_completion_add_free(fence, free_shadow_stg, f);
        bytes += total;
    }
    // Masked ranges (4-byte aligned, at most MERGE_MAX each): a staging buffer holds whole ranges and, after them, the
    // range lists of its dispatches, one per pool and value, each list at an aligned offset.
    const uint64_t al = storage_align();
    int bound = 0;
    for (i = np; i < n;) {
        uint64_t total = 0;
        int j = i;
        while (j < n && (j == i || (total + a[j].size <= lim - STG_LIST &&
                                    (uint64_t)(j - i + 1) * (16 + al) + al <= STG_LIST)))
            total += a[j].size, j++;
        uint64_t lofs = (total + al - 1) & ~(al - 1);
        uint64_t need = lofs + (uint64_t)(j - i) * (16 + al), cap;
        VkBuffer sb;
        VmaAllocation sa;
        void *mp;
        prologue_stg_get(need, &sb, &sa, &mp, &cap);
        uint8_t *p = mp;
        uint64_t so = 0;
        for (int k = i; k < j; k++) {
            memcpy(p + so, (const void *)(uintptr_t)(a[k].r->import_lo + a[k].off), a[k].size);
            so += a[k].size;
        }
        if (!bound) vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, WM.pipe), bound = 1;
        so = 0;
        for (int g = i; g < j;) {
            PoolRec *r = a[g].r;
            uint64_t wv = smk[g], base = a[g].off & ~(al - 1), end = a[g].off + a[g].size;
            lofs = (lofs + al - 1) & ~(al - 1);
            uint64_t l0 = lofs;
            uint32_t tot = 0;
            int h = g;
            for (; h < j && a[h].r == r && smk[h] == wv; h++) {
                uint64_t e = a[h].off + a[h].size > end ? a[h].off + a[h].size : end;
                if (h > g && (e - base > MERGE_SPAN || tot + a[h].size / 4 > MERGE_WORDS)) break;
                end = e;
                uint32_t *q = (uint32_t *)(p + lofs);
                q[0] = (uint32_t)((a[h].off - base) / 4), q[1] = (uint32_t)(so / 4), q[2] = (uint32_t)(a[h].size / 4);
                q[3] = tot;
                tot += (uint32_t)(a[h].size / 4);
                so += a[h].size, lofs += 16;
            }
            VkDescriptorBufferInfo bi[5] = {{sb, 0, total}, {sb, 0, total}, {r->mbuf, base, end - base},
                                            {sb, l0, (uint64_t)(h - g) * 16},
                                            {r->kbuf, r->kslot * (wv % MASK_SLOTS), r->kslot}};
            wm_dispatch(cb, bi, (uint32_t)(h - g), tot, 2, (uint32_t)(base / 4));
            g = h;
        }
        vmaFlushAllocation(vk_ctx()->vma, sa, 0, cap ? need : VK_WHOLE_SIZE);
        StgFree *f = malloc(sizeof *f);
        if (!f) rt_fatal("vk: out of memory");
        f->b = sb, f->a = sa, f->map = mp, f->cap = cap;
        vk_completion_add_free(fence, free_shadow_stg, f);
        bytes += total;
        i = j;
    }
    mrep.upload_bytes += bytes;
    uint64_t dt = qpc() - t0;
    plat_mutex_lock(&aw_lock);
    ah_stage_bytes += bytes, ah_stage_n++, ah_stage_ns += dt;
    plat_mutex_unlock(&aw_lock);
}

void vk_mem_mirror_prologue(VkCommandBuffer cb, uint64_t fence, int chunk) {
    plat_mutex_lock(&mirror_lock);
    int need_snap = snl_has_unsnapped(chunk);
    if (!pend_seal && !pois_seal && !need_snap) {
        plat_mutex_unlock(&mirror_lock);
        return;
    }
    int staged = vk_ahead_g.msync && pend_seal;
    if (vk_ahead_on && !staged)   // the copies read guest memory when the GPU runs them
        for (int i = 0; i < pend_seal; i++) vk_ahead_read(pend[i].r->import_lo + pend[i].off, pend[i].size, AH_MSYNC, fence);
    // staged: the masked copies are compute dispatches (stage_ranges) that read the masks earlier merges wrote
    VkPipelineStageFlags2 st = VK_PIPELINE_STAGE_2_COPY_BIT | (staged ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT : 0);
    VkAccessFlags2 sw = VK_ACCESS_2_TRANSFER_WRITE_BIT | (staged ? VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT : 0);
    mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, st,
             VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT |
                 (staged ? VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT : 0));
    // TOTK_MIRROR_LAZY=poison: the fills go before every copy into these mirrors, which are sealed with them or later
    if (pois_seal) {
        for (int i = 0; i < pois_seal; i++)
            vk_cmd_fill(cb, pois[i]->mbuf, 0, (pois[i]->import_hi - pois[i]->import_lo) & ~3ull, MIRROR_POISON);
        mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                 VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
        memmove(pois, pois + pois_seal, sizeof *pois * (size_t)(npois - pois_seal));
        npois -= pois_seal, pois_seal = 0;
    }
    if (staged) stage_ranges(cb, pend, pend_seal, fence);
    else {
        uint64_t b0 = mrep.upload_bytes;
        copy_ranges(cb, pend, pend_seal, 1, &mrep.upload_bytes, &mrep.upload_copies);
        if (vk_ahead_g.lag) {
            plat_mutex_lock(&aw_lock);
            ah_inplace_bytes += mrep.upload_bytes - b0;
            plat_mutex_unlock(&aw_lock);
        }
    }
    if (need_snap) {   // the snapshots read what the uploads above wrote
        if (pend_seal) mbarrier(cb, st, sw, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        snap_copies(cb, chunk);
    }
    // to every later command: also orders a later value's clear of a mask slot after the reads above
    mbarrier(cb, st, sw, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    memmove(pend, pend + pend_seal, sizeof *pend * (size_t)(npend - pend_seal));
    npend -= pend_seal, pend_seal = 0;
    mrep.prologues++;
    plat_mutex_unlock(&mirror_lock);
}

// ---- verify mode
typedef struct { PoolRec *r; uint64_t off, len, dst; uint32_t mgen; } VSample;
static volatile int64_t vt_unkept;   // verify: pages skipped as their granule was not kept yet (lazy), over the run
typedef struct { uint32_t sub; int n; VkBuffer buf; VmaAllocation alloc; const uint8_t *map; VSample s[VERIFY_SAMPLES]; } VJob;
static int ver_i;
static uint64_t ver_off;

// The CPU wrote the page since the mirror's sync that mgen records: stamped later, or its write-watch bit is set.
static int page_dirty(uint64_t a, uint32_t mgen) {
    uint32_t *s = gen_slot(a, 0);
    if (s && __atomic_load_n(s, __ATOMIC_RELAXED) > mgen) return 1;
    uint64_t p[1];
    return mem_written_peek(a, 1ull << GEN_PAGE_SHIFT, p, 1) != 0;   // UINT64_MAX (not watched) counts as written
}

// page_dirty under gen_lock shared. Every write-watch query resets the bits and stamps the pages it found written in one
// step under gen_lock held exclusively (snap_regions, query_stamp, vk_mem_ahead_observe): a query between the two
// reads of page_dirty, unlocked, makes a page the CPU wrote look clean. No fence wait happens under gen_lock, so the
// completion thread may take it.
static int page_dirty_locked(uint64_t a, uint32_t mgen) {
    gen_lock_s();
    int d = page_dirty(a, mgen);
    plat_mutex_unlock_shared(&gen_lock);
    return d;
}

static int later_wb(const PoolRec *r, uint32_t sub) {   // a later submission's write-back merge landed in the pool
    uint32_t wb = __atomic_load_n(&r->wb_sub, __ATOMIC_RELAXED);
    return wb != sub && wb - sub < 0x80000000u;
}

static void verify_cb(void *arg) {   // completion thread
    VJob *j = arg;
    static volatile int32_t logged;
    uint64_t pages = 0, skipped = 0, bad = 0, race = 0, late = 0, unkept = 0;
    for (int i = 0; i < j->n; i++) {
        const VSample *s = &j->s[i];
        PoolRec *r = s->r;
        if (later_wb(r, j->sub)) {
            skipped += s->len >> GEN_PAGE_SHIFT;
            continue;
        }
        for (uint64_t o = 0; o < s->len; o += 1ull << GEN_PAGE_SHIFT) {
            uint64_t a = r->import_lo + s->off + o;
            if (r->gsub) {   // a lazy mirror holds a granule from the submission of its first use on
                uint32_t gs = __atomic_load_n(&r->gsub[(s->off + o) >> GRAN_SHIFT], __ATOMIC_RELAXED);
                if (!gs || (int32_t)(gs - j->sub) > 0) { skipped++, unkept++; continue; }
            }
            const uint8_t *m = j->map + s->dst + o, *g = (const uint8_t *)(uintptr_t)a;
            pages++;
            if (!memcmp(m, g, 1ull << GEN_PAGE_SHIFT)) continue;
            if (page_dirty(a, s->mgen)) { skipped++; continue; }
            if (page_dirty_locked(a, s->mgen)) { skipped++, race++; continue; }
            // A later submission may have finished recording after the check above and merged its write-back into
            // guest memory during this loop; a GPU write sets no write-watch bit.
            if (later_wb(r, j->sub)) { skipped++, late++; continue; }
            bad++;
            if (plat_inc32(&logged) <= VERIFY_LOG) {
                int k = 0, e = (1 << GEN_PAGE_SHIFT) - 1;
                while (k < e && m[k] == g[k]) k++;
                while (e > k && m[e] == g[e]) e--;
                char f[160];
                flag_names(r->flags, f, sizeof f);
                rt_log("mem: verify mismatch: pool %#llx+%#llx (%s) offset %#llx: bytes %#x..%#x of the page differ, "
                       "mirror %02x guest %02x at the first (submission %u)", (unsigned long long)r->lo,
                       (unsigned long long)r->size, f, (unsigned long long)(a - r->lo), k, e, m[k], g[k], j->sub);
            }
        }
    }
    plat_add64(&v_pages, (int64_t)pages);
    plat_add64(&v_skipped, (int64_t)skipped);
    plat_add64(&v_mismatch, (int64_t)bad);
    plat_add64(&vt_pages, (int64_t)pages);
    plat_add64(&vt_skipped, (int64_t)skipped);
    plat_add64(&vt_mismatch, (int64_t)bad);
    plat_add64(&vt_race, (int64_t)race);
    plat_add64(&vt_late_wb, (int64_t)late);
    plat_add64(&vt_unkept, (int64_t)unkept);
    vmaDestroyBuffer(vk_ctx()->vma, j->buf, j->alloc);
    free(j);
}

// The run total of the verify counts, once at exit: the mirror frame lines come at frames 600 and 1800 only.
// Also the lazy granule totals, verify mode or not.
void vk_mem_verify_log(void) {
    static int32_t done;
    if (!vk_mirror_on || plat_xchg32(&done, 1)) return;
    if (mirror_lazy)
        rt_log("mem: mirror granules over the run (TOTK_MIRROR_LAZY=%s): kept %.1f of %.1f MiB of mirrors made (%.1f%%); "
               "live %.1f of %.1f MiB; GPU writes past their binding's granules %lld",
               mirror_lazy == 2 ? "count" : mirror_poison ? "poison" : "1", m_gran_run / 1048576.0, m_mirror_run / 1048576.0,
               m_mirror_run ? 100.0 * (double)m_gran_run / (double)m_mirror_run : 0.0, m_gran_live / 1048576.0,
               m_live_bytes / 1048576.0, (long long)m_gran_missed);
    if (!mirror_verify) return;
    rt_log("mem: verify over the run: pages compared %lld, skipped %lld (written since; %lld of them written during the "
           "check, %lld written back by a later submission, %lld in granules not kept yet), mismatches %lld",
           (long long)vt_pages, (long long)vt_skipped, (long long)vt_race, (long long)vt_late_wb, (long long)vt_unkept,
           (long long)vt_mismatch);
}

static int verify_record(VkCommandBuffer cb, uint64_t fence) {
    VJob *j = calloc(1, sizeof *j);
    if (!j) rt_fatal("vk: out of memory");
    uint64_t left = VERIFY_BYTES, dst = 0;
    plat_mutex_lock_shared(&pool_lock);
    for (int tries = 0; nm && left && j->n < VERIFY_SAMPLES && tries <= nm; tries++) {
        if (ver_i >= nm) ver_i = 0, ver_off = 0;
        PoolRec *r = mlist[ver_i];
        uint64_t size = r->import_hi - r->import_lo;
        if (ver_off >= size) { ver_i++, ver_off = 0; continue; }
        uint64_t len = size - ver_off < left ? size - ver_off : left;
        j->s[j->n++] = (VSample){r, ver_off, len, dst, r->mgen};
        dst += len, left -= len, ver_off += len;
        if (ver_off >= size) ver_i++, ver_off = 0;
    }
    plat_mutex_unlock_shared(&pool_lock);
    if (!j->n) { free(j); return 0; }
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = dst,
                             .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &j->buf, &j->alloc, &info) != VK_SUCCESS) { free(j); return 0; }
    j->map = info.pMappedData;
    j->sub = msub;
    mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
             VK_ACCESS_2_TRANSFER_READ_BIT);
    for (int i = 0; i < j->n; i++) {
        VkBufferCopy c = {j->s[i].off, j->s[i].dst, j->s[i].len};
        vkCmdCopyBuffer(cb, j->s[i].r->mbuf, j->buf, 1, &c);
    }
    mbarrier(cb, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
             VK_ACCESS_2_HOST_READ_BIT);
    vk_completion_add(fence, verify_cb, j);
    return j->n + 2;
}

int vk_mem_mirror_end(VkCommandBuffer cb, uint64_t fence) {
    if (!vk_mirror_on) return 0;
    int rec = 0;
    uint64_t seq = part_seq_now();   // the last part's: its signal is the value's
    plat_mutex_lock(&mirror_lock);
    rec += merge_back_sel(cb, fence, seq, -1);
    if (nchunks) {   // the last part's prologue still records snapshot copies into them; back to the pool at the fence
        SnapFree *f = malloc(sizeof *f + sizeof(SnapChunk) * (size_t)nchunks);
        if (!f) rt_fatal("vk: out of memory");
        f->n = nchunks;
        memcpy(f->c, chunks, sizeof(SnapChunk) * (size_t)nchunks);
        vk_completion_add_free(fence, snap_free, f);
    }
    rec += copy_wbl_sel(cb, fence, seq, -1, 0);
    plat_mutex_unlock(&mirror_lock);
    if (mirror_verify) rec += verify_record(cb, fence);
    plat_mutex_lock(&mirror_stat_lock);
    uint64_t *d = (uint64_t *)&macc, *s = (uint64_t *)&mrep;
    for (size_t i = 0; i < sizeof macc / sizeof(uint64_t); i++) d[i] += s[i];
    plat_mutex_unlock(&mirror_stat_lock);
    memset(&mrep, 0, sizeof mrep);
    return rec;
}

int vk_mem_mirror_chunk_has_wb(int chunk) {
    if (!vk_mirror_on || !part_on || chunk < 0) return 0;
    int hit = 0, small_only = !shadow_is_on();
    plat_mutex_lock(&mirror_lock);
    for (int i = 0; i < nsnl && !hit; i++)
        if (!snl[i].merged && snl[i].owner == chunk) hit = 1;
    for (int i = 0; i < nwbl && !hit; i++)
        if (wbl_match(&wbl[i], chunk, small_only)) hit = 1;
    plat_mutex_unlock(&mirror_lock);
    return hit;
}

int vk_mem_mirror_chunk_end(VkCommandBuffer cb, uint64_t fence, uint64_t seq, int chunk) {
    if (!vk_mirror_on || !seq || chunk < 0) return 0;
    int rec = 0, small_only = !shadow_is_on();
    plat_mutex_lock(&mirror_lock);
    int m = merge_back_sel(cb, fence, seq, chunk);
    rec += m;
    rec += copy_wbl_sel(cb, fence, seq, chunk, small_only);
    plat_mutex_unlock(&mirror_lock);
    if (vk_ahead_g.lag && rec) {
        plat_mutex_lock(&aw_lock);
        if (m) ah_part_merges++;
        else ah_part_barriers++;
        plat_mutex_unlock(&aw_lock);
    }
    return rec;
}

// With a direct shadow, part_direct requests the same host barrier as an import. The CPU can then merge a
// single writer's result at the part signal without waiting for the rest of the submission (shadow_read_part).
//
// TOTK_SYNC_AHEAD in place, at a split: the game reads a GPU result after its frame wait, which returns a frame early,
// and the CPU copies a mirror sync out of guest memory at submit (stage_ranges); both wait for the GPU write to be in
// guest memory. A mirror's merge at the submission's end made them wait for all of the value's GPU work: the reads in
// a 4K fight came 4.4 parts after their write, on average. So the ranges this part's shaders wrote are merged back at
// its end (merge_back_sel: one barrier, the merge dispatches, a barrier to the host), and a part with a GPU write into an
// imported pool ends with a barrier that makes those writes visible to the host; the waits then wait for this part's
// signal (vk_sync_part_wait). Each merged range closes (snl[i].merged): a later write of it, in a later part, takes a new
// snapshot, so the next merge writes only what changed after this one. The CPU's words keep their place as before: the
// merge writes only words the GPU changed. TOTK_SYNC_AHEAD_PARTS=0: no part merges, waits for the whole value.
int vk_mem_mirror_part_end(VkCommandBuffer cb, uint64_t fence) {
    uint64_t seq = part_seq_now();
    int rec = 0, merged = 0, copied = 0;
    if (seq && vk_mirror_on) {
        int small_only = !shadow_is_on();
        plat_mutex_lock(&mirror_lock);
        int m = merge_back_sel(cb, fence, seq, -1);
        if (m) rec += m, merged = 1;
        int c = copy_wbl_sel(cb, fence, seq, -1, small_only);
        if (c) rec += c, copied = 1;
        plat_mutex_unlock(&mirror_lock);
    }
    if (seq && part_direct && !merged && !copied) {
        mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                 VK_ACCESS_2_HOST_READ_BIT);
        rec++;
    }
    if (vk_ahead_g.lag && (merged || copied || (seq && part_direct))) {
        plat_mutex_lock(&aw_lock);
        if (merged) ah_part_merges++;
        else ah_part_barriers++;
        plat_mutex_unlock(&aw_lock);
    }
    part_direct = 0;
    part_on = RT_KNOB_ON(shadow_parts) || (vk_ahead_g.lag && RT_KNOB_ON(vk_ahead_g.parts));   // for the next part
    return rec;
}

// One summary line: with TOTK_TRACE=perf every 60 frames, else at frames 600 and 1800.
static void mirror_log(uint64_t frame) {
    static uint64_t last, ww_last;
    gen_lock_x();
    uint64_t wc = ww_calls, wb = ww_bytes, wt = ww_ticks, dc = ww_dirty_calls, dt = ww_dirty_ticks, wp = ww_pages;
    ww_pages = 0;
    uint64_t nr = n_frz_refused;
    ww_calls = ww_bytes = ww_ticks = ww_dirty_calls = ww_dirty_ticks = n_frz_refused = 0;
    plat_mutex_unlock(&gen_lock);
    double wf = frame > ww_last ? (double)(frame - ww_last) : 1.0;
    ww_last = frame;
    uint64_t fz, ff, ft, fo;
    mem_freeze_stats(&fz, &ff, &ft, &fo);
    if (rt_trace & RT_TRACE_PERF)
        rt_log("mem: write-watch frame %llu: per frame, every consumer: %.1f queries over %.1f MiB, %.3f ms (%.1f found "
               "%.0f written pages, %.3f ms); frozen %.0f MiB; since the last line: freezes %llu, thaws by a write %llu, by a file read "
               "or mapping change %llu, refused %llu",
               (unsigned long long)frame, wc / wf, wb / wf / 1048576.0, qpc_ms(wt) / wf, dc / wf, wp / wf, qpc_ms(dt) / wf,
               fz * 2.0, (unsigned long long)ff, (unsigned long long)ft, (unsigned long long)fo, (unsigned long long)nr);
    int64_t kg = plat_xchg64(&n_frz_gpu, 0), tg = plat_xchg64(&n_thaw_gpu, 0);
    if (kg || tg)   // gpu_writes: before this, every count here was a region frozen under a GPU write
        rt_log("mem: frame %llu: regions the GPU writes, since the last line: %lld kept from freezing, %lld frozen ones "
               "thawed", (unsigned long long)frame, (long long)kg, (long long)tg);
    if (!vk_mirror_on) return;
    plat_mutex_lock(&mirror_stat_lock);
    MirrorAcc a = macc;
    memset(&macc, 0, sizeof macc);
    plat_mutex_unlock(&mirror_stat_lock);
    double f = frame > last ? (double)(frame - last) : 1.0, M = 1048576.0;
    last = frame;
    uint64_t fc = (uint64_t)plat_xchg64(&m_flush_calls, 0), fb = (uint64_t)plat_xchg64(&m_flush_bytes, 0);
    char ver[320] = "";
    int vn = 0;
    if (mirror_lazy)
        vn = snprintf(ver, sizeof ver, "; granules kept %.1f of %.1f MiB live, %.1f of %.1f MiB over the run",
                      m_gran_live / M, m_live_bytes / M, m_gran_run / M, m_mirror_run / M);
    if (mirror_sparse || sp_nslabs)
        vn += snprintf(ver + vn, sizeof ver - (size_t)vn,
                       "; sparse: %d slabs (%.1f MiB alloc), bound %.1f of %.1f MiB virtual",
                       sp_nslabs, sp_nslabs * 16.0, sp_bound_pages / 16.0, sp_virtual_bytes / M);
    if (mirror_verify)
        snprintf(ver + vn, sizeof ver - (size_t)vn,
                 "; verify: pages compared %lld, skipped %lld (written since, or a granule not kept yet), mismatches %lld",
                 (long long)plat_xchg64(&v_pages, 0), (long long)plat_xchg64(&v_skipped, 0),
                 (long long)plat_xchg64(&v_mismatch, 0));
    // The mirrors let into free space of VMA's blocks past a VRAM test the whole blocks failed (mirror_fits), and the
    // free space inside VMA's device-local blocks now, which the VRAM budget's use counts as taken.
    char inblock[192];
    snprintf(inblock, sizeof inblock, "; in free block space past the VRAM test %lld (%.1f MiB); %.0f MiB free inside "
             "VMA's device-local blocks, %.0f of it in the texture pool's", (long long)m_inblock_n, m_inblock_bytes / M,
             vma_free_in_blocks(vk_ctx()) / M, tex_pool_free_bytes() / M);
    rt_log("mem: mirror frame %llu: pools %lld, %.1f MiB device-local; stay imported: budget %lld (%.1f MiB), untracked "
           "%lld, overlapping %lld, failed %lld, retried %lld, made %lld; per frame: submits %.2f, syncs %.1f, upload %.3f MiB in %.1f ranges, "
           "first use %.2f pools %.3f MiB, write-back %.3f MiB in %.1f ranges, merge %.3f MiB in %.1f dispatches "
           "(snapshots %.3f MiB, new buffers %.2f), flush calls %.1f (%.3f MiB), queries "
           "%.1f pre-snap (%.1f MiB) + %.1f sync, prologues %.2f, tracking cpu %.3f ms (pre-snap %.3f, syncs %.3f)%s%s",
           (unsigned long long)frame, (long long)m_live_n, m_live_bytes / M, (long long)m_refused_n[MR_BUDGET],
           m_refused_bytes[MR_BUDGET] / M, (long long)m_refused_n[MR_UNTRACKED], (long long)m_refused_n[MR_OVERLAP],
           (long long)m_refused_n[MR_ALLOC], (long long)m_retry_n, (long long)m_retry_made, a.subs / f, a.syncs / f, a.upload_bytes / f / M, a.upload_copies / f,
           a.first_n / f, a.first_bytes / f / M, a.wb_bytes / f / M, a.wb_copies / f, a.merge_bytes / f / M,
           a.merge_dispatches / f, a.snap_bytes / f / M, a.snap_allocs / f, fc / f, fb / f / M,
           a.presnap_queries / f, a.presnap_bytes / f / M, a.sync_queries / f, a.prologues / f, qpc_ms(a.presnap_t + a.sync_t) / f,
           qpc_ms(a.presnap_t) / f, qpc_ms(a.sync_t) / f, ver, inblock);
    rt_log("mem: mirror frame %llu: upload sources per frame, overlaps counted twice: written pages %.3f MiB; flush ranges "
           "%.2f, %.3f MiB, from %.1f flushes of %.3f MiB", (unsigned long long)frame, a.page_bytes / f / M, a.flush_n / f,
           a.flush_bytes / f / M, a.flush_calls / f, a.flush_sum / f / M);
}

// With TOTK_TRACE=perf every 600 frames: what holds device-local memory, to see what grows over a long session.
// VMA's blocks and allocations on the device-local heaps, texture entries with their own memory, the VRAM mirrors and
// the objects waiting for their last submission to retire.
static void vram_log(uint64_t frame) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    VmaBudget vb[VK_MAX_MEMORY_HEAPS];
    vmaGetHeapBudgets(c->vma, vb);
    uint64_t blocks = 0, block_bytes = 0, allocs = 0, alloc_bytes = 0;
    for (uint32_t h = 0; h < c->mem_props.memoryHeapCount && h < VK_MAX_MEMORY_HEAPS; h++)
        if (c->mem_props.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
            blocks += vb[h].statistics.blockCount, block_bytes += vb[h].statistics.blockBytes,
                allocs += vb[h].statistics.allocationCount, alloc_bytes += vb[h].statistics.allocationBytes;
    VkTexCensus t;
    vk_texture_census(&t);
    const double M = 1048576.0;
    rt_log("mem: vram frame %llu: vma %llu blocks %.0f MiB, %llu allocations %.0f MiB; textures live %llu (own memory %llu, "
           "%.0f MiB), released %llu (own memory %llu, %.0f MiB); mirrors %lld %.0f MiB; releases pending %d",
           (unsigned long long)frame, (unsigned long long)blocks, block_bytes / M, (unsigned long long)allocs,
           alloc_bytes / M, (unsigned long long)t.live, (unsigned long long)t.own_live, t.bytes_live / M,
           (unsigned long long)t.released, (unsigned long long)t.own_released, t.bytes_released / M, (long long)m_live_n,
           m_live_bytes / M, dead_pending());
    vk_texture_released_log(frame);
}

// Device class: INTEGRATED -> uma; a discrete GPU with a DEVICE_LOCAL heap of 1 GiB or more beside a
// heap that is not device-local (host memory) -> discrete; otherwise uma (import everywhere). Sets the mirror mode.
void vk_mem_class_log(const VkPhysicalDeviceProperties *p, const VkPhysicalDeviceMemoryProperties *m, int host_import) {
    int big_local = -1, host_heap = -1;
    for (uint32_t h = 0; h < m->memoryHeapCount; h++) {
        if (m->memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
            if (m->memoryHeaps[h].size >= (1ull << 30) && big_local < 0) big_local = (int)h;
        } else if (host_heap < 0) host_heap = (int)h;
    }
    static const char *const types[] = {"other", "integrated", "discrete", "virtual", "cpu"};
    int t = (int)p->deviceType;
    const char *tn = t >= 0 && t <= 4 ? types[t] : "unknown";
    const char *cls, *why;
    if (p->deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) cls = "uma", why = "integrated gpu";
    else if (p->deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) cls = "uma", why = "not a discrete gpu";
    else if (big_local < 0) cls = "uma", why = "no device-local heap of 1 GiB or more";
    else if (host_heap < 0) cls = "uma", why = "every heap is device-local";
    else cls = "discrete", why = "device-local heap separate from host memory";
    int discrete = cls[0] == 'd';
    host_backed = !discrete ? HB_UMA : HB_PROBE;   // a discrete GPU is measured once the device exists
    const char *rs = cfg_get("TOTK_MEM_RESERVE_MIB");
    room_reserve = (rs && *rs ? strtoull(rs, NULL, 10) : 1536) << 20;   // Windows, other programs, our own heap
    const char *fs = cfg_get("TOTK_MEM_MIRROR_FLOOR_MIB");
    mirror_floor = (fs && *fs ? strtoull(fs, NULL, 10) : 512) << 20;
    if (mirror_floor > room_reserve || host_backed == HB_UMA) mirror_floor = room_reserve;
    char line[2048];
    size_t k = (size_t)snprintf(line, sizeof line, "mem: class %s (%s; device type %d %s, %s)", cls, why, t, tn, p->deviceName);
    for (uint32_t h = 0; h < m->memoryHeapCount; h++)
        k += (size_t)snprintf(line + k, k < sizeof line ? sizeof line - k : 0, "; heap %u %.0f MiB flags %#x%s%s", h,
                              m->memoryHeaps[h].size / 1048576.0, m->memoryHeaps[h].flags,
                              m->memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT ? " DEVICE_LOCAL" : "",
                              m->memoryHeaps[h].flags & VK_MEMORY_HEAP_MULTI_INSTANCE_BIT ? " MULTI_INSTANCE" : "");
    rt_log("%s", line);
    k = (size_t)snprintf(line, sizeof line, "mem: types");
    for (uint32_t i = 0; i < m->memoryTypeCount; i++) {
        VkMemoryPropertyFlags f = m->memoryTypes[i].propertyFlags;
        k += (size_t)snprintf(line + k, k < sizeof line ? sizeof line - k : 0, "; %u heap %u flags %#x%s%s%s%s%s", i,
                              m->memoryTypes[i].heapIndex, f, f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT ? " DEVICE_LOCAL" : "",
                              f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT ? " HOST_VISIBLE" : "",
                              f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT ? " HOST_COHERENT" : "",
                              f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT ? " HOST_CACHED" : "",
                              f & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT ? " LAZY" : "");
    }
    rt_log("%s", line);
    if (host_backed == HB_UMA)
        rt_log("mem: device memory against system memory: commit and physical memory (uma), reserve %llu MiB "
               "(TOTK_MEM_RESERVE_MIB)", (unsigned long long)(room_reserve >> 20));
    mirror_mode(discrete, host_import);
}

// ---------------------------------------------------------------- upload batches and deferred destruction
typedef struct { VkBuffer buf; VmaAllocation alloc; } Staging;
typedef struct {
    VkCommandBuffer cb;
    VkFence fence;
    uint64_t seq;
    Staging *stg;
    int nstg, cap;
    VkDeviceSize held;   // staging and scratch bytes freed when the batch completes (vk_upload_held)
} Batch;

enum { DEAD_IMAGE = 1, DEAD_IMAGE_VMA, DEAD_VIEW, DEAD_BUFFER_VMA, DEAD_HOST };   // DEAD_HOST: free(handle)
typedef struct { int kind; uint64_t handle; VmaAllocation alloc; uint64_t seq, tl; } Dead;

static PlatRMutex cmd_lock;
static PlatOnce cmd_once = PLAT_ONCE_INIT;
static VkCommandPool cmd_pool;
static Batch open_b;
static int open_active;
static Batch *inflight;
static int ninflight, cap_inflight;
static Batch *spare;                  // completed batches whose command buffer and fence are reused
static int nspare, cap_spare;
static uint64_t next_seq, done_seq;   // batches handed out / completed (all batches up to done_seq)
static Dead *dead;
static int ndead, cap_dead;
static uint64_t tl_noted;             // value of the submission being recorded, else of the last one (vk_mem_note_fence)
static _Thread_local uint64_t tl_noted_here;   // the value this thread noted: it records that submission
// For the device loss report (vk_mem_fault_log), written under cmd_lock into fixed storage: the newest upload batch
// submissions and the newest deferred frees.
#define UPLOAD_RING 8
#define DEFER_RING 16
static struct { uint64_t seq; VkFence fence; } upload_ring[UPLOAD_RING];
static uint64_t upload_ring_n;
static struct { int kind; uint64_t handle, seq, tl, issued; } defer_ring[DEFER_RING];
static uint64_t defer_ring_n;

static int reaper_on;                 // vk_mem_reaper: the completion thread destroys the deferred objects

static void cmd_init(void *p) {
    (void)p;
    return;
}

static void grow(void **arr, int *cap, size_t elem) {
    *cap = *cap ? *cap * 2 : 16;
    void *n = realloc(*arr, (size_t)*cap * elem);
    if (!n) rt_fatal("vk: out of memory (upload bookkeeping)");
    *arr = n;
}

static void free_staging(VkCtx *c, Batch *b) {
    for (int i = 0; i < b->nstg; i++) vmaDestroyBuffer(c->vma, b->stg[i].buf, b->stg[i].alloc);
    b->nstg = 0;
}

static void upload_check(VkResult r, const char *operation) {
    if (r != VK_SUCCESS) {
        vk_device_fault_report(r);
        rt_fatal("vk: upload %s failed (%d)", operation, (int)r);
    }
}

// Batches complete in submission order (one queue): retire from the front while their fences are signalled.
static void retire(VkCtx *c, int wait_all) {
    int k = 0;
    for (; k < ninflight; k++) {
        Batch *b = &inflight[k];
        if (wait_all) {
            uint64_t p0 = perf_begin();
            VkResult r = vkWaitForFences(c->device, 1, &b->fence, VK_TRUE, UINT64_MAX);
            perf_end(PERF_FENCE, p0);
            upload_check(r, "fence wait");
        } else {
            VkResult r = vkGetFenceStatus(c->device, b->fence);
            if (r == VK_NOT_READY) break;
            upload_check(r, "fence status");
        }
        free_staging(c, b);
        done_seq = b->seq;
        if (nspare == cap_spare) grow((void **)&spare, &cap_spare, sizeof *spare);
        spare[nspare++] = *b;
    }
    memmove(inflight, inflight + k, (size_t)(ninflight - k) * sizeof *inflight);
    ninflight -= k;
}

// One deferred object whose users the GPU has finished: tl is the timeline value the GPU had reached when it was taken.
static void dead_destroy(VkCtx *c, const Dead *d, uint64_t tl) {
    if (d->kind == DEAD_HOST) {
        free((void *)(uintptr_t)d->handle);
        return;
    }
    rec_check_handle(d->kind == DEAD_VIEW ? REC_VIEW : d->kind == DEAD_BUFFER_VMA ? REC_BUFFER : REC_IMAGE, d->handle, 1,
                     d->tl, tl);
    switch (d->kind) {
    case DEAD_IMAGE: vkDestroyImage(c->device, (VkImage)(uintptr_t)d->handle, NULL); break;
    case DEAD_IMAGE_VMA: vmaDestroyImage(c->vma, (VkImage)(uintptr_t)d->handle, d->alloc); break;
    case DEAD_VIEW: vkDestroyImageView(c->device, (VkImageView)(uintptr_t)d->handle, NULL); break;
    case DEAD_BUFFER_VMA: vmaDestroyBuffer(c->vma, (VkBuffer)(uintptr_t)d->handle, d->alloc); break;
    }
}

static void collect_locked(VkCtx *c) {
    retire(c, 0);
    uint64_t tl = 0;
    if (c->timeline) upload_check(vkGetSemaphoreCounterValue(c->device, c->timeline, &tl), "timeline query");
    int k = 0;
    for (int i = 0; i < ndead; i++) {
        Dead *d = &dead[i];
        if (d->seq > done_seq || d->tl > tl) { dead[k++] = *d; continue; }
        dead_destroy(c, d, tl);
    }
    ndead = k;
}

VkCommandBuffer vk_upload_begin(void) {
    plat_once(&cmd_once, cmd_init, NULL);
    if (!plat_rmutex_trylock(&cmd_lock)) {
        uint64_t t0 = plat_now_ns();
        plat_rmutex_lock(&cmd_lock);
        vk_wait_note(VKW_UPLOCK, plat_now_ns() - t0);
    }
    VkCtx *c = vk_ctx();
    if (!c) rt_fatal("vk: upload before vk_init");
    if (open_active) return open_b.cb;
    if (!cmd_pool) {
        VkCommandPoolCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                      .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                      .queueFamilyIndex = c->gfx_family};
        if (vkCreateCommandPool(c->device, &pi, NULL, &cmd_pool) != VK_SUCCESS) rt_fatal("vk: upload command pool");
    }
    retire(c, 0);
    memset(&open_b, 0, sizeof open_b);
    if (nspare) {
        Batch s = spare[--nspare];
        open_b.cb = s.cb, open_b.fence = s.fence, open_b.stg = s.stg, open_b.cap = s.cap;
        upload_check(vkResetCommandBuffer(open_b.cb, 0), "command buffer reset");
        upload_check(vkResetFences(c->device, 1, &open_b.fence), "fence reset");
    } else {
        VkCommandBufferAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cmd_pool,
                                          .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
        VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (vkAllocateCommandBuffers(c->device, &ai, &open_b.cb) != VK_SUCCESS ||
            vkCreateFence(c->device, &fi, NULL, &open_b.fence) != VK_SUCCESS)
            rt_fatal("vk: upload command buffer");
    }
    VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                   .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    upload_check(vkBeginCommandBuffer(open_b.cb, &bi), "command buffer begin");
    open_b.seq = ++next_seq;
    vk_crumb(open_b.cb, VK_CRUMB_UPLOAD, open_b.seq);
    open_active = 1;
    return open_b.cb;
}

void vk_upload_end(void) { plat_rmutex_unlock(&cmd_lock); }

// Staging memory comes from a pool of its own that keeps STG_MIN_BLOCKS blocks from its first use (at boot). In the
// default pools VMA creates a block under the lock of its memory type (VmaBlockVector::Allocate), so a block made by
// the headroom thread (vk_headroom.c) or a burst of uploads held every staging allocation of the render thread: one
// took 47-50 ms, for a few bytes, in the first frame after a save load. Larger buffers than a block go to the default
// pool.
#define STG_MIN_BLOCKS 2
static VmaPool stg_pool;
static int stg_pool_tried;

typedef struct { const VkBufferCreateInfo *bi; const VmaAllocationCreateInfo *aci; VkBuffer b; VmaAllocation a;
                 VmaAllocationInfo info; VkResult r; } StgTry;
static int staging_try(void *arg) {
    StgTry *t = arg;
    vk_mem_collect();   // upload batches and deferred objects the GPU finished meanwhile
    t->r = rt_oom_forced(RT_OOM_STAGING) ? VK_ERROR_OUT_OF_DEVICE_MEMORY
                                         : vmaCreateBuffer(vk_ctx()->vma, t->bi, t->aci, &t->b, &t->a, &t->info);
    if ((t->r == VK_ERROR_OUT_OF_DEVICE_MEMORY || t->r == VK_ERROR_OUT_OF_HOST_MEMORY) && t->aci->pool) {
        VmaAllocationCreateInfo fb = *t->aci;
        fb.pool = NULL;
        t->r = vmaCreateBuffer(vk_ctx()->vma, t->bi, &fb, &t->b, &t->a, &t->info);
        if (t->r == VK_SUCCESS) {
            static volatile int32_t logged;
            if (!plat_xchg32(&logged, 1))
                rt_log("vk: staging pool out of memory; fell back to VMA default pool for %llu bytes",
                       (unsigned long long)t->bi->size);
        }
    }
    return t->r == VK_SUCCESS;
}

// A failed staging buffer waits for memory (rt_oom_wait) before it ends the game: the headroom blocks go and the GPU's
// finished batches are freed at once, released textures at the next submit (vk_oom_release). The caller may hold the
// texture lock and cmd_lock (vk_upload_begin), both of which vk_oom_release may take after them, and no VMA lock. The open
// batch is not submitted: its caller records into it after this returns.
void *vk_staging(VkDeviceSize size, VkBuffer *buf, VmaAllocation *alloc) {
    VkCtx *c = vk_ctx();
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size ? size : 16,
                             .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};   // stage_ranges' masked copies read it
    VmaAllocationCreateInfo aci = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                   .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    if (!__atomic_load_n(&stg_pool_tried, __ATOMIC_ACQUIRE)) {
        plat_once(&cmd_once, cmd_init, NULL);
        plat_rmutex_lock(&cmd_lock);
        if (!stg_pool_tried) {
            uint32_t type;
            VmaPoolCreateInfo pi = {.blockSize = STG_BLOCK, .minBlockCount = STG_MIN_BLOCKS};
            if (vmaFindMemoryTypeIndexForBufferInfo(c->vma, &bi, &aci, &type) == VK_SUCCESS) {
                pi.memoryTypeIndex = type;
                if (vmaCreatePool(c->vma, &pi, &stg_pool) != VK_SUCCESS) stg_pool = NULL;
            }
            rt_log("vk: staging pool %s (%d blocks of %llu MiB kept)", stg_pool ? "created" : "unavailable: default pool",
                   STG_MIN_BLOCKS, (unsigned long long)(STG_BLOCK >> 20));
            __atomic_store_n(&stg_pool_tried, 1, __ATOMIC_RELEASE);
        }
        plat_rmutex_unlock(&cmd_lock);
    }
    if (stg_pool && bi.size <= STG_BLOCK / 2) aci.pool = stg_pool;
    StgTry st = {.bi = &bi, .aci = &aci};
    st.r = rt_oom_forced(RT_OOM_STAGING) ? VK_ERROR_OUT_OF_DEVICE_MEMORY
                                         : vmaCreateBuffer(c->vma, &bi, &aci, &st.b, &st.a, &st.info);
    if (st.r != VK_SUCCESS) {
        VkResult first = st.r;
        if (first == VK_ERROR_OUT_OF_HOST_MEMORY || first == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
            vk_oom_release();
            rt_oom_wait("vk: staging buffer", bi.size, staging_try, &st);
        }
        if (st.r != VK_SUCCESS)
            rt_fatal("vk: staging buffer of %llu bytes failed (%d, first %d)", (unsigned long long)size, (int)st.r,
                     (int)first);
    }
    VkBuffer b = st.b;
    VmaAllocation a = st.a;
    VmaAllocationInfo info = st.info;
    *buf = b;
    if (alloc) *alloc = a;   // the caller destroys it (vmaDestroyBuffer) after vk_upload_flush(1)
    else {
        if (open_b.nstg == open_b.cap) grow((void **)&open_b.stg, &open_b.cap, sizeof *open_b.stg);
        open_b.stg[open_b.nstg++] = (Staging){b, a};
        open_b.held += bi.size;
    }
    return info.pMappedData;
}


// Records the deferred shadow copies (vk_mem_shadow_sync queued the ranges): the guest bytes go into staging buffers
// now, the GPU copies them into the pools' shadows. The barrier before waits for every earlier command, writes and
// reads alike (a read of the shadow must be over before the copy overwrites it); the one after makes the copies visible
// to the rest of the queue, including the mirror copies that follow in this command buffer. The staging buffers are
// freed when the value completes. Replay thread, sub_lock held.
void vk_mem_shadow_prologue(VkCommandBuffer cb, uint64_t fence) {
    if (!ndq) return;
    mbarrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_MEMORY_READ_BIT,
             VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const uint64_t lim = STG_BLOCK / 2;
    uint64_t copies = 0;
    int i = 0;
    uint64_t at_i = 0;   // bytes of dq[i] already recorded
    while (i < ndq) {
        uint64_t total = 0, jo = at_i;   // how much the next staging buffer holds
        for (int j = i; j < ndq && total < lim;) {
            uint64_t left = dq[j].len - jo, take = left < lim - total ? left : lim - total;
            total += take;
            if (take == left) j++, jo = 0;
            else jo += take;
        }
        VkBuffer sb;
        VmaAllocation sa;
        void *mp;
        uint64_t cap;
        prologue_stg_get(total, &sb, &sa, &mp, &cap);
        uint8_t *p = mp;
        for (uint64_t at = 0; at < total;) {
            const DRange *d = &dq[i];
            uint64_t left = d->len - at_i, take = left < total - at ? left : total - at;
            memcpy(p + at, (const void *)(uintptr_t)(d->addr + at_i), take);
            VkBufferCopy bc = {at, d->addr + at_i - d->r->import_lo, take};
            vkCmdCopyBuffer(cb, sb, d->r->buf, 1, &bc);
            copies++;
            at += take, at_i += take;
            if (at_i == d->len) i++, at_i = 0;
        }
        vmaFlushAllocation(vk_ctx()->vma, sa, 0, cap ? total : VK_WHOLE_SIZE);
        StgFree *f = malloc(sizeof *f);
        if (!f) rt_fatal("vk: out of memory");
        f->b = sb, f->a = sa, f->map = mp, f->cap = cap;
        vk_completion_add_free(fence, free_shadow_stg, f);
    }
    mbarrier(cb, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
             VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    ndq = 0;
    plat_mutex_lock(&shadow_lock);
    s_defer_copies += copies;
    plat_mutex_unlock(&shadow_lock);
}

// Device-local scratch of the upload batch (the GPU deswizzle's linear copies, the ASTC decoder's blocks and texels):
// a pool of its own, like staging, so the replay thread neither waits on the default pool's lock while another thread
// makes a block there (the headroom thread: about 8 ms for 256 MiB) nor makes one itself for a few MiB. One block
// of SCR_BLOCK is kept from the first use; larger buffers than half a block go to the default pool.
#define SCR_BLOCK (64ull << 20)
static VmaPool scr_pool;
static int scr_pool_tried;

VkResult vk_scratch_buffer(VkDeviceSize size, VkBuffer *buf, VmaAllocation *alloc) {
    VkCtx *c = vk_ctx();
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size ? size : 16,
                             .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                      VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo aci = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (!__atomic_load_n(&scr_pool_tried, __ATOMIC_ACQUIRE)) {
        plat_once(&cmd_once, cmd_init, NULL);
        plat_rmutex_lock(&cmd_lock);
        if (!scr_pool_tried) {
            // two blocks with 8 GiB or more of device-local memory: fight2's first world frame deswizzles about
            // 280 MiB, more than the GPU finishes while the replay records, and the pool grew by four blocks there
            VkDeviceSize vram = 0;
            for (uint32_t h = 0; h < c->mem_props.memoryHeapCount && h < VK_MAX_MEMORY_HEAPS; h++)
                if (c->mem_props.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT && c->mem_props.memoryHeaps[h].size > vram)
                    vram = c->mem_props.memoryHeaps[h].size;
            uint32_t type;
            VmaPoolCreateInfo pi = {.blockSize = SCR_BLOCK, .minBlockCount = vram >= (8ull << 30) ? 2 : 1};
            if (vmaFindMemoryTypeIndexForBufferInfo(c->vma, &bi, &aci, &type) == VK_SUCCESS) {
                pi.memoryTypeIndex = type;
                if (vmaCreatePool(c->vma, &pi, &scr_pool) != VK_SUCCESS) scr_pool = NULL;
            }
            rt_log("vk: upload scratch pool %s (%u blocks of %llu MiB kept)", scr_pool ? "created" : "unavailable: default pool",
                   (unsigned)pi.minBlockCount, (unsigned long long)(SCR_BLOCK >> 20));
            __atomic_store_n(&scr_pool_tried, 1, __ATOMIC_RELEASE);
        }
        plat_rmutex_unlock(&cmd_lock);
    }
    if (scr_pool && bi.size <= SCR_BLOCK / 2) aci.pool = scr_pool;
    VkResult r = vmaCreateBuffer(c->vma, &bi, &aci, buf, alloc, NULL);
    if (r == VK_SUCCESS && open_active) open_b.held += bi.size;   // the caller defers its free to the open batch
    return r;
}

VkDeviceSize vk_upload_held(void) { return open_active ? open_b.held : 0; }

// Own memory of the game's textures (vk_texture.c create_tex): a pool of its own with blocks of TOTK_TEX_BLOCK_MIB
// (default 64; 0 puts textures back in the default pools). In the default pools textures shared 256 MiB blocks with the
// mirrors and other buffers, and a block went back to the driver only once all of them were gone: on the RX 9070,
// after 4.5 minutes of roaming the field, 3 of the 9 device-local blocks were 13-27% full, held by 87-223 small
// textures and buffers each, and the full ones had hundreds of free gaps under 1 MiB, so blocks held 800 MiB more than
// their allocations. Where device memory takes process commit (vk_mem_host_probe) that commit backs nothing. A smaller
// block, holding textures only, empties sooner and wastes less when it does not. With the pool the same 10-minute route
// ended with 807 MiB of blocks beyond their allocations instead of 1037, the texture pool's 22 blocks mostly 75-100%
// full, and the slow frames did not grow.
// An image of a quarter block or more gets memory of its own (a dedicated allocation) that goes back to the driver
// with the image; so do images the driver prefers that for, and images the pool's memory type does not take. VMA
// checks neither for a custom pool (VmaAllocator_T::AllocateMemory takes the pool's type as it is), so the image's
// requirements are read here first.
static VmaPool tex_pool;
static uint32_t tex_type;
static VkDeviceSize tex_block;
static int tex_pool_tried;

static void tex_pool_init(VkCtx *c, const VkImageCreateInfo *ci) {
    plat_once(&cmd_once, cmd_init, NULL);
    plat_rmutex_lock(&cmd_lock);
    if (!tex_pool_tried) {
        tex_block = (VkDeviceSize)cfg_int("TOTK_TEX_BLOCK_MIB") << 20;   // schema default 64
        VmaAllocationCreateInfo aci = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        VmaPoolCreateInfo pi = {.blockSize = tex_block};
        if (tex_block && vmaFindMemoryTypeIndexForImageInfo(c->vma, ci, &aci, &tex_type) == VK_SUCCESS) {
            pi.memoryTypeIndex = tex_type;
            if (vmaCreatePool(c->vma, &pi, &tex_pool) != VK_SUCCESS) tex_pool = NULL;
        }
        if (tex_pool) {
            vk_headroom_pool(tex_pool, tex_type, tex_block);
            rt_log("vk: texture pool: blocks of %llu MiB in memory type %u; images of %llu MiB or more get memory of "
                   "their own (TOTK_TEX_BLOCK_MIB)", (unsigned long long)(tex_block >> 20), tex_type,
                   (unsigned long long)(tex_block >> 22));
        } else {
            rt_log("vk: texture pool %s: textures go to the default pools (TOTK_TEX_BLOCK_MIB)",
                   tex_block ? "unavailable" : "off");
        }
        __atomic_store_n(&tex_pool_tried, 1, __ATOMIC_RELEASE);
    }
    plat_rmutex_unlock(&cmd_lock);
}

// Bytes inside the texture pool's blocks that no texture holds; 0 without the pool (mirror_fits, mirror_log).
static uint64_t tex_pool_free_bytes(void) {
    if (!__atomic_load_n(&tex_pool_tried, __ATOMIC_ACQUIRE) || !tex_pool) return 0;
    VmaStatistics st;
    vmaGetPoolStatistics(vk_ctx()->vma, tex_pool, &st);
    return st.blockBytes > st.allocationBytes ? st.blockBytes - st.allocationBytes : 0;
}

VkResult vk_texture_image(const VkImageCreateInfo *ci, VkImage *img, VmaAllocation *alloc) {
    VkCtx *c = vk_ctx();
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (!__atomic_load_n(&tex_pool_tried, __ATOMIC_ACQUIRE)) tex_pool_init(c, ci);
    if (tex_pool) {
        VkDeviceImageMemoryRequirements q = {.sType = VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS, .pCreateInfo = ci};
        VkMemoryDedicatedRequirements dr = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
        VkMemoryRequirements2 mr = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &dr};
        vkGetDeviceImageMemoryRequirements(c->device, &q, &mr);
        if (dr.requiresDedicatedAllocation || dr.prefersDedicatedAllocation || mr.memoryRequirements.size >= tex_block / 4)
            ai.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
        else if (mr.memoryRequirements.memoryTypeBits >> tex_type & 1)
            ai = (VmaAllocationCreateInfo){.usage = VMA_MEMORY_USAGE_UNKNOWN, .pool = tex_pool};   // the pool's type
    }
    return vmaCreateImage(c->vma, ci, &ai, img, alloc, NULL);
}

// Fallback texture allocation when the texture pool and a retry after vk_oom_release() are still out of memory:
// first tries VMA's default allocator (smaller blocks than the 64 MiB texture pool, still device-preferred),
// then falls back to system memory (adapted from SavageWindRecomp textures.c create_image, #1592).
VkResult vk_texture_image_fallback(const VkImageCreateInfo *ci, VkImage *img, VmaAllocation *alloc, int *in_host) {
    VkCtx *c = vk_ctx();
    if (in_host) *in_host = 0;
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VkResult r = rt_oom_forced(RT_OOM_IMAGE) ? VK_ERROR_OUT_OF_DEVICE_MEMORY
                                             : vmaCreateImage(c->vma, ci, &ai, img, alloc, NULL);
    if (r == VK_ERROR_OUT_OF_DEVICE_MEMORY || r == VK_ERROR_OUT_OF_HOST_MEMORY) {
        VmaAllocationCreateInfo host_ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST};
        r = vmaCreateImage(c->vma, ci, &host_ai, img, alloc, NULL);
        if (r == VK_SUCCESS && in_host) *in_host = 1;
    }
    return r;
}

// At device creation: the staging and scratch pools with their kept blocks, made through a first small buffer each
// (freed at once), so the first world frame does not allocate them (staging was first used there once the GPU took
// the early texture uploads).
void vk_upload_pools_init(void) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    VkBuffer b;
    VmaAllocation a;
    vk_staging(16, &b, &a);
    vmaDestroyBuffer(c->vma, b, a);
    if (vk_scratch_buffer(16, &b, &a) == VK_SUCCESS) vmaDestroyBuffer(c->vma, b, a);
}

uint64_t vk_upload_flush(int wait) {
    plat_once(&cmd_once, cmd_init, NULL);
    plat_rmutex_lock(&cmd_lock);
    VkCtx *c = vk_ctx();
    uint64_t seq = next_seq;
    if (open_active) vk_texture_jobs_wait();
    if (c && open_active) {
        for (int i = 0; i < open_b.nstg; i++)
            upload_check(vmaFlushAllocation(c->vma, open_b.stg[i].alloc, 0, VK_WHOLE_SIZE), "staging flush");
        vk_crumb(open_b.cb, VK_CRUMB_UPLOAD_END, open_b.seq);
        upload_check(vkEndCommandBuffer(open_b.cb), "command buffer end");
        VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &open_b.cb};
        VkResult r;
        int ms = 0;
        vk_queue_lock();
        for (;;) {
            r = vkQueueSubmit(c->gfx_queue, 1, &si, open_b.fence);
            if (!vk_submit_should_retry(r, &ms)) break;
            vk_queue_unlock();
            plat_sleep_ms(20);
            vk_queue_lock();
        }
        vk_queue_unlock();
        upload_check(r, "submit");
        if (ninflight == cap_inflight) grow((void **)&inflight, &cap_inflight, sizeof *inflight);
        inflight[ninflight++] = open_b;
        upload_ring[upload_ring_n % UPLOAD_RING].seq = open_b.seq;
        upload_ring[upload_ring_n % UPLOAD_RING].fence = open_b.fence;
        __atomic_store_n(&upload_ring_n, upload_ring_n + 1, __ATOMIC_RELEASE);
        open_active = 0;
    }
    if (c && wait) {
        // retire stops at a fence that is not VK_SUCCESS, so a lost device must end here: else the loop spins
        // forever with no report (the completion thread only notices a loss while a submission is pending).
        while (ninflight && done_seq < seq) {
            uint64_t p0 = perf_begin();
            VkResult r = vkWaitForFences(c->device, 1, &inflight[0].fence, VK_TRUE, UINT64_MAX);
            perf_end(PERF_FENCE, p0);
            if (r != VK_SUCCESS) {
                vk_device_fault_report(r);
                rt_fatal("vk: upload fence wait failed (%d; device lost?)", (int)r);
            }
            retire(c, 0);
        }
    }
    // With the completion thread reaping, the finished deferred objects are its to destroy: here they held the replay
    // thread and cmd_lock for their vkFreeMemory, the stall the reaper keeps off both.
    if (c) {
        if (__atomic_load_n(&reaper_on, __ATOMIC_RELAXED)) retire(c, 0);
        else collect_locked(c);
    }
    plat_rmutex_unlock(&cmd_lock);
    return seq;
}

static void defer(int kind, uint64_t handle, VmaAllocation alloc, uint64_t min_tl) {
    plat_once(&cmd_once, cmd_init, NULL);
    plat_rmutex_lock(&cmd_lock);
    if (ndead == cap_dead) grow((void **)&dead, &cap_dead, sizeof *dead);
    // The open batch may record into the object: it counts as the newest user. The GPU must also be past every
    // submission that names it, including the one being recorded, which may name it and is not submitted yet:
    // vk_texture.c slot_resolve hands a draw a released entry, and entry_of, sweep_released and the VRAM pressure drop
    // destroy released entries. tl_noted is that submission's value from the start of its recording (vk_sync.c
    // vk_sync_submit), whichever thread destroys the object. With the synchronous replay a game thread finalizing a
    // texture (vk_backend.c vk_be_texture_release) destroys entries while another game thread records; stamped with
    // the last submitted value, as the recording thread's own fence was the only one seen, the object was freed once
    // the GPU reached that value, before the submission naming it ran: "write invalid" device faults on NVIDIA. LAS
    // Recomp and Savage Wind Recomp stamp every deferral with the submission being recorded (runtime/nvn/vulkan/
    // textures.c defer: vk_pending_seq).
    // Between recordings tl_noted is the last submitted value N, but the present thread submits the blit of N's image
    // (and the FSR, colour and HDR compute that reads it: gfx_present.c present_image) after N, with a fence and no
    // timeline signal. Stamped N, an object freed then (a pool finalized or a texture released after the game's fence
    // wait) went at the next collect while the blit could still read it. The next value's signal comes after the blit
    // in queue order: stamp at least that, as retire_value does for pool records.
    uint64_t tl = tl_noted, issued = vk_sync_issued();
    if (kind != DEAD_HOST && tl > issued && tl_noted_here != tl) n_cross_defer++, cross_defer_tl = tl;
    if (tl < issued + 1) tl = issued + 1;
    if (min_tl > tl) tl = min_tl;   // vk_defer_buffer_until
    uint64_t seq = open_active ? open_b.seq : next_seq;
    dead[ndead++] = (Dead){kind, handle, alloc, seq, tl};
    if (kind != DEAD_HOST) {
        int i = (int)(defer_ring_n % DEFER_RING);
        defer_ring[i].kind = kind, defer_ring[i].handle = handle, defer_ring[i].seq = seq, defer_ring[i].tl = tl;
        defer_ring[i].issued = issued;
        __atomic_store_n(&defer_ring_n, defer_ring_n + 1, __ATOMIC_RELEASE);
    }
    if (kind != DEAD_HOST)
        rec_check_handle(kind == DEAD_VIEW ? REC_VIEW : kind == DEAD_BUFFER_VMA ? REC_BUFFER : REC_IMAGE, handle, 0, tl,
                         vk_sync_fence_done());
    plat_rmutex_unlock(&cmd_lock);
}

static int dead_pending(void) {
    plat_once(&cmd_once, cmd_init, NULL);
    plat_rmutex_lock(&cmd_lock);
    int n = ndead;
    plat_rmutex_unlock(&cmd_lock);
    return n;
}

void vk_defer_image(VkImage img, VmaAllocation alloc) {
    if (img) defer(alloc ? DEAD_IMAGE_VMA : DEAD_IMAGE, (uint64_t)(uintptr_t)img, alloc, 0);
}
void vk_defer_view(VkImageView view) { if (view) defer(DEAD_VIEW, (uint64_t)(uintptr_t)view, NULL, 0); }
void vk_defer_buffer(VkBuffer buf, VmaAllocation alloc) {
    if (buf) defer(DEAD_BUFFER_VMA, (uint64_t)(uintptr_t)buf, alloc, 0);
}
// A buffer a submission of timeline value tl writes or reads that may not be submitted yet (vk_texture.c eager
// write-back snapshots): it goes once the GPU has reached tl, whatever vk_mem_note_submit has seen.
void vk_defer_buffer_until(VkBuffer buf, VmaAllocation alloc, uint64_t tl) {
    if (buf) defer(DEAD_BUFFER_VMA, (uint64_t)(uintptr_t)buf, alloc, tl);
}
void vk_defer_free(void *p) { if (p) defer(DEAD_HOST, (uint64_t)(uintptr_t)p, NULL, 0); }

// The device fault report: no lock, since a thread that holds cmd_lock may be waiting for the report's own lock
// (vk_upload_flush reports a failed submit with cmd_lock held).
void vk_mem_fault_log(void) {
    rt_log("vk: deferred frees at the fault: %d pending, stamp %llu, submitted %llu, done %llu; %llu deferred off the "
           "recording thread during a recording (newest stamp %llu)",
           __atomic_load_n(&ndead, __ATOMIC_RELAXED), (unsigned long long)__atomic_load_n(&tl_noted, __ATOMIC_RELAXED),
           (unsigned long long)vk_sync_issued(), (unsigned long long)vk_sync_fence_done(),
           (unsigned long long)__atomic_load_n(&n_cross_defer, __ATOMIC_RELAXED),
           (unsigned long long)__atomic_load_n(&cross_defer_tl, __ATOMIC_RELAXED));
    VkCtx *c = vk_ctx();
    uint64_t n = __atomic_load_n(&upload_ring_n, __ATOMIC_ACQUIRE);
    rt_log("vk: upload batches at the fault: %d in flight, batch %llu open %d, %llu handed out, all up to %llu done",
           __atomic_load_n(&ninflight, __ATOMIC_RELAXED), (unsigned long long)open_b.seq,
           __atomic_load_n(&open_active, __ATOMIC_RELAXED), (unsigned long long)__atomic_load_n(&next_seq, __ATOMIC_RELAXED),
           (unsigned long long)__atomic_load_n(&done_seq, __ATOMIC_RELAXED));
    for (uint64_t k = n > UPLOAD_RING ? n - UPLOAD_RING : 0; k < n; k++) {
        uint64_t seq = upload_ring[k % UPLOAD_RING].seq;
        if (seq <= __atomic_load_n(&done_seq, __ATOMIC_RELAXED)) continue;
        VkResult r = c ? vkGetFenceStatus(c->device, upload_ring[k % UPLOAD_RING].fence) : VK_SUCCESS;
        rt_log("vk:   upload batch %llu submitted, fence %s", (unsigned long long)seq,
               r == VK_SUCCESS ? "signalled" : r == VK_NOT_READY ? "not signalled" : "lost");
    }
    static const char *const kinds[] = {"?", "image", "image", "view", "buffer", "host"};
    n = __atomic_load_n(&defer_ring_n, __ATOMIC_ACQUIRE);
    for (uint64_t k = n > DEFER_RING ? n - DEFER_RING : 0; k < n; k++) {
        int i = (int)(k % DEFER_RING), kind = defer_ring[i].kind;
        rt_log("vk:   deferred free %llu: %s %#llx, stamp %llu (submitted then %llu), upload batch %llu",
               (unsigned long long)k, kinds[kind >= 0 && kind <= DEAD_HOST ? kind : 0],
               (unsigned long long)defer_ring[i].handle, (unsigned long long)defer_ring[i].tl,
               (unsigned long long)defer_ring[i].issued, (unsigned long long)defer_ring[i].seq);
    }
}

void vk_mem_note_fence(uint64_t timeline_value) {
    plat_once(&cmd_once, cmd_init, NULL);
    plat_rmutex_lock(&cmd_lock);
    if (timeline_value > tl_noted) tl_noted = timeline_value;
    tl_noted_here = timeline_value;
    plat_rmutex_unlock(&cmd_lock);
}

// The later of the submission being recorded (tl_noted, noted from its start: vk_sync.c vk_sync_submit) and the next
// one to be submitted.
static uint64_t retire_value(void) {
    plat_once(&cmd_once, cmd_init, NULL);
    plat_rmutex_lock(&cmd_lock);
    uint64_t v = vk_sync_issued() + 1;
    if (tl_noted > v) v = tl_noted;
    plat_rmutex_unlock(&cmd_lock);
    return v;
}

void vk_mem_collect(void) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    plat_once(&cmd_once, cmd_init, NULL);
    plat_rmutex_lock(&cmd_lock);
    collect_locked(c);
    plat_rmutex_unlock(&cmd_lock);
}

// The completion thread's collect (vk_sync.c completion_main, after it published `done`). Under cmd_lock it only
// retires the finished upload batches and moves up to max finished deferred objects out of the list; it destroys them
// after the unlock. vkDestroy* and vmaDestroy* of a dedicated allocation (vkFreeMemory) took up to tens of ms a pass
// on weak machines (#1715, #1768), and under cmd_lock that held vk_upload_begin and, through it, create_tex and every
// thread waiting for the texture lock behind it. The objects are the ones collect_locked would free: the GPU is past
// their stamp and their upload batch, both read under cmd_lock, so destroying them after the unlock frees nothing
// earlier. reap_lock is held through the destroys, so vk_mem_shutdown (which takes it first) never destroys the
// allocator's pools while one is in flight. Returns 1 when finished objects are left for the next pass.
static PlatMutex reap_lock = PLAT_MUTEX_INIT;
static Dead *reap_buf;
static int reap_cap;

void vk_mem_reaper(int on) { __atomic_store_n(&reaper_on, on, __ATOMIC_RELAXED); }

int vk_mem_reap(int max) {
    VkCtx *c = vk_ctx();
    if (!c) return 0;
    plat_once(&cmd_once, cmd_init, NULL);
    plat_mutex_lock(&reap_lock);
    plat_rmutex_lock(&cmd_lock);
    retire(c, 0);
    uint64_t tl = 0;
    if (c->timeline) upload_check(vkGetSemaphoreCounterValue(c->device, c->timeline, &tl), "timeline query");
    if (reap_cap < max) {
        Dead *n = realloc(reap_buf, sizeof *n * (size_t)max);
        if (!n) rt_fatal("vk: out of memory (deferred frees)");
        reap_buf = n, reap_cap = max;
    }
    int k = 0, n = 0, more = 0;
    for (int i = 0; i < ndead; i++) {
        Dead *d = &dead[i];
        if (d->seq > done_seq || d->tl > tl) dead[k++] = *d;
        else if (n < max) reap_buf[n++] = *d;
        else dead[k++] = *d, more = 1;
    }
    ndead = k;
    plat_rmutex_unlock(&cmd_lock);
    for (int i = 0; i < n; i++) dead_destroy(c, &reap_buf[i], tl);
    plat_mutex_unlock(&reap_lock);
    return more;
}

// Lock order: the texture lock, then cmd_lock (create_tex records under the first), then the headroom lock, which is
// held only around VMA calls. A caller holding cmd_lock takes it again (recursive) and keeps the fence thread's own
// collect (vk_sync.c) out meanwhile, so this collects for it.
void vk_oom_release(void) {
    rt_oom_request();
    vk_headroom_release();
    VkCtx *c = vk_ctx();
    if (c) stg_recycle_drain(c);
    vk_mem_collect();
}

void vk_mem_stats(VkMemStats *s) {
    memset(s, 0, sizeof *s);
    plat_mutex_lock_shared(&pool_lock);
    for (int i = 0; i < pool_index.n; i++) {
        const PoolRec *r = pool_index.e[i].buf;
        if (r->kind == POOL_IMPORT) s->imported_pools++;
        else if (r->kind == POOL_PHYS) s->physical_pools++;
        else s->virtual_pools++;
    }
    plat_mutex_unlock_shared(&pool_lock);
    s->import_failures = (uint64_t)n_import_failures;
    s->upload_batches = next_seq;
}

void vk_mem_shutdown(void) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    vk_upload_flush(1);
    vk_queue_lock();
    VkResult idle = vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    upload_check(idle, "shutdown wait");
    merge_release(c);
    vk_texture_shutdown();
    plat_mutex_lock(&reap_lock);   // no completion-thread destroy in flight from here on (vk_mem_reap)
    plat_rmutex_lock(&cmd_lock);
    retire(c, 1);
    uint64_t keep = tl_noted;
    tl_noted = 0;
    for (int i = 0; i < ndead; i++) dead[i].seq = 0, dead[i].tl = 0;   // the device is idle
    collect_locked(c);
    tl_noted = keep;
    for (int i = 0; i < nspare; i++) {
        vkDestroyFence(c->device, spare[i].fence, NULL);
        free(spare[i].stg);
    }
    nspare = 0;
    if (cmd_pool) vkDestroyCommandPool(c->device, cmd_pool, NULL);
    cmd_pool = VK_NULL_HANDLE;
    stg_recycle_drain(c);   // strictly before stg_pool is destroyed
    if (stg_pool) vmaDestroyPool(c->vma, stg_pool);   // after retire: no staging buffer is left in it
    stg_pool = NULL;
    stg_pool_tried = 0;
    if (scr_pool) vmaDestroyPool(c->vma, scr_pool);   // deferred scratch buffers went with collect_locked above
    scr_pool = NULL;
    scr_pool_tried = 0;
    vk_headroom_pool(NULL, 0, 0);   // frees the headroom's anchor in the texture pool
    if (tex_pool) vmaDestroyPool(c->vma, tex_pool);   // textures went with vk_texture_shutdown, deferred ones above
    tex_pool = NULL;
    tex_pool_tried = 0;
    if (fill_src) vmaDestroyBuffer(c->vma, fill_src, fill_src_alloc);   // the device is idle: no copy reads it
    fill_src = VK_NULL_HANDLE, fill_src_alloc = NULL;
    fill_once = (PlatOnce)PLAT_ONCE_INIT;   // a device made again (probes) makes its own on first use
    plat_rmutex_unlock(&cmd_lock);
    plat_mutex_unlock(&reap_lock);
    plat_mutex_lock(&pool_lock);
    for (int i = 0; i < pool_index.n; i++) destroy_rec(c, pool_index.e[i].buf);
    pool_index.n = 0;
    // mirrors went with their pools
    nm = npend = pend_seal = nwbl = nsnl = snl_seal = ndq = npois = pois_seal = 0;
    plat_mutex_lock(&snap_pool_lock);
    for (int i = 0; i < nsnap_pool; i++) vmaDestroyBuffer(c->vma, snap_pool[i].buf, snap_pool[i].alloc);
    nsnap_pool = 0, snap_pool_bytes = 0;
    plat_mutex_unlock(&snap_pool_lock);
    plat_mutex_lock(&shadow_lock);
    for (int i = 0; i < nspend; i++) free(spend[i].base);
    nstouch = nspend = 0;   // shadows too
    s_live_n = s_live_bytes = 0;
    plat_mutex_unlock(&shadow_lock);
    for (int i = 0; i < nretiring; i++) destroy_rec(c, retiring[i]);   // finalized ones whose callback never ran
    nretiring = 0;
    __atomic_add_fetch(&pool_gen, 1, __ATOMIC_RELEASE);
    vk_bind_epoch_bump();
    GEN_BUMP(4);
    nphys = 0;
    plat_mutex_unlock(&pool_lock);
    gen_lock_x();
    for (uint64_t i = 0; i < GEN_CHUNKS; i++) free(gen_chunk[i]), gen_chunk[i] = NULL;
    plat_mutex_lock(&gstamp_lock);
    free(gstamp), free(gdrain);
    gstamp = gdrain = NULL;
    ngstamp = cgstamp = cgdrain = 0;
    __atomic_store_n(&gstamp_n, 0, __ATOMIC_RELEASE);
    plat_mutex_unlock(&gstamp_lock);
    plat_mutex_unlock(&gen_lock);
}
