// VRAM headroom: the next VMA block of a memory type is allocated on a background thread, not on the render thread.
//
// VMA places an allocation in an existing block of its memory type and allocates a new block (vkAllocateMemory, 32 to
// 256 MiB) only when none has room. On the render thread that took 8-19 ms per block, several times in the first
// minute of play while VRAM grows (textures from create_tex, mirrors). A new VkDeviceMemory made by any other thread
// (VMA's pfnAllocate callback) wakes this thread for its memory type, which it then checks every 500 ms. A check
// allocates half a default block of that type (the largest size VMA still places in blocks, not in dedicated memory).
// When a block has that much room the allocation lands there and is freed at once. When none has, VMA allocates a new
// block here, and the allocation stays as that block's anchor: VMA deletes an empty block at the next free of its
// type (VmaBlockVector::Free, "we have another empty block"), so a spare block left empty lasted until the next
// texture went. The previous anchor is freed then, which gives its half block to the render thread, so at most half
// a block per memory type is held back.
// Under VRAM pressure no headroom is kept: a new spare block is allocated only while use plus two blocks stays under
// 85% of the budget (vk_memory.c). The one already held counts in that use, so it stays until the use itself passes
// 85%: judged by the same two blocks it was freed, deleted and made again every 500 ms (mkw-recomp 0fb62bc, MIT:
// ~240 blocks of 256 MiB in ten minutes on a Steam Deck). The same holds when the system runs short of memory (room),
// and for HR_HOLD_MS after an allocation failed anywhere (vk_headroom_release).
// The texture pool (vk_memory.c vk_texture_image) is kept ahead the same way, with its own anchor of half its block.
// TOTK_VRAM_HEADROOM=0 turns it off.

#include "cfg.h"
#include "host.h"
#include "vk.h"
#include "platform/platform.h"

#define HR_PERIOD_MS 500
#define HR_SMALL_HEAP (1ull << 30)   // VMA_SMALL_HEAP_MAX_SIZE: smaller heaps use blocks of a heap eighth
#define HR_HOLD_MS 30000u

static struct {
    int on, stop;
    PlatMutex lock;             // held around each top-up; vk_headroom_stop takes it before the allocator goes
    int started;
    PlatEvent ev;               // auto-reset: another thread allocated, or stop
    volatile uint32_t tid;      // the headroom thread's id
    volatile int64_t types;    // memory types a thread other than this one allocated device memory of
    volatile int64_t made;     // blocks this thread brought in
    volatile int64_t other;    // device memory of 32 MiB or more other threads allocated (VMA blocks, large dedicated)
    VmaAllocation anchor[64]; // per memory type: the half block that keeps the newest spare block from being deleted
    VmaPool pool;             // the texture pool, its memory type and block size, and its anchor
    uint32_t pool_type;
    VkDeviceSize pool_block;
    VmaAllocation pool_anchor;
    volatile int pool_dirty;  // set by vk_headroom_pool so headroom_main resumes checking the pool
    volatile uint64_t hold_until;   // plat_now_ms before which no spare block is kept (vk_headroom_release)
} H;

static void VKAPI_PTR on_allocate(VmaAllocator a, uint32_t type, VkDeviceMemory m, VkDeviceSize size, void *user) {
    (void)a, (void)m, (void)size, (void)user;
    if (!H.on || type >= 64) return;
    if (plat_thread_id() == H.tid) {
        plat_inc64(&H.made);
        return;
    }
    if (size >= 32ull << 20) plat_inc64(&H.other);
    plat_or64(&H.types, (int64_t)(1ull << type));
    plat_event_set(&H.ev);
}

const VmaDeviceMemoryCallbacks *vk_headroom_callbacks(void) {
    static const VmaDeviceMemoryCallbacks cb = {.pfnAllocate = on_allocate};
    H.on = !cfg_get("TOTK_VRAM_HEADROOM") || cfg_bool("TOTK_VRAM_HEADROOM");
    return H.on ? &cb : NULL;
}

static VkDeviceSize block_size(const VkCtx *c, uint32_t type) {
    const VkPhysicalDeviceMemoryProperties *mp;
    vmaGetMemoryProperties(c->vma, &mp);
    VkDeviceSize heap = mp->memoryHeaps[mp->memoryTypes[type].heapIndex].size;
    return heap <= HR_SMALL_HEAP ? (heap / 8 + 31) & ~31ull : c->vma_block;   // VMA's preferredLargeHeapBlockSize
}

// The spare block is memory the game does not use yet; where device memory takes host memory it is kept only while the
// system has four blocks to spare beyond the reserve (vk_mem_host_room). On the RX 9070 the spare blocks held 1.4 GB
// of commit. `more` is the space asked on top of the heap's current use (2 * block to grow, 0 to keep an anchor).
static int room(const VkCtx *c, uint32_t type, VkDeviceSize block, VkDeviceSize more) {
    VmaBudget b[VK_MAX_MEMORY_HEAPS];
    vmaGetHeapBudgets(c->vma, b);
    const VmaBudget *h = &b[c->mem_props.memoryTypes[type].heapIndex];
    VkDeviceSize host_need = more ? 4 * block : 2 * block;
    return h->budget && h->usage + more <= h->budget / 100 * 85 && vk_mem_host_room() >= host_need;
}

static void drop_anchor(const VkCtx *c, VmaAllocation *anchor) {
    if (*anchor) vmaFreeMemory(c->vma, *anchor);
    *anchor = NULL;
}

// pool NULL: the default pool of the type. Returns 0 when VMA returned dedicated memory (stop checking this type until
// another thread allocates device memory of it).
static int top_up(const VkCtx *c, uint32_t type, VmaPool pool, VkDeviceSize block, VmaAllocation *anchor) {
    // Device-local types only: textures and mirrors grow there. Host memory types are woken by the staging pool's own
    // blocks (vk_memory.c vk_staging), while their default pool held 4 MiB: on the RX 9070 the spare blocks of types 1
    // and 3 held 512 MiB of commit for nothing. Device-local types the host can map (resizable BAR: the uniform
    // snapshot arenas of vk_usnap.c, mapped buffers) are skipped too: xc2-recomp saw every write-watch reset of the
    // process cost about six times as much from the second 256 MiB block of such a type on (15 to 90 us a query, RTX
    // 4070 Laptop; mechanism not known), and #1636 (RX 6800) shows write-watch time 0.05 -> 17 ms a frame at the same
    // query count. Those types grow in arena steps, so a block allocated there on the render thread is rare.
    VkMemoryPropertyFlags f = c->mem_props.memoryTypes[type].propertyFlags;
    if (!(f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) || (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ||
        plat_now_ms() < __atomic_load_n(&H.hold_until, __ATOMIC_RELAXED)) {
        drop_anchor(c, anchor);
        return 1;
    }
    int grow = room(c, type, block, 2 * block);
    if (!grow && (!*anchor || !room(c, type, block, 0))) {
        drop_anchor(c, anchor);
        return 1;
    }
    VkMemoryRequirements req = {.size = block / 2, .alignment = 256, .memoryTypeBits = 1u << type};
    VmaAllocationCreateInfo ai = {.flags = grow ? 0 : VMA_ALLOCATION_CREATE_NEVER_ALLOCATE_BIT,
                                  .usage = VMA_MEMORY_USAGE_UNKNOWN, .pool = pool};
    VmaAllocation a;
    int64_t before = H.made;
    if (vmaAllocateMemory(c->vma, &req, &ai, &a, NULL) != VK_SUCCESS) {
        if (!grow) drop_anchor(c, anchor);   // the spare block is in use and no other may come: hand its room over
        return 1;
    }
    if (H.made == before) {   // there was room
        vmaFreeMemory(c->vma, a);
        return 1;
    }
    VmaAllocationInfo2 info;
    vmaGetAllocationInfo2(c->vma, a, &info);
    if (info.dedicatedMemory) {   // VMA could not make a block: this memory has room for nobody else
        vmaFreeMemory(c->vma, a);
        return 0;
    }
    drop_anchor(c, anchor);
    *anchor = a;
    static volatile int32_t logged;
    int32_t k = plat_inc32(&logged);
    if (k <= 32 || !(k & (k - 1)))
        rt_log("vk: headroom: a %.0f MiB block of memory type %u%s allocated ahead (%lld so far; %lld allocations of "
               "32 MiB or more on other threads)", (double)info.blockSize / 1048576.0, type,
               pool ? " (texture pool)" : "", (long long)H.made, (long long)H.other);
    return 1;
}

static void headroom_main(void *arg) {
    (void)arg;
    __atomic_store_n(&H.tid, plat_thread_id(), __ATOMIC_RELEASE);
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    uint64_t watch = 0;   // memory types seen so far
    int pool_watch = 1;
    for (;;) {
        if (watch) plat_event_wait_ns(&H.ev, (uint64_t)HR_PERIOD_MS * 1000000u);
        else plat_event_wait(&H.ev);
        uint64_t newly = (uint64_t)plat_xchg64(&H.types, 0);
        watch |= newly;
        if (plat_xchg32(&H.pool_dirty, 0)) pool_watch = 1;
        plat_mutex_lock(&H.lock);
        const VkCtx *c = H.stop ? NULL : vk_ctx();
        if (H.pool && H.pool_type < 64 && (newly >> H.pool_type & 1)) pool_watch = 1;
        for (uint32_t t = 0; c && t < c->mem_props.memoryTypeCount && t < 64; t++)
            if (watch >> t & 1) {
                if (!top_up(c, t, NULL, block_size(c, t), &H.anchor[t])) watch &= ~(1ull << t);
                if (pool_watch && H.pool && t == H.pool_type &&
                    !top_up(c, t, H.pool, H.pool_block, &H.pool_anchor))
                    pool_watch = 0;
            }
        int stop = H.stop;
        if (stop && (c = vk_ctx())) {
            for (uint32_t t = 0; t < 64; t++) drop_anchor(c, &H.anchor[t]);
            drop_anchor(c, &H.pool_anchor);
        }
        plat_mutex_unlock(&H.lock);
        if (stop) return;
    }
}

// Before the allocator is destroyed: waits for a running top-up, frees the anchors, and the thread allocates no more.
void vk_headroom_stop(void) {
    if (!H.started) return;
    plat_mutex_lock(&H.lock);
    H.stop = 1;
    const VkCtx *c = vk_ctx();
    for (uint32_t t = 0; c && t < 64; t++) drop_anchor(c, &H.anchor[t]);
    if (c) drop_anchor(c, &H.pool_anchor);
    plat_mutex_unlock(&H.lock);
    plat_event_set(&H.ev);
}

void vk_headroom_pool(VmaPool pool, uint32_t type, VkDeviceSize block) {
    if (!H.started) return;
    plat_mutex_lock(&H.lock);
    const VkCtx *c = vk_ctx();
    if (c) drop_anchor(c, &H.pool_anchor);
    H.pool = pool, H.pool_type = type, H.pool_block = block;
    plat_xchg32(&H.pool_dirty, 1);
    plat_mutex_unlock(&H.lock);
}

// After a failed allocation: the spare blocks go at once (an empty VMA block takes the next allocation of its type or
// is given back), and none is kept for HR_HOLD_MS. H.lock is held only around VMA calls, so the caller may hold any lock
// of ours, just no VMA lock.
void vk_headroom_release(void) {
    __atomic_store_n(&H.hold_until, plat_now_ms() + HR_HOLD_MS, __ATOMIC_RELAXED);
    if (!H.started) return;
    int n = 0;
    plat_mutex_lock(&H.lock);
    const VkCtx *c = H.stop ? NULL : vk_ctx();
    for (uint32_t t = 0; c && t < 64; t++)
        if (H.anchor[t]) drop_anchor(c, &H.anchor[t]), n++;
    if (c && H.pool_anchor) drop_anchor(c, &H.pool_anchor), n++;
    plat_mutex_unlock(&H.lock);
    static volatile int32_t logged;
    if (n && plat_inc32(&logged) <= 8) rt_log("vk: headroom: %d spare blocks freed after a failed allocation", n);
}

void vk_headroom_start(void) {
    if (!H.on || H.started) return;
    plat_mutex_init(&H.lock);
    plat_event_init(&H.ev, 0, 0);
    if (!plat_thread_spawn(headroom_main, NULL, "vk headroom", 0)) {
        H.on = 0;
        rt_log("vk: headroom: no thread, new VMA blocks stay on the allocating thread");
        return;
    }
    H.started = 1;
    rt_log("vk: headroom: the next VMA block of each memory type in use is allocated on a background thread "
           "(TOTK_VRAM_HEADROOM=0 turns it off)");
}
