// Uniform blocks as of the submit call. NVN starts the GPU when nvnQueueSubmitCommands returns and the GPU reads the
// constants soon after; here the replay records for several milliseconds, and the GPU reads a pool's bytes when it
// runs the part that uses them (the VRAM mirror's sync copies run then, vk_memory.c "VRAM mirror"). Meanwhile the game,
// having handed the frame over, rewrites per-object uniform blocks on other threads with no fence: late draws read
// another object's matrix (phantom rocks, a flat far field; TotK 1.2.1's producer f_70008c6460, 14-24 ms after the
// submit). So at the start of a submission's recording every uniform range it binds is copied into an arena of its own,
// and the uniform bindings of the replay use the copy.
// - Only ranges of imported pools (memory the CPU writes) are copied, aligned out to 256 bytes (the largest
//   minUniformBufferOffsetAlignment) and at most 64 KiB from the bound address, overlapping ones merged.
// - A range the GPU wrote in a submission that has not completed is left out: its bytes reach guest memory only with
//   that submission's write-back, the mirror holds them until then.
// - A GPU write within the submission (UpdateUniformBuffer, a storage buffer a shader writes, a buffer copy or fill,
//   an image-to-buffer copy: vk_usnap_drop) drops the copies it touches from then on, so later draws read the result.
//   A chunked replay (vk_exec.c) records the ops out of order: its scan drops at the position of the op
//   (vk_usnap_drop_at, scan_writes for the shaders' stores), and a chunk finds a copy only at a position before that.
// - The arena goes back to a free list once the submission's fence is done (completion thread).
// - With the per-object motion, a scene submission's arena (vk_usnap_scene: the replay drew into the scene depth) is
//   kept past its fence as the last-frame copy (PV): the next scene submission's motion draws bind last frame's blocks
//   from it (vk_usnap_prev). It goes back to the free list at the fence of the submission that replaces or drops it,
//   which is the submission whose motion draws read it (or a later one): its lists are recorded and run within that
//   submission (vk_exec_draw.c vk_mvobj_execute drops a list of another fence), and the GPU finishes a submission's
//   work, and every earlier one's, before its fence. One arena held beyond those in flight, whatever the session length.
// The design follows MacNativeGames' TOTK_UBO_SNAPSHOT (games/totk/third_party/d2r_gfx/gfx/nvn/nvn_mtl.m usnap_take,
// usnap_drop; MIT, Copyright (c) 2026 jhaizhou); the code is ours.
// The copy is taken where vk_exec_record starts: at the submit call when the replay runs on the submitting thread, later
// with TOTK_REPLAY_ASYNC; a chunked replay takes it on a recording thread while its scan runs. TOTK_UBO_SNAPSHOT=0 binds live memory as before; =ab alternates (TOTK_AB).
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "vk.h"
#include "vk_dlaa.h"
#include "platform/platform.h"

#define ALIGN 256u
#define MAX_RANGE (64u << 10)
#define ARENA_MIN (4u << 20)
// Adapted from mkw-recomp @ 615d4cd4 runtime/gfx/vk/mem/vk_usnap.c (MIT): preallocate three arenas of each new largest
// power-of-two size so in-flight submissions do not stall on a new VMA block mid-gameplay.
#define ARENAS 3
#define CALL_DEPTH 16

typedef struct Arena {
    struct Arena *next;
    VkBuffer buf;
    VmaAllocation alloc;
    uint8_t *map;
    uint8_t *cpu;    // with the per-object motion (vk_objmv_wanted: DLSS, FSR 3.1, or frame generation with its objects),
                     // the bytes of the regions the CPU reads back many times (Reg.host) in host memory too, at the same
                     // offsets (vk_usnap_bytes): map is often device memory through the BAR, written fast but read back
                     // at about a microsecond a cache line. The other regions go into map alone, as without the motion.
                     // Frame generation turns on and off live: a region's host flag says whether this submission wrote
                     // its host copy, so a stale copy from an earlier submission is never read.
    uint64_t size;
} Arena;

// host: a vertex-stage binding of a bank the per-object motion compares (vk_mvprev_kept), of the camera (c4) or, with
// feedback bounds, of the model (c7), whose bytes the CPU reads (vk_exec_draw.c mo_prev_block, fb_rect, vk_mvprev_find,
// vk_dlaa.c): its region also gets a host copy
typedef struct { uint64_t lo, hi; uint32_t host; } Rng;
// drop_at: dropped from this position on; UINT64_MAX not. other: a drop came from a GPU write other than an
// UpdateUniformBuffer of a replay that is not chunked (vk_usnap_bytes_ub)
typedef struct { uint64_t lo, hi, off, drop_at; uint32_t host, other; } Reg;
typedef struct { uint64_t lo, hi, fence; } Wrote;

static struct {
    int mode;                   // rt_knob: 0 off, 1 on, 2 ab
    int on;                     // this submission has a snapshot
    uint64_t fence, gen;
    Arena *arena;
    Rng *col;                   // collected ranges
    int ncol, ccol;
    Reg *reg;                   // merged, sorted by lo, disjoint
    int nreg, creg;
    Wrote *wr;                  // GPU writes of submissions not known to be complete
    int nwr, cwr;
    int nwr_sorted;             // wr[0, nwr_sorted) is the last wr_prune's result (sorted, disjoint); drops append
    int bounds;                 // TOTK_FEEDBACK_BOUNDS this submission: the model block (vertex c7) gets a host copy too
    int fast_now;               // this submission's snapshot was built by the fast path (drop skips repeated writes)
    // since the last summary; hits: those of callers without a counter of their own and those vk_usnap_hits_add brings
    // in from the replay contexts' counters
    uint64_t subs, regions, bytes, hbytes, copy_ns, hits, drops, inflight, refused, off_subs, no_index;
    int check;                  // TOTK_DRAWPLAN_CHECK: vk_usnap_find runs the binary search beside the index
} U;

// Direct index of the regions for vk_usnap_find: 256-byte granule (addr >> 8) -> the region that holds it. A region
// starts on a 256-byte boundary and the next one starts past its end (the merge in vk_usnap_begin), so a granule
// overlaps one region at most, and when addr lies in a region at all it is the one holding addr's granule, as the
// binary search over region ends finds it. Open addressing with linear probing, at least twice as many slots as
// granules; a slot belongs to the current build while its stamp equals IX.stamp, so the table is never cleared. It
// grows to the largest submission's granule count, at most IX_MAX_GRANULES (64 MiB of regions, far above the few MiB
// a frame copies); a submission above that uses the binary search (U.no_index counts them).
#define IX_MAX_GRANULES (1u << 18)
typedef struct { uint64_t g; uint32_t stamp; int32_t reg; } IxSlot;
static struct {
    IxSlot *s;
    uint32_t mask, stamp;
    int ok;                     // the index describes U.reg
} IX;
static uint64_t ck_finds, ck_bad;   // TOTK_DRAWPLAN_CHECK counts over the run (vk_usnap_check_counts)

static Arena *free_arenas;
static uint64_t arenas_made;   // free_lock: the largest size made so far
// the last scene submission's arena and regions (vk_usnap_prev); its regions' drop_at final
static struct {
    Arena *arena;
    Reg *reg;
    int nreg, creg;
} PV;
static int scene;   // vk_usnap_scene since the last vk_usnap_begin
static PlatMutex free_lock = PLAT_MUTEX_INIT;
static PlatMutex drop_lock = PLAT_MUTEX_INIT;   // threads recording chunks of one submission drop concurrently

static void *grow(void *p, int *cap, size_t elem) {
    int n = *cap ? *cap * 2 : 1024;
    void *q = realloc(p, (size_t)n * elem);
    if (!q) rt_fatal("vk_usnap: out of memory");
    *cap = n;
    return q;
}

static Arena *arena_new(uint64_t size) {
    Arena *a = calloc(1, sizeof *a);
    if (!a) rt_fatal("vk_usnap: out of memory");
    a->size = size;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = a->size,
                             // transfer source: DLAA copies the camera block out (vk_dlaa.c mv_pass)
                             .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                      VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    // Device-local through the BAR when the device has it (the GPU reads constants on every draw), else host memory.
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                           VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    VkResult res = vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &a->buf, &a->alloc, &info);
    if (res != VK_SUCCESS) {
        rt_log("vk_usnap: arena of %llu bytes failed (%d): this submission binds live memory",
               (unsigned long long)a->size, (int)res);
        free(a);
        return NULL;
    }
    a->map = info.pMappedData;
    rt_log("vk_usnap: new arena of %.1f MiB", a->size / 1048576.0);
    return a;
}

static void arena_done(void *arg) {   // completion thread: the GPU has read it
    Arena *a = arg;
    plat_mutex_lock(&free_lock);
    a->next = free_arenas, free_arenas = a;
    plat_mutex_unlock(&free_lock);
}

static Arena *arena_get(uint64_t need) {
    uint64_t size = ARENA_MIN;
    while (size < need) size *= 2;
    plat_mutex_lock(&free_lock);
    Arena **pp = &free_arenas, *a = NULL;
    for (; *pp; pp = &(*pp)->next)
        if ((*pp)->size >= need) {
            a = *pp, *pp = a->next;
            break;
        }
    plat_mutex_unlock(&free_lock);
    if (a || !(a = arena_new(size))) return a;
    plat_mutex_lock(&free_lock);
    int first = size > arenas_made;
    if (first) arenas_made = size;
    plat_mutex_unlock(&free_lock);
    for (int i = 1; first && i < ARENAS; i++) {
        Arena *more = arena_new(size);
        if (more) arena_done(more);
    }
    return a;
}

// The ranges one uniform binding adds to the snapshot, into out (at most 3): its own range, aligned down to ALIGN and
// at most MAX_RANGE from the bound address, and with the motion check its neighbours that lie in an imported pool.
static inline __attribute__((always_inline)) int bind_ranges(const p_bind_buf *b, Rng *out) {
    if (!b->addr || !b->size) return 0;
    int m = 0;
    uint64_t n = b->size < MAX_RANGE ? b->size : MAX_RANGE;
    // TOTK_MVPREV_CHECK: the vertex stage's object and bone blocks, also the game's other copy on either side, which
    // still holds last frame's (vk_mvprev.c compares it with the last-frame copy)
    uint64_t step = vk_mvprev_step(b->stage, b->index, b->size);
    uint32_t host = b->stage == 0 && (b->index == 1 || (b->index == 4 && U.bounds) || vk_mvprev_kept(b->index));
    if (!step) {
        out[0] = (Rng){b->addr & ~(uint64_t)(ALIGN - 1), b->addr + n, host};
        return 1;
    }
    // which neighbours lie in an imported pool, per block and vk_mem_gen: the same blocks are bound by many draws, and
    // two resolves for each binding were a quarter of the snapshot's time
    static struct { uint64_t addr, size, gen; int ok; } nc[1024];
    uint32_t ci = (uint32_t)((b->addr ^ n << 48) * 0x9E3779B97F4A7C15ull >> 54);
    uint64_t gen = vk_mem_gen();
    int known = nc[ci].addr == b->addr && nc[ci].size == n && nc[ci].gen == gen, ok = 0;
    for (int k = -1; k <= 1; k++) {
        uint64_t at = b->addr + (uint64_t)((int64_t)k * (int64_t)step);
        if (k < 0 && b->addr < step) continue;
        // a neighbour past its pool would make the whole merged region fail the pool check below, and the bindings
        // in it read live memory again
        VkMemSpan sp;
        uint64_t lo = at & ~(uint64_t)(ALIGN - 1);
        if (k && known) {
            if (!(nc[ci].ok >> (k + 1) & 1)) continue;
        } else if (k) {
            if (!vk_mem_resolve(lo, at + n - lo, &sp) || sp.alloc || !sp.pool || sp.avail < at + n - lo ||
                (sp.cls != VK_MCLS_HOST_CACHED && sp.cls != VK_MCLS_HOST_UNC))
                continue;
            ok |= 1 << (k + 1);
        }
        out[m++] = (Rng){lo, at + n, host};
    }
    if (!known) nc[ci].addr = b->addr, nc[ci].size = n, nc[ci].gen = gen, nc[ci].ok = ok;
    return m;
}

static void keys_add(const Rng *r, int m);

// Walks a command stream for its uniform bindings: their ranges into U.col, or with fast into the key list (keys_add).
static void collect(const op_hdr *h, int depth, int fast) {
    for (;;) {
        if (h->size < sizeof *h || (h->size & 7) || h->op >= OP_COUNT_)
            rt_fatal("vk_usnap: corrupt command record at %p: op %u size %u", (const void *)h, h->op, h->size);
        const void *a = nvn_op_payload(h);
        if (h->op == OP_END) return;
        if (h->op == OP_JUMP) {
            h = (const op_hdr *)(uintptr_t)((const p_jump *)a)->target;
            continue;
        }
        if (h->op == OP_CALL && depth < CALL_DEPTH) collect(nvn_op_first(((const p_jump *)a)->target), depth + 1, fast);
        if (h->op == OP_BIND_UBO) {
            Rng r[3];
            int m = bind_ranges(a, r);
            if (fast) keys_add(r, m);
            else
                for (int k = 0; k < m; k++) {
                    if (U.ncol == U.ccol) U.col = grow(U.col, &U.ccol, sizeof *U.col);
                    U.col[U.ncol++] = r[k];
                }
        }
        h = nvn_op_next(h);
    }
}

static int by_lo(const void *a, const void *b) {
    uint64_t x = ((const Rng *)a)->lo, y = ((const Rng *)b)->lo;
    return x < y ? -1 : x > y;
}
static int wr_by_lo(const void *a, const void *b) {
    uint64_t x = ((const Wrote *)a)->lo, y = ((const Wrote *)b)->lo;
    return x < y ? -1 : x > y;
}

// Sorts the collected ranges by lo. A town frame binds about 10,000 uniform ranges and qsort took half a millisecond
// of the copy's 0.96 ms on the game thread, so they go through an LSD radix sort on (lo - lowest) / ALIGN, three
// passes of 11 bits; qsort is left for a span that does not fit in 33 bits (2 TiB).
#define RADIX_BITS 11
static void sort_col(void) {
    static Rng *tmp;
    static int ctmp;
    int n = U.ncol;
    if (n < 2) return;
    uint64_t lo = UINT64_MAX, hi = 0;
    for (int i = 0; i < n; i++) {
        if (U.col[i].lo < lo) lo = U.col[i].lo;
        if (U.col[i].lo > hi) hi = U.col[i].lo;
    }
    if ((hi - lo) / ALIGN >> (3 * RADIX_BITS)) {
        qsort(U.col, (size_t)n, sizeof *U.col, by_lo);
        return;
    }
    if (ctmp < n) {
        free(tmp);
        ctmp = U.ccol;
        if (!(tmp = malloc((size_t)ctmp * sizeof *tmp))) rt_fatal("vk_usnap: out of memory");
    }
    Rng *src = U.col, *dst = tmp;
    for (int pass = 0; pass < 3; pass++) {
        int shift = pass * RADIX_BITS, count[1 << RADIX_BITS] = {0};
        for (int i = 0; i < n; i++) count[(src[i].lo - lo) / ALIGN >> shift & ((1 << RADIX_BITS) - 1)]++;
        for (int k = 0, sum = 0; k < 1 << RADIX_BITS; k++) {
            int c = count[k];
            count[k] = sum, sum += c;
        }
        for (int i = 0; i < n; i++) dst[count[(src[i].lo - lo) / ALIGN >> shift & ((1 << RADIX_BITS) - 1)]++] = src[i];
        Rng *t = src;
        src = dst, dst = t;
    }
    if (src != U.col) memcpy(U.col, src, (size_t)n * sizeof *src);   // three passes end in tmp
}

// Keeps the GPU writes of submissions that are not done, merged into disjoint ranges sorted by lo (the terrain rewrites
// one block before every draw: hundreds of equal entries), each with the newest fence among its parts. done: the
// newest completed fence (vk_sync_fence_done), read once per snapshot.
static void wr_prune(uint64_t done) {
    int n = 0;
    for (int i = 0; i < U.nwr; i++)
        if (U.wr[i].fence > done) U.wr[n++] = U.wr[i];
    qsort(U.wr, (size_t)n, sizeof *U.wr, wr_by_lo);
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (m && U.wr[i].lo <= U.wr[m - 1].hi) {
            if (U.wr[i].hi > U.wr[m - 1].hi) U.wr[m - 1].hi = U.wr[i].hi;
            if (U.wr[i].fence > U.wr[m - 1].fence) U.wr[m - 1].fence = U.wr[i].fence;
        } else {
            U.wr[m++] = U.wr[i];
        }
    }
    U.nwr = U.nwr_sorted = m;
}
static int wr_hits(uint64_t lo, uint64_t hi) {   // wr_prune ran: disjoint, sorted
    int a = 0, b = U.nwr;
    while (a < b) {
        int k = (a + b) / 2;
        if (U.wr[k].hi <= lo) a = k + 1;
        else b = k;
    }
    return a < U.nwr && U.wr[a].lo < hi;
}

static void summary(void) {
    if (U.subs + U.off_subs < 3600) return;
    double s = U.subs ? (double)U.subs : 1.0;
    rt_log("vk_usnap: %llu submissions with a snapshot, %llu without; per submission %.0f ranges, %.1f KiB copied "
           "(%.1f KiB of it into host memory too) in %.3f ms, %.0f uniform bindings from the copy, %.1f dropped by GPU "
           "writes, %.1f left out (GPU writes in flight), %.1f refused (not an imported pool)%s",
           (unsigned long long)U.subs, (unsigned long long)U.off_subs, U.regions / s, U.bytes / s / 1024.0,
           U.hbytes / s / 1024.0, U.copy_ns / s / 1e6, __atomic_load_n(&U.hits, __ATOMIC_RELAXED) / s, U.drops / s,
           U.inflight / s, U.refused / s, U.no_index ? "; some without the direct index (too large)" : "");
    __atomic_store_n(&U.hits, 0, __ATOMIC_RELAXED);
    U.subs = U.off_subs = U.regions = U.bytes = U.hbytes = U.copy_ns = U.drops = U.inflight = U.refused = U.no_index = 0;
}

// TOTK_USNAP_HINT (region_of, below)
static int hint_mode = -1, hint_on;   // rt_knob: 0 off, 1 on, 2 ab, 3 check; this submission: 0 search, 1 hint, 3 check
static void hint_log(void);

static inline uint32_t ix_hash(uint64_t g) { return (uint32_t)(g * 0x9E3779B97F4A7C15ull >> 32); }

// Builds IX over U.reg (sorted, disjoint, final for this submission).
static void ix_build(void) {
    IX.ok = 0;
    uint64_t ng = 0;
    for (int i = 0; i < U.nreg; i++) ng += ((U.reg[i].hi - 1) >> 8) - (U.reg[i].lo >> 8) + 1;
    if (ng > IX_MAX_GRANULES) {
        U.no_index++;
        return;
    }
    uint32_t cap = 4096;
    while (cap < 2 * ng) cap <<= 1;
    if (!IX.s || cap > IX.mask + 1) {
        free(IX.s);
        if (!(IX.s = calloc(cap, sizeof *IX.s))) rt_fatal("vk_usnap: out of memory");
        IX.mask = cap - 1, IX.stamp = 0;
    }
    if (!++IX.stamp) memset(IX.s, 0, ((size_t)IX.mask + 1) * sizeof *IX.s), IX.stamp = 1;   // the stamps wrapped
    for (int i = 0; i < U.nreg; i++)
        for (uint64_t g = U.reg[i].lo >> 8, ge = (U.reg[i].hi - 1) >> 8; g <= ge; g++) {
            uint32_t k = ix_hash(g) & IX.mask;
            while (IX.s[k].stamp == IX.stamp && IX.s[k].g != g) k = (k + 1) & IX.mask;
            if (IX.s[k].stamp != IX.stamp) IX.s[k] = (IxSlot){g, IX.stamp, i};
        }
    IX.ok = 1;
}

// The region holding addr's granule, -1 none (IX.ok).
static inline int ix_find(uint64_t addr) {
    uint64_t g = addr >> 8;
    for (uint32_t k = ix_hash(g) & IX.mask;; k = (k + 1) & IX.mask) {
        const IxSlot *e = &IX.s[k];
        if (e->stamp != IX.stamp) return -1;
        if (e->g == g) return e->reg;
    }
}

// The old merge: U.col sorted by lo into regions, keeping only what lies wholly in one imported pool and no GPU write in
// flight touches (wr_hits: wr_prune ran). Returns the bytes the regions take in the arena.
static uint64_t merge_col(Reg **reg, int *nreg, int *creg) {
    *nreg = 0;
    uint64_t total = 0;
    for (int i = 0; i < U.ncol;) {
        uint64_t lo = U.col[i].lo, hi = U.col[i].hi;
        uint32_t host = U.col[i].host;
        for (i++; i < U.ncol && U.col[i].lo <= hi; i++) {
            if (U.col[i].hi > hi) hi = U.col[i].hi;
            host |= U.col[i].host;
        }
        VkMemSpan sp;
        if (!vk_mem_resolve(lo, hi - lo, &sp) || sp.alloc || !sp.pool || sp.avail < hi - lo ||
            (sp.cls != VK_MCLS_HOST_CACHED && sp.cls != VK_MCLS_HOST_UNC)) {
            U.refused++;
            continue;
        }
        if (wr_hits(lo, hi)) {
            U.inflight++;
            continue;
        }
        if (*nreg == *creg) *reg = grow(*reg, creg, sizeof **reg);
        (*reg)[(*nreg)++] = (Reg){lo, hi, total, UINT64_MAX, host, 0};
        total += (hi - lo + ALIGN - 1) & ~(uint64_t)(ALIGN - 1);
    }
    return total;
}

// The fast path (TOTK_USNAP_FAST, on by default; ab picks it per submission): the same regions as collect + sort_col +
// wr_prune + merge_col with less work on the render thread, which runs it before the replay of every submission.
// - The uniform bindings come from the walk nvn_submit_prepare already made over the submission's ops for deferred
//   binds on the same thread (nvn_submit_ubo_binds), not from a second walk of the command stream; without that list
//   (asynchronous or chunked replay) collect walks as before.
// - Each range is one 64-bit key: its 256-byte granule (lo >> 8) above its length (hi - lo < 2^17: at most MAX_RANGE
//   from an address less than ALIGN past lo) and the host bit. A frame binds the same blocks many times (about 10,000
//   bindings for 2,000 regions); a direct-mapped table of the keys taken in this submission drops exact repeats, which
//   add nothing to the merged union. The keys are sorted by granule with the radix passes the granule span needs,
//   their counts taken in one read. The merge takes the largest end and ORs the host bits among equal starts, so the
//   order of equal granules does not matter.
// - The pool check of a region goes through a one-entry resolve cache (vk_mem_resolve_memo): sorted regions lie in a
//   few dozen pools, so most regions are answered by one compare before the per-thread resolve cache's set lookup.
// - The GPU writes in flight are pruned by sorting only the writes appended since the last prune and merging them
//   into that prune's sorted result (wr_prune_fast); the regions, sorted, meet them in one forward pass.
// TOTK_USNAP_FAST=check builds the regions both ways, compares the region tables and the pruned writes, and copies
// the old way's regions again to compare the bytes; the counts go to the log at exit (vk_usnap_exit_log).
#define SEEN_BITS 10
#define KEY_LEN_BITS 17
static struct {
    int mode;                   // 0 off, 1 on, 2 check, 3 ab; -1 not read
    uint64_t *key, *tmp;        // range keys, the radix sort's other buffer
    int nkey, ckey;
    uint64_t gmin, gmax;        // lowest and highest granule among the keys
    int bad;                    // a range the key cannot hold (lo >= 2^54): this submission takes the old path
    uint64_t seen[1u << SEEN_BITS];
    Wrote *wtmp;                // wr_prune_fast's output, swapped with U.wr
    int cwtmp;
    VkResolveMemo memo;
    // check
    Reg *ck;
    int nck, cck;
    Wrote *ckwr;
    int cckwr;
    uint8_t *ckbuf;
    uint64_t ckcap;
    uint64_t ck_subs, ck_tab, ck_wr, ck_bytes, ck_bad_bytes, ck_moved;
    // over the run (vk_usnap_exit_log)
    uint64_t subs, ns, binds, keys, regs, wr_in, walked, old_subs;
} F = {.mode = -1};

static void keys_add(const Rng *r, int m) {
    for (int k = 0; k < m; k++) {
        if (r[k].lo >> 54) {
            F.bad = 1;
            continue;
        }
        uint64_t g = r[k].lo >> 8, key = g << (KEY_LEN_BITS + 1) | (r[k].hi - r[k].lo) << 1 | r[k].host;
        uint32_t s = (uint32_t)(key * 0x9E3779B97F4A7C15ull >> (64 - SEEN_BITS));
        if (F.seen[s] == key) continue;
        F.seen[s] = key;
        if (F.nkey == F.ckey) {
            int c = F.ckey;
            F.key = grow(F.key, &F.ckey, sizeof *F.key);
            F.tmp = grow(F.tmp, &c, sizeof *F.tmp);
        }
        F.key[F.nkey++] = key;
        if (g < F.gmin) F.gmin = g;
        if (g > F.gmax) F.gmax = g;
    }
}

static int key_by_granule(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a >> (KEY_LEN_BITS + 1), y = *(const uint64_t *)b >> (KEY_LEN_BITS + 1);
    return x < y ? -1 : x > y;
}

// Sorts F.key by granule: LSD radix on (granule - gmin), RADIX_BITS a pass, only the passes the span needs.
static void sort_keys(void) {
    int n = F.nkey;
    if (n < 2) return;
    uint64_t span = F.gmax - F.gmin;
    int bits = span ? 64 - __builtin_clzll(span) : 0, passes = (bits + RADIX_BITS - 1) / RADIX_BITS;
    if (passes > 3) {
        qsort(F.key, (size_t)n, sizeof *F.key, key_by_granule);
        return;
    }
    static uint32_t count[3][1 << RADIX_BITS];
    memset(count, 0, sizeof count[0] * (size_t)passes);
    const uint32_t mask = (1u << RADIX_BITS) - 1;
    for (int i = 0; i < n; i++) {
        uint64_t g = (F.key[i] >> (KEY_LEN_BITS + 1)) - F.gmin;
        for (int p = 0; p < passes; p++) count[p][g >> (p * RADIX_BITS) & mask]++;
    }
    for (int p = 0; p < passes; p++)
        for (uint32_t k = 0, sum = 0; k <= mask; k++) {
            uint32_t c = count[p][k];
            count[p][k] = sum, sum += c;
        }
    uint64_t *src = F.key, *dst = F.tmp;
    for (int p = 0; p < passes; p++) {
        int shift = p * RADIX_BITS;
        for (int i = 0; i < n; i++) {
            uint64_t key = src[i];
            dst[count[p][((key >> (KEY_LEN_BITS + 1)) - F.gmin) >> shift & mask]++] = key;
        }
        uint64_t *t = src;
        src = dst, dst = t;
    }
    F.key = src, F.tmp = dst;   // both have F.ckey slots
}

// wr_prune with less work: wr[0, nwr_sorted) is already sorted and disjoint and stays so after the done ones leave;
// only the writes appended since are sorted, then the two lists are merged. The same merged ranges and fences as
// wr_prune: a merge of ranges sorted by lo gives the same union and the same newest fence in any order of equal starts.
static void wr_prune_fast(uint64_t done) {
    int a = 0, b = U.nwr_sorted;
    for (int i = 0; i < U.nwr_sorted; i++)
        if (U.wr[i].fence > done) U.wr[a++] = U.wr[i];
    int nb = 0;
    for (int i = U.nwr_sorted; i < U.nwr; i++)
        if (U.wr[i].fence > done) U.wr[b + nb++] = U.wr[i];
    qsort(U.wr + b, (size_t)nb, sizeof *U.wr, wr_by_lo);
    while (F.cwtmp < a + nb) F.wtmp = grow(F.wtmp, &F.cwtmp, sizeof *F.wtmp);
    int m = 0, i = 0, j = b;
    while (i < a || j < b + nb) {
        Wrote w = j >= b + nb || (i < a && U.wr[i].lo <= U.wr[j].lo) ? U.wr[i++] : U.wr[j++];
        if (m && w.lo <= F.wtmp[m - 1].hi) {
            if (w.hi > F.wtmp[m - 1].hi) F.wtmp[m - 1].hi = w.hi;
            if (w.fence > F.wtmp[m - 1].fence) F.wtmp[m - 1].fence = w.fence;
        } else {
            F.wtmp[m++] = w;
        }
    }
    Wrote *t = U.wr;
    int c = U.cwr;
    U.wr = F.wtmp, U.cwr = F.cwtmp, F.wtmp = t, F.cwtmp = c;
    U.nwr = U.nwr_sorted = m;
}

// merge_col over F.key.
static uint64_t merge_keys(void) {
    U.nreg = 0;
    uint64_t total = 0;
    int w = 0;
    const uint64_t lmask = (1u << KEY_LEN_BITS) - 1;
    for (int i = 0; i < F.nkey;) {
        uint64_t k = F.key[i], lo = k >> (KEY_LEN_BITS + 1) << 8, hi = lo + (k >> 1 & lmask);
        uint32_t host = (uint32_t)(k & 1);
        for (i++; i < F.nkey; i++) {
            uint64_t k2 = F.key[i], lo2 = k2 >> (KEY_LEN_BITS + 1) << 8, hi2 = lo2 + (k2 >> 1 & lmask);
            if (lo2 > hi) break;
            if (hi2 > hi) hi = hi2;
            host |= (uint32_t)(k2 & 1);
        }
        VkMemSpan sp;
        if (!vk_mem_resolve_memo(lo, hi - lo, &sp, &F.memo) || sp.alloc || !sp.pool || sp.avail < hi - lo ||
            (sp.cls != VK_MCLS_HOST_CACHED && sp.cls != VK_MCLS_HOST_UNC)) {
            U.refused++;
            continue;
        }
        while (w < U.nwr && U.wr[w].hi <= lo) w++;   // wr_hits: the first write ending above lo, regions ascend
        if (w < U.nwr && U.wr[w].lo < hi) {
            U.inflight++;
            continue;
        }
        if (U.nreg == U.creg) U.reg = grow(U.reg, &U.creg, sizeof *U.reg);
        U.reg[U.nreg++] = (Reg){lo, hi, total, UINT64_MAX, host, 0};
        total += (hi - lo + ALIGN - 1) & ~(uint64_t)(ALIGN - 1);
    }
    return total;
}

// TOTK_USNAP_BINDS (vk.h vk_usnap_binds): the mode (0 off, 1 on, 2 ab, 3 check; -1 not read), this submission's side
// (0 off, 1 on, 3 check), the submit's bind list build_fast read (NULL: it walked the stream), and per bind its address
// and the region the direct index gives it (-1 none). The list is in the order the replay walks the stream: both walk
// the submission's command buffers in order and enter calls where they stand (nvn_api_cmd.c resolve_deferred,
// vk_exec.c walk). The replay takes a bind's region only when its address equals the one listed at its position, so a
// list that went out of step costs lookups, not answers.
static struct {
    int mode, cur;
    const p_bind_buf *list;
    uint32_t nlist;
    uint64_t *addr;
    int32_t *reg;
    uint32_t n, cap;
    int on;                     // the arrays describe this submission
    uint64_t serial;            // numbers the submissions: bumped by every vk_usnap_begin, whichever way it builds
} BR = {.mode = -1};

static void binds_build(void) {
    BR.on = 0;
    if (!BR.cur || !BR.list || !IX.ok) return;
    if (BR.cap < BR.nlist) {
        uint32_t c = BR.cap ? BR.cap : 4096;
        while (c < BR.nlist) c *= 2;
        free(BR.addr), free(BR.reg);
        BR.addr = malloc(sizeof *BR.addr * c), BR.reg = malloc(sizeof *BR.reg * c);
        if (!BR.addr || !BR.reg) rt_fatal("vk_usnap: out of memory");
        BR.cap = c;
    }
    // Independent probes in one loop over an index this thread just wrote: the replay's probes, one per uniform build,
    // each wait for their line in turn among the draw's other work.
    for (uint32_t i = 0; i < BR.nlist; i++) {
        const p_bind_buf *b = &BR.list[i];
        BR.addr[i] = b->addr;
        BR.reg[i] = b->addr && b->size ? (int32_t)ix_find(b->addr) : -1;
    }
    BR.n = BR.nlist, BR.on = 1;
}

int vk_usnap_binds(VkUsnapBinds *b) {
    int on = BR.on && U.on;
    *b = (VkUsnapBinds){on ? BR.addr : NULL, on ? BR.reg : NULL, on ? BR.n : 0, BR.mode < 0 ? 0 : BR.cur, BR.serial};
    return on;
}

// The fast path's regions in U.reg; 0 when a range did not fit a key (F.bad): the caller takes the old path.
static int build_fast(const uint64_t *handles, int n, uint64_t done, uint64_t *total) {
    F.nkey = 0, F.bad = 0, F.gmin = UINT64_MAX, F.gmax = 0;
    memset(F.seen, 0, sizeof F.seen);
    const p_bind_buf *v;
    uint32_t nv;
    BR.list = NULL;
    if (nvn_submit_ubo_binds(handles, n, &v, &nv)) {
        BR.list = v, BR.nlist = nv;
        F.binds += nv;
        for (uint32_t i = 0; i < nv; i++) {
            Rng r[3];
            int m = bind_ranges(&v[i], r);
            keys_add(r, m);
        }
    } else {
        F.walked++;
        for (int i = 0; i < n; i++)
            if (handles[i]) collect(nvn_op_first(handles[i]), 0, 1);
    }
    if (F.bad) return 0;
    F.keys += (uint64_t)F.nkey, F.wr_in += (uint64_t)U.nwr;
    sort_keys();
    wr_prune_fast(done);
    *total = merge_keys();
    return 1;
}

// TOTK_USNAP_FAST=check, after build_fast: the old way (wr_prune, collect, sort_col, merge_col) from F.ckwr, a copy
// of the writes as they were before the fast prune (n0 of them), into F.ck; compares the pruned writes and the region
// tables. Returns 1 when the tables match.
static int check_tables(const uint64_t *handles, int n, int n0, uint64_t done, uint64_t total) {
    uint64_t refused = U.refused, inflight = U.inflight;
    Wrote *keep = U.wr;
    int nkeep = U.nwr, ckeep = U.cwr;
    U.wr = F.ckwr, U.nwr = n0, U.cwr = F.cckwr;
    wr_prune(done);
    int wbad = U.nwr != nkeep || memcmp(U.wr, keep, sizeof *keep * (size_t)nkeep);
    U.ncol = 0;
    for (int i = 0; i < n; i++)
        if (handles[i]) collect(nvn_op_first(handles[i]), 0, 0);
    sort_col();
    uint64_t ck_total = merge_col(&F.ck, &F.nck, &F.cck);
    int npruned = U.nwr;
    F.ckwr = U.wr, F.cckwr = U.cwr;
    U.wr = keep, U.nwr = nkeep, U.cwr = ckeep, U.nwr_sorted = nkeep;
    U.refused = refused, U.inflight = inflight;
    int tbad = F.nck != U.nreg || ck_total != total;
    for (int i = 0; !tbad && i < U.nreg; i++)
        tbad = F.ck[i].lo != U.reg[i].lo || F.ck[i].hi != U.reg[i].hi || F.ck[i].off != U.reg[i].off ||
               F.ck[i].host != U.reg[i].host;
    F.ck_subs++;
    if (wbad && ++F.ck_wr <= 8)
        rt_log("usnap check: pruned GPU writes differ: %d the old way, %d the fast way", npruned, nkeep);
    if (tbad && ++F.ck_tab <= 8)
        rt_log("usnap check: regions differ: %d (%llu bytes) the old way, %d (%llu bytes) the fast way", F.nck,
               (unsigned long long)ck_total, U.nreg, (unsigned long long)total);
    return !tbad && !wbad;
}

// TOTK_USNAP_FAST=check: the old way's regions copied into host memory just before the arena copy (pre, F.ckbuf) and
// just after it (post), then compared with the arena. The game writes uniform blocks on other threads meanwhile (the
// reason for the snapshot), so a byte of a correct copy holds its value at some moment between the two reads: a byte
// counts as wrong only when it equals neither; bytes that changed between pre and post are counted apart.
static void check_bytes_pre(uint64_t total) {
    if (F.ckcap < total) {
        free(F.ckbuf);
        if (!(F.ckbuf = malloc(2 * total))) rt_fatal("vk_usnap: out of memory");
        F.ckcap = total;
    }
    for (int i = 0; i < F.nck; i++)
        memcpy(F.ckbuf + F.ck[i].off, (const void *)(uintptr_t)F.ck[i].lo, F.ck[i].hi - F.ck[i].lo);
}

static void check_bytes_post(const uint8_t *map) {
    uint8_t *post = F.ckbuf + F.ckcap;
    for (int i = 0; i < F.nck; i++)
        memcpy(post + F.ck[i].off, (const void *)(uintptr_t)F.ck[i].lo, F.ck[i].hi - F.ck[i].lo);
    for (int i = 0; i < F.nck; i++) {
        const uint8_t *a = F.ckbuf + F.ck[i].off, *p = post + F.ck[i].off, *b = map + F.ck[i].off;
        uint64_t len = F.ck[i].hi - F.ck[i].lo, bad = 0, moved = 0;
        F.ck_bytes += len;
        if (!memcmp(a, b, len) && !memcmp(p, b, len)) continue;
        for (uint64_t k = 0; k < len; k++) bad += a[k] != b[k] && p[k] != b[k], moved += a[k] != p[k];
        F.ck_moved += moved;
        if (!bad) continue;
        if (F.ck_bad_bytes < 64)
            rt_log("usnap check: %llu bytes of region %#llx+%#llx match neither read of guest memory",
                   (unsigned long long)bad, (unsigned long long)F.ck[i].lo, (unsigned long long)len);
        F.ck_bad_bytes += bad;
    }
}

void vk_usnap_exit_log(void) {
    static int32_t done;
    if (F.mode < 0 || plat_xchg32(&done, 1)) return;
    double s = F.subs ? (double)F.subs : 1.0, f = F.subs - F.old_subs ? (double)(F.subs - F.old_subs) : 1.0;
    uint64_t pns = 0, pn = 0;
    nvn_submit_prepare_ns(&pns, &pn);
    rt_log("vk_usnap: over the run %llu snapshots (usnap_fast %d), vk_usnap_begin %.4f ms each, nvn_submit_prepare "
           "%.4f ms each (%llu); fast path per submission: %.0f binds from the submit's list, %.0f ranges after the "
           "repeat filter, %.0f GPU writes before the prune; %llu walked the stream, %llu took the old path",
           (unsigned long long)F.subs, F.mode, F.ns / s / 1e6, pn ? pns / (double)pn / 1e6 : 0.0,
           (unsigned long long)pn, F.binds / f, F.keys / f, F.wr_in / f, (unsigned long long)F.walked,
           (unsigned long long)F.old_subs);
    if (F.mode == 2)
        rt_log("usnap check: %llu submissions built both ways: %llu region table mismatches, %llu pruned write "
               "mismatches; %llu bytes compared, %llu match neither read of guest memory around the copy (%llu "
               "changed by the game between the reads)", (unsigned long long)F.ck_subs,
               (unsigned long long)F.ck_tab, (unsigned long long)F.ck_wr, (unsigned long long)F.ck_bytes,
               (unsigned long long)F.ck_bad_bytes, (unsigned long long)F.ck_moved);
}

// Both copies of a host-read range get the same bytes, even while the game writes guest memory on other threads: the
// host copy first, then the device copy from it.
static uint64_t copy_regions(uint8_t *map, uint8_t *cpu, int begin, int end) {
    uint64_t hbytes = 0;
    for (int i = begin; i < end; i++) {
        const Reg *r = &U.reg[i];
        uint64_t len = r->hi - r->lo;
        if (r->host) memcpy(cpu + r->off, (const void *)(uintptr_t)r->lo, len), memcpy(map + r->off, cpu + r->off, len), hbytes += len;
        else memcpy(map + r->off, (const void *)(uintptr_t)r->lo, len);
    }
    return hbytes;
}

// TOTK_USNAP_WORKER: the sequential replay's memory preparation on one more thread. The mirror preparation and the
// uniform snapshot are independent (chunked replay runs them on two threads too, vk_exec.c prep_run). The worker runs
// vk_mem_mirror_begin while the submitting thread builds the snapshot; on a large fast snapshot it then copies a prefix
// of the merged, disjoint ranges while the submitting thread copies the rest and builds the lookup tables. The
// submitting thread keeps the bind list and the tables (nvn_api_cmd.c nvn_submit_ubo_binds is thread-local) and waits
// for the worker before it flushes the arena and before the replay, also when there is no snapshot. Without VRAM
// mirrors (vk_mirror_on 0: an integrated GPU, shadow storage) there is nothing to prepare, so the submitting thread
// calls vk_mem_mirror_begin itself and the worker only takes the copy of a large snapshot.
enum { SNAP_MIRROR, SNAP_COPY, SNAP_STOP };
static struct {
    PlatThread *thread;
    PlatEvent start, done;
    int job, priority, end, pending;   // pending: a job was handed out and its done event not yet waited for
    uint64_t bytes;
} W;

static void worker_go(int job) {
    W.job = job, W.pending = 1;
    plat_event_set(&W.start);
}

static void worker_wait(void) {
    if (W.pending) plat_event_wait(&W.done), W.pending = 0;
}

static void snapshot_main(void *arg) {
    (void)arg;
    plat_thread_priority(W.priority);
    perf_core_thread(PCORE_SNAPSHOT);   // the replay waits for it every submission, like the recorder
    for (;;) {
        plat_event_wait(&W.start);
        if (W.job == SNAP_STOP) return;
        if (W.job == SNAP_MIRROR) {
            vk_mem_mirror_begin();
        } else {
            W.bytes = copy_regions(U.arena->map, U.arena->cpu, 0, W.end);
            // The device copy may be a write-combined mapping: its stores must be visible before the submitting
            // thread flushes the allocation and hands the commands to the recorder (vk_rec.c rec_submit). x86 does
            // not order write-combined stores with the event's ordinary store without an sfence.
#if defined(__x86_64__) || defined(_M_X64)
            _mm_sfence();
#else
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
        }
        plat_event_set(&W.done);
    }
}

static void snapshot_begin(const uint64_t *handles, int n, uint64_t fence, int worker) {
    if (!U.mode) U.mode = rt_knob("UBO_SNAPSHOT", "1") + 1, U.check = rt_knob("DRAWPLAN_CHECK", "0") != 0;   // mode +1: 0 is "not read yet"
    if (F.mode < 0) {
        const char *e = cfg_get("TOTK_USNAP_FAST");
        F.mode = !e || !*e ? 0 : !strcmp(e, "check") ? 2 : !strcmp(e, "ab") ? 3 : strcmp(e, "0") != 0;
        nvn_submit_ubo_log(F.mode != 0 && U.mode - 1 != 0);
        if (F.mode)
            rt_log("vk_usnap: snapshot from the submit's uniform binds, key sort, resolve memo, write prune and direct "
                   "index (TOTK_USNAP_FAST: usnap fast) %s", F.mode == 3 ? "on in the B blocks (TOTK_AB)" : F.mode == 2 ? "check" : "on");
    }
    if (hint_mode < 0) {
        const char *h = cfg_get("TOTK_USNAP_HINT");
        hint_mode = h && !strcmp(h, "check") ? 3 : rt_knob("USNAP_HINT", "0");
        if (hint_mode)
            rt_log("vk_usnap: region hint (TOTK_USNAP_FAST: usnap hint) %s%s",
                   hint_mode == 3 ? "check" : hint_mode == 2 ? "in the B blocks (TOTK_AB)" : "on",
                   F.mode ? "; it serves only submissions built the old way, the others look regions up in the direct "
                            "index" : "");
    }
    hint_on = hint_mode == 3 ? 3 : RT_KNOB_ON(hint_mode) ? 1 : 0;
    hint_log();
    if (BR.mode < 0) {
        const char *e = cfg_get("TOTK_USNAP_BINDS");
        BR.mode = e && !strcmp(e, "check") ? 3 : rt_knob("USNAP_BINDS", "0");
        if (BR.mode)
            rt_log("vk_usnap: uniform binds take their snapshot region at the snapshot build (TOTK_USNAP_FAST: usnap "
                   "binds) %s%s", BR.mode == 3 ? "check" : BR.mode == 2 ? "in the B blocks (TOTK_AB)" : "on",
                   F.mode ? "" : "; without usnap fast no snapshot has the bind list, so it does nothing");
    }
    // A new serial before any way out: a slot's region (vk_exec_draw.c ub_cursor, UbSlot.rserial) taken in an earlier
    // submission indexes that submission's U.reg, so it must not match in one built the old way (build_fast failed,
    // the A blocks of TOTK_USNAP_FAST=ab) or with no snapshot at all, where binds_build does not run.
    BR.cur = BR.mode == 3 ? 3 : RT_KNOB_ON(BR.mode) ? 1 : 0, BR.on = 0, BR.list = NULL, BR.serial++;
    U.on = 0, U.fence = fence, U.gen++, U.fast_now = 0;
    U.bounds = vk_sync_feedback_bounds() != 0;   // read once per submission, before any range is built
    vk_bind_epoch_bump();
    IX.ok = 0;
    summary();
    if (!RT_KNOB_ON(U.mode - 1)) {
        U.off_subs++;
        return;
    }
    uint64_t t0 = kern_now_ns();
    F.subs++;
    // ab: the side of this submission; the bind list for the next one is gathered on its side's guess (a submission
    // at a block edge without the list walks the stream itself, as build_fast does whenever the list is missing)
    int n0 = U.nwr, fast = F.mode == 3 ? rt_ab() : F.mode != 0;
    if (F.mode == 3 && U.mode - 1 != 0) nvn_submit_ubo_log(fast);
    if (F.mode == 2) {
        while (F.cckwr < n0) F.ckwr = grow(F.ckwr, &F.cckwr, sizeof *F.ckwr);
        memcpy(F.ckwr, U.wr, sizeof *U.wr * (size_t)n0);
    }
    uint64_t total = 0, done = vk_sync_fence_done();   // one value for both ways in the check
    if (fast && !build_fast(handles, n, done, &total)) fast = 0;
    int checked = fast && F.mode == 2 && check_tables(handles, n, n0, done, total);
    if (!fast) {
        F.old_subs++;
        U.ncol = 0;
        for (int i = 0; i < n; i++)
            if (handles[i]) collect(nvn_op_first(handles[i]), 0, 0);
        sort_col();
        wr_prune(done);
        total = merge_col(&U.reg, &U.nreg, &U.creg);
    }
    U.fast_now = fast;
    if (!U.nreg || !(U.arena = arena_get(total))) {
        F.ns += kern_now_ns() - t0;
        return;
    }
    uint8_t *map = U.arena->map, *cpu = NULL;
    if (vk_objmv_wanted() || U.bounds) {
        if (!U.arena->cpu && !(U.arena->cpu = malloc(U.arena->size))) rt_fatal("vk_usnap: out of memory");
        cpu = U.arena->cpu;
    } else {
        for (int i = 0; i < U.nreg; i++) U.reg[i].host = 0;   // nothing reads them back: the device copy alone
    }
    if (checked) check_bytes_pre(total);
    // With the worker, a large fast snapshot is copied in two disjoint parts: the worker takes the first 70% of the
    // ranges, as this thread also builds the lookup tables, which read only the finished range table.
    int cut = 0;
    if (worker && fast && total >= (1u << 20) && U.nreg >= 256) {
        worker_wait();   // the mirror preparation, if it was handed out, is finished
        cut = (int)((int64_t)U.nreg * 7 / 10);
        W.end = cut;
        worker_go(SNAP_COPY);
    }
    uint64_t hbytes = copy_regions(map, cpu, cut, U.nreg);
    if (cut) {
        ix_build(), binds_build();
        worker_wait();
        hbytes += W.bytes;
    }
    vmaFlushAllocation(vk_ctx()->vma, U.arena->alloc, 0, total);   // a no-op on coherent memory
    if (fast && !cut) ix_build(), binds_build();   // TOTK_USNAP_FAST; off, region_of searches (or takes TOTK_USNAP_HINT's hint)
    U.on = 1;
    uint64_t t1 = kern_now_ns();
    U.subs++, U.regions += (uint64_t)U.nreg, U.bytes += total, U.hbytes += hbytes, U.copy_ns += t1 - t0;
    F.regs += (uint64_t)U.nreg, F.ns += t1 - t0;
    if (checked) check_bytes_post(map);
}

// Chunked replay prepares the mirror on a thread of its own (vk_exec.c prep_run).
void vk_usnap_begin(const uint64_t *handles, int n, uint64_t fence) {
    snapshot_begin(handles, n, fence, 0);
}

void vk_usnap_prepare(const uint64_t *handles, int n, uint64_t fence) {
    static int mode = -1;
    if (mode < 0) {
        // Default off: the worker overlaps VRAM mirror prep with the snapshot, which gained little (~0.1-0.16 ms) and
        // competes with game threads on 6-8 core CPUs or caused more lone long frames on UHD 770. TOTK_USNAP_WORKER=1
        // turns it on.
        mode = rt_knob("USNAP_WORKER", "0");
        // One more busy thread per submission; the recorder's timed poll uses the same bar (vk_rec.c rec_begin).
        if (mode && plat_cpu_usable() < 6) {
            rt_log("vk_usnap: %d usable logical processors: memory prepared on the submitting thread (TOTK_USNAP_WORKER)",
                   plat_cpu_usable());
            mode = 0;
        }
    }
    if (RT_KNOB_ON(mode)) {
        if (!W.thread) {
            W.priority = plat_thread_priority_get();
            plat_event_init(&W.start, 0, 0);
            plat_event_init(&W.done, 0, 0);
            W.thread = plat_thread_new(snapshot_main, NULL, "vk snapshot");
            if (W.thread) rt_log("vk_usnap: preparing memory on a worker (TOTK_USNAP_WORKER)");
            else {
                rt_log("vk_usnap: cannot start the snapshot worker, preparing memory on the submitting thread");
                mode = 0;
            }
        }
        if (W.thread) {
            if (vk_mirror_on) worker_go(SNAP_MIRROR);
            else vk_mem_mirror_begin();
            snapshot_begin(handles, n, fence, 1);
            worker_wait();   // also when there was no snapshot to split
            return;
        }
    }
    vk_mem_mirror_begin();
    vk_usnap_begin(handles, n, fence);
}

void vk_usnap_end(uint64_t fence) {
    int keep = __atomic_load_n(&scene, __ATOMIC_RELAXED) && U.arena && U.arena->cpu;
    // a scene submission replaces the last-frame copy (or drops it, without a snapshot of its own); so does the motion
    // going off, which no longer reads it
    if (PV.arena && (__atomic_load_n(&scene, __ATOMIC_RELAXED) || !vk_mvprev_on()))
        vk_completion_add(fence, arena_done, PV.arena), PV.arena = NULL, PV.nreg = 0;
    if (keep) {
        Reg *r = PV.reg;
        int c = PV.creg;
        PV.arena = U.arena, PV.reg = U.reg, PV.nreg = U.nreg, PV.creg = U.creg;
        U.reg = r, U.creg = c, U.nreg = 0;
    } else if (U.arena) {
        vk_completion_add(fence, arena_done, U.arena);
    }
    U.arena = NULL;
    __atomic_store_n(&scene, 0, __ATOMIC_RELAXED);
    U.on = 0, U.gen++;
    vk_bind_epoch_bump();
}

void vk_usnap_scene(void) {
    if (!__atomic_load_n(&scene, __ATOMIC_RELAXED)) __atomic_store_n(&scene, 1, __ATOMIC_RELAXED);
}

int vk_usnap_prev(uint64_t addr, uint64_t n, uint64_t align, VkDescriptorBufferInfo *out, const uint8_t **bytes) {
    if (!PV.arena || !n) return 0;
    int lo = 0, hi = PV.nreg;
    while (lo < hi) {   // first region whose end is above addr
        int m = (lo + hi) / 2;
        if (PV.reg[m].hi <= addr) lo = m + 1;
        else hi = m;
    }
    if (lo >= PV.nreg) return 0;
    const Reg *r = &PV.reg[lo];
    // a region a GPU write dropped held other bytes for the draws after it: left out, as vk_usnap_bytes does
    if (r->drop_at != UINT64_MAX || !r->host || addr < r->lo || addr + n > r->hi) return 0;
    uint64_t off = r->off + (addr - r->lo);
    if (off % align) return 0;
    *out = (VkDescriptorBufferInfo){PV.arena->buf, off, n};
    *bytes = PV.arena->cpu + off;
    return 1;
}

// First region whose end is above a.
static int first_above(uint64_t a) {
    int lo = 0, hi = U.nreg;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (U.reg[m].hi <= a) lo = m + 1;
        else hi = m;
    }
    return lo;
}

// TOTK_USNAP_HINT: the region of a bound address, remembered per address hash. Draws bind the same blocks thousands of
// times a frame (14.5-16k lookups a submission on the sky islands), and first_above's binary search over ~1,900
// regions ran for each. An entry is only a hint: it is used when the region it names in this submission's list holds
// the address; the regions are disjoint and sorted, so that region is the one first_above finds, and otherwise the
// search runs and the entry takes its answer. Entries are never cleared. 4-byte entries, read and written whole, so the
// threads recording chunks of one submission may share them. 0 (default): the search every time; 1: the hint; ab:
// the hint in the B blocks (TOTK_AB); check: both, a differing answer counted and the first ones logged, and every
// 64th lookup times each path (cycles). The hits counter of the summary line is a plain add with the hint on: a
// locked add per lookup only fed a log line. Shape after MacNativeGames' usnap_find hint
// (games/totk/third_party/d2r_gfx/gfx/nvn/nvn_mtl.m, MIT); the code is ours.
#define HINT_BITS 10
static uint32_t hint_tab[1u << HINT_BITS];
static struct {
    uint64_t calls, hits, mism, logged, samples, cyc_search, cyc_hint, cyc_hint_hit, samples_hit, tsc0, ns0, subs;
} HS;

static uint32_t hint_slot(uint64_t addr) { return (uint32_t)((addr >> 8) * 0x9E3779B97F4A7C15ull >> (64 - HINT_BITS)); }

static int hint_probe(uint64_t addr) {   // the hinted region if it holds addr, else -1
    uint32_t k = __atomic_load_n(&hint_tab[hint_slot(addr)], __ATOMIC_RELAXED);
    return k < (uint32_t)U.nreg && U.reg[k].lo <= addr && addr < U.reg[k].hi ? (int)k : -1;
}

static int region_of(uint64_t addr) {
    if (!hint_on) return first_above(addr);
    if (hint_on == 1) {
        int k = hint_probe(addr);
        if (k >= 0) return k;
        int j = first_above(addr);
        if (j < U.nreg) __atomic_store_n(&hint_tab[hint_slot(addr)], (uint32_t)j, __ATOMIC_RELAXED);
        return j;
    }
    // check: both answers; a sampled lookup times each path alone, in alternating order (the second finds the
    // region's line warm)
    uint64_t c = __atomic_add_fetch(&HS.calls, 1, __ATOMIC_RELAXED);
    int k, j;
    if (!(c & 63)) {
        uint64_t t0 = __builtin_ia32_rdtsc(), t1, t2;
        if (c & 64) {
            k = hint_probe(addr), t1 = __builtin_ia32_rdtsc(), j = first_above(addr), t2 = __builtin_ia32_rdtsc();
            HS.cyc_hint += t1 - t0, HS.cyc_search += t2 - t1;
            if (k >= 0) HS.cyc_hint_hit += t1 - t0, HS.samples_hit++;
        } else {
            j = first_above(addr), t1 = __builtin_ia32_rdtsc(), k = hint_probe(addr), t2 = __builtin_ia32_rdtsc();
            HS.cyc_search += t1 - t0, HS.cyc_hint += t2 - t1;
            if (k >= 0) HS.cyc_hint_hit += t2 - t1, HS.samples_hit++;
        }
        HS.samples++;
    } else {
        k = hint_probe(addr), j = first_above(addr);
    }
    if (k >= 0) {
        __atomic_add_fetch(&HS.hits, 1, __ATOMIC_RELAXED);
        if (k != j && __atomic_fetch_add(&HS.mism, 1, __ATOMIC_RELAXED) < 8)
            rt_log("vk_usnap: TOTK_USNAP_FAST=check (usnap hint): the hint for %#llx names region %d, the search %d",
                   (unsigned long long)addr, k, j);
    } else if (j < U.nreg) {
        __atomic_store_n(&hint_tab[hint_slot(addr)], (uint32_t)j, __ATOMIC_RELAXED);
    }
    return j;
}

// Every 600 submissions with the hint in check mode: lookups, hits, differing answers, sampled cycles per path.
static void hint_log(void) {
    if (hint_mode != 3 || ++HS.subs % 600) return;
    uint64_t ns = kern_now_ns(), tsc = __builtin_ia32_rdtsc();
    double ghz = HS.ns0 && ns > HS.ns0 ? (double)(tsc - HS.tsc0) / (double)(ns - HS.ns0) : 0;
    if (ghz > 0 && HS.samples) {
        double k = 1.0 / 600, s = 1.0 / (double)HS.samples;
        rt_log("vk_usnap: TOTK_USNAP_FAST=check (usnap hint): %.0f lookups per submission, the hint held %.1f%%, %llu differed "
               "from the search so far; sampled %llu: search %.1f ns, hint %.1f ns (%.1f ns when it held)",
               HS.calls * k, HS.calls ? 100.0 * HS.hits / HS.calls : 0, (unsigned long long)HS.mism,
               (unsigned long long)HS.samples, HS.cyc_search * s / ghz, HS.cyc_hint * s / ghz,
               HS.samples_hit ? HS.cyc_hint_hit / (double)HS.samples_hit / ghz : 0);
    }
    HS.calls = HS.hits = HS.samples = HS.cyc_search = HS.cyc_hint = HS.cyc_hint_hit = HS.samples_hit = 0;
    HS.tsc0 = tsc, HS.ns0 = ns;
}

// off is a multiple of align. Every caller passes a power of two (Vulkan's offset alignments are); the division stays
// for any other value.
static inline int misaligned(uint64_t off, uint64_t align) {
    return (align & (align - 1)) ? off % align != 0 : (off & (align - 1)) != 0;
}

// vk_usnap_find's answer from region i (-1 or past the last: none): 1 and *off when [addr, addr+n) lies in it, it is
// not dropped at at, and the copy's offset is aligned.
static inline int find_in(int i, uint64_t addr, uint64_t n, uint64_t at, uint64_t align, uint64_t *off) {
    if (i < 0 || i >= U.nreg) return 0;
    const Reg *r = &U.reg[i];
    if (__atomic_load_n(&r->drop_at, __ATOMIC_RELAXED) <= at || addr < r->lo || addr + n > r->hi) return 0;
    *off = r->off + (addr - r->lo);
    return !misaligned(*off, align);
}

// TOTK_DRAWPLAN_CHECK: the binary search's answer against the index's, both under the drop lock so that a drop by
// another chunk's thread cannot fall between them.
static void find_check(uint64_t addr, uint64_t n, uint64_t at, uint64_t align) {
    uint64_t o1 = 0, o2 = 0;
    plat_mutex_lock(&drop_lock);
    int a = find_in(first_above(addr), addr, n, at, align, &o1);
    int b = find_in(IX.ok ? ix_find(addr) : region_of(addr), addr, n, at, align, &o2);
    plat_mutex_unlock(&drop_lock);
    __atomic_add_fetch(&ck_finds, 1, __ATOMIC_RELAXED);
    if (a != b || (a && o1 != o2)) {
        uint64_t k = __atomic_add_fetch(&ck_bad, 1, __ATOMIC_RELAXED);
        if (k <= 8)
            rt_log("drawplan check: uniform snapshot lookup of %#llx+%#llx differs: search %d offset %#llx, index %d "
                   "offset %#llx", (unsigned long long)addr, (unsigned long long)n, a, (unsigned long long)o1, b,
                   (unsigned long long)o2);
    }
}

// vk_usnap_find's work after the region of addr is known (U.on, n > 0).
static inline __attribute__((always_inline)) int find_at(int reg, uint64_t addr, uint64_t n, uint64_t at, uint64_t align,
                                                         VkDescriptorBufferInfo *out, uint64_t *hits) {
    uint64_t off = 0;
    if (U.check) find_check(addr, n, at, align);
    if (!find_in(reg, addr, n, at, align, &off)) return 0;
    *out = (VkDescriptorBufferInfo){U.arena->buf, off, n};
    if (hits && U.fast_now) ++*hits;   // TOTK_USNAP_FAST: the caller's own counter, a plain add
    else if (hint_on) U.hits++;        // log-only: an add the recording chunks may race on
    else __atomic_fetch_add(&U.hits, 1, __ATOMIC_RELAXED);
    return 1;
}

int vk_usnap_find(uint64_t addr, uint64_t n, uint64_t at, uint64_t align, VkDescriptorBufferInfo *out, uint64_t *hits) {
    if (!U.on || !n) return 0;
    return find_at(IX.ok ? ix_find(addr) : region_of(addr), addr, n, at, align, out, hits);
}

// reg: the region the index gives addr in this submission (BR.reg), the one vk_usnap_find would probe for.
int vk_usnap_find_reg(int32_t reg, uint64_t addr, uint64_t n, uint64_t at, uint64_t align, VkDescriptorBufferInfo *out,
                      uint64_t *hits) {
    if (!U.on || !n) return 0;
    return find_at(reg, addr, n, at, align, out, hits);
}

int vk_usnap_peek_reg(int32_t reg, uint64_t addr, uint64_t n, uint64_t at, uint64_t align, VkDescriptorBufferInfo *out) {
    uint64_t off = 0;
    if (!U.on || !n || !find_in(reg, addr, n, at, align, &off)) return 0;
    *out = (VkDescriptorBufferInfo){U.arena->buf, off, n};
    return 1;
}

void vk_usnap_hits_add(uint64_t n) {
    if (n) __atomic_fetch_add(&U.hits, n, __ATOMIC_RELAXED);
}

void vk_usnap_check_counts(uint64_t *finds, uint64_t *bad) {
    *finds = __atomic_load_n(&ck_finds, __ATOMIC_RELAXED), *bad = __atomic_load_n(&ck_bad, __ATOMIC_RELAXED);
}

static void drop(uint64_t addr, uint64_t n, uint64_t at, int ub) {
    if (!U.mode || !n) return;
    plat_mutex_lock(&drop_lock);
    // the fast path's wr_prune_fast takes the writes appended since the last prune as a list to sort; the terrain
    // rewrites one block before each draw, so the same write comes hundreds of times in a row: one entry is enough
    const Wrote *last = U.nwr > U.nwr_sorted ? &U.wr[U.nwr - 1] : NULL;
    if (!(U.fast_now && last && last->lo == addr && last->hi == addr + n && last->fence == U.fence)) {
        if (U.nwr == U.cwr) U.wr = grow(U.wr, &U.cwr, sizeof *U.wr);
        U.wr[U.nwr++] = (Wrote){addr, addr + n, U.fence};
    }
    if (U.on)
        for (int i = first_above(addr); i < U.nreg && U.reg[i].lo < addr + n; i++)
        {
            if (!ub) __atomic_store_n(&U.reg[i].other, 1, __ATOMIC_RELAXED);
            if (at < U.reg[i].drop_at) {
                if (U.reg[i].drop_at == UINT64_MAX) U.drops++;
                __atomic_store_n(&U.reg[i].drop_at, at, __ATOMIC_RELAXED);
                __atomic_add_fetch(&U.gen, 1, __ATOMIC_RELAXED);
                vk_bind_epoch_bump();
            }
        }
    plat_mutex_unlock(&drop_lock);
}

void vk_usnap_drop(uint64_t addr, uint64_t n) { drop(addr, n, 0, 0); }
void vk_usnap_drop_ub(uint64_t addr, uint64_t n) { drop(addr, n, 0, 1); }
void vk_usnap_drop_at(uint64_t addr, uint64_t n, uint32_t at) { drop(addr, n, at, 0); }

uint64_t vk_usnap_gen(void) { return __atomic_load_n(&U.gen, __ATOMIC_RELAXED); }

// The exact constants the driver reads for this descriptor. Reject a scratch overlay, a dropped region or a
// different binding at the same guest address. The feedback test never falls back to live guest memory or the BAR.
const float *vk_usnap_bound_floats(uint64_t addr, uint64_t n, const VkDescriptorBufferInfo *bound) {
    if (!U.on || !U.arena->cpu || bound->buffer != U.arena->buf || bound->range < n || (bound->offset & 3)) return NULL;
    int i = IX.ok ? ix_find(addr) : region_of(addr);
    uint64_t off;
    if (!find_in(i, addr, n, UINT32_MAX, 1, &off) || off != bound->offset || !U.reg[i].host) return NULL;
    return (const float *)(U.arena->cpu + off);
}

// the host copy of a host region, else the device copy (slow to read through the BAR, read rarely)
const uint8_t *vk_usnap_bytes(uint64_t addr, uint64_t n) {
    if (!U.on || !n) return NULL;
    int i = first_above(addr);
    if (i >= U.nreg) return NULL;
    const Reg *r = &U.reg[i];
    if (__atomic_load_n(&r->drop_at, __ATOMIC_RELAXED) != UINT64_MAX || addr < r->lo || addr + n > r->hi) return NULL;
    return (r->host && U.arena->cpu ? U.arena->cpu : U.arena->map) + r->off + (addr - r->lo);
}

// The submit-time bytes of a region that only UpdateUniformBuffer dropped: with this submission's updates applied on
// top in order they are the bytes a binding reads at this point. TOTK_BIND_STATS counts the merged copies they could
// source (vk_exec_draw.c ub_stats). *host: they lie in host memory (the device copy is read through the BAR, slowly).
const uint8_t *vk_usnap_bytes_ub(uint64_t addr, uint64_t n, int *host) {
    if (!U.on || !n) return NULL;
    int i = first_above(addr);
    if (i >= U.nreg) return NULL;
    const Reg *r = &U.reg[i];
    if (__atomic_load_n(&r->other, __ATOMIC_RELAXED) || addr < r->lo || addr + n > r->hi) return NULL;
    *host = r->host && U.arena->cpu;
    return (*host ? U.arena->cpu : U.arena->map) + r->off + (addr - r->lo);
}

// The arenas back on the free list (vk_exec_draw_shutdown: the device is idle, every completion ran).
void vk_usnap_shutdown(void) {
    if (W.thread) {
        worker_wait();
        W.job = SNAP_STOP;
        plat_event_set(&W.start);
        plat_thread_join(W.thread);
        W.thread = NULL;
    }
    plat_mutex_lock(&free_lock);
    if (PV.arena) PV.arena->next = free_arenas, free_arenas = PV.arena, PV.arena = NULL;
    for (Arena *a = free_arenas, *next; a; a = next) next = a->next, vmaDestroyBuffer(vk_ctx()->vma, a->buf, a->alloc), free(a->cpu), free(a);
    free_arenas = NULL, arenas_made = 0;
    plat_mutex_unlock(&free_lock);
}
