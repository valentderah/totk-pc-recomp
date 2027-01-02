// Draws, binds and dispatches of the Vulkan op-stream replay: the strong
// vk_exec_op_draw behind vk_exec.c's weak hook. The bind ops fill the VkExec slots; a draw opens the pass, resolves the
// bound program to translated shaders (the translator's answers come from the bound state), asks vk_pipeline.c for the
// pipeline, pushes (or allocates) set 0 as VkPipeInfo.bindings says and records the dynamic state, vertex and index
// buffers and the draw. A dispatch ends the pass and does the same for the compute shader. UPDATE_UB is a buffer copy
// from transient memory between full barriers.
//
// Per command buffer the replay keeps transient memory (support buffers, copied uniform ranges, generated indices),
// descriptor pools, image views and the storage-buffer ranges the GPU may write; all of it is freed, and the ranges are
// reported with vk_gpu_written, from one completion callback once the submission's fence is done (the write watch
// does not see GPU writes). The memos and per-command-buffer state belong to one recording context (VkExecDraw); the
// tables the contexts of a chunked replay share (stand-ins, depth twins, views) take their own locks.
//
// Provenance: the op semantics (bind ops, program and slot conventions, draw and dispatch flow, vertex streams with a
// zeroed buffer for unbound ones) follow MacNativeGames games/totk/third_party/d2r_gfx/gfx/nvn/nvn_mtl.m:7409-7460,
// 9365-9488, 9489-9921, 10013-10079 @ b75be8cf (MIT, Copyright (c) 2026 jhaizhou); the uniform-buffer spans, texture and
// sampler descriptor lookups and the dispatch flow follow LAS Recomp runtime/nvn/vulkan/exec.c:1851-1908, 2300-2516
// @ da35b83a (MIT, Copyright (c) 2026 Peiikai). The support buffer layout is Ryujinx's SupportBuffer.cs (MIT).
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__SSE4_2__) && defined(__x86_64__)
#include <nmmintrin.h>
#endif

#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "nvn_hmap.h"
#include "vk.h"
#include "vk_exec.h"
#include "vk_feedback_bounds.h"
#include "vk_feedback_split.h"
#include "platform/platform.h"
#include "vk_dlaa.h"
#include "memx.h"

#define MAX_BINDINGS 128
#define MAX_DESC 1024
#define CHUNK_BYTES (4u << 20)
#define ZERO_BYTES 65536u
#define SUPPORT_BYTES 1488u   // Ryujinx SupportBuffer (std140): alpha_test, is_bgra[8], viewport_inverse, viewport_size, ...;
                              // 1408 pcss, 1424 shadow_spread, 1440 pcss_depth and 1456 pcss_scale (translator patches 0010,
                              // 0011, 0017), 1472 HDR (support_fill)
#define SUP_IN 11             // support_in: viewport size, point size, then pcss_depth and pcss_scale per cascade
#define NVN_STAGE_VS 0
#define NVN_STAGE_FS 1
#define NVN_STAGE_CS 5
#define ONESHOT_WAIT_MS 30000u   // prepare_draw: how long a one-shot draw waits for its pipeline before it is skipped

enum { W_PROGRAM, W_SHADER, W_PIPELINE, W_NO_VS, W_INDEX, W_UB, W_BIND, W_SSBO_ALIGN, W_SSBO_SLOT, W_RESTART, W_INDIRECT, W_PROGRAM_SET, W_DEPTH_FIRST,
       W_COUNT };

static void warn_once(int key, const char *fmt, ...) {
    static volatile int32_t seen[W_COUNT];
    if (__atomic_exchange_n(&seen[key], 1, __ATOMIC_RELAXED)) return;
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    rt_log("vk: %s (logged once)", msg);
}

static void *grow(void *p, int *cap, size_t elem) {
    *cap = *cap ? *cap * 2 : 8;
    p = realloc(p, elem * (size_t)*cap);
    if (!p) rt_fatal("vk: out of memory");
    return p;
}

// ---- resources of one command buffer, freed by its completion callback

typedef struct { VkBuffer buf; VmaAllocation alloc; uint8_t *map; uint64_t size, used; } Chunk;
typedef struct {
    VkImage image;
    VkFormat format;
    VkImageViewType type;
    uint32_t aspect, level0, levels, layer0, layers, swz;
} ViewKey;
_Static_assert(sizeof(ViewKey) == 40, "ViewKey is hashed as bytes: no padding");
typedef struct { uint64_t addr, size; } Range;
typedef struct {
    Chunk *chunks;
    int nchunks, cchunks;
    VkDescriptorPool *pools;
    int npools, cpools;
    Range *written;
    int nwritten, cwritten;
    int write_part, first_write;         // shadow readbacks: coalesce writes only within the same part
    uint64_t fence;                      // the value cb_done waits for
    uint64_t serial;                     // unique per CbRes, for the descriptor pool journal
} CbRes;
static uint64_t cbres_serial;            // atomic

// Descriptor pools and full-size transient chunks go back to these lists when their command buffer completes, instead
// of being destroyed and created again for the next one: each creation is a driver memory allocation (on Windows an
// allocation, a map and a paging-fence wait on the CPU), about ten of them per frame inside the replay.
#define SPARE_POOLS 64
#define SPARE_CHUNKS 16
static PlatMutex spare_lock = PLAT_MUTEX_INIT;
static VkDescriptorPool spare_pool[SPARE_POOLS];
static Chunk spare_chunk[SPARE_CHUNKS];
static int nspare_pool, nspare_chunk;

// ---- Descriptor pool journal, always on: what a device loss needs to tell whether a descriptor pool was reset under a
// command buffer that still used its sets (a set bound after its pool's reset loses the device on NVIDIA). A ring keeps
// the last PJ_N events: a CbRes made, a pool handed to a CbRes (from the spare list or new), a pool reset or destroyed.
// That is a few events a submission and nothing per draw. The ring is logged
// after a device loss (vk_device_fault_report). The owner of each pool is checked as it is handed out and as it is
// reset, under spare_lock: a pool handed out while another CbRes holds it, or reset by a CbRes that does not hold it,
// is logged at once (at most 4 times) with the events before it.
#define PJ_N 1024          // power of two
#define PJ_SHOW 64         // events logged with an owner conflict
#define PJ_SHOW_LOST 256   // events logged after a device loss
#define PO_N 4096          // pool owner table, open addressing, power of two
enum { PJ_CBRES = 1, PJ_SPARE, PJ_NEW, PJ_RESET, PJ_DESTROY, PJ_KINDS };
typedef struct { uint64_t pool, serial, fence, issued; uint32_t kind, tid; } PjEvent;
static PjEvent pj[PJ_N];
static uint64_t pj_n;                                        // atomic: events so far
// pool 0: empty slot, 1: slot of a destroyed pool. live: the holder's serial until its reset begins (cb_done clears it
// before vkResetDescriptorPool while TOTK_DESCWRITE=check runs, else with serial), read lock-free by vk_exec_pool_held.
// Every field is written under spare_lock with atomic stores, so the lock-free reader never sees a torn value.
typedef struct { uint64_t pool, serial, fence, live; } PoolOwner;
static PoolOwner po[PO_N];                                   // spare_lock
static int po_used;                                          // spare_lock: slots ever taken
static volatile int32_t po_full;                             // a pool found no slot: the table does not know it
static volatile int32_t pool_bad;                            // owner conflicts found
static volatile int32_t desc_chk;                            // TOTK_DESCWRITE=check (desc_write_mode)
static uint64_t aset_batches;   // alloc_set_batched: batches of more than one set (replay context threads, atomic)

void vk_exec_draw_counts(uint64_t *batches, int *stale, uint64_t *journal) {   // --probe-vkexec
    *batches = __atomic_load_n(&aset_batches, __ATOMIC_RELAXED);
    *stale = __atomic_load_n(&pool_bad, __ATOMIC_RELAXED);
    *journal = __atomic_load_n(&pj_n, __ATOMIC_RELAXED);
}

static void pj_add(int kind, VkDescriptorPool pool, uint64_t serial, uint64_t fence) {
    uint64_t i = __atomic_fetch_add(&pj_n, 1, __ATOMIC_RELAXED) & (PJ_N - 1);
    pj[i] = (PjEvent){(uint64_t)(uintptr_t)pool, serial, fence, vk_sync_issued(), (uint32_t)kind, plat_thread_id()};
}

// The last `last` events, oldest first. Lock-free: after a device loss the threads that write the ring may be stuck
// holding locks; an event written meanwhile can show torn.
static void pj_log(int last) {
    static const char *const kinds[PJ_KINDS] = {"?", "CbRes made", "pool from the spare list", "new pool", "pool reset",
                                                "pool reset and destroyed"};
    uint64_t n = __atomic_load_n(&pj_n, __ATOMIC_ACQUIRE), k = n < (uint64_t)last ? n : (uint64_t)last;
    rt_log("vk_exec: descriptor pool journal, the last %llu of %llu events (thread: event, pool, CbRes, its value; the "
           "newest value submitted then); GPU done %llu, submitted %llu", (unsigned long long)k, (unsigned long long)n,
           (unsigned long long)vk_sync_fence_done(), (unsigned long long)vk_sync_issued());
    for (uint64_t i = n - k; i < n; i++) {
        const PjEvent *e = &pj[i & (PJ_N - 1)];
        rt_log("vk_exec:   %u: %s, pool %#llx, CbRes %llu, value %llu; submitted %llu", e->tid,
               kinds[e->kind < PJ_KINDS ? e->kind : 0], (unsigned long long)e->pool, (unsigned long long)e->serial,
               (unsigned long long)e->fence, (unsigned long long)e->issued);
    }
}

void vk_exec_pool_journal_log(void) { pj_log(PJ_SHOW_LOST); }

static void pool_take(VkDescriptorPool p, const CbRes *r, int spare);
static int pool_release(VkDescriptorPool p, const CbRes *r, int destroyed, uint64_t *other, uint64_t *of);
static void pool_conflict(const char *what, uint64_t pool, const CbRes *r, uint64_t other, uint64_t other_fence);

// --probe-vkexec: two CbRes of the probe's own, never submitted, take one pool handle that names no Vulkan object, then
// the one that no longer holds it resets it. Each step must log an owner conflict with the journal: returns the
// conflicts found (2). The handle's slot is freed and the conflict count restored, so later checks start clean.
int vk_exec_pool_journal_selftest(void) {
    CbRes a = {.serial = UINT64_MAX - 1, .fence = 1}, b = {.serial = UINT64_MAX - 2, .fence = 2};
    VkDescriptorPool p = (VkDescriptorPool)(uintptr_t)0x7e57d00d000ull;
    int32_t bad0 = __atomic_load_n(&pool_bad, __ATOMIC_RELAXED);
    pool_take(p, &a, 0);
    pool_take(p, &b, 1);   // a holds it
    uint64_t other = 0, of = 0;
    plat_mutex_lock(&spare_lock);
    int bad = pool_release(p, &a, 1, &other, &of);   // b holds it
    plat_mutex_unlock(&spare_lock);
    pj_add(PJ_DESTROY, p, a.serial, a.fence);
    if (bad) pool_conflict("reset by", (uint64_t)(uintptr_t)p, &a, other, of);
    int found = __atomic_load_n(&pool_bad, __ATOMIC_RELAXED) - bad0;
    __atomic_store_n(&pool_bad, bad0, __ATOMIC_RELAXED);
    return found;
}

static uint32_t po_hash(uint64_t h) { return (uint32_t)((h * 0x9E3779B97F4A7C15ull) >> 40) & (PO_N - 1); }

// spare_lock held: the pool's slot, made when add is set; NULL when it has none (the table filled up: no check).
static PoolOwner *po_slot(uint64_t h, int add) {
    PoolOwner *free_slot = NULL;
    for (uint32_t i = po_hash(h), k = 0; k < PO_N; k++, i = (i + 1) & (PO_N - 1)) {
        PoolOwner *e = &po[i];
        if (e->pool == h) return e;
        if (e->pool == 1 && !free_slot) free_slot = e;
        if (!e->pool) {
            if (!add) return NULL;
            if (!free_slot) {
                if (po_used >= PO_N / 4 * 3) {
                    __atomic_store_n(&po_full, 1, __ATOMIC_RELAXED);
                    return NULL;
                }
                po_used++, free_slot = e;
            }
            break;
        }
    }
    if (!add || !free_slot) return NULL;
    __atomic_store_n(&free_slot->serial, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&free_slot->fence, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&free_slot->live, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&free_slot->pool, h, __ATOMIC_RELEASE);
    return free_slot;
}

// Lock-free: the slot of a pool the table holds, NULL when it holds none. A slot only goes from empty to a pool and
// from a pool to destroyed (1) and back to a pool, never back to empty, so the probe from the hash reaches a pool that
// was inserted before the call, as under the lock.
static PoolOwner *po_find(uint64_t h) {
    for (uint32_t i = po_hash(h), k = 0; k < PO_N; k++, i = (i + 1) & (PO_N - 1)) {
        uint64_t p = __atomic_load_n(&po[i].pool, __ATOMIC_ACQUIRE);
        if (p == h) return &po[i];
        if (!p) return NULL;
    }
    return NULL;
}

int vk_exec_pool_held(uint64_t pool, uint64_t serial, uint64_t *owner) {
    PoolOwner *e = po_find(pool);
    if (!e) {
        *owner = 0;
        return __atomic_load_n(&po_full, __ATOMIC_RELAXED) ? -1 : 0;   // full: maybe never entered; else destroyed
    }
    uint64_t live = __atomic_load_n(&e->live, __ATOMIC_SEQ_CST);
    *owner = __atomic_load_n(&e->serial, __ATOMIC_RELAXED);
    if (__atomic_load_n(&e->pool, __ATOMIC_ACQUIRE) != pool) return *owner = 0, 0;   // destroyed meanwhile
    return live == serial;
}

// cb_done, TOTK_DESCWRITE=check: the reset of pool p begins, so the recorder's check (vk_exec_pool_held) sees it from
// here on. Sequentially consistent with the recorder's load after its write: a write that overlapped the reset fails it.
static void pool_unlive(VkDescriptorPool p) {
    PoolOwner *e = po_find((uint64_t)(uintptr_t)p);
    if (e) __atomic_store_n(&e->live, 0, __ATOMIC_SEQ_CST);
}

static void pool_conflict(const char *what, uint64_t pool, const CbRes *r, uint64_t other, uint64_t other_fence) {
    if (plat_inc32(&pool_bad) > 4) return;
    rt_log("vk_exec: descriptor pool %#llx %s CbRes %llu (value %llu) while %s%llu (value %llu) holds it; submitted "
           "%llu, done %llu, thread %u", (unsigned long long)pool, what, (unsigned long long)r->serial,
           (unsigned long long)r->fence, other ? "CbRes " : "no CbRes, ", (unsigned long long)other,
           (unsigned long long)other_fence, (unsigned long long)vk_sync_issued(),
           (unsigned long long)vk_sync_fence_done(), plat_thread_id());
    pj_log(PJ_SHOW);
}

// alloc_set: pool p goes to CbRes r, from the spare list (spare) or new.
static void pool_take(VkDescriptorPool p, const CbRes *r, int spare) {
    uint64_t h = (uint64_t)(uintptr_t)p, other = 0, of = 0;
    plat_mutex_lock(&spare_lock);
    PoolOwner *e = po_slot(h, 1);
    if (e) {
        other = e->serial, of = e->fence;
        __atomic_store_n(&e->serial, r->serial, __ATOMIC_RELAXED);
        __atomic_store_n(&e->fence, r->fence, __ATOMIC_RELAXED);
        __atomic_store_n(&e->live, r->serial, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&spare_lock);
    pj_add(spare ? PJ_SPARE : PJ_NEW, p, r->serial, r->fence);
    if (other) pool_conflict("handed to", h, r, other, of);
}

// cb_done, spare_lock held, after the pool's reset: 1 when CbRes r did not hold it. *other: who did.
static int pool_release(VkDescriptorPool p, const CbRes *r, int destroyed, uint64_t *other, uint64_t *of) {
    PoolOwner *e = po_slot((uint64_t)(uintptr_t)p, 0);
    if (!e) return 0;   // not in the table: unknown, not checked
    int bad = e->serial != r->serial;
    *other = e->serial, *of = e->fence;
    __atomic_store_n(&e->live, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&e->serial, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&e->fence, 0, __ATOMIC_RELAXED);
    if (destroyed) __atomic_store_n(&e->pool, 1, __ATOMIC_RELEASE);
    return bad;
}

// State of the command buffer being recorded that the Vulkan command buffer itself holds.
typedef struct {
    VkPipeline pipe[2];                  // bound per bind point: 0 graphics, 1 compute
    VkPipeState st;                      // the state vk_pipeline_set_dynamic last recorded
    int st_valid;
    int st_pm;                           // st equals PipeMemo.s (set where both were the draw's state, cleared at
                                         // every write of PipeMemo): TOTK_BIND_INC skips the compare of st
    int dyn_valid;                       // vk_pipeline_set_dynamic_delta's record of this command buffer's dynamic state
                                         // holds (TOTK_DYN_DELTA); pipeline binds keep it, the memset clears it
    uint32_t st_wmask[2];                // effective stencil write masks last recorded (0 when all ops are KEEP)
    int st_wmask_valid;
    uint32_t vmask;                      // the vertex bindings st's vertex input reads (valid with st_valid)
    uint32_t vres;                       // the streams whose vb entry was resolved from vin (others: the zero buffer)
    VkBuffer vb[17];                     // vertex buffers last bound
    VkDeviceSize vo[17], vsz[17], vstr[17];
    int vcls[17];                        // their pool class and pool record, for the census
    void *vpool[17];
    NVNbufferRange vin[16];              // the ranges they were resolved from, under vk_mem_gen vgen
    uint64_t vgen;
    int vb_valid;
    uint8_t support[SUPPORT_BYTES];      // last support buffer and where it lives
    float sup_in[SUP_IN];                // the support_fill arguments it was filled from
    VkBuffer sup_buf;
    VkDeviceSize sup_off;
    int sup_valid;
    uint8_t c0[3][VK_C0_BYTES];          // last c0 bank per stage (vertex, fragment, compute) and where it lives
    VkBuffer c0_buf[3];
    VkDeviceSize c0_off[3];
    int c0_valid[3];
    struct { p_bind_buf ssbo[16], ubo[16]; uint32_t dim[3], binst; } c0_in[3];   // what vk_c0_fill read for c0[k]
    VkPipelineLayout ds_layout;          // graphics layout the sets below were last pushed or bound with
    VkDescriptorSet ds_bound[2];         // allocated set bound per set number (0: none or pushed since)
    VkDescriptorSet ds_last[2];          // last allocated and written set per set number, contents in DS
    VkDescriptorSetLayout ds_last_layout[2];
    int ds_pushed[2];                    // set number holds the push of DS.psig under ds_layout
    // TOTK_DRAWTRIM: DS.psig does not hold the last push of the set (an incremental push left it); psig_would: check
    // mode's note that the trim would have left it
    uint8_t psig_stale[2], psig_would[2];
    int res_valid;                       // the graphics sets bound hold what the inputs in RS give (bind_resources)
    int bi_valid;                        // TOTK_BIND_INC: VkExecDraw.BL holds this command buffer's last prepared draw
    int fs_valid;                        // TOTK_FRAGSKIP: ds_last[1] holds the fragment set the inputs in RS.fh give
} CbState;

// Contents of CbState.ds_last: the set's packed descriptors (VkDescSlot), which with its layout determine every write. A draw
// whose allocated set would hold the same reuses the set instead of allocating and writing one (a per-draw
// cost). psig: the same for the last push per set number; a push equal to it under the same layout is not recorded
// again (the descriptors stay bound across pipeline binds of that layout).
#define DS_SIG_BYTES (MAX_DESC * sizeof(VkDescSlot))
typedef struct { uint32_t n[2], pn[2]; uint8_t sig[2][DS_SIG_BYTES], psig[2][DS_SIG_BYTES]; } DescSigs;

// TOTK_BIND_STATS counters (bind_stats).
typedef struct {
    uint64_t draws, bind[2], desc[2], push, push_skip, set_new, set_reuse, ac_miss, same_prog, same_all, bind_skip;
    uint64_t dirty_pass2;                // TOTK_BIND_DIRTY: draws whose own builds moved a generation kept bindings read
} BindStats;

// TOTK_DYN_DELTA (prepare_draw): the mode and, for the perf line, the set_dynamic calls, the commands they recorded
// (a full call counts 1) and the calls that recorded none.
static struct { int mode; uint64_t calls, cmds, empty; } DD = {-1};

// TOTK_PIPE_KEYGEN and TOTK_PIPE_VI (prepare_draw, pk_keygen and pk_vi): the modes (0 off, 1 on, 2 ab, 3 check; -1 not
// read) and, in check mode, a census of the pipeline step logged every 600 frames: draws that reached it, took the memo
// by pipe_gen, could take it by the key generation alone (dyn), had a key field written (key), had another shader,
// primitive or draw field than the memo (fields) or no memo (nomemo); the dyn draws compared with the full path and
// those whose state or pipeline differed, or whose full lookup was still pending; of the dyn draws whose recorded state
// equalled the memo's (the on side's kg_st), those compared at the dynamic state step (st_checked), where the on side's
// two-field compare answered otherwise than the full compare (st_short), and where the recorded state with only the
// two fields patched, as the on side keeps it, differs from the full state (st_patch).
static struct {
    int mode, vi_mode;
    uint64_t frame, frames;
    uint64_t steps, take, dyn, key, fields, nomemo, checked, st_differ, info_differ, pending;
    uint64_t st_checked, st_short, st_patch;
} PK = {-1, -1};

// The inputs of the last graphics bind_resources (bind_sig) and what its build counted for the traffic census, which a
// skipped build counts again. RS_BYTES bounds the bound-slot bytes a pipeline reads (RsList): per binding at most one
// c0 storage table, otherwise one bound range or handle per descriptor.
#define RS_BYTES (MAX_BINDINGS * sizeof(((VkExec *)0)->ssbo[0]) + MAX_DESC * sizeof(p_bind_buf))
typedef struct { int cls, use; uint64_t bytes; } RsCount;
typedef struct {
    uint32_t hn;                         // words of h the last signature filled; 0: none
    uint64_t h[28];                      // generations, feedback images, support inputs, base instance
    const VkPipeInfo *info;              // the pipeline whose RsList ranges body holds, as of bind op generation gen
    uint64_t gen;
    uint8_t body[RS_BYTES];
    int rec;                             // a graphics build is running: count_use records, scratch copies mark volatile
    int volatile_;                       // the build copied guest bytes into transient memory: a rebuild differs
    RsCount cnt[2 * VK_MCLS_N], pcnt[2 * VK_MCLS_N];
    int ncnt, pncnt, cnt_over;
    int cmds;                            // check mode: pushes, binds and set writes the build recorded
    uint32_t ckn;                        // check mode: the last build's packed descriptors (bytes in ck)
    uint8_t ck[DS_SIG_BYTES];
    // TOTK_FRAGSKIP: where bind_sig put its words in h (the support inputs, c0's base instance, the storage addresses
    // read from uniform blocks) and its overlay hash over the fragment stage's bindings alone (ovf).
    uint32_t hsup, hc0, hptr;
    uint64_t ovf;
    // The fragment set's inputs of the last draw (frag_sig): fh, and the bound-slot bytes of its ranges in fbody as of
    // fs_gen fgen under the key fkey (0: none stored).
    uint32_t fhn;
    uint64_t fh[40];
    uint64_t fkey, fgen;
    uint8_t fbody[RS_BYTES];
    int frec, fvol;                      // a fragment set build is running: count_use also records into fcnt
    RsCount fcnt[2 * VK_MCLS_N], pfcnt[2 * VK_MCLS_N];
    int fncnt, pfncnt, fcnt_over;
} RsState;

// UpdateUniformBuffer overlays of the submission being replayed (op_update_ub, TOTK_UB_OVERLAY). Here because
// bind_sig reads them (ov_at).
#define OV_N 2048
#define OV_FOREIGN 4096
static struct {
    int mode;                  // rt_knob: 0 off, 1 on, 2 ab; -1 unread
    uint64_t fence;            // the submission the lists belong to
    uint64_t serial;           // numbers the overlays, so bind_sig tells one from the next at the same range
    uint64_t gen;              // bumped by every change of the list o (TOTK_BIND_INC: a binding may read other bytes)
    uint64_t lo, hi;           // the span of the overlays: most bindings lie outside it
    uint32_t n, np, nf;
    int f_over;                // more foreign writes than f holds: no more overlays in this submission
    struct { uint64_t lo, hi, serial; VkBuffer buf; VkDeviceSize off; } o[OV_N];   // oldest first, no two equal
    struct { uint64_t dst; VkBuffer src; VkDeviceSize soff; VkMemSpan sp; uint64_t size; } p[OV_N];   // to copy
    struct { uint64_t lo, hi; } f[OV_FOREIGN];   // GPU writes of other kinds
    // since the last perf line (vk_exec_ub_perf)
    uint64_t c_update, c_overlaid, c_overlaid_out, c_flush, c_bind, c_merged, c_reused, c_mixed, c_inpass, c_outside,
        c_early, c_order;
} OV = {.mode = -1};

// A binding without a size reaches to the end of its backing: as far as the overlays go, for ov_at.
static uint64_t ov_rest(uint64_t addr) { return addr < OV.hi ? OV.hi - addr : 1; }

// The serial of the newest overlay a binding of [addr, addr+n) reads from, 0 for none (bind_sig).
static uint64_t ov_at(const VkExec *ex, uint64_t addr, uint64_t n) {
    if (!OV.n || OV.fence != ex->fence || addr >= OV.hi || addr + n <= OV.lo) return 0;
    for (uint32_t i = OV.n; i-- > 0;)
        if (addr < OV.o[i].hi && addr + n > OV.o[i].lo) return OV.o[i].serial;
    return 0;
}

// The bound-slot bytes of VkExec a pipeline's descriptors read, as ranges merged where they touch, built once per
// pipeline info: c0's storage table, the uniform and storage ranges of the bound slots and the texture and image
// handles. sup and c0: the support inputs and the base instance count too. p: storage buffers whose address the shader
// loads from a user uniform block; the address read from the block counts too. ok 0: never skipped (too many
// descriptors or such buffers).
#define RS_PTRS 4
typedef struct { uint32_t off, len; } RsRange;
typedef struct { int st; const GfxShaderRes *res; } RsPtr;
// TOTK_BIND_INC: the bound slots a graphics pipeline's descriptors read, per stage (0 vertex, 1 fragment). always:
// descriptors rebuilt on every draw (written storage buffers and those whose address a uniform block holds).
typedef struct {
    uint32_t ubo[2];                     // uniform slots 3..20 (bit slot - 3: the OP_BIND_UBO index)
    uint32_t ssbo[2];                    // storage slots read through c0's table
    uint64_t tex[2][2];                  // texture handle slots 0..127
    uint64_t ftex[2];                    // every fragment texture slot, buffer textures too (feedback_scan reads them)
    uint32_t img[2];                     // image handle slots 0..31
    uint8_t c0[2], c1[2];                // reads c0 (every storage slot and the base instance), the compiler constants
    uint8_t gfx;                         // every binding is a vertex or fragment one
    uint16_t always, ndesc;
    uint8_t wr;                          // a storage binding the shaders write (BiTest: always built, for its side effects)
} BiMask;
// TOTK_BIND_INC: per binding of a graphics pipeline, the marks and generations whose change makes bind_resources build
// it again (bi_tests). f: BT_* flags; st: the stage the masks are of; the masks: the slots of that stage it reads.
enum { BT_ALWAYS = 1, BT_C0 = 2, BT_C1 = 4, BT_BUF = 8, BT_TEX = 16 };
typedef struct { uint8_t f, st, dep; uint32_t ubo, ssbo, img; uint64_t tex[2]; } BiTest;
// TOTK_FRAGSKIP (frag_sig): the fragment set's part, set 1 of a pipeline with independent sets. fok: it may be kept
// (allocated, not pushed; every binding a fragment one or its support buffer; no storage the shader writes). fkey:
// a hash of its bindings (resource, kind, type, count, binding) and set layout, equal for pipelines whose set 1 builds
// alike; fn ranges after the n of r, from the fragment stage's slots only; fnd descriptors; fsup, fc0, fc1: it binds
// the support buffer, c0, the compiler constants (slot 1, read from the program).
typedef struct { uint64_t fkey; uint32_t fn, fnd; uint8_t fok, fsup, fc0, fc1; } RsFrag;
// TOTK_BIND_DIRTY: per graphics pipeline info, which bindings a draw must build again, found from the marks instead of
// a visit of every binding (bi_sparse_want). Bit i of a mask is binding i. doff: binding i's first descriptor in the
// packed array; nd: all descriptors. Per stage (0 vertex, 1 fragment) and slot: the one binding that reads it (0xff
// none). ok 0: a slot is read by two bindings, or the info has more than 128 bindings: every binding is visited.
typedef struct {
    uint8_t ok;
    uint32_t nd;
    uint64_t always[2], tex[2], buf[2], c1[2], c0[2], c0ss[2][2];   // by BiTest flag; c0ss: c0 of stage s
    uint32_t um[2], sm[2], im[2];                                    // slots of the stage some binding reads
    uint64_t tm[2][2];
    uint8_t ubo[2][18], ssbo[2][16], img[2][32], tx[2][128];
    uint16_t doff[MAX_BINDINGS];
} BiSparse;
// TOTK_BIND_FAST (bind_fast_ok): whether a draw of this pipeline may skip bind_resources when nothing it reads changed
// (ok: every binding of the vertex or fragment stage, a dirty map, sets with templates, a non-empty set 0, no binding
// built on every draw other than up to two support-buffer bindings — set 0 VS and set 1 FS under GPL two-set layouts),
// their descriptor indices (sup[0..nsup-1]) and per set the packed bytes bind_resources' set step compares (0: empty).
// why: when not ok, the first reason bf_info found (BFL_*, the TOTK_TRACE=perf census of bind_draw).
typedef struct { uint8_t ok, why, nsup; uint16_t sup[2]; uint32_t bytes[2]; } BfInfo;
// BFL_ALWAYS*: a binding other than up to two support buffers is built on every draw (bi_tests' BT_ALWAYS): a storage
// buffer the shader writes, one whose address is not in c0's table (a user uniform block holds it, ssbo_slot -1), or else.
enum { BFL_NOTGFX, BFL_SPARSE, BFL_SIZE, BFL_ALWAYS_WRITTEN, BFL_ALWAYS_UBOADDR, BFL_ALWAYS, BFL_EMPTY0, BFL_NOTPL, BFL_N };
typedef struct { uint32_t n, bytes; uint8_t sup, c0, ok, np; RsPtr p[RS_PTRS]; BiMask m; BiTest *t; BiSparse *sp; RsFrag f; BfInfo bf; RsRange r[]; } RsList;
// (program, stage, answers) -> shader, 4-way set-associative, most recently used first. A miss costs a SHA-256 of the
// whole shader code (gfx_shader.c req_init), slow on CPUs without SHA instructions: a field frame looks up ~3000 and
// the 2048-slot direct-mapped table this replaced missed 3% of them on conflicts.
#define SHADER_SETS 2048
#define SHADER_WAYS 4
// wt: WT's give-up count (wt_gone) + 1 when the entry was last learned into WT, 0 never (shader_for).
typedef struct { uint64_t serial, h; int stage; int used; GfxShaderAnswers a; const GfxShader *s; uint32_t wt; } ShaderEnt;   // h: hash of a

// Which shader of a program serves each NVN stage, and its code length, per program serial (new at every
// nvnProgramSetShaders): 4-way set-associative (adapted from mkw-recomp @ eb7fa30f, MIT) so a busy frame's programs do
// not evict each other and re-read cold guest control blocks.
#define STAGEM_SETS 256
#define STAGEM_WAYS 4
typedef struct { uint64_t serial; int8_t idx[6]; uint32_t len[6]; } StageMemo;

// Texture and image types of a stage's first 32 slots, each kept with the handle and the generation and slot token it
// was looked up under: a slot is looked up again, a hash probe, only when the handle changed or its slot may resolve
// otherwise (slot_still).
typedef struct { uint64_t tex[32], img[32], ttok[32], itok[32]; uint32_t tgen[32], igen[32]; uint8_t tt[32], it[32]; } AcSlots;

// The slots of (program, stage) whose types its translation reads (gfx_shader_slot_mask), learned from its first
// shader; ~0u while unknown. The types of other slots select the same shader, so answers_for leaves them zero instead
// of looking up all 64 handles. Direct-mapped by serial and stage; a collision only relearns.
#define SLOTM_N 4096
typedef struct { uint64_t serial; int st; uint32_t m; } SlotMask;

// The inline uniform updates of the submission being replayed (upd_note).
#define UPD_N 4096
typedef struct {
    uint64_t fence;                      // the submission the entries belong to
    uint32_t n;                          // updates noted in it
    VkExecUpd u[UPD_N];
} UpdRing;

// The image and the levels [l0, l1) and layers [a0, a1) a texture's view covers.
typedef struct { VkImage image; uint32_t l0, l1, a0, a1; } SubRange;

// The subresource a texture handle samples (feedback_scan).
#define FM_N 8192
typedef struct { uint64_t h, tok; uint32_t gen; SubRange r; } FbMemo;

// Sampled-texture descriptors per (handle, resource type, separate) (tex_info_lookup). One cache line: td_prefetch
// requests it ahead of bind_resources' loop. The layout is not kept: a hit sets it from image (in_fbl).
// TOTK_TEXCHK_PUSH (tex_info_lookup's td_check): wg is the entry's write generation after its last full storage check
// (vk_texture_push_base); push packs VK_TEXCHK_* (bits 0-1), the number of 2 MiB regions of its storage minus one
// (2-3), the low 7 bits of the submission of its last full check (4-10) and the first region (11-28, address >> 21).
#define TD_N 8192
typedef struct {
    uint64_t h, tok;
    uint32_t gen, epoch, sgen;
    uint16_t type;
    uint8_t separate, valid;
    VkImage image;
    VkSampler sampler;
    VkImageView view;
    uint32_t wg, push;
} TexMemo;
_Static_assert(sizeof(TexMemo) == 64, "TexMemo is one cache line");

// The previous draw's shaders and what they were looked up from (prepare_draw).
typedef struct {
    const prog_t *prog;
    uint64_t serial;
    uint32_t gen, tex_serial;
    uint64_t pipe_gen;                   // VkExec.pipe_gen when pipe was copied
    uint64_t tex[2][32], img[2][32];
    VkPipeState pipe;
    // TOTK_SHADER_KEY, filled while it is on (sk): the read masks of both stages taken before the lookup, the vertex
    // attribute types answers_for derived from pipe, the attribute words those types were last confirmed for and the
    // texture serial at which the masked handles were last compared. Kept apart from pipe and tex_serial, so the whole
    // state compare keeps its own key.
    uint32_t mask[2], sk_tex_serial, sk_vattr[16];
    uint8_t attr_type[16], sk;
    uint8_t part;                        // TOTK_DRAWTRIM: only what memo_match_sk reads was copied (pipe.color_fmt, the
                                         // read slots' handles); never compared whole
} MemoKey;
typedef struct { int valid, has_fs; MemoKey k; const GfxShader *vs, *fs; } ShaderMemo;

// The pipelines found before, by state: vk_pipeline_graphics_async takes the pipeline cache's lock, which the contexts
// of a chunked replay would take on every draw whose state differs from the draw before. 2,048 entries in groups of
// four ways, replaced in turn, so states whose hashes land in the same group do not evict each other as they would in
// a direct-mapped table (about 0.73 MiB per replay context). The hash only picks the candidate: pc_match compares the
// whole state before an entry is used, so the hash need not agree across CPUs.
// vi: the vertex input vk_pipeline_set_dynamic_delta built for s (TOTK_PIPE_VI), NULL until then; freed when the entry
// takes another state. tests/pipe_cache_check.py forces tag collisions and checks the replacement order.
static inline unsigned pc_hash(const VkPipeState *s) {
#if defined(__SSE4_2__) && defined(__x86_64__)
    // Three independent CRC32C streams, so the CPU overlaps their latencies.
    const uint8_t *p = (const uint8_t *)s;
    uint64_t a = 0, b = 0, c = 0;
    size_t i = 0;
    for (; i + 24 <= sizeof *s; i += 24) {
        uint64_t x[3];
        memcpy(x, p + i, sizeof x);
        a = _mm_crc32_u64(a, x[0]);
        b = _mm_crc32_u64(b, x[1]);
        c = _mm_crc32_u64(c, x[2]);
    }
    for (; i < sizeof *s; i += 8) {
        uint64_t v = 0;
        memcpy(&v, p + i, sizeof *s - i < 8 ? sizeof *s - i : 8);
        a = _mm_crc32_u64(a, v);
    }
    return (uint32_t)(a + (b ^ (b >> 12)) + (c ^ (c >> 20)));
#else
    return (unsigned)nvn_hm_hash(s, sizeof *s);
#endif
}

#define PC_N 2048
#define PC_WAYS 4
_Static_assert(PC_WAYS > 0 && !(PC_WAYS & (PC_WAYS - 1)) && PC_N > PC_WAYS && !(PC_N & (PC_N - 1)),
               "the pipeline cache index and replacement counter wrap by masking");
typedef struct {
    uint32_t key[PC_WAYS];
    unsigned next;
} PipeGroup;

// The slot for a hash: the way whose tag matches, else the group's next way in turn. Two states with the same full tag
// share one way; the group's other ways keep their states.
static inline unsigned pc_slot(PipeGroup *groups, uint32_t key) {
    unsigned base = key & (PC_N / PC_WAYS - 1);
    PipeGroup *g = groups + base;
    key |= 1u;   // bit zero is already in the group index; a zero tag marks an empty way
    for (unsigned w = 0; w < PC_WAYS; w++)
        if (g->key[w] == key) return base * PC_WAYS + w;
    unsigned w = g->next++ & (PC_WAYS - 1);
    g->key[w] = key;
    return base * PC_WAYS + w;
}

typedef struct { const VkPipeInfo *info; VkPipeState s; VkVtxIn *vi; } PipeCache;

static inline int pc_match(const PipeCache *pc, const VkPipeState *s) {
    return pc->info && MX_EQ(&pc->s, s, sizeof *s);
}

// TOTK_PIPE_WAYS: 1 (the default) looks states up in the groups of four (pc_slot, pc_hash); 0 in the first 1,024
// entries, direct-mapped by nvn_hm_hash, as before; ab switches with the A/B blocks (entries a side wrote stay valid on
// the other: pc_match compares the whole state). Read once. Under TOTK_TRACE=perf the sequential replay counts the
// lookups and the ones that missed and went to vk_pipeline_graphics_async (drawcut_perf_lines).
static struct { int mode; uint64_t looks, misses; } PCW = {-1, 0, 0};

static int pipe_ways_mode(void) {
    if (PCW.mode < 0) {
        PCW.mode = rt_knob("PIPE_WAYS", "1");
        rt_log("vk_exec: replay pipeline lookup: %s (TOTK_PIPE_WAYS)",
               PCW.mode == 2 ? "four ways in the B blocks of ab, direct-mapped in the A blocks"
               : PCW.mode ? "2,048 entries in groups of four ways" : "1,024 direct-mapped entries");
    }
    return PCW.mode;
}
// A program's last shader pairs, kept per program serial (prepare_draw, TOTK_PROG_OBJ), each with the inputs that
// chose it: the vertex answers' attribute types, the fragment answers' output types and the texture and image types
// of each stage's read slots (slot_mask_of). Equal inputs are equal answers, so the pair is what the two shader lookups
// would return, found without building and hashing the answers or probing the shader table. With the pair, the facts
// later steps read from the shaders: the fragment shader's texture resources (feedback_scan) and whether either stage
// may write storage (barrier_merge). Set-associative by serial, the least recently used way replaced: bounded.
#define PO_SETS 256
#define PO_WAYS 4
#define PO_VARS 2
typedef struct {
    uint8_t atype[16];                   // GfxShaderAnswers.attr_type of the vertex stage (pipe_answers fills 16)
    uint8_t ftype[8];                    // GfxShaderAnswers.frag_out_type of the fragment stage
    uint8_t tt[2][32], it[2][32];        // texture and image types of the read slots, vertex and fragment (others 0)
} PoKey;
typedef struct {
    const GfxShader *vs, *fs;            // vs NULL: an empty way; fs NULL: the program has no fragment stage
    PoKey k;                             // the inputs the pair was looked up with
    const GfxShaderRes *ftex;            // the fragment shader's texture resources (feedback_scan)
    int nftex;
    uint8_t writes;                      // shader_may_write_storage of either stage
} PoVar;
typedef struct {
    uint64_t serial;                     // 0: an empty way
    const prog_t *prog;
    uint64_t use;                        // VkExecDraw.po_tick at the last use
    uint8_t has[2];                      // the program has a vertex, a fragment stage (prog_stage)
    uint32_t mask[2];                    // slot_mask_of of each stage when the variants were made
    PoVar v[PO_VARS];                    // most recently used first
} ProgObj;
// TOTK_PROG_OBJ's mode (0 off, 1 on, 2 ab, 3 check; -1 not read) and check mode's counts (po_census).
static struct { int mode; uint64_t frame, frames, asked, hits, made, checked, differ, facts; } POS = {-1};

// The previous draw's pipeline and the state it was found for (prepare_draw). gen: VkExec.pipe_gen when s was built
// from VkExec.pipe; kgen: pipe_gen - pipe_dyn then (TOTK_PIPE_KEYGEN). pc: the PC entry whose state equals s in the
// vertex shader, attribute and stream fields (it was set from s or s from it; NULL: none), whose vi the draw uses.
typedef struct { int valid; VkPipeState s; const VkPipeInfo *info; uint64_t gen, kgen; PipeCache *pc; } PipeMemo;

// TOTK_BIND_INC (section before prepare_draw): the last prepared graphics draw of the command buffer, as far as the
// next draw's decisions compare it (valid with CbState.bi_valid), and the census of those decisions.
#define BI_MV 10
typedef struct {
    const VkPipeInfo *info;
    const prog_t *prog;
    uint64_t serial, pipe_gen;
    uint64_t gt[4], gb[4];               // bi_gt, bi_gb before its build
    uint32_t binst, slots_gen, pass_serial, tex_serial;
    const GfxShader *vs, *fs;
    uint8_t sx[4];                       // the state fields a draw sets: prim, restart, feedback, depth_minus_w
    uint8_t sm_ok;                       // the shader memo (SM) holds this draw's shaders and lookup inputs
    uint8_t fb_ok;                       // VkExec's feedback scan memo (fb_fs ...) holds this draw's scan
    uint32_t vmask, vused;               // vused: the streams its bind_vertex_buffers resolved
    uint64_t vgen;
    uint64_t ep;                         // TOTK_BIND_FAST: vk_bind_epoch read before gt and gb (0: not read)
} BiLast;
typedef struct {
    uint64_t frame;                      // gfx_counters.frames at the last draw counted
    uint32_t frames;                     // frames since the last line
    uint64_t draws, cls[4], b_gen, desc, rec[4], always, mv[BI_MV], slots[5];
    uint64_t sh_keep, sh_memo, fb_n, fb_keep, fb_memo, vb_skip, pg_hit;
    uint64_t mism, mism_total, checked;
    uint64_t ckart;                      // check: kept bindings not compared, an earlier check-only build moved their generations
    // check: kept texture descriptors that differ from the full path while the slot generation moved after the draw
    // read it (bgt), mostly a game thread registering the slot under the draw, which off mode races the same way.
    // Not in mism (bi_slot_moved).
    uint64_t slot_mv, slot_mv_total;
    // TOTK_BIND_DIRTY=check: prepared graphics draws (all), those bind_inc keeps from (inc), those the dirty map was
    // compared on (draws) and their bindings, bindings bi_again builds that the map left out (mism, also counted in
    // BiCensus.mism), draws on would give a second pass (a generation moved during the draw). Kept across the
    // 300-frame lines, like mism_total.
    uint64_t dchk[6];
    uint32_t mism_frame, frame_lines;
} BiCensus;
enum { BIM_PIPE, BIM_DYN, BIM_SHADER, BIM_FB, BIM_VB, BIM_DESC, BIM_N };   // check mode's kinds of difference
enum { DK_ALL, DK_INC, DK_DRAWS, DK_BIND, DK_MISM, DK_PASS2 };            // BiCensus.dchk
static int bind_inc_mode(void);
static int bind_inc_base(void);
static int bim_base = -1, bim_cur;   // bind_inc_base, bind_inc_mode
static int bid_sparse;               // TOTK_BIND_DIRTY: sparse binding visits, sets allocated one at a time
static int bid_ab_inc;               // TOTK_BIND_DIRTY=ab with TOTK_BIND_INC=1: bind_inc on in both blocks, sparse in B
static void bi_mismatch(struct VkExec *ex, int kind, const char *fmt, ...);
static void bi_slot_moved(struct VkExec *ex, const char *fmt, uint32_t since, ...);

// TOTK_BIND_INC: what building one descriptor counted (count_use; n 0: nothing, more than 1: never kept) and whether it
// copied guest bytes into transient memory (vol: a rebuild may differ, so it is never kept).
typedef struct { uint8_t vol, n; int16_t cls; int32_t use; uint64_t bytes; } BiMeta;
// The packed descriptors of the last graphics build (bind_resources writes them here while TOTK_BIND_INC is set), the
// pipeline they are for (valid with CbState.bi_valid) and, per descriptor, BiMeta.
typedef struct {
    const VkPipeInfo *info;
    BiMeta *cur;                         // count_use and the transient copies record here while a descriptor is built
    VkDescSlot d[MAX_DESC];
    BiMeta meta[MAX_DESC];
    VkDescSlot old[MAX_DESC];            // check mode: the descriptors before the build
    BiMeta mold[MAX_DESC];
    uint8_t vol[MAX_BINDINGS];           // per binding: a descriptor of its last build has BiMeta.vol
    uint64_t volm[2];                    // the same as a mask (TOTK_BIND_DIRTY)
} BiDesc;

// TOTK_BIND_WHY=1 with TOTK_BIND_INC on (bind_why_on): per descriptor bind_resources handles, kept or the first reason
// it was built, by kind of binding; summed per draw into VkExecDraw.BW and logged every 300 frames (bw_log).
// Whole draw not incremental: BW_GFX not a prepared graphics draw (a dispatch, gfx or bgt false); bi_plan's reasons
// BW_NOLAST (no last draw in this command buffer), BW_CHUNK, BW_PIPE (another pipeline than the last draw's), BW_BIINFO
// (BI holds another pipeline's build), BW_NOGFX (a binding of another stage); BW_NEEDW (a set
// without a template). Per binding, bi_again's terms in order: BW_VOL (a transient copy), the flags fl (BW_ALWAYS,
// BW_C1 program, BW_C0 base instance, BW_BUF G_buf moved, BW_TEX G_tex moved), BW_C0SSBO (c0 and a storage slot
// changed), BW_SLOT (a slot it reads changed); BW_MIDMV (a build earlier in the draw moved its generations); BW_OTHER.
enum { BW_KEPT, BW_GFX, BW_NOLAST, BW_CHUNK, BW_PIPE, BW_BIINFO, BW_NOGFX, BW_NEEDW, BW_VOL, BW_ALWAYS, BW_C1,
       BW_C0, BW_BUF, BW_TEX, BW_C0SSBO, BW_SLOT, BW_MIDMV, BW_OTHER, BW_N };
enum { BWK_UBO, BWK_TEX, BWK_SSBO, BWK_SUP, BWK_VIEW, BWK_N };   // uniform, texture or image, storage, support, texel view
// Whole-set reuse with dynamic uniform buffers (bw_sets): per set index, the sets a draw binds (n), those equal to the
// last set of the same program and set index byte for byte (exact), with every uniform buffer's offset left out
// (nooff), and with offset and range left out (norange); a table per (program, set) of hashes of the last set. The
// range ubo_info gives per (program, stage, slot) against the last draw's: same, other, first seen. ps: the pushes,
// push skips, allocated sets written and reused (BindStats) at the last line.
#define BW_SC 512
#define BW_RG 4096
typedef struct {
    uint64_t frame;                      // gfx_counters.frames at the last draw counted
    uint32_t frames;
    uint64_t draws, c[BWK_N][BW_N];
    uint64_t sets[2][4], rng[3], ps[4];
    struct { uint64_t key, h[3]; } sc[2][BW_SC];
    struct { uint64_t key, range; } rg[BW_RG];
} BiWhy;

// TOTK_BIND_INC on: graphics descriptor sets allocated in batches (alloc_set_batched). Adapted from Savage Wind Recomp
// runtime/nvn/vulkan/exec.c vk_alloc_set (https://github.com/Revivedx/SavageWindRecomp @
// 740b18025fe11ba03c117dbb56668db304b5043e, MIT, Copyright (c) 2026 Revivedx and the Savage Wind Recomp contributors,
// Copyright (c) 2026 Peiikai).
#define ASET_CACHE 16
#define ASET_BATCH 16
typedef struct {
    VkDescriptorSetLayout layout;
    uint64_t fence;
    int n, next;
    VkDescriptorPool pool;               // the pool set[] came from (TOTK_DESCWRITE=check)
    VkDescriptorSet set[ASET_BATCH];
} ASetCache;

// TOTK_USNAP_BINDS, per stage and uniform slot (ubo_info): the snapshot region the slot's last bind got from the
// submission's list (raddr, rserial: the bound address and vk_usnap_binds' serial it holds for), and the binding ub_bind
// last answered "no overlay" for (addr, size) under the overlay list's generation and submission (ovgen, ovfence).
typedef struct { uint64_t raddr, rserial, addr, size, ovgen, ovfence; int32_t reg; } UbSlot;

// TOTK_SLOT_DESC (sld_*), per recording context: per stage (0 vertex, 1 fragment) and guest slot, the descriptor the
// slot's last graphics build gave and that build's census (BiMeta), valid while the slot was not rebound since (uv, tv:
// the bind marks clear them at each prepared draw, sld_begin) and the generation group the build read kept its version
// (v against gtv for textures, gbv for uniform buffers: bumped when G_tex or G_buf differs from the last draw's). An
// entry also keeps what it was built for: the bound range (uniform), the handle, resource type and separate flag
// (texture). Uniform slots 3..20 and sampled texture slots 0..127; 12.5 KiB, nothing grows.
typedef struct { VkDescSlot d; BiMeta m; uint64_t addr, size; uint32_t v; } SldUbo;
typedef struct { VkDescSlot d; uint64_t h; uint32_t v; uint16_t type; uint8_t sep; } SldTex;
typedef struct {
    uint64_t fence;                      // the submission the entries belong to
    uint64_t gt[4], gb[4];               // G_tex and G_buf at the last draw
    uint32_t gtv, gbv;                   // their versions
    uint32_t uv[2];                      // valid uniform entries, bit slot - 3
    uint64_t tv[2][2];                   // valid texture entries
    SldUbo u[2][18];
    SldTex t[2][128];
} SlotDesc;

#define FK_MAX 32   // TOTK_FB_KEY: texture handles a feedback scan keeps; a shader that samples more scans in full

// The memos and command buffer state of one recording context (VkExec.draw). Nothing in it is shared: the context's
// thread reads and writes it without a lock.
typedef struct VkExecDraw {
    CbRes *cur;                          // resources of the submission being recorded
    uint64_t cur_fence;
    CbState B;
    DescSigs DS;
    BindStats BS;
    RsState RS;
    BiLast BL;
    BiCensus BC;
    BiWhy BW;
    BiDesc BI;
    ASetCache aset[ASET_CACHE];
    nvn_hmap rs_lists;                   // VkPipeInfo pointer -> RsList, until shutdown
    const VkPipeInfo *rs_last;           // the last lookup
    const RsList *rs_last_l;
    uint32_t c0_dim[3], c0_binst;        // the dispatch size and base instance of the draw or dispatch being bound
    uint64_t bind_gen;                   // bumped by every bind op that changes ex->prog, ubo, ssbo, tex or img
    uint64_t fs_gen;                     // the same, for the fragment stage's ubo, ssbo, tex and img only (frag_sig)
    uint64_t fs_n[4];                    // TOTK_FRAGSKIP counters not yet added to FSC (draws, whole, kept, built)
    int twin_dispatch;                   // op_dispatch*: the resources being bound are a dispatch's
    uint64_t wait_frame, wait_left_ns;   // prepare_draw: full-screen pipeline waits left in this frame
    uint64_t usnap_hits;                 // ubo_info's bindings from the uniform snapshot, until vk_exec_draw_flush
    uint64_t dd_calls, dd_cmds, dd_empty;   // prepare_draw's dynamic state calls for DD, until vk_exec_draw_flush
    ShaderEnt shader_tab[SHADER_SETS][SHADER_WAYS];
    StageMemo stagem[STAGEM_SETS][STAGEM_WAYS];
    AcSlots AC[6];
    SlotMask slotm[SLOTM_N];
    FbMemo FM[FM_N];
    TexMemo TD[TD_N];
    ShaderMemo SM;
    ProgObj PO[PO_SETS][PO_WAYS];        // TOTK_PROG_OBJ
    uint64_t po_tick;
    const PoVar *pv;                     // the last variant chosen or made; valid for the shaders it names
    PipeMemo PM;
    PipeGroup groups[PC_N / PC_WAYS];
    PipeCache PC[PC_N];
    UpdRing UPD;
    VkWriteDescriptorSet w[MAX_BINDINGS];   // bind_resources' scratch
    VkDescSlot d[MAX_DESC];
    VkBufferView bv[MAX_DESC];
    RsRange rs_tmp[MAX_DESC], rs_ftmp[MAX_DESC];   // rs_list's
    struct { uint64_t addr; float key[8], out[8]; int valid; } PCSS;   // pcss_cascades' last camera block and answer
    // TOTK_FB_KEY: the last full feedback scan's handles in the shader's resource order, the attachments each one
    // samples, and the shader, pass and slot generation the scan ran under (feedback_scan)
    struct { const GfxShader *fs; uint32_t gen, pass, n; int ok; uint64_t h[FK_MAX]; uint32_t r[FK_MAX]; } FK;
    // TOTK_USNAP_BINDS (ub_cursor): the submission's bind list and the position of the next OP_BIND_UBO in it (ok 0:
    // none, or out of step), and per stage and uniform slot what ubo_info may take without a lookup (UbSlot).
    struct { uint64_t fence, serial; const uint64_t *addr; const int32_t *reg; uint32_t n, i; int mode, ok; } UC;
    UbSlot US[6][18];
    // TOTK_BIND_FAST, per prepared draw: its side (0 off, 1 on, 3 check) and vk_bind_epoch read before its generations
    int bf_side;
    uint64_t bf_e0;
    int sld_side;                        // TOTK_SLOT_DESC: the side of the draw being prepared (0 off, 1 on, 3 check)
    SlotDesc SD;
    uint32_t fb_wr, fb_self;             // feedback_written: colour targets written by this draw, and those also sampled
    uint8_t fb_pos;                      // vertex input 0 is a float position of at least 3 components
} VkExecDraw;

static VkExecDraw *draw_new(VkExec *ex) {
    VkExecDraw *D = calloc(1, sizeof *D);
    if (!D) rt_fatal("vk: out of memory (replay context)");
    D->bind_gen = 1, D->fs_gen = 1;
    D->UC.fence = UINT64_MAX;   // no submission's
    return ex->draw = D;
}

static void cb_done(void *arg) {   // completion thread
    CbRes *r = arg;
    VkCtx *c = vk_ctx();
    for (int i = 0; i < r->nwritten; i++) vk_gpu_written(r->written[i].addr, r->written[i].size);
    int chk = __atomic_load_n(&desc_chk, __ATOMIC_RELAXED);
    for (int i = 0; i < r->npools; i++) {
        if (chk) pool_unlive(r->pools[i]);   // before the reset: a recorder write still running sees it
        // TOTK_REC_CHECK: a packet of the part being recorded that still names the pool (a set write's check words)
        rec_check_handle(REC_POOL, (uint64_t)(uintptr_t)r->pools[i], 1, r->fence, vk_sync_fence_done());
        vkResetDescriptorPool(c->device, r->pools[i], 0);
        uint64_t other = 0, of = 0;
        plat_mutex_lock(&spare_lock);
        int kept = nspare_pool < SPARE_POOLS;
        if (kept) spare_pool[nspare_pool++] = r->pools[i];
        int bad = pool_release(r->pools[i], r, !kept, &other, &of);
        plat_mutex_unlock(&spare_lock);
        pj_add(kept ? PJ_RESET : PJ_DESTROY, r->pools[i], r->serial, r->fence);
        if (bad) pool_conflict("reset by", (uint64_t)(uintptr_t)r->pools[i], r, other, of);
        if (!kept) vkDestroyDescriptorPool(c->device, r->pools[i], NULL);
    }
    for (int i = 0; i < r->nchunks; i++) {
        plat_mutex_lock(&spare_lock);
        int kept = r->chunks[i].size == CHUNK_BYTES && nspare_chunk < SPARE_CHUNKS;
        if (kept) spare_chunk[nspare_chunk++] = r->chunks[i];
        plat_mutex_unlock(&spare_lock);
        if (!kept) vmaDestroyBuffer(c->vma, r->chunks[i].buf, r->chunks[i].alloc);
    }
    free(r->written), free(r->pools), free(r->chunks), free(r);
}

// The context's counters into the shared summaries, once per recorded submission or chunk.
void vk_exec_draw_flush(VkExec *ex) {
    if (!ex->draw) return;
    VkExecDraw *D = ex->draw;
    vk_usnap_hits_add(D->usnap_hits);
    D->usnap_hits = 0;
    if (D->dd_calls) {
        __atomic_fetch_add(&DD.calls, D->dd_calls, __ATOMIC_RELAXED), __atomic_fetch_add(&DD.cmds, D->dd_cmds, __ATOMIC_RELAXED);
        __atomic_fetch_add(&DD.empty, D->dd_empty, __ATOMIC_RELAXED);
        D->dd_calls = D->dd_cmds = D->dd_empty = 0;
    }
}

// Also after the bound state was replaced (a chunk's start): bind_sig compares the bound slots again.
void vk_exec_draw_new_cb(VkExec *ex) {
    vk_exec_dirty_all(ex);
    if (!ex->draw) return;
    memset(&ex->draw->B, 0, sizeof ex->draw->B);
    ex->draw->bind_gen++, ex->draw->fs_gen++;
    ex->draw->FK.ok = 0;   // TOTK_FB_KEY: a new command buffer scans in full once
}

void vk_exec_draw_shaders(const VkExec *ex, const GfxShader **vs, const GfxShader **fs) {
    int valid = ex->draw && ex->draw->B.st_valid;
    *vs = valid ? ex->draw->B.st.vs : NULL;
    *fs = valid ? ex->draw->B.st.fs : NULL;
}

// Marks a dispatch about to be recorded (vk.h vk_pass_mark_begin); the caller ends it after the dispatch.
static VkPassMark *dispatch_mark(VkExec *ex, const GfxShader *cs, uint32_t x, uint32_t y, uint32_t z) {
    VkPassMark *m = vk_pass_mark_begin(ex->cb, VK_MARK_DISPATCH, ex->fence);
    if (!m) return NULL;
    m->step = ex->mark_dispatches++;
    m->w = x, m->h = y, m->d = z, m->draws = 0, m->ncolor = 0;
    m->first[0] = cs, m->first[1] = m->last[0] = m->last[1] = NULL;
    return m;
}

static CbRes *cb_res(VkExec *ex) {
    VkExecDraw *D = ex->draw;
    if (D->cur && D->cur_fence == ex->fence) return D->cur;
    D->cur = calloc(1, sizeof *D->cur);
    if (!D->cur) rt_fatal("vk: out of memory");
    D->cur->fence = ex->fence;
    D->cur->serial = __atomic_add_fetch(&cbres_serial, 1, __ATOMIC_RELAXED);
    pj_add(PJ_CBRES, VK_NULL_HANDLE, D->cur->serial, ex->fence);
    D->cur_fence = ex->fence;
    memset(&D->B, 0, sizeof D->B);
    vk_completion_add(ex->fence, cb_done, D->cur);
    return D->cur;
}

typedef struct { const VkBufferCreateInfo *bi; const VmaAllocationCreateInfo *ai; Chunk *c; VmaAllocationInfo info;
                 VkResult r; } ChunkTry;
static int chunk_try(void *arg) {
    ChunkTry *t = arg;
    vk_mem_collect();   // the fence thread's collect waits while the caller holds cmd_lock
    t->r = rt_oom_forced(RT_OOM_CHUNK) ? VK_ERROR_OUT_OF_DEVICE_MEMORY
                                       : vmaCreateBuffer(vk_ctx()->vma, t->bi, t->ai, &t->c->buf, &t->c->alloc, &t->info);
    return t->r == VK_SUCCESS;
}

static uint8_t *scratch(VkExec *ex, uint64_t size, VkBuffer *buf, VkDeviceSize *off) {
    CbRes *r = cb_res(ex);
    size = (size + 255) & ~255ull;
    Chunk *c = r->nchunks ? &r->chunks[r->nchunks - 1] : NULL;
    if (!c || c->used + size > c->size) {
        if (r->nchunks == r->cchunks) r->chunks = grow(r->chunks, &r->cchunks, sizeof *r->chunks);
        c = &r->chunks[r->nchunks];
        uint64_t n = size > CHUNK_BYTES ? size : CHUNK_BYTES;
        int reused = 0;
        if (n == CHUNK_BYTES) {
            plat_mutex_lock(&spare_lock);
            if (nspare_chunk) *c = spare_chunk[--nspare_chunk], reused = 1;
            plat_mutex_unlock(&spare_lock);
        }
        if (reused) {
            c->used = 0;
            r->nchunks++;
            *buf = c->buf;
            *off = 0;
            c->used = size;
            return c->map;
        }
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n,
                                 .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                          VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                          VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        // HOST_COHERENT: the CPU fills these chunks and never flushes them. Intel's integrated GPUs (ANV, Meteor Lake)
        // offer host-cached memory only without coherence, which VMA picks for random host access: the GPU then read
        // what an earlier submission left in the chunk (an UpdateUniformBuffer payload of another draw: a lighting
        // shader's step count of 0x3f800000 instead of 128, and a loop of a billion steps).
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                      .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
                                      .requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
        // Out of memory: the recording waits for memory (rt_oom_wait) with what it holds (the texture lock at most,
        // which vk_oom_release takes before cmd_lock); new chunks are made only when the spare ones ran out.
        ChunkTry ct = {.bi = &bi, .ai = &ai, .c = c};
        ct.r = rt_oom_forced(RT_OOM_CHUNK) ? VK_ERROR_OUT_OF_DEVICE_MEMORY
                                           : vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &c->buf, &c->alloc, &ct.info);
        if (ct.r == VK_ERROR_OUT_OF_HOST_MEMORY || ct.r == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
            vk_oom_release();
            rt_oom_wait("vk: transient buffer", n, chunk_try, &ct);
        }
        if (ct.r != VK_SUCCESS) rt_fatal("vk: transient buffer of %llu bytes failed (%d)", (unsigned long long)n, (int)ct.r);
        c->map = ct.info.pMappedData, c->size = n, c->used = 0;
        r->nchunks++;
    }
    *buf = c->buf;
    *off = c->used;
    uint8_t *p = c->map + c->used;
    c->used += size;
    return p;
}

static int ub_bind(VkExec *ex, uint64_t addr, uint64_t n, uint64_t align, VkDescriptorBufferInfo *out);
static void ub_written(VkExec *ex, uint64_t addr, uint64_t n);

static void note_written(VkExec *ex, uint64_t addr, uint64_t size) {
    CbRes *r = cb_res(ex);
    // A second writer in a later part must reach vk_mem_gpu_pending too: otherwise the first part's
    // signal could let the game read the shadow while that later part still writes it.
    if (r->write_part != ex->part_start) {
        r->write_part = ex->part_start;
        if (vk_mem_shadow_on() && vk_mem_parts_on()) r->first_write = r->nwritten;
    }
    for (int i = r->first_write; i < r->nwritten; i++)
        if (r->written[i].addr == addr && r->written[i].size == size) return;
    if (r->nwritten == r->cwritten) r->written = grow(r->written, &r->cwritten, sizeof *r->written);
    r->written[r->nwritten++] = (Range){addr, size};
    if (vk_mem_gpu_pending(addr, size)) ex->rb_pending = 1, ex->rb_at = ex->split_draws;
}

// ---- stand-ins for what a binding names but the game did not bind (zeros, a 1x1 image, the default sampler)

enum { DV_1D, DV_1D_ARRAY, DV_2D, DV_2D_ARRAY, DV_3D, DV_CUBE, DV_CUBE_ARRAY, DV_2D_MS, DV_2D_MS_ARRAY, DV_COUNT };

static struct {
    int ready;
    VkBuffer zbuf;
    VmaAllocation zalloc;
    VkBufferView zview;
    VkSampler samp, samp_shadow;
    struct { VkImage image; VmaAllocation alloc; VkImageView view, sview; } img[DV_COUNT];
} Z;

static const struct { VkImageType t; VkImageViewType vt; uint32_t layers; VkSampleCountFlagBits s; VkImageCreateFlags f; } dinfo[DV_COUNT] = {
    {VK_IMAGE_TYPE_1D, VK_IMAGE_VIEW_TYPE_1D, 1, VK_SAMPLE_COUNT_1_BIT, 0},
    {VK_IMAGE_TYPE_1D, VK_IMAGE_VIEW_TYPE_1D_ARRAY, 1, VK_SAMPLE_COUNT_1_BIT, 0},
    {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 1, VK_SAMPLE_COUNT_1_BIT, 0},
    {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 1, VK_SAMPLE_COUNT_1_BIT, 0},
    {VK_IMAGE_TYPE_3D, VK_IMAGE_VIEW_TYPE_3D, 1, VK_SAMPLE_COUNT_1_BIT, 0},
    {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_CUBE, 6, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT},
    {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, 6, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT},
    {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 1, VK_SAMPLE_COUNT_4_BIT, 0},
    {VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 1, VK_SAMPLE_COUNT_4_BIT, 0}};

// A 1x1 stand-in image of view type dinfo[i] in `fmt`, moved to GENERAL by the upload batch (which reaches the queue before
// the submission that uses it). *sview is the view a storage descriptor takes (a cube becomes a 2D array).
static void make_dummy(int i, VkFormat fmt, VkImage *image, VmaAllocation *alloc, VkImageView *view, VkImageView *sview) {
    VkCtx *c = vk_ctx();
    int ms = dinfo[i].s != VK_SAMPLE_COUNT_1_BIT;
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = dinfo[i].f, .imageType = dinfo[i].t,
                            .format = fmt, .extent = {1, 1, 1}, .mipLevels = 1, .arrayLayers = dinfo[i].layers,
                            .samples = dinfo[i].s, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | (ms ? 0 : VK_IMAGE_USAGE_STORAGE_BIT),
                            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VmaAllocationCreateInfo ia = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ia, image, alloc, NULL) != VK_SUCCESS) rt_fatal("vk: stand-in image %d failed", i);
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *image,
                                .viewType = dinfo[i].vt, .format = fmt,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, dinfo[i].layers}};
    if (vkCreateImageView(c->device, &vi, NULL, view) != VK_SUCCESS) rt_fatal("vk: stand-in view failed");
    *sview = *view;
    if (!ms && (dinfo[i].vt == VK_IMAGE_VIEW_TYPE_CUBE || dinfo[i].vt == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY)) {
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        if (vkCreateImageView(c->device, &vi, NULL, sview) != VK_SUCCESS) rt_fatal("vk: stand-in view failed");
    }
    VkImageMemoryBarrier2 bar = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                 .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                 .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                                 .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                 .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                 .image = *image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, dinfo[i].layers}};
    VkCommandBuffer cb = vk_upload_begin();
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &bar};
    vkCmdPipelineBarrier2(cb, &di);
    vk_upload_end();
}

// Storage image stand-ins in the format a shader declares (GfxShaderRes.format: Ryujinx TextureFormat order); Vulkan wants
// the view format to match the declaration. Created on first use.
static const VkFormat tex_format[40] = {
    VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8_UNORM, VK_FORMAT_R8_SNORM, VK_FORMAT_R8_UINT, VK_FORMAT_R8_SINT,
    VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16_UNORM, VK_FORMAT_R16_SNORM, VK_FORMAT_R16_UINT, VK_FORMAT_R16_SINT,
    VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32_UINT, VK_FORMAT_R32_SINT, VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8_SNORM,
    VK_FORMAT_R8G8_UINT, VK_FORMAT_R8G8_SINT, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16_SNORM,
    VK_FORMAT_R16G16_UINT, VK_FORMAT_R16G16_SINT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32_SINT,
    VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SNORM, VK_FORMAT_R8G8B8A8_UINT, VK_FORMAT_R8G8B8A8_SINT,
    VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_R16G16B16A16_SNORM, VK_FORMAT_R16G16B16A16_UINT,
    VK_FORMAT_R16G16B16A16_SINT, VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_UINT, VK_FORMAT_R32G32B32A32_SINT,
    VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_A2B10G10R10_UINT_PACK32, VK_FORMAT_B10G11R11_UFLOAT_PACK32};
static struct { int used, di; VkFormat fmt; VkImage image; VmaAllocation alloc; VkImageView view, sview; } SD[48];

static PlatMutex dummy_lock = PLAT_MUTEX_INIT;   // the contexts make stand-ins on first use

static VkImageView storage_dummy(int di, int code) {
    VkFormat fmt = code > 0 && code < 40 ? tex_format[code] : VK_FORMAT_R8G8B8A8_UNORM;
    if (fmt == VK_FORMAT_R8G8B8A8_UNORM || dinfo[di].s != VK_SAMPLE_COUNT_1_BIT) return Z.img[di].sview;
    VkImageView v = Z.img[di].sview;
    plat_mutex_lock(&dummy_lock);
    for (int i = 0; i < 48; i++) {
        if (!SD[i].used) {
            SD[i].used = 1, SD[i].di = di, SD[i].fmt = fmt;
            make_dummy(di, fmt, &SD[i].image, &SD[i].alloc, &SD[i].view, &SD[i].sview);
            v = SD[i].sview;
            break;
        }
        if (SD[i].di == di && SD[i].fmt == fmt) {
            v = SD[i].sview;
            break;
        }
    }
    plat_mutex_unlock(&dummy_lock);
    return v;
}

static void dummies_make(void);

static void dummies_init(void) {
    if (__atomic_load_n(&Z.ready, __ATOMIC_ACQUIRE)) return;
    plat_mutex_lock(&dummy_lock);
    if (!Z.ready) dummies_make();
    plat_mutex_unlock(&dummy_lock);
}

static void dummies_make(void) {
    VkCtx *c = vk_ctx();
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = ZERO_BYTES,
                             .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                      VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                      VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
                                  .requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};   // the memset below is not flushed
    VmaAllocationInfo info;
    if (vmaCreateBuffer(c->vma, &bi, &ai, &Z.zbuf, &Z.zalloc, &info) != VK_SUCCESS) rt_fatal("vk: zero buffer failed");
    memset(info.pMappedData, 0, ZERO_BYTES);
    VkBufferViewCreateInfo bv = {.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, .buffer = Z.zbuf,
                                 .format = VK_FORMAT_R32G32B32A32_SFLOAT, .range = ZERO_BYTES};
    if (vkCreateBufferView(c->device, &bv, NULL, &Z.zview) != VK_SUCCESS) rt_fatal("vk: zero buffer view failed");
    samp_par sp;
    memset(&sp, 0, sizeof sp);
    sp.lod_max = 1000.0f;
    Z.samp = vk_sampler_for(&sp);
    sp.cmp_mode = 1, sp.cmp_func = NVN_DEPTH_FUNC_ALWAYS;
    Z.samp_shadow = vk_sampler_for(&sp);

    for (int i = 0; i < DV_COUNT; i++)
        make_dummy(i, VK_FORMAT_R8G8B8A8_UNORM, &Z.img[i].image, &Z.img[i].alloc, &Z.img[i].view, &Z.img[i].sview);
    __atomic_store_n(&Z.ready, 1, __ATOMIC_RELEASE);
}

// TOTK_FEEDBACK_BOUNDS (fb_order), sequential replay only. mesh: measured vertex and index ranges, four per set;
// program: draw_program's answers by shader; sampler: fb_sampler's answers; batch: the draws sharing the last barrier.
typedef struct {
    VkBuffer buf;
    uint64_t addr;
    uint32_t size, mirror, epoch, stamp;
    uint32_t limit;   // positions covered by the box, or one past the highest index in an index stream
    uint8_t stride, ready;
    FbBox box;
} FbMesh;

static struct {
    FbMesh mesh[1024][4];
    struct { const GfxShader *s; const struct FbProgram *p; } program[2048];
    struct { uint32_t gen; VkSampler sampler; } sampler[16];
    FbBatch batch;
} FB;

// check: the occlusion queries of fb_probe. busy: from begin until the completion thread read and reset the slot.
#define FBP_N 8192
static struct {
    VkQueryPool pool;
    int state;                     // 0 not set up, 1 on, -1 unavailable
    uint32_t next;
    volatile uint8_t busy[FBP_N];
    volatile int64_t probed, outside, samples;
} FBP;

static void twins_release(VkCtx *c);

static void rs_forget(VkExec *ex) {   // the pipeline infos the lists are keyed by go with the device
    if (!ex->draw) return;
    nvn_hm_clear(&ex->draw->rs_lists, free);
    ex->draw->rs_last = NULL, ex->draw->rs_last_l = NULL;
    for (int i = 0; i < PC_N; i++) free(ex->draw->PC[i].vi);
    memset(ex->draw->groups, 0, sizeof ex->draw->groups);
    memset(ex->draw->PC, 0, sizeof ex->draw->PC), ex->draw->PM.valid = 0, ex->draw->PM.pc = NULL;
}

// Releases the stand-ins and the depth twins. The device must be idle; the game path leaves them to process exit like
// the pipelines.
void vk_exec_draw_shutdown(void) {
    vk_usnap_shutdown();   // the snapshot worker can run for a submission that drew nothing
    if (!Z.ready) return;
    VkCtx *c = vk_ctx();
    twins_release(c);
    for (int i = 0; i < DV_COUNT; i++) {
        if (Z.img[i].sview != Z.img[i].view) vkDestroyImageView(c->device, Z.img[i].sview, NULL);
        vkDestroyImageView(c->device, Z.img[i].view, NULL);
        vmaDestroyImage(c->vma, Z.img[i].image, Z.img[i].alloc);
    }
    for (int i = 0; i < 48 && SD[i].used; i++) {
        if (SD[i].sview != SD[i].view) vkDestroyImageView(c->device, SD[i].sview, NULL);
        vkDestroyImageView(c->device, SD[i].view, NULL);
        vmaDestroyImage(c->vma, SD[i].image, SD[i].alloc);
    }
    memset(SD, 0, sizeof SD);
    vk_exec_contexts(rs_forget);
    for (int i = 0; i < nspare_pool; i++) vkDestroyDescriptorPool(c->device, spare_pool[i], NULL);
    for (int i = 0; i < nspare_chunk; i++) vmaDestroyBuffer(c->vma, spare_chunk[i].buf, spare_chunk[i].alloc);
    nspare_pool = nspare_chunk = 0;
    rec_check_handle(REC_BUFFER_VIEW, (uint64_t)(uintptr_t)Z.zview, 1, 0, vk_sync_fence_done());
    vkDestroyBufferView(c->device, Z.zview, NULL);
    vmaDestroyBuffer(c->vma, Z.zbuf, Z.zalloc);
    memset(&Z, 0, sizeof Z);
    memset(&FB, 0, sizeof FB);
    if (FBP.state > 0) vkDestroyQueryPool(c->device, FBP.pool, NULL);
    memset(&FBP, 0, sizeof FBP);
    vk_fbs_release();
}

// ---- resource types

static VkImageViewType res_view_type(uint16_t t) {
    int arr = t & 0x100;
    switch (t & 0xff) {
    case 1: return arr ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D;
    case 4: return VK_IMAGE_VIEW_TYPE_3D;
    case 5: return arr ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE;
    default: return arr ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    }
}

static int dummy_index(VkImageViewType vt, int ms) {
    switch (vt) {
    case VK_IMAGE_VIEW_TYPE_1D: return DV_1D;
    case VK_IMAGE_VIEW_TYPE_1D_ARRAY: return DV_1D_ARRAY;
    case VK_IMAGE_VIEW_TYPE_3D: return DV_3D;
    case VK_IMAGE_VIEW_TYPE_CUBE: return DV_CUBE;
    case VK_IMAGE_VIEW_TYPE_CUBE_ARRAY: return DV_CUBE_ARRAY;
    case VK_IMAGE_VIEW_TYPE_2D_ARRAY: return ms ? DV_2D_MS_ARRAY : DV_2D_ARRAY;
    default: return ms ? DV_2D_MS : DV_2D;
    }
}

// GFX_TEX_* of a bound texture slot (the translator's tex_type / img_type answers).
static int gfx_type_of(const VkTexImage *img, const view_t *v, int hv) {
    if (hv && v->set_target) return vk_pipeline_tex_type(v->target);
    int ms = img->samples > 1;
    switch (img->view_type) {
    case VK_IMAGE_VIEW_TYPE_1D: return GFX_TEX_1D;
    case VK_IMAGE_VIEW_TYPE_1D_ARRAY: return GFX_TEX_1D_ARRAY;
    case VK_IMAGE_VIEW_TYPE_2D_ARRAY: return ms ? GFX_TEX_2D_MS_ARRAY : GFX_TEX_2D_ARRAY;
    case VK_IMAGE_VIEW_TYPE_3D: return GFX_TEX_3D;
    case VK_IMAGE_VIEW_TYPE_CUBE: return GFX_TEX_CUBE;
    case VK_IMAGE_VIEW_TYPE_CUBE_ARRAY: return GFX_TEX_CUBE_ARRAY;
    default: return ms ? GFX_TEX_2D_MS : GFX_TEX_2D;
    }
}

static VkComponentSwizzle swz_of(uint8_t s) {
    switch (s) {
    case NVN_TEXTURE_SWIZZLE_ZERO: return VK_COMPONENT_SWIZZLE_ZERO;
    case NVN_TEXTURE_SWIZZLE_ONE: return VK_COMPONENT_SWIZZLE_ONE;
    case NVN_TEXTURE_SWIZZLE_R: return VK_COMPONENT_SWIZZLE_R;
    case NVN_TEXTURE_SWIZZLE_G: return VK_COMPONENT_SWIZZLE_G;
    case NVN_TEXTURE_SWIZZLE_B: return VK_COMPONENT_SWIZZLE_B;
    default: return VK_COMPONENT_SWIZZLE_A;
    }
}

// A view in STENCIL mode samples the stencil plane (TextureViewSetDepthStencilMode); otherwise depth wins. The
// translator declares every sampled image float and the shader takes the raw bits, as for integer formats (nxnative
// nvn_mtl.m).
VkImageAspectFlags vk_exec_view_aspect(const VkTexImage *img, const view_t *v, int hv) {
    if (hv && v->set_dsmode && v->dsmode == NVN_TEXTURE_DEPTH_STENCIL_MODE_STENCIL && (img->aspect & VK_IMAGE_ASPECT_STENCIL_BIT))
        return VK_IMAGE_ASPECT_STENCIL_BIT;
    return img->aspect & VK_IMAGE_ASPECT_DEPTH_BIT     ? VK_IMAGE_ASPECT_DEPTH_BIT
           : img->aspect & VK_IMAGE_ASPECT_STENCIL_BIT ? VK_IMAGE_ASPECT_STENCIL_BIT
                                                       : VK_IMAGE_ASPECT_COLOR_BIT;
}

// Image views of registered textures, kept for their image's lifetime: made per command buffer they were created again
// every frame (vkCreateImageView took about 8% of the fight replay on the 7900X). Used under the texture lock, as
// vk_exec_image_gone is (destroy_tex), which hands the views of a destroyed image to the deferred release with it.
typedef struct ViewNode { struct ViewNode *next; ViewKey k; VkImageView view; } ViewNode;
static nvn_hmap view_of;                 // ViewKey -> VkImageView
static nvn_hmap views_by_image;          // VkImage -> its first ViewNode

// An image view of a registered texture for a shader resource of type `rtype` (GfxShaderRes.type); VK_NULL_HANDLE when
// the image cannot serve it (the caller binds a stand-in). Texture lock held.
static VkImageView get_view(VkExec *ex, const VkTexImage *img, const view_t *v, int hv, uint16_t rtype, int storage) {
    VkImageViewType vt = res_view_type(rtype);
    int ms = (rtype & 0x200) != 0;
    if ((img->samples > 1) != ms || (storage && ms)) return VK_NULL_HANDLE;
    if (storage && !(img->usage & VK_IMAGE_USAGE_STORAGE_BIT)) return VK_NULL_HANDLE;
    int cube = vt == VK_IMAGE_VIEW_TYPE_CUBE || vt == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    int ok = 0;
    switch (vt) {
    case VK_IMAGE_VIEW_TYPE_1D:
    case VK_IMAGE_VIEW_TYPE_1D_ARRAY: ok = img->type == VK_IMAGE_TYPE_1D; break;
    case VK_IMAGE_VIEW_TYPE_3D: ok = img->type == VK_IMAGE_TYPE_3D; break;
    case VK_IMAGE_VIEW_TYPE_CUBE:
    case VK_IMAGE_VIEW_TYPE_CUBE_ARRAY:
        ok = img->type == VK_IMAGE_TYPE_2D && (img->view_type == VK_IMAGE_VIEW_TYPE_CUBE || img->view_type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY);
        break;
    default: ok = img->type == VK_IMAGE_TYPE_2D; break;
    }
    if (!ok) return VK_NULL_HANDLE;
    uint32_t l0 = hv && v->set_levels ? v->base_level : 0;
    if (l0 >= img->levels) return VK_NULL_HANDLE;
    uint32_t nl = hv && v->set_levels && v->nlevels ? v->nlevels : img->levels - l0;
    if (l0 + nl > img->levels) nl = img->levels - l0;
    if (storage) nl = 1;
    uint32_t y0 = 0, ny = 1;
    if (vt != VK_IMAGE_VIEW_TYPE_3D) {
        y0 = hv && v->set_layers ? v->min_layer : 0;
        if (y0 >= img->layers) return VK_NULL_HANDLE;
        uint32_t rest = hv && v->set_layers && v->nlayers ? v->nlayers : img->layers - y0;
        if (y0 + rest > img->layers) rest = img->layers - y0;
        if (vt == VK_IMAGE_VIEW_TYPE_1D || vt == VK_IMAGE_VIEW_TYPE_2D) ny = 1;
        else if (vt == VK_IMAGE_VIEW_TYPE_CUBE) ny = 6;
        else if (vt == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) ny = rest / 6 * 6;
        else ny = rest;
        if (!ny || y0 + ny > img->layers) return VK_NULL_HANDLE;
    }
    if (storage && cube) vt = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    uint32_t aspect = vk_exec_view_aspect(img, v, hv);
    uint8_t sw[4] = {NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_G, NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_A};
    if (!storage) {   // MNG nvn_mtl.m tex_swizzle_sel: view selectors replace the texture's, then the format remap
        memcpy(sw, hv && v->set_swizzle ? v->swz : img->swz, 4);
        if (img->alpha_one || img->chan[0])
            for (int i = 0; i < 4; i++) {
                if (img->alpha_one && sw[i] == NVN_TEXTURE_SWIZZLE_A) sw[i] = NVN_TEXTURE_SWIZZLE_ONE;
                else if (img->chan[0] && sw[i] >= NVN_TEXTURE_SWIZZLE_R && sw[i] <= NVN_TEXTURE_SWIZZLE_A)
                    sw[i] = img->chan[sw[i] - NVN_TEXTURE_SWIZZLE_R];
            }
    }
    uint32_t swz = (uint32_t)sw[0] | (uint32_t)sw[1] << 8 | (uint32_t)sw[2] << 16 | (uint32_t)sw[3] << 24;
    ViewKey k = {img->image, img->format, vt, aspect, l0, nl, y0, ny, swz};
    if (!view_of.klen) nvn_hm_init(&view_of, sizeof(ViewKey)), nvn_hm_init(&views_by_image, sizeof(VkImage));
    VkImageView found = (VkImageView)nvn_hm_get(&view_of, &k);
    if (found) return found;
    VkImageViewCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img->image, .viewType = vt,
                                .format = img->format,
                                .components = {swz_of(sw[0]), swz_of(sw[1]), swz_of(sw[2]), swz_of(sw[3])},
                                .subresourceRange = {aspect, l0, nl, y0, ny}};
    VkImageViewUsageCreateInfo use = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO,
                                      .usage = VK_IMAGE_USAGE_SAMPLED_BIT};
    if (img->block_views) ci.pNext = &use;   // the image's COLOR_ATTACHMENT usage is its block views' (vk_texture.c)
    VkImageView view;
    if (vkCreateImageView(vk_ctx()->device, &ci, NULL, &view) != VK_SUCCESS) return VK_NULL_HANDLE;
    if (img->gone) {   // dropped since the lookup: its views were purged and a new one would outlive the image
        vk_defer_view(view);
        return view;
    }
    ViewNode *n = malloc(sizeof *n);
    if (!n) rt_fatal("vk: out of memory");
    *n = (ViewNode){nvn_hm_get(&views_by_image, &img->image), k, view};
    nvn_hm_put(&views_by_image, &img->image, n);
    nvn_hm_put(&view_of, &k, (void *)view);
    return view;
}

// An attachment view of a registered texture, kept with its sampled views for the image's lifetime: made per command
// buffer, every render target's views were created again each frame (vkCreateImageView under vk_exec_pass_begin, 2%
// of the fight replay on the 7900X). Attachment keys carry a swizzle word no sampled key has (those hold four NVN
// selectors, each below 8). The texture lock guards the tables, as for get_view; vk_exec_pass_begin may already hold it.
VkImageView vk_exec_target_view(const VkTexImage *img, VkFormat format, VkImageViewType type, uint32_t aspect,
                                uint32_t level, uint32_t base, uint32_t layers, int blocks) {
    ViewKey k = {img->image, format, type, aspect, level, 1, base, layers, blocks ? 0xfffffffeu : 0xffffffffu};
    vk_texture_lock();
    if (!view_of.klen) nvn_hm_init(&view_of, sizeof(ViewKey)), nvn_hm_init(&views_by_image, sizeof(VkImage));
    VkImageView view = (VkImageView)nvn_hm_get(&view_of, &k);
    if (img->fmt_list && format != img->format && format != img->fmt_alt) {
        static uint64_t fmt_warn;
        if (fmt_warn++ < 16)
            rt_log("vk_exec: rt_fmt_list warning: view format %d outside image format list (%d, %d)",
                   (int)format, (int)img->format, (int)img->fmt_alt);
    }
    if (!view) {
        VkImageViewCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img->image,
                                    .viewType = type, .format = format, .subresourceRange = {aspect, level, 1, base, layers}};
        VkImageViewUsageCreateInfo use = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO,
                                          .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT};
        if (blocks) ci.pNext = &use;   // not the BC image's sampling and transfer usages
        if (vkCreateImageView(vk_ctx()->device, &ci, NULL, &view) != VK_SUCCESS)
            rt_fatal("vk: render target view (format %d) could not be created", (int)format);
        if (img->gone) {   // dropped since resolve_target (get_view)
            vk_defer_view(view);
        } else {
            ViewNode *n = malloc(sizeof *n);
            if (!n) rt_fatal("vk: out of memory");
            *n = (ViewNode){nvn_hm_get(&views_by_image, &img->image), k, view};
            nvn_hm_put(&views_by_image, &img->image, n);
            nvn_hm_put(&view_of, &k, (void *)view);
        }
    }
    vk_texture_unlock();
    return view;
}

void vk_exec_image_gone(VkImage image) {
    vk_exec_bc_gone(image);
    vk_hdr_image_gone(image);
    if (!views_by_image.klen) return;
    for (ViewNode *n = nvn_hm_del(&views_by_image, &image), *next; n; n = next) {
        next = n->next;
        nvn_hm_del(&view_of, &n->k);
        vk_defer_view(n->view);
        free(n);
    }
}

// ---- TOTK_DRAWCUT

int vk_drawcut;
int vk_drawrest;

// TOTK_SHADER_KEY (memo_match) and TOTK_FB_KEY (feedback_scan): each mode is read once (0 off, 1 on, 2 ab, 3 check)
// and its side for the submission being recorded (0 off, 1 on, 3 check) is set by vk_exec_drawcut_begin, as
// vk_drawcut is. What a side records it keeps in fields of its own (MemoKey.sk, VkExecDraw.FK), so an off side pays
// nothing for them and a memo made on one side stays valid on the other.
static int sk_mode = -1, sk_cur, fk_mode = -1, fk_cur;

static const char *knob_side(int m) { return m == 3 ? "check" : m == 2 ? "on in the B blocks (TOTK_AB)" : "on"; }

// TOTK_DRAWTRIM (1 default, 0, ab, check): three copies and fetches a draw makes for nothing.
// - bind_resources with TOTK_DRAWREST and TOTK_BIND_INC on fetches the sampled textures' memo entries ahead only for
//   the bindings the draw builds again (td_prefetch's skip); the kept ones read no entry.
// - The shader memo's key made with TOTK_SHADER_KEY on (not check) holds only what memo_match_sk reads: the target
//   formats of the bound state and the handles of each stage's read slots (all of a stage whose mask is not known),
//   not the 360-byte state and 1 KiB of handles. Such a key (MemoKey.part) never matches by the whole-state compare,
//   which would read the rest: a submission or chunk without TOTK_SHADER_KEY looks the shaders up again.
// - An incremental push (TOTK_BIND_INC, a set some binding of the same pipeline changed) does not copy the pushed
//   descriptors into DS.psig: the incremental skip reads only the binding changes and DS.pn. psig is marked stale
//   instead, and a later push equal to the stale bytes is recorded again where the compare would have skipped it:
//   the same descriptors bound, one more push command.
// check: does all three as before and counts what the trim would change: prefetches left out, shader memo decisions
// that differ with the key's other bytes overwritten, and pushes the stale psig would add (DT, logged every 600 frames).
static struct { int mode; uint64_t frame, frames, pf_all, pf_skip, sk_cmp, sk_differ, push_extra, push_trim; } DT = {-1};

static int drawtrim(void) {
    if (DT.mode < 0) {
        const char *e = cfg_get("TOTK_DRAWTRIM");
        DT.mode = e && !strcmp(e, "check") ? 3 : rt_knob("DRAWTRIM", "0");
        if (DT.mode) rt_log("vk_exec: draw trims (TOTK_PROG_TRIM: draw trim) %s", knob_side(DT.mode));
    }
    return DT.mode == 3 ? 3 : RT_KNOB_ON(DT.mode);
}

static void dt_log(void) {
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (f == DT.frame) return;
    DT.frame = f;
    if (++DT.frames % 600) return;
    rt_log("draw trim check: %llu of %llu texture memo prefetches left out; %llu shader memo decisions compared with a "
           "trimmed key, %llu differed; %llu incremental pushes would leave psig, %llu pushes it would add",
           (unsigned long long)DT.pf_skip, (unsigned long long)DT.pf_all, (unsigned long long)DT.sk_cmp,
           (unsigned long long)DT.sk_differ, (unsigned long long)DT.push_trim, (unsigned long long)DT.push_extra);
    DT.pf_skip = DT.pf_all = 0;
}

// TOTK_BIND_FAST (1 default, 0, ab, check): a draw with nothing changed prepared from what the last draw left. It works
// where TOTK_BIND_DIRTY's sparse binding visits run (TOTK_BIND_DIRTY=1, or its B blocks under ab; TOTK_BIND_INC's
// machinery on, not its check) and outside chunks; elsewhere it does nothing.
// - The generations bi_gt and bi_gb read from other modules (texture slots, samplers, the submit epoch, pools and
//   mirrors, uniform snapshots, DLSS's swap) are the last prepared draw's while vk_bind_epoch, read before them, has not
//   moved (bi_gens), and the build's test for a generation its own work moved reads only the epoch too (bi_moved): one
//   load instead of five calls into vk_texture.c, vk_memory.c and vk_usnap.c, twice a draw. The words of the draw's own
//   context (feedback layout serial, DLSS swap test, overlay generation, submission) are read as before.
// - A draw with the last draw's pipeline whose bindings did not change (same program, base instance and generations,
//   no bind mark on a slot the pipeline reads, no transient copy, equal support buffer inputs) does not run
//   bind_resources (bind_fast_ok): its descriptors are the last build's, the push sets hold their push and the
//   allocated sets are bound. A pipeline with a storage binding built on every draw never takes it: a written one has
//   side effects each draw needs, and one whose address a uniform block holds changes without any bind op.
// check: takes both decisions beside the full path. Where the epoch says unchanged the generations are read in full
// and compared (a difference counts as raced when the epoch moves within 50 ms, a writer between its two stores, else as
// missed); every draw the fast path would take runs bind_resources and is compared with what the skip leaves
// (descriptors and their census, set commands, bound sets). Counts every 600 frames (bf_census).
static struct {
    int mode, cur;   // cur: the side of the submission being recorded (0 off, 1 on, 3 check)
    uint64_t frame, frames, draws, eq, would, ep_cmp, ep_missed, ep_raced, f_cmp, f_differ;
} BF = {-1};

static int bind_fast_mode(void) {
    if (BF.mode < 0) {
        const char *e = cfg_get("TOTK_BIND_FAST");
        int m = e && !strcmp(e, "check") ? 3 : rt_knob("BIND_FAST", "0");
        int b = bind_inc_base();
        if (m)
            rt_log("vk_exec: draws with nothing changed kept by an epoch (TOTK_BIND_FAST: bind fast) %s%s", knob_side(m),
                   b == 1 || b == 3 ? "" : "; under TOTK_BIND_INC=check it does nothing");
        BF.mode = m;
    }
    return BF.mode;
}

// TOTK_SLOT_DESC (1 default, 0, ab, check): descriptors per guest slot across pipelines. TOTK_BIND_INC keeps a
// descriptor only from the last draw of the same pipeline; a draw of another pipeline builds all of its ~11, though the
// game rebound only a few of the slots it reads since a pipeline last read them. The context keeps per stage and slot
// the descriptor the slot's last build gave (VkExecDraw.SD): uniform slots 3..20 (ubo_info depends on the stage, the
// slot's bound range and G_buf alone) and sampled textures (tex_info: the handle, the resource type, the separate flag
// and G_tex). A binding the draw would build takes them when no bind op touched the slot since, the group's generations
// are those the entry was built under, the entry was built for the same handle and type, and its build copied nothing
// to transient memory nor counted twice. A build earlier in the same draw may move a group (an entry made, a mirror
// created): it is read again before the next take, as TOTK_BIND_INC's midmv does. Only in draws TOTK_BIND_INC does not
// keep from (another pipeline, the first of a command buffer); not in chunks. on needs TOTK_BIND_INC=1 or
// TOTK_BIND_DIRTY=1; check also works under TOTK_BIND_INC=check: it builds every binding it would have taken, compares
// descriptor and census with the entry (a difference whose group moved under the draw counts apart: a slot registered
// on a game thread meanwhile) and counts every 600 frames (sld_census).
static struct { int mode, cur; uint64_t frame, frames, asked, found, cmp, differ, moved; } SLD = {-1};

static int slot_desc_mode(void) {
    if (SLD.mode < 0) {
        const char *e = cfg_get("TOTK_SLOT_DESC");
        int m = e && !strcmp(e, "check") ? 3 : rt_knob("SLOT_DESC", "0");
        if (m)   // on takes entries only where bind_inc is on, not under its check (prepare_draw, sld_side)
            rt_log("vk_exec: descriptors kept per guest slot across pipelines (TOTK_BIND_FAST: slot desc) %s%s",
                   knob_side(m), m == 1 && bind_inc_base() == 2 ? "; under TOTK_BIND_INC=check it does nothing" : "");
        SLD.mode = m;
    }
    return SLD.mode;
}

// TOTK_TEXCHK_PUSH (0 default, 1, ab, check): the storage check a texture descriptor memo hit makes at a slot's first
// binding in a submission (tex_info_lookup's td_check) runs only where the write-watch stamps say the texture may have
// changed. Today that check looks the slot up (vk_texture_by_id_locked: two cold lines, the slot and its entry) and
// asks the page table under its lock, about 1,300 times a frame on the fort, nearly always to find nothing. With push
// the memo keeps the entry's write generation after its last full check and the 2 MiB regions its storage spans; the
// hit skips the check when each region was snapped in this submission, is write-watched and has no page stamped
// since (vk_memory.c vk_mem_snap_clean), or when the check does nothing for the entry (not mirrored, GPU-owned).
// Everything else takes today's check: a stamped region, a region not snapped yet, an untracked one, an entry never
// uploaded, and every 64 submissions an entry was bound, so its liveness (vk_texture.c dead_candidate) holds. Every
// path that changes a texture's bytes ends in a page stamp (vk_memory.c stamp_page); every path that changes the entry
// moves the slot token and misses the memo, as before. The chunked replay keeps today's check. check: push decides,
// and where it skipped, today's check runs too; an upload it makes is counted as missed (the stamp was there before the
// decision) or late (stamped after it) and the first few are logged. Counts under TOTK_TRACE=perf every 60 frames.
enum { TPW_SKIP_CLEAN, TPW_SKIP_NONE, TPW_PULL, TPW_LIVE, TPW_UNSNAPPED, TPW_UNTRACKED, TPW_WRITTEN, TPW_N };
static struct {
    int mode, cur;   // cur: the side of the submission being recorded (0 off, 1 on, 3 check)
    uint64_t n[TPW_N], cmp, missed, late;   // the replay thread's context only (td_check skips chunks)
} TP = {-1};

static int texchk_mode(void) {
    if (TP.mode < 0) {
        const char *e = cfg_get("TOTK_TEXCHK_PUSH");
        int m = e && !strcmp(e, "check") ? 3 : rt_knob("TEXCHK_PUSH", "1");
        if (m) rt_log("vk_exec: texture storage checks only where the write-watch stamps moved (TOTK_TEXCHK_PUSH) %s", knob_side(m));
        TP.mode = m;
    }
    return TP.mode;
}

// Per-draw census of bind_fast_ok under TOTK_TRACE=perf (bind_draw): which test fails first, and the draws whose only
// failing test is a uniform slot the pipeline reads changed (TOTK_UBO_LEAN's share). The replay thread's context only.
enum { BFW_OK, BFW_NOBUILD, BFW_PIPE, BFW_TRANSIENT, BFW_COUNTING, BFW_LIST, BFW_GTEX, BFW_GBUF, BFW_PROG, BFW_UBO,
       BFW_SSBO, BFW_IMG, BFW_TEX, BFW_C0SS, BFW_MODES, BFW_SUPPORT, BFW_LAYOUT, BFW_SETS, BFW_N };
static struct { uint64_t draws, bound, why[BFW_N], list[BFL_N], ubo_only, frame; } BW;   // list: by BFL_* (bf_info)
// TOTK_FEEDBACK_BOUNDS: on (3 check) for this frame, and the dependencies considered, bounded and shared.
static struct { uint64_t considered, bounded, shared, differ; int on; } FBC;

// TOTK_UBO_LEAN (sequential replay only): bind_uniforms updates only the changed uniform descriptors of a draw that
// bind_fast_ok passes with its uniform slots ignored, and c0_graphics reuses the graphics driver constant banks of the
// recording. mode: the setting (3 check), cur: this frame's side.
static struct { int mode, cur; uint64_t draws, retries, raced, differ; } UL = {.mode = -1};
static struct { uint64_t hits, misses; } CC0;

// TOTK_TRACE=perf: the TP and BW counts per frame, once per 60 frames, at the first submission after the perf line.
static void drawcut_perf_lines(void) {
    if (!(rt_trace & RT_TRACE_PERF)) return;
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (!BW.frame) BW.frame = f;
    if (f / 60 == BW.frame / 60 || f <= BW.frame) return;
    double fr = (double)(f - BW.frame);
    BW.frame = f;
    if (TP.mode > 0) {
        uint64_t *n = TP.n, due = 0;
        for (int i = 0; i < TPW_N; i++) due += n[i];
        rt_log("perf: frame %llu: texchk push: %.1f first bindings a frame with a storage check due, skipped %.1f "
               "(clean %.1f, nothing to check %.1f), checked %.1f (never uploaded %.1f, liveness %.1f, region not "
               "snapped %.1f, untracked %.1f, region written %.1f); check: %.1f compared a frame, %llu missed, %llu late",
               (unsigned long long)f, due / fr, (n[TPW_SKIP_CLEAN] + n[TPW_SKIP_NONE]) / fr, n[TPW_SKIP_CLEAN] / fr,
               n[TPW_SKIP_NONE] / fr, (due - n[TPW_SKIP_CLEAN] - n[TPW_SKIP_NONE]) / fr, n[TPW_PULL] / fr,
               n[TPW_LIVE] / fr, n[TPW_UNSNAPPED] / fr, n[TPW_UNTRACKED] / fr, n[TPW_WRITTEN] / fr, TP.cmp / fr,
               (unsigned long long)TP.missed, (unsigned long long)TP.late);
        memset(TP.n, 0, sizeof TP.n), TP.cmp = 0;
    }
    if (PCW.mode >= 0) {
        rt_log("perf: frame %llu: pipe lookup: %.1f table lookups a frame, %.1f missed", (unsigned long long)f,
               PCW.looks / fr, PCW.misses / fr);
        PCW.looks = PCW.misses = 0;
    }
    const uint64_t *w = BW.why;
    rt_log("perf: frame %llu: bind fast: %.1f draws a frame bound, %.1f through bind_fast_ok, kept %.1f; first failing "
           "test (draws a frame): no build %.1f, pipeline %.1f, transient %.1f, counting %.1f, list %.1f, G_tex %.1f, "
           "G_buf %.1f, program %.1f, uniform %.1f, storage %.1f, image %.1f, texture %.1f, c0 storage %.1f, modes %.1f, "
           "support %.1f, layout %.1f, sets %.1f; uniform only %.1f",
           (unsigned long long)f, BW.draws / fr, BW.bound / fr, w[BFW_OK] / fr, w[BFW_NOBUILD] / fr, w[BFW_PIPE] / fr,
           w[BFW_TRANSIENT] / fr, w[BFW_COUNTING] / fr, w[BFW_LIST] / fr, w[BFW_GTEX] / fr, w[BFW_GBUF] / fr,
           w[BFW_PROG] / fr, w[BFW_UBO] / fr, w[BFW_SSBO] / fr, w[BFW_IMG] / fr, w[BFW_TEX] / fr, w[BFW_C0SS] / fr,
           w[BFW_MODES] / fr, w[BFW_SUPPORT] / fr, w[BFW_LAYOUT] / fr, w[BFW_SETS] / fr, BW.ubo_only / fr);
    const uint64_t *q = BW.list;
    rt_log("perf: frame %llu: bind fast: list refused (draws a frame): not graphics %.1f, no sparse plan %.1f, too many "
           "bindings or sets %.1f, a binding built every draw: written storage buffer %.1f, storage buffer addressed by a "
           "uniform block %.1f, other %.1f; empty set 0 %.1f, a set without a template %.1f",
           (unsigned long long)f, q[BFL_NOTGFX] / fr, q[BFL_SPARSE] / fr, q[BFL_SIZE] / fr, q[BFL_ALWAYS_WRITTEN] / fr,
           q[BFL_ALWAYS_UBOADDR] / fr, q[BFL_ALWAYS] / fr, q[BFL_EMPTY0] / fr, q[BFL_NOTPL] / fr);
    if (UL.mode > 0) {
        rt_log("perf: frame %llu: ubo lean%s: %.1f draws a frame, %llu retries, %llu changed during check, %llu differences; "
               "graphics c0: %.1f banks reused and %.1f filled per frame",
               (unsigned long long)f, UL.cur == 3 ? " check" : "", UL.draws / fr, (unsigned long long)UL.retries,
               (unsigned long long)UL.raced, (unsigned long long)UL.differ, CC0.hits / fr, CC0.misses / fr);
        UL.draws = 0, CC0.hits = CC0.misses = 0;
    }
    if (vk_ctx()->feedback_bounds) {
        rt_log("perf: frame %llu: feedback bounds%s: %.1f dependencies, %.1f bounded, %.1f shared per frame, %llu differences",
               (unsigned long long)f, FBC.on == 3 ? " check" : "", FBC.considered / fr, FBC.bounded / fr,
               FBC.shared / fr, (unsigned long long)FBC.differ);
        if (FBC.on == 3)
            rt_log("perf: frame %llu: feedback bounds check: %lld draws probed outside their rectangle so far, %lld drew there",
                   (unsigned long long)f, (long long)__atomic_load_n(&FBP.probed, __ATOMIC_RELAXED),
                   (long long)__atomic_load_n(&FBP.outside, __ATOMIC_RELAXED));
        FBC.considered = FBC.bounded = FBC.shared = 0;
    }
    BW.draws = BW.bound = BW.ubo_only = 0;
    memset(BW.why, 0, sizeof BW.why), memset(BW.list, 0, sizeof BW.list);
}

void vk_exec_drawcut_begin(void) {
    static int mode = -1, rest = -1;
    if (sk_mode < 0) {
        const char *e = cfg_get("TOTK_SHADER_KEY");
        sk_mode = e && !strcmp(e, "check") ? 3 : rt_knob("SHADER_KEY", "0");
        if (sk_mode) rt_log("vk_exec: shader memo keyed on what the lookup reads (TOTK_DRAW_MEMO: shader key) %s", knob_side(sk_mode));
    }
    if (fk_mode < 0) {
        const char *e = cfg_get("TOTK_FB_KEY");
        fk_mode = e && !strcmp(e, "check") ? 3 : rt_knob("FB_KEY", "0");
        if (fk_mode) rt_log("vk_exec: feedback scan of the changed handles only (TOTK_DRAW_MEMO: feedback key) %s", knob_side(fk_mode));
    }
    __atomic_store_n(&sk_cur, sk_mode == 3 ? 3 : RT_KNOB_ON(sk_mode), __ATOMIC_RELAXED);
    __atomic_store_n(&fk_cur, fk_mode == 3 ? 3 : RT_KNOB_ON(fk_mode), __ATOMIC_RELAXED);
    if (mode < 0) {
        mode = rt_knob("DRAWCUT", "1");
        rt_log("vk_exec: per-draw cuts (TOTK_DRAWCUT) %s", mode == 2 ? "in the B blocks" : mode ? "on" : "off");
    }
    if (rest < 0) {
        rest = rt_knob("DRAWREST", "0");
        if (rest)
            rt_log("vk_exec: resolve cache by pool range, paired shader lookups and per-draw memo prefetches "
                   "(TOTK_DRAW_MEMO: draw rest) on%s", rest == 2 ? " in the B blocks (TOTK_AB)" : "");
    }
    __atomic_store_n(&vk_drawrest, RT_KNOB_ON(rest), __ATOMIC_RELAXED);
    int on = RT_KNOB_ON(mode);
    if (bind_inc_base() == 3) {
        if (bid_ab_inc) bim_cur = 1, bid_sparse = rt_ab();
        else bim_cur = rt_ab();
    }
    int bf = bind_fast_mode();
    BF.cur = bf == 3 ? 3 : RT_KNOB_ON(bf);
    if (UL.mode < 0) {
        const char *e = cfg_get("TOTK_UBO_LEAN");
        UL.mode = e && !strcmp(e, "check") ? 3 : rt_knob("UBO_LEAN", "1");
    }
    UL.cur = UL.mode == 3 ? 3 : RT_KNOB_ON(UL.mode);
    FBC.on = vk_sync_feedback_bounds();
    int sl = slot_desc_mode();
    SLD.cur = sl == 3 ? 3 : RT_KNOB_ON(sl);
    int tp = texchk_mode();
    TP.cur = tp == 3 ? 3 : RT_KNOB_ON(tp);
    drawcut_perf_lines();
    __atomic_store_n(&vk_drawcut, on, __ATOMIC_RELAXED);
    __atomic_store_n(&vk_mem_counting, !on, __ATOMIC_RELAXED);
}

// ---- program to shaders


static int find_stage_scan(const prog_t *p, int nvn_stage, const uint8_t **ctl, const uint8_t **code, uint32_t *len) {
    for (uint32_t i = 0; i < p->nstage && i < 6; i++) {
        const uint8_t *c = p->sd[i].control;
        if (!c || !p->sd[i].data) continue;
        uint32_t st;
        memcpy(&st, c + 0x714, 4);
        if ((int)st != nvn_stage) continue;
        memcpy(len, c + 0x704, 4);
        *ctl = c, *code = (const uint8_t *)(uintptr_t)p->sd[i].data;
        return 1;
    }
    return 0;
}


static int find_stage(VkExecDraw *D, const prog_t *p, int nvn_stage, const uint8_t **ctl, const uint8_t **code, uint32_t *len) {
    if (!p->serial || (unsigned)nvn_stage >= 6) return find_stage_scan(p, nvn_stage, ctl, code, len);
    StageMemo *set = D->stagem[p->serial * 0x9E3779B97F4A7C15ull >> 56];
    int hit = -1;
    for (int k = 0; k < STAGEM_WAYS; k++) {
        if (set[k].serial == p->serial) { hit = k; break; }
    }
    if (hit < 0) {
        for (int k = STAGEM_WAYS - 1; k > 0; k--) set[k] = set[k - 1];
        StageMemo *m = &set[0];
        m->serial = p->serial;
        memset(m->idx, -1, sizeof m->idx);
        memset(m->len, 0, sizeof m->len);
        for (uint32_t i = 0; i < p->nstage && i < 6; i++) {
            const uint8_t *c = p->sd[i].control;
            if (!c || !p->sd[i].data) continue;
            uint32_t st;
            memcpy(&st, c + 0x714, 4);
            if (st < 6 && m->idx[st] < 0) m->idx[st] = (int8_t)i, memcpy(&m->len[st], c + 0x704, 4);
        }
    } else if (hit > 0) {
        StageMemo t = set[hit];
        for (int k = hit; k > 0; k--) set[k] = set[k - 1];
        set[0] = t;
    }
    const StageMemo *m = &set[0];
    int i = m->idx[nvn_stage];
    if (i < 0) return 0;
    *ctl = p->sd[i].control, *code = (const uint8_t *)(uintptr_t)p->sd[i].data, *len = m->len[nvn_stage];
    return 1;
}


// The bound program's serial and stages: TOTK_DRAWCUT takes them from the bind op (p_bind_program, vk_exec.h prog_st),
// read with the op stream, instead of the program object and its control sections in guest memory, a few cache misses
// per draw. Vertex, fragment and compute stages; others are looked up in the program.
static inline uint64_t prog_serial(const VkExec *ex) { return vk_drawcut ? ex->prog_serial : ex->prog->serial; }

static const p_prog_stage *bound_stage(const VkExec *ex, int st) {
    int k = st == NVN_STAGE_VS ? 0 : st == NVN_STAGE_FS ? 1 : st == NVN_STAGE_CS ? 2 : -1;
    return vk_drawcut && k >= 0 ? &ex->prog_st[k] : NULL;
}

// find_stage for the bound program; *c1 (may be NULL) the offset of its compiler constants after the code.
static int prog_stage(VkExec *ex, int st, const uint8_t **ctl, const uint8_t **code, uint32_t *len, uint32_t *c1) {
    const p_prog_stage *b = bound_stage(ex, st);
    if (b) {
        if (!b->ctl) return 0;
        *ctl = b->ctl, *code = b->code, *len = b->len;
        if (c1) *c1 = b->c1;
        return 1;
    }
    if (!find_stage(ex->draw, ex->prog, st, ctl, code, len)) return 0;
    if (c1) memcpy(c1, *ctl + 0x700, 4);
    return 1;
}

// vk_texture_slot_token of the slot a texture or image handle names; an empty handle always resolves to nothing.
static uint64_t token_of(uint64_t h) { return h ? vk_texture_slot_token((int)(h & 0xfffff)) : 1; }

// A chunk asks for this handle at every op: what it resolves to depends on the op (vk_texture_slot_moves).
static int slot_moves(const VkExec *ex, uint64_t h) { return ex->chunked && h && vk_texture_slot_moves((int)(h & 0xfffff)); }

// Whether what handle h resolved to under the global generation *egen and its slot token etok (both read before that
// lookup) still holds at global generation gen: nothing at all changed since, or not its slot (the token, read only when
// the global generation moved, about every 16 draws). A token hit moves *egen to gen. That stamp is sound only because
// gen is read first and vk_texture.c publishes a slot's token before the generation that announces it
// (slots_gen_publish): a token read after gen is at least as new as gen, so a registration or entry change racing with
// the replay is either before gen (the token misses) or after it (ordered after this draw, gen moves again).
static int slot_still(uint32_t *egen, uint64_t etok, uint64_t h, uint32_t gen) {
    if (*egen == gen) return 1;
    uint64_t t = token_of(h);
    if (!t || t != etok) return 0;
    *egen = gen;
    return 1;
}
static int shader_memo_on(void);


static uint32_t slotm_idx(uint64_t serial, int st) { return (uint32_t)((serial * 8 + (uint64_t)st) * 0x9E3779B97F4A7C15ull >> 52); }

static uint32_t slot_mask_of(VkExecDraw *D, uint64_t serial, int st) {
    const typeof(D->slotm[0]) *e = &D->slotm[slotm_idx(serial, st)];
    return serial && e->serial == serial && e->st == st ? e->m : ~0u;
}

static void slot_mask_learn(VkExecDraw *D, uint64_t serial, int st, const GfxShader *s) {
    if (!serial || slot_mask_of(D, serial, st) != ~0u) return;
    D->slotm[slotm_idx(serial, st)] = (typeof(D->slotm[0])){serial, st, gfx_shader_slot_mask(s)};
}

// The shader of each (program, stage) a context translated, for the state scan of a chunked replay
// (vk_exec_draw_writes): which storage buffers a stage writes is a property of its code, the same in every translation.
// Nothing else reads it: without replay threads (TOTK_REPLAY_WORKERS 0, read at start) TOTK_DRAWCUT leaves it empty.
// s NULL: the program has no such stage, or it failed to translate. Shared by the contexts and read by the scan without
// a lock: a writer takes wt_lock and clears the key while it changes the entry, a reader checks the key before and
// after reading the shader. A program not found holds the chunks after its draw (vk_exec.c scan_writes), so the table
// is large and set-associative: a field frame in 1.2.1 draws with programs whose serials reach some 25,000 within a
// minute, and the 4096 direct-mapped entries this replaced missed in nearly every chunk, which then waited for the one
// before it. A full set gives up its oldest program (the lowest serial).
#define WT_WAYS 8
#define WT_SETS (1 << 14)
static struct { uint64_t key; const GfxShader *s; } WT[WT_SETS][WT_WAYS];
static PlatMutex wt_lock = PLAT_MUTEX_INIT;
// Programs WT gave up, under wt_lock. An entry learned while it read n stays in WT while it still reads n: a shader_tab
// hit learns its entry again only after a give-up anywhere, instead of probing WT's set (two cold lines) every time.
static uint32_t wt_gone;

static uint64_t wt_key(uint64_t serial, int st) { return serial << 4 | (uint64_t)st << 1 | 1; }

static typeof(WT[0][0]) *wt_set(uint64_t k) { return WT[(k * 0x9E3779B97F4A7C15ull) >> (64 - 14)]; }

static int wt_way(const typeof(WT[0][0]) *set, uint64_t k) {
    for (int w = 0; w < WT_WAYS; w++)
        if (__atomic_load_n(&set[w].key, __ATOMIC_ACQUIRE) == k) return w;
    return -1;
}

// WT is read only by a chunked replay: with TOTK_DRAWCUT on and no replay workers wt_learn stores nothing.
static int wt_needed(void) {
    static int need = -1;
    if (!vk_drawcut) return 1;
    if (need < 0) need = cfg_int("TOTK_REPLAY_WORKERS") > 0;
    return need;
}

static void wt_learn(uint64_t serial, int st, const GfxShader *s) {
    if (!wt_needed()) return;
    uint64_t k = wt_key(serial, st);
    typeof(WT[0][0]) *set = wt_set(k);
    if (!serial || wt_way(set, k) >= 0) return;
    plat_mutex_lock(&wt_lock);
    if (wt_way(set, k) < 0) {
        int w = 0;
        for (int i = 1; i < WT_WAYS; i++)
            if (set[i].key < set[w].key) w = i;   // an empty way (key 0) first, else the oldest
        if (set[w].key) __atomic_add_fetch(&wt_gone, 1, __ATOMIC_RELEASE);   // before the key leaves
        __atomic_store_n(&set[w].key, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&set[w].s, s, __ATOMIC_RELEASE);
        __atomic_store_n(&set[w].key, k, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&wt_lock);
}

// TOTK_DRAWPLAN_CHECK=1: a shader_tab hit that skipped wt_learn finds its entry in WT (a give-up on another thread
// between the two reads would count too; the check runs replay on one thread). Skipped while wt_learn stores nothing.
static int drawplan_check(void);
static uint64_t wt_checked, wt_bad;
static void wt_check(uint64_t serial, int st) {
    if (!wt_needed()) return;
    uint64_t k = wt_key(serial, st);
    __atomic_add_fetch(&wt_checked, 1, __ATOMIC_RELAXED);
    if (serial && wt_way(wt_set(k), k) < 0) __atomic_add_fetch(&wt_bad, 1, __ATOMIC_RELAXED);
}

static int wt_find(uint64_t serial, int st, const GfxShader **s) {
    uint64_t k = wt_key(serial, st);
    const typeof(WT[0][0]) *set = wt_set(k);
    int w = serial ? wt_way(set, k) : -1;
    if (w < 0) return 0;
    *s = __atomic_load_n(&set[w].s, __ATOMIC_ACQUIRE);
    return __atomic_load_n(&set[w].key, __ATOMIC_ACQUIRE) == k;
}

static uint8_t type_of_handle(uint64_t h) {   // texture lock held
    view_t v;
    int hv;
    const VkTexImage *img = h ? vk_texture_by_id_locked((int)(h & 0xfffff), &v, &hv) : NULL;
    return img ? (uint8_t)gfx_type_of(img, &v, hv) : 0;
}

// The vertex (st VS) or fragment answers of ex->pipe into a, zeroed: with TOTK_DRAWCUT kept in ex until a write to
// the fields they derive from (VkExec.ans_ok), since draws look shaders up far more often than the game binds vertex
// formats or render targets. TOTK_SHADER_MEMO=check computes them again and stops on a difference.
static void pipe_answers(VkExec *ex, int st, GfxShaderAnswers *a) {
    int vs = st == NVN_STAGE_VS, bit = vs ? 1 : 2;
    uint8_t *keep = vs ? ex->ans_attr : ex->ans_frag, *out = vs ? a->attr_type : a->frag_out_type;
    size_t n = vs ? sizeof ex->ans_attr : sizeof ex->ans_frag;
    _Static_assert(sizeof ex->ans_attr <= sizeof a->attr_type && sizeof ex->ans_frag <= sizeof a->frag_out_type,
                   "kept answers fit");
    if (!vk_drawcut || !(ex->ans_ok & bit)) {
        vk_pipeline_answers(&ex->pipe, vs ? a : NULL, vs ? NULL : a);
        if (vk_drawcut) memcpy(keep, out, n), ex->ans_ok |= (uint8_t)bit;
        return;
    }
    memcpy(out, keep, n);
    if (shader_memo_on() == 2) {
        GfxShaderAnswers c;
        memset(&c, 0, sizeof c);
        vk_pipeline_answers(&ex->pipe, vs ? &c : NULL, vs ? NULL : &c);
        if (memcmp(vs ? c.attr_type : c.frag_out_type, out, n))
            rt_fatal("vk_exec: kept %s answers differ from the pipeline state", vs ? "vertex" : "fragment");
    }
}

// The texture and image types of stage st's slots in mask, into tt and it, through the per-stage slot memo (AC); other
// slots are left as they are.
static void slot_types(VkExec *ex, int st, uint32_t mask, uint8_t tt[32], uint8_t it[32]) {
    VkExecDraw *D = ex->draw;
    typeof(D->AC[0]) *c = &D->AC[st];
    // The generation and tokens are read before the lookups (one that creates an entry changes them) and unlocked: a
    // registration racing with them is ordered after this draw, and a slot stored under older ones is only looked up
    // again.
    uint32_t gen = vk_texture_slots_gen();
    int locked = 0, check = shader_memo_on() == 2;
    for (uint32_t m = mask; m; m &= m - 1) {
        int slot = __builtin_ctz(m);
        uint64_t h = ex->tex[st][slot], hi = ex->img[st][slot];
        int tmiss = c->tex[slot] != h || !c->ttok[slot] || slot_moves(ex, h) || !slot_still(&c->tgen[slot], c->ttok[slot], h, gen);
        int imiss = c->img[slot] != hi || !c->itok[slot] || slot_moves(ex, hi) || !slot_still(&c->igen[slot], c->itok[slot], hi, gen);
        uint64_t ttk = tmiss ? token_of(h) : 0, itk = imiss ? token_of(hi) : 0;
        if ((tmiss || imiss || check) && !locked) vk_texture_lock(), locked = 1, D->BS.ac_miss++;
        if (tmiss) c->tt[slot] = type_of_handle(h), c->tex[slot] = h, c->ttok[slot] = ttk, c->tgen[slot] = gen;
        if (imiss) c->it[slot] = type_of_handle(hi), c->img[slot] = hi, c->itok[slot] = itk, c->igen[slot] = gen;
        if (check && (type_of_handle(h) != c->tt[slot] || type_of_handle(hi) != c->it[slot]))   // TOTK_SHADER_MEMO=check
            rt_fatal("vk_exec: kept texture types of stage %d slot %d differ from a lookup", st, slot);
        tt[slot] = c->tt[slot], it[slot] = c->it[slot];
    }
    if (locked) vk_texture_unlock();
}

// The answers of stage st for the slots in mask; the types of other slots stay zero.
static void answers_for(VkExec *ex, int st, const uint8_t *ctl, uint32_t mask, GfxShaderAnswers *a) {
    memset(a, 0, sizeof *a);
    if (st == NVN_STAGE_VS || st == NVN_STAGE_FS) pipe_answers(ex, st, a);
    else
        for (int k = 0; k < 3; k++) {
            uint32_t l;
            memcpy(&l, ctl + 0x748 + 4 * k, 4);
            a->local[k] = (uint16_t)(l ? l : 1);
        }
    slot_types(ex, st, mask, a->tex_type, a->img_type);
}

// *present: the program has this stage. Returns NULL when it has not or the translation failed. pending (graphics
// stages, vk_pipeline_async_on): a shader not translated yet is queued and NULL returned with *pending = 1. await: a
// shader queued earlier is waited for (gfx_shader_await) instead.
static _Thread_local int sf_mvprev;   // shader_for asks for the vertex shader's last-frame variant (per-object motion)
// Chunks of one submission note their scene draws for DLSS's motion one at a time: the list, its memos and the
// last-frame block tables (vk_mvprev.c, vk_mvsurvey.c) are shared; vk_mvobj_execute reads the list once the chunks
// before DLSS's evaluation are recorded (vk_exec.c run_job).
static PlatMutex mo_lock = PLAT_MUTEX_INIT;

// A stage's lookup inputs (shader_key) and the lookup (shader_find); shader_for does both. prepare_draw makes both
// stages' keys before either lookup, so the fragment stage's table set, a cold line, loads while the vertex stage's
// lookup runs.
typedef struct {
    const uint8_t *ctl, *code;
    uint32_t len;
    int prog, present;   // prog: a program is bound; present: it has the stage
    uint64_t serial, h;
    ShaderEnt *set;      // NULL without a serial
    GfxShaderAnswers a;
} ShaderKey;

static void shader_key(VkExec *ex, int st, ShaderKey *k) {
    VkExecDraw *D = ex->draw;
    k->prog = ex->prog != NULL, k->present = 0, k->set = NULL, k->h = 0;
    if (!ex->prog) return;
    k->serial = prog_serial(ex);
    if (vk_drawcut && k->serial != ex->prog->serial && shader_memo_on() == 2)   // TOTK_SHADER_MEMO=check
        warn_once(W_PROGRAM_SET, "program %llu was set again after its bind: draws recorded before keep its stages",
                  (unsigned long long)k->serial);
    if (vk_drawrest && st == NVN_STAGE_VS && k->serial) __builtin_prefetch(&D->slotm[slotm_idx(k->serial, NVN_STAGE_FS)]);
    if (!prog_stage(ex, st, &k->ctl, &k->code, &k->len, NULL)) return;
    k->present = 1;
    answers_for(ex, st, k->ctl, slot_mask_of(D, k->serial, st), &k->a);
    k->a.mvprev = (uint8_t)(sf_mvprev && st == NVN_STAGE_VS);
    if (k->serial) {
        k->h = (k->serial * 0x9E3779B97F4A7C15ull ^ (uint64_t)st) ^ nvn_hm_hash(&k->a, sizeof k->a);   // a is zero-padded
        k->set = D->shader_tab[(k->h ^ k->h >> 29) & (SHADER_SETS - 1)];
        const char *e = (const char *)&k->set[0];   // the most recently used way, where most lookups end
        if (vk_drawrest)
            __builtin_prefetch(e), __builtin_prefetch(e + 64), __builtin_prefetch(e + 128), __builtin_prefetch(e + sizeof *k->set - 1);
    }
}

// *missed: the table had no entry and the shader was looked up or translated (its side effects may change another
// stage's key).
static const GfxShader *shader_find(VkExec *ex, int st, ShaderKey *k, int *present, int *pending, int await, int *missed) {
    VkExecDraw *D = ex->draw;
    *present = 0, *missed = 0;
    if (pending) *pending = 0;
    if (!k->prog) return NULL;
    if (!k->present) {
        wt_learn(k->serial, st, NULL);
        return NULL;
    }
    *present = 1;
    uint64_t serial = k->serial, h = k->h;
    ShaderEnt *set = k->set;
    if (set) {
        for (int w = 0; w < SHADER_WAYS && set[w].used; w++) {
            ShaderEnt *e = &set[w];
            if (e->serial != serial || e->stage != st || (vk_memx_mode == 1 && e->h != h) || MX_NE(&e->a, &k->a, sizeof k->a)) continue;
            if (w) {   // to the front
                ShaderEnt hit = *e;
                memmove(&set[1], &set[0], w * sizeof *set);
                set[0] = hit;
            }
            uint32_t gone = __atomic_load_n(&wt_gone, __ATOMIC_ACQUIRE);   // before the lookup in wt_learn
            if (!vk_drawrest || set[0].wt != gone + 1) {   // again after WT gave an entry up, maybe this one
                wt_learn(serial, st, set[0].s);
                set[0].wt = gone + 1;
            } else if (drawplan_check()) {
                wt_check(serial, st);
            }
            return set[0].s;
        }
    }
    *missed = 1;
    const GfxShaderAnswers *a = &k->a;
    int gs = st == NVN_STAGE_VS ? GFX_STAGE_VS : st == NVN_STAGE_FS ? GFX_STAGE_FS : GFX_STAGE_CS;
    const GfxShader *s = await ? gfx_shader_await(gs, k->ctl, k->code, k->len, a)
                       : pending && (vk_pipeline_async_on() || a->mvprev) ? gfx_shader_get_async(gs, k->ctl, k->code, k->len, a, pending)
                                                            : gfx_shader_get(gs, k->ctl, k->code, k->len, NULL, a);
    if (pending && *pending) return NULL;
    if (s) slot_mask_learn(D, serial, st, s);
    uint32_t gone = __atomic_load_n(&wt_gone, __ATOMIC_ACQUIRE);
    wt_learn(serial, st, s);
    if (!s) warn_once(W_SHADER, "a stage %d shader of program %llu failed to translate: draws with it are skipped", st,
                      (unsigned long long)serial);
    else if (set) {   // in front, the least recently used way drops out
        memmove(&set[1], &set[0], (SHADER_WAYS - 1) * sizeof *set);
        set[0] = (ShaderEnt){.serial = serial, .h = h, .stage = st, .used = 1, .a = *a, .s = s, .wt = gone + 1};
    }
    return s;
}

static const GfxShader *shader_for(VkExec *ex, int st, int *present, int *pending, int await);

// TOTK_DRAWPLAN_CHECK=1: prepare_draw's paired lookups that both found their table entry, against shader_for in order.
static uint64_t sp_checked, sp_bad;
static void shader_pair_check(VkExec *ex, const GfxShader *vs, const GfxShader *fs, int hv, int hf, int wv, int wf) {
    int hv2, hf2, wv2, wf2;
    const GfxShader *v2 = shader_for(ex, NVN_STAGE_VS, &hv2, &wv2, 0), *f2 = shader_for(ex, NVN_STAGE_FS, &hf2, &wf2, 0);
    __atomic_add_fetch(&sp_checked, 1, __ATOMIC_RELAXED);
    if (v2 != vs || f2 != fs || hv2 != hv || hf2 != hf || wv2 != wv || wf2 != wf) __atomic_add_fetch(&sp_bad, 1, __ATOMIC_RELAXED);
}

static const GfxShader *shader_for(VkExec *ex, int st, int *present, int *pending, int await) {
    ShaderKey k;
    int missed;
    shader_key(ex, st, &k);
    return shader_find(ex, st, &k, present, pending, await, &missed);
}

// ---- descriptors

static int nvn_stage_of(int gfx_stage) {
    return gfx_stage == GFX_STAGE_VS ? NVN_STAGE_VS : gfx_stage == GFX_STAGE_FS ? NVN_STAGE_FS : NVN_STAGE_CS;
}

static VkDescriptorBufferInfo zero_info(uint64_t max) {
    return (VkDescriptorBufferInfo){Z.zbuf, 0, max < ZERO_BYTES ? max : ZERO_BYTES};
}

// vk_mem_count, also kept per (class, use) while a graphics build runs (RS).
static void count_use(VkExecDraw *D, int cls, int use, uint64_t n) {
    vk_mem_count(cls, use, n);
    if (D->BI.cur) {
        BiMeta *m = D->BI.cur;
        if (m->n++) m->vol = 1;   // a second count: not kept (one is all a descriptor build makes)
        m->cls = (int16_t)cls, m->use = use, m->bytes = n;
    }
    if (!D->RS.rec) return;
    if (D->RS.frec) {
        int i = 0;
        while (i < D->RS.fncnt && (D->RS.fcnt[i].cls != cls || D->RS.fcnt[i].use != use)) i++;
        if (i < D->RS.fncnt) D->RS.fcnt[i].bytes += n;
        else if (i < (int)(sizeof D->RS.fcnt / sizeof D->RS.fcnt[0])) D->RS.fcnt[D->RS.fncnt++] = (RsCount){cls, use, n};
        else D->RS.fcnt_over = 1;
    }
    for (int i = 0; i < D->RS.ncnt; i++)
        if (D->RS.cnt[i].cls == cls && D->RS.cnt[i].use == use) {
            D->RS.cnt[i].bytes += n;
            return;
        }
    if (D->RS.ncnt < (int)(sizeof D->RS.cnt / sizeof D->RS.cnt[0])) D->RS.cnt[D->RS.ncnt++] = (RsCount){cls, use, n};
    else D->RS.cnt_over = 1;
}

// A buffer descriptor for [addr, addr+size) of guest memory: its backing (a pool's VRAM mirror when it has one) when
// aligned, a copy in transient memory when the backing is host memory with an unaligned offset. 0 when neither works.
// written: the shader stores into it (a mirror's range goes back to guest memory at the end of the submission).
static int bind_range(VkExec *ex, uint64_t addr, uint64_t size, uint64_t align, uint64_t max, int use, int written,
                      VkDescriptorBufferInfo *out) {
    VkExecDraw *D = ex->draw;
    VkMemSpan sp;
    if (!addr || !vk_mem_resolve(addr, 1, &sp)) return 0;
    uint64_t n = size && size < sp.avail ? size : sp.avail;
    if (n > max) n = max;
    if (!n) return 0;
    if (!written && (use == VK_MUSE_UBO || use == VK_MUSE_SSBO) && ub_bind(ex, addr, n, align, out)) {
        count_use(ex->draw, VK_MCLS_SCRATCH, use, n);
        return 1;
    }
    if (sp.offset % align == 0) {
        VK_MEM_USE(sp, n);
        VK_AHEAD_READ(sp, addr, n, use);
        if (written) ub_written(ex, addr, n);
        *out = (VkDescriptorBufferInfo){sp.buffer, sp.offset, n};
        if (written)
            vk_mem_gpu_wrote_shader(&sp, n), vk_usnap_drop_at(addr, n, ex->chunked ? ex->drop_n : 0),
                vk_exec_ub_foreign(ex, addr, n);
        count_use(ex->draw, sp.cls, use, n);
        VK_MEM_BOUND(sp);
        return 1;
    }
    if (sp.alloc) return 0;
    VkBuffer b;
    VkDeviceSize o;
    D->RS.volatile_ = 1;
    if (D->BI.cur) D->BI.cur->vol = 1;
    memcpy(scratch(ex, n, &b, &o), (const void *)(uintptr_t)addr, n);
    vk_mem_count(sp.cls, VK_MUSE_CPU_READ, n);
    vk_mem_count(VK_MCLS_SCRATCH, use, n);
    *out = (VkDescriptorBufferInfo){b, o, n};
    return 1;
}

static void c0_table(uint8_t *at, const p_bind_buf b[16]) {
    for (int r = 0; r < 16; r++) {
        uint64_t a = b[r].addr;
        uint32_t n = (uint32_t)b[r].size;
        memcpy(at + 16 * r, &a, 8);
        memcpy(at + 16 * r + 8, &n, 4);
    }
}

// The driver constant bank c0 as GLSLC-compiled shaders read it. Storage-buffer tables {u64 address, u32 size} every
// 16 bytes at 0x110 (vertex), 0x510 (fragment), 0x310 (compute): Ryujinx's GlobalToStorage fallback loads each
// candidate base from here and compares the global pointer against it. Compute: dispatch size at 0x200, the uniform
// buffer table at 0x210 + 16 r. Graphics: the largest point size (Maxwell's limit, GLSLC clamps gl_PointSize to it) at
// 0x610, the base instance at 0x644. Other stages: zeros. Unbound slots read zero, since the replay keeps them zero.
// Layout: nxnative dm/gfx/nvn/nvn_mtl.m (MIT).
void vk_c0_fill(uint8_t bank[VK_C0_BYTES], int stage, const p_bind_buf ssbo[16], const p_bind_buf ubo[16],
                const uint32_t dispatch[3], uint32_t base_instance) {
    memset(bank, 0, VK_C0_BYTES);
    int base = stage == NVN_STAGE_VS ? 0x110 : stage == NVN_STAGE_FS ? 0x510 : stage == NVN_STAGE_CS ? 0x310 : -1;
    if (base < 0) return;
    c0_table(bank + base, ssbo);
    if (stage == NVN_STAGE_CS) {
        memcpy(bank + 0x200, dispatch, 12);
        c0_table(bank + 0x210, ubo);
        return;
    }
    const float max_point = 2047.0f;
    memcpy(bank + 0x610, &max_point, 4);
    memcpy(bank + 0x644, &base_instance, 4);
}

static int c0_on(void) {   // TOTK_FIX_C0=0: c0 reads zeros instead of the driver constants
    static int on = -1;
    if (on < 0) {
        on = cfg_bool("TOTK_FIX_C0");
    }
    return on;
}

// Graphics draws often switch back and forth between base instances. Their c0 banks
// are immutable for the life of the recording's scratch (cb_res). Unlike compute c0,
// no indirect-dispatch copy can patch these bytes. Keep the full storage table as
// well as the instance, since vk_c0_fill reads it even for unbound slots.
static VkDescriptorBufferInfo c0_graphics(VkExec *ex, int st, int k) {
    typedef struct {
        uint64_t serial;
        uint32_t instance;
        VkDescriptorBufferInfo range;
        const uint8_t *mapped;
        p_bind_buf ssbo[16];
    } Bank;
    static Bank cache[2][128];
    VkExecDraw *D = ex->draw;
    uint32_t instance = D->c0_binst;
    Bank *b = &cache[k][instance & (sizeof cache[k] / sizeof cache[k][0] - 1)];
    int hit = b->serial == D->cur->serial && b->instance == instance && b->range.buffer &&
              MX_EQ(b->ssbo, ex->ssbo[st], sizeof b->ssbo);
    if (!hit) {
        CC0.misses++;
        uint8_t bytes[VK_C0_BYTES];
        vk_c0_fill(bytes, st, ex->ssbo[st], ex->ubo[st], D->c0_dim, instance);
        uint8_t *p = scratch(ex, sizeof bytes, &b->range.buffer, &b->range.offset);
        MX_CPY(p, bytes, sizeof bytes);
        b->mapped = p;
        b->range.range = sizeof bytes;
        b->serial = D->cur->serial;
        b->instance = instance;
        MX_CPY(b->ssbo, ex->ssbo[st], sizeof b->ssbo);
    } else {
        CC0.hits++;
        if (UL.cur != 3) return b->range;
        uint8_t bytes[VK_C0_BYTES];
        vk_c0_fill(bytes, st, ex->ssbo[st], ex->ubo[st], D->c0_dim, instance);
        if (memcmp(b->mapped, bytes, sizeof bytes))
            rt_fatal("vk_exec: cached graphics constants differ from a fresh c0 bank");
    }
    return b->range;
}

// The ordinary path keeps just the last scratch range per shader stage; a bank equal to the stage's previous one
// reuses its range, so it costs no copy.
static VkDescriptorBufferInfo c0_info(VkExec *ex, int st) {
    VkExecDraw *D = ex->draw;
    int k = st == NVN_STAGE_VS ? 0 : st == NVN_STAGE_FS ? 1 : 2;
    // vk_c0_fill reads the storage slots, and the uniform slots and dispatch size for compute or the base instance for
    // graphics: equal inputs give the same bank, so neither the fill nor the 2 KiB compare is needed.
    if (st == NVN_STAGE_VS || st == NVN_STAGE_FS) {
        if (!ex->chunked && UL.cur) return c0_graphics(ex, st, k);
        if (D->B.c0_valid[k] && D->B.c0_in[k].binst == D->c0_binst &&
            MX_EQ(D->B.c0_in[k].ssbo, ex->ssbo[st], sizeof D->B.c0_in[k].ssbo))
            return (VkDescriptorBufferInfo){D->B.c0_buf[k], D->B.c0_off[k], VK_C0_BYTES};
        MX_CPY(D->B.c0_in[k].ssbo, ex->ssbo[st], sizeof D->B.c0_in[k].ssbo);
        D->B.c0_in[k].binst = D->c0_binst;
    } else {
        typeof(D->B.c0_in[0]) in;
        memset(&in, 0, sizeof in);
        memcpy(in.ssbo, ex->ssbo[st], sizeof in.ssbo);
        memcpy(in.ubo, ex->ubo[st], sizeof in.ubo), memcpy(in.dim, D->c0_dim, sizeof in.dim);
        if (D->B.c0_valid[k] && MX_EQ(&in, &D->B.c0_in[k], sizeof in))
            return (VkDescriptorBufferInfo){D->B.c0_buf[k], D->B.c0_off[k], VK_C0_BYTES};
        D->B.c0_in[k] = in;
    }
    uint8_t tmp[VK_C0_BYTES];
    vk_c0_fill(tmp, st, ex->ssbo[st], ex->ubo[st], D->c0_dim, D->c0_binst);
    if (!D->B.c0_valid[k] || MX_NE(tmp, D->B.c0[k], VK_C0_BYTES)) {
        MX_CPY(scratch(ex, VK_C0_BYTES, &D->B.c0_buf[k], &D->B.c0_off[k]), tmp, VK_C0_BYTES);
        MX_CPY(D->B.c0[k], tmp, VK_C0_BYTES);
        D->B.c0_valid[k] = 1;
    }
    return (VkDescriptorBufferInfo){D->B.c0_buf[k], D->B.c0_off[k], VK_C0_BYTES};
}

// The buffer range limits, read once: the device's properties are a cold cache line on every binding of every draw.
static struct { uint64_t ubo_max, ubo_align, sbo_max, sbo_align; } LIM;

static void limits_init(void) {
    const VkPhysicalDeviceLimits *l = &vk_ctx()->props.limits;
    LIM.ubo_align = l->minUniformBufferOffsetAlignment, LIM.sbo_max = l->maxStorageBufferRange;
    LIM.sbo_align = l->minStorageBufferOffsetAlignment;
    __atomic_store_n(&LIM.ubo_max, l->maxUniformBufferRange, __ATOMIC_RELEASE);
}

// Per-object motion (section at the end): while it records a draw again, these replace the uniform bindings of the
// vertex stage's slots 18-20 (last frame's camera, bones and place) and the fragment stage's slot 3 (its parameters).
// Per thread: the other chunks' draws go on meanwhile and keep their own bindings.
static _Thread_local int mo_ovr_on;
static _Thread_local VkDescriptorBufferInfo mo_ovr[2][32];   // [vertex, fragment][slot]; buffer 0: not replaced

// ---- TOTK_USNAP_BINDS (1 default, 0, ab, check; read per submission by vk_usnap.c, vk.h vk_usnap_binds)
// A uniform build (ubo_info, slots 3..20) without the two lookups that depend only on the bound address and on state
// the submission changes rarely:
// - the snapshot copy: the region of each uniform bind of the submission comes from the snapshot build, which probes
//   the regions' direct index for every bind of the submit's list in one loop (vk_usnap.c binds_build). The replay
//   walks the same list in the same order: at each OP_BIND_UBO the next entry must hold the bind's address, else the
//   list is left for the rest of the submission (ub_cursor). The slot keeps that region (UbSlot.reg), and ubo_info
//   passes it to vk_usnap_find_reg, which is vk_usnap_find without its index probe; the index is built once per
//   submission, so the region is the one the probe would find.
// - the overlay scan: ub_bind's "no overlay touches this binding" holds while the overlay list keeps its generation
//   (OV.gen, bumped by every change of the list and with each new submission) and the binding its address and size;
//   the slot keeps the last such answer (UbSlot.ovgen, ovfence) and ub_bind is not called again.
// Neither in a chunk of a chunked replay (the scan's state, per-op drops). check: both lookups as before, compared
// with what the slot keeps; the differences and the counts go to the log (ubx_log).
static struct { uint64_t frame, frames, builds, reg, none, checked, differ, ov_differ, desync, binds; } UBX;

static void ubx_log(void) {
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (f == UBX.frame) return;
    UBX.frame = f;
    if (++UBX.frames % 600) return;
    double k = UBX.builds ? 100.0 / (double)UBX.builds : 0;
    rt_log("usnap binds check: %llu uniform builds, %.1f%% with a kept region, %.1f%% with a kept no-overlay answer; "
           "%llu regions compared, %llu differed, %llu overlays found where the slot kept none; %llu binds walked, "
           "%llu lists out of step", (unsigned long long)UBX.builds, UBX.reg * k, UBX.none * k,
           (unsigned long long)UBX.checked, (unsigned long long)UBX.differ, (unsigned long long)UBX.ov_differ,
           (unsigned long long)UBX.binds, (unsigned long long)UBX.desync);
    UBX.builds = UBX.reg = UBX.none = UBX.binds = 0;
}

static void ubx_differ(int overlay, uint64_t addr, uint64_t n) {
    uint64_t k = overlay ? UBX.ov_differ++ : UBX.differ++;
    if (k < 8)
        rt_log("usnap binds check: uniform binding %#llx+%#llx: %s", (unsigned long long)addr, (unsigned long long)n,
               overlay ? "an overlay holds it where the slot kept none" : "the kept region gives another copy than the lookup");
}

// check, after the lookup gave found and *bi: what the slot's region gives.
static void ubx_check(const UbSlot *u, int r, int none, int found, const VkDescriptorBufferInfo *bi, uint64_t addr,
                      uint64_t n, uint64_t align) {
    ubx_log();
    UBX.builds++, UBX.none += (uint64_t)none;
    if (!r) return;
    UBX.reg++, UBX.checked++;
    VkDescriptorBufferInfo b2;
    int f2 = vk_usnap_peek_reg(u->reg, addr, n, UINT32_MAX, align, &b2);
    if (f2 != found || (found && (b2.buffer != bi->buffer || b2.offset != bi->offset || b2.range != bi->range)))
        ubx_differ(0, addr, n);
}

// OP_BIND_UBO outside a chunk: the next entry of the submission's bind list, its region kept with the slot.
static void ub_cursor(VkExec *ex, const p_bind_buf *b) {
    VkExecDraw *D = ex->draw;
    if (D->UC.fence != ex->fence) {
        VkUsnapBinds l;
        D->UC.ok = vk_usnap_binds(&l);
        D->UC.fence = ex->fence, D->UC.serial = l.serial, D->UC.addr = l.addr, D->UC.reg = l.reg, D->UC.n = l.n;
        D->UC.i = 0, D->UC.mode = l.mode;
    }
    if (!D->UC.ok) return;
    if (D->UC.mode == 3) UBX.binds++;
    uint32_t i = D->UC.i++;
    if (i >= D->UC.n || D->UC.addr[i] != b->addr) {
        D->UC.ok = 0;
        if (UBX.desync++ < 8)
            rt_log("usnap binds: uniform bind %u of submission %llu (%#llx) is not the list's (%u binds): the list is left "
                   "for the rest of the submission", i, (unsigned long long)ex->fence, (unsigned long long)b->addr, D->UC.n);
        return;
    }
    if (b->stage >= 0 && b->stage < 6 && b->index >= 0 && b->index < 18) {
        UbSlot *u = &D->US[b->stage][b->index];
        u->raddr = b->addr, u->rserial = D->UC.serial, u->reg = D->UC.reg[i];
    }
}

static VkDescriptorBufferInfo ubo_info(VkExec *ex, int st, int slot) {
    if (mo_ovr_on && (st == NVN_STAGE_VS || st == NVN_STAGE_FS) && slot >= 0 && slot < 32 && mo_ovr[st][slot].buffer)
        return mo_ovr[st][slot];
    if (!__atomic_load_n(&LIM.ubo_max, __ATOMIC_ACQUIRE)) limits_init();
    uint64_t max = LIM.ubo_max, align = LIM.ubo_align;
    VkDescriptorBufferInfo bi;
    if (slot == 0 && c0_on()) return c0_info(ex, st);
    if (slot == 1 && ex->prog) {   // compiler constants stored after the shader code
        const uint8_t *ctl, *code;
        uint32_t len, c1;
        if (prog_stage(ex, st, &ctl, &code, &len, &c1)) {
            if (c1 < len && bind_range(ex, (uint64_t)(uintptr_t)code + c1, len - c1, align, max, VK_MUSE_UBO, 0, &bi))
                return bi;
        }
    } else if (slot >= 3 && slot - 3 < 18) {
        const p_bind_buf *b = &ex->ubo[st][slot - 3];
        VkExecDraw *D = ex->draw;
        // TOTK_USNAP_BINDS (ub_cursor): this submission's side; never in a chunk
        int um = !ex->chunked && D->UC.fence == ex->fence ? D->UC.mode : 0;
        UbSlot *u = um && st < 6 ? &D->US[st][slot - 3] : NULL;
        uint64_t n = b->size < max ? b->size : max;
        if (b->size) {
            // ub_bind answers "no overlay" again while the overlay list (OV.gen, OV.fence) and the binding stay
            int none = u && u->ovgen == OV.gen && u->ovfence == ex->fence && u->addr == b->addr && u->size == b->size;
            if (!(none && um == 1)) {
                if (ub_bind(ex, b->addr, n, align, &bi)) {   // updated in this pass
                    if (none) ubx_differ(1, b->addr, n);    // check: the memo said none
                    count_use(D, VK_MCLS_SCRATCH, VK_MUSE_UBO, bi.range);
                    return bi;
                }
                if (u) u->addr = b->addr, u->size = b->size, u->ovgen = OV.gen, u->ovfence = ex->fence;
            }
            // the slot's region only while this submission's list is in step (UC.ok: built, and the walk matched it so
            // far) and the region was taken from it (rserial: vk_usnap_begin bumps the serial for every submission)
            int r = u && D->UC.ok && u->rserial == D->UC.serial && u->raddr == b->addr, found;
            if (r && um == 1) {   // the region the snapshot build gave this bind
                found = vk_usnap_find_reg(u->reg, b->addr, n, UINT32_MAX, align, &bi, &D->usnap_hits);
            } else {
                found = vk_usnap_find(b->addr, n, ex->chunked ? ex->drop_n : UINT32_MAX, align, &bi, &D->usnap_hits);   // as of the submit call
                if (um == 3) ubx_check(u, r, none, found, &bi, b->addr, n, align);
            }
            if (found) {
                count_use(D, VK_MCLS_SCRATCH, VK_MUSE_UBO, bi.range);
                return bi;
            }
        }
        if (bind_range(ex, b->addr, b->size, align, max, VK_MUSE_UBO, 0, &bi)) return bi;
    }
    return zero_info(max);
}

// The NVN slot of a storage binding. Ryujinx numbers a shader's storage buffers in the order it meets them
// (GfxShaderRes.slot); the NVN slot is the entry of the driver constant buffer c0 that holds the buffer's address
// (cbuf_slot 0, handle = word offset): 16-byte entries at byte 0x110 (vertex), 0x510 (fragment) and 0x310 (compute).
// A compute address at c0 0x210..0x30f is uniform block (offset - 0x210) / 16 read as storage: *ubo is set. -1: the
// address is not in c0 (the shader loads it from a user uniform block: ubo_ptr) or the stage has no known table.
// Mapping: MacNativeGames games/totk/tools/totk_xlate/Service.cs:206-222 @ b75be8cf (MIT, Copyright (c) 2026 jhaizhou).
static int ssbo_slot(const GfxShaderRes *r, int st, int *ubo) {
    *ubo = 0;
    if (r->cbuf_slot != 0) return -1;
    int off = r->handle * 4, base = st == NVN_STAGE_VS ? 0x110 : st == NVN_STAGE_FS ? 0x510 : st == NVN_STAGE_CS ? 0x310 : -1;
    if (st == NVN_STAGE_CS && off >= 0x210 && off < 0x310 && (off - 0x210) % 16 == 0) {
        *ubo = 1;
        return (off - 0x210) / 16;
    }
    return base >= 0 && off >= base && off < base + 0x100 && (off - base) % 16 == 0 ? (off - base) / 16 : -1;
}

// 1 when the shader loads the storage buffer's address from a user uniform block (cbuf_slot 3.., NVN uniform slot
// cbuf_slot - 3, byte offset handle * 4). The Depths terrain reads its vertices through one, about 500 draws a frame;
// with a zero buffer they collapse and the ground is missing. MacNativeGames resolves these the same way (NVN_RB_SBUFU,
// games/totk/third_party/d2r_gfx/gfx/nvn/nvn_mtl.m @ b75be8cf).
static int ubo_ptr_res(const GfxShaderRes *r) {
    return r->cbuf_slot >= 3 && r->cbuf_slot - 3 < 18;
}

// The inline uniform updates of the submission being replayed, newest last (a ring of UPD_N). op_update_ub writes them
// into the buffer's GPU copy; guest memory gets them only from the write-back when the submission ends. The terrain
// rewrites its pointer block this way before every draw, all at one address, so ubo_ptr reads the latest update that
// covers the pointer, else memory. Payloads stay in the recorded command buffer for the whole replay.
static void upd_note(VkExec *ex, const p_update_ub *u) {
    VkExecDraw *D = ex->draw;
    if (ex->chunked) {   // the scan listed it
        ex->upd_n++;
        return;
    }
    if (D->UPD.fence != ex->fence) D->UPD.fence = ex->fence, D->UPD.n = 0;
    D->UPD.u[D->UPD.n++ % UPD_N] = (VkExecUpd){u->dst, u->dst + u->size, u->data};
}

// 1 when an update of this submission supplied [a, a+n).
static int upd_read(const VkExec *ex, uint64_t a, void *out, size_t n) {
    VkExecDraw *D = ex->draw;
    const VkExecUpd *u = ex->upd;   // a chunk: the scan's list of the submission, of which upd_n precede this op
    uint32_t cnt = ex->upd_n, mask = UINT32_MAX;
    if (!ex->chunked) {
        if (D->UPD.fence != ex->fence) return 0;
        u = D->UPD.u, cnt = D->UPD.n, mask = UPD_N - 1;
    }
    for (uint32_t i = cnt, end = cnt > UPD_N ? cnt - UPD_N : 0; i-- > end;) {
        const VkExecUpd *e = &u[i & mask];
        if (a >= e->hi || a + n <= e->lo) continue;
        if (a < e->lo || a + n > e->hi) return 0;   // partly covered: memory
        MX_CPY(out, e->data + (a - e->lo), n);
        return 1;
    }
    return 0;
}

// Applies the updates of this submission that touch [a, a+n) onto out, oldest first (ub_bind's merged copies).
static void upd_apply(const VkExec *ex, uint64_t a, uint8_t *out, size_t n) {
    const UpdRing *U = &ex->draw->UPD;
    if (U->fence != ex->fence) return;
    for (uint32_t i = U->n > UPD_N ? U->n - UPD_N : 0; i < U->n; i++) {
        const VkExecUpd *e = &U->u[i % UPD_N];
        uint64_t lo = e->lo > a ? e->lo : a, hi = e->hi < a + n ? e->hi : a + n;
        if (lo < hi) MX_CPY(out + (lo - a), e->data + (lo - e->lo), hi - lo);
    }
}

// That address as the bound block holds it at this point of the replay; 0 when the block is unbound or too short. The
// block has no size field.
static uint64_t ubo_ptr(const VkExec *ex, int st, const GfxShaderRes *r) {
    const p_bind_buf *u = &ex->ubo[st][r->cbuf_slot - 3];
    uint64_t off = (uint64_t)r->handle * 4, a = 0;
    VkMemSpan sp;
    if (!u->addr || u->size < off + 8 || upd_read(ex, u->addr + off, &a, 8)) return a;
    if (vk_mem_resolve(u->addr + off, 8, &sp)) memcpy(&a, (const void *)(uintptr_t)(u->addr + off), 8);
    return a;
}

// The binding a storage buffer resource names at this point of the replay, NULL when it names none. *ubo: a compute
// shader's uniform binding; up holds the binding of an address read from a uniform block (size 0: up to the end of
// the backing).
static const p_bind_buf *ssbo_bound(const VkExec *ex, int st, const GfxShaderRes *r, p_bind_buf *up, int *ubo) {
    int slot = ssbo_slot(r, st, ubo);
    if (slot >= 0 && slot < 16) return *ubo ? &ex->ubo[st][slot] : &ex->ssbo[st][slot];
    if (!ubo_ptr_res(r)) return NULL;
    up->addr = ubo_ptr(ex, st, r);
    return up;
}

// vk_caps.c: shaders translated for sbuf_align address the buffer from its address rounded down to it.
static uint64_t sbuf_lead(uint64_t addr) { return vk_caps.sbuf_align ? addr & (vk_caps.sbuf_align - 1) : 0; }

static VkDescriptorBufferInfo ssbo_info(VkExec *ex, int st, const GfxShaderRes *r, int written) {
    if (!__atomic_load_n(&LIM.ubo_max, __ATOMIC_ACQUIRE)) limits_init();
    uint64_t max = LIM.sbo_max, align = LIM.sbo_align;
    VkDescriptorBufferInfo bi;
    int ubo;
    p_bind_buf up = {0};
    const p_bind_buf *b = ssbo_bound(ex, st, r, &up, &ubo);
    if (b) {
        uint64_t lead = sbuf_lead(b->addr);
        if (bind_range(ex, b->addr - lead, b->size ? b->size + lead : 0, align, max, ubo ? VK_MUSE_UBO : VK_MUSE_SSBO,
                       written, &bi)) {
            if (written && bi.buffer != VK_NULL_HANDLE) note_written(ex, b->addr - lead, bi.range);
            return bi;
        }
        if (b->addr) warn_once(W_SSBO_ALIGN, "storage buffer %#llx is not backed or not aligned: a zero buffer is bound",
                               (unsigned long long)b->addr);
    } else {
        warn_once(W_SSBO_SLOT, "a storage buffer whose address is at c%d+%#x (stage %d) is not replayed: a zero buffer is bound",
                  r->cbuf_slot, r->handle * 4, st);
    }
    return zero_info(max);
}

int vk_exec_draw_writes(const VkExec *s, int dispatch, uint64_t (*out)[2], int max) {
    if (!s->prog) return 0;
    static const int gfx[] = {NVN_STAGE_VS, NVN_STAGE_FS}, cs[] = {NVN_STAGE_CS};
    const int *st = dispatch ? cs : gfx, nst = dispatch ? 1 : 2;
    const GfxShader *sh[2];
    for (int i = 0; i < nst; i++)
        if (!wt_find(prog_serial(s), st[i], &sh[i])) return -1;
    if (!__atomic_load_n(&LIM.ubo_max, __ATOMIC_ACQUIRE)) limits_init();
    int n = 0;
    for (int i = 0; i < nst; i++) {
        const GfxShaderRes *r;
        int nr = sh[i] ? gfx_shader_resources(sh[i], GFX_RES_SSBO, &r) : 0;
        for (int j = 0; j < nr; j++) {
            int ubo;
            p_bind_buf up = {0};
            const p_bind_buf *b = (r[j].flags & 1) ? ssbo_bound(s, st[i], &r[j], &up, &ubo) : NULL;
            VkMemSpan sp;
            if (!b || !b->addr) continue;
            uint64_t lead = sbuf_lead(b->addr), addr = b->addr - lead, size = b->size ? b->size + lead : 0;
            if (!vk_mem_resolve(addr, 1, &sp)) continue;
            uint64_t len = size && size < sp.avail ? size : sp.avail;   // as bind_range binds it
            if (len > LIM.sbo_max) len = LIM.sbo_max;
            if (!len) continue;
            if (n == max) return -1;
            out[n][0] = addr, out[n][1] = len, n++;
        }
    }
    return n;
}

// ---- feedback loops (maxwell.md 1.9, vk.h VkCtx.feedback)
// TotK's G-buffer and terrain shaders sample targets of the pass that renders them, at their own pixel, after earlier
// draws of the pass wrote them (albedo, normals, R32F linear depth). Maxwell reads see those writes; in Vulkan the read
// is undefined without a barrier, and on the RX 9070 it showed as dark screen-aligned blocks on the island ground
// and hid Tulin's sage spirit. Before a draw whose fragment shader samples an attachment of
// the open pass that a draw or clear of the pass wrote since the pass began or the last barrier:
// - VK_FEEDBACK_LAYOUT: the image is learned (VkTexImage.fb_learned; it has the feedback usage since its creation), the
//   pass restarts once with it in ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT, and from then on its passes attach it in that
//   layout, its descriptors carry that layout, the draws that sample it use a pipeline with the feedback flag
//   (VkPipeState.feedback) and a by-region barrier precedes such a draw.
// - VK_FEEDBACK_RESTART: the pass ends and restarts behind the full barrier (vk_exec_pass_begin).
static int in_fbl(const VkExec *ex, VkImage img) {
    for (int i = 0; i < ex->nfbl; i++)
        if (ex->fbl_img[i] == img) return 1;
    return 0;
}


static SubRange sub_of(const VkTexImage *img, const view_t *v, int hv) {
    SubRange r = {img->image, 0, img->levels, 0, img->layers};
    if (hv && v->set_levels) r.l0 = v->base_level, r.l1 = v->base_level + (v->nlevels ? v->nlevels : img->levels);
    if (hv && v->set_layers) r.a0 = v->min_layer, r.a1 = v->min_layer + (v->nlayers ? v->nlayers : img->layers);
    return r;
}

// Attachment slots of the open pass (bit 8 depth) whose subresource r covers.
static uint32_t attached_as(const VkExec *ex, const SubRange *r) {
    uint32_t m = 0;
    if (!r->image) return 0;
    for (uint32_t i = 0; i < 9; i++) {
        const VkExecTarget *t = i < 8 ? &ex->color[i] : &ex->depth;
        if ((i < 8 && i >= ex->pass_ncolor) || t->image != r->image) continue;
        if (t->level < r->l0 || t->level >= r->l1) continue;
        if (!t->is3d && (t->base_layer + t->layers <= r->a0 || t->base_layer >= r->a1)) continue;
        m |= 1u << i;
    }
    return m;
}

// TOTK_TEX_MEMO (tex_info, feedback_scan): 0 off, 1 on, 2 (=check) computes every hit again and stops on a difference.
static int td_mode(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = cfg_value("TOTK_TEX_MEMO");
        on = !strcmp(e, "check") ? 2 : strcmp(e, "0") != 0;
    }
    return on;
}

// The subresource a texture handle samples, per handle, kept while its slot resolves the same (slot_still): a draw's
// texture bindings change the whole-scan memo below, but the handles they bind were mostly looked up before, in this
// pass or an earlier one. Direct-mapped.
static SubRange sampled_sub(uint64_t h) {   // texture lock held
    view_t v;
    int hv;
    const VkTexImage *img = vk_texture_by_id_locked((int)(h & 0xfffff), &v, &hv);
    return img ? sub_of(img, &v, hv) : (SubRange){0};
}

// Attachments of the open pass the fragment shader fs samples; kept while the shader, the texture bindings and the
// pass stay the same.
static const RsList *rs_list(const VkExec *ex, const VkPipeInfo *info);

// The attachments of the open pass handle h samples (0 for no handle): its subresource from the FM memo while its slot
// resolves the same under gen (slot_still), else a lookup, which takes the texture lock into *locked and fills FM.
static uint32_t fb_handle(VkExec *ex, uint64_t h, uint32_t gen, int memo, int *locked) {
    VkExecDraw *D = ex->draw;
    if (!h) return 0;
    typeof(D->FM[0]) *f = &D->FM[(h * 0x9E3779B97F4A7C15ull) >> 51];
    if (memo && f->h == h && !slot_moves(ex, h) && slot_still(&f->gen, f->tok, h, gen)) {
        if (memo == 2) {
            if (!*locked) vk_texture_lock(), *locked = 1;
            SubRange c = sampled_sub(h);
            if (memcmp(&c, &f->r, sizeof c))
                rt_fatal("vk_exec: feedback memo of handle %#llx differs from a lookup", (unsigned long long)h);
        }
        return attached_as(ex, &f->r);
    }
    uint64_t tok = token_of(h);   // before the lookup
    if (!*locked) vk_texture_lock(), *locked = 1;
    SubRange sr = sampled_sub(h);
    if (tok) *f = (typeof(*f)){.h = h, .tok = tok, .gen = gen, .r = sr};
    else f->h = 0;
    return attached_as(ex, &sr);
}

// TOTK_FB_KEY: delta scans (handles looked up in them), check mode's scans again and the answers that differed
static struct { uint64_t delta, looked, checked, differ; } FKS;

// TOTK_FB_KEY (fk_cur): a scan of the same shader in the same pass under the same slot generation as the last full
// scan (D->FK) looks up only the handles that changed since and takes every other handle's sampled attachments from
// D->FK. What a handle samples depends on nothing else: its subresource under that generation, and attached_as on the
// pass's targets, which stay while the pass does. The tex_serial key above, and TOTK_BIND_INC's keep, scan every handle
// again after a texture bind of a slot the shader reads, though most of its handles stayed. A switch left off records
// nothing. check: decides as on, then scans in full and logs an answer that differs.
// The texture resources of fragment shader fs, from the last program object variant when it holds fs (TOTK_PROG_OBJ):
// the shader's reflection arrays are a cold line on every scan.
static int prog_obj_mode(void);
static int fs_textures(const VkExecDraw *D, const GfxShader *fs, const GfxShaderRes **res) {
    const PoVar *v = D->pv;
    if (!v || !v->vs || v->fs != fs || !prog_obj_mode()) return gfx_shader_resources(fs, GFX_RES_TEX, res);
    if (POS.mode == 3) {
        const GfxShaderRes *r;
        if (gfx_shader_resources(fs, GFX_RES_TEX, &r) != v->nftex || (v->nftex && r != v->ftex)) {
            POS.facts++;
            return gfx_shader_resources(fs, GFX_RES_TEX, res);
        }
    }
    *res = v->ftex;
    return v->nftex;
}

static uint32_t feedback_scan(VkExec *ex, const GfxShader *fs) {
    VkExecDraw *D = ex->draw;
    if (ex->fb_fs == fs && ex->fb_serial == ex->fs_tex_serial && ex->fb_pass == ex->pass_serial) return ex->fb_sampled;
    // TOTK_BIND_INC: the memo holds the last prepared draw's scan (BL.fb_ok) of this shader in this pass, and since then
    // no op changed a fragment texture slot the shader reads (the pipeline's BiMask.ftex) and no slot was registered:
    // a texture bind elsewhere (tex_serial) no longer forces the scan.
    int bim = bind_inc_mode(), keep = 0;
    if (bim && D->B.bi_valid && D->BL.fb_ok && !ex->chunked && ex->fb_fs == fs && D->BL.fs == fs &&
        ex->fb_pass == ex->pass_serial && vk_texture_slots_gen() == D->BL.slots_gen) {
        const BiMask *bm = &rs_list(ex, D->BL.info)->m;
        keep = !(ex->dirt.tex[NVN_STAGE_FS][0] & bm->ftex[0]) && !(ex->dirt.tex[NVN_STAGE_FS][1] & bm->ftex[1]);
        if (keep && bim == 1) {
            ex->fb_serial = ex->fs_tex_serial;
            return ex->fb_sampled;
        }
    }
    uint32_t kept = ex->fb_sampled;
    const GfxShaderRes *res;
    int n = fs_textures(D, fs, &res);
    int memo = td_mode(), locked = 0;
    // TOTK_FB_KEY. Not where TOTK_BIND_INC=check compares its keep (keep set): that compare needs the full scan.
    int fk = !ex->chunked ? __atomic_load_n(&fk_cur, __ATOMIC_RELAXED) : 0, fk_hit = 0;
    uint32_t fk_m = 0;
    if (fk && !keep && D->FK.ok && D->FK.fs == fs && D->FK.pass == ex->pass_serial && D->FK.gen == vk_texture_slots_gen()) {
        uint32_t j = 0;
        for (int r = 0; r < n; r++)
            for (int k = 0; k < (res[r].count ? res[r].count : 1); k++, j++) {
                int slot = res[r].slot + k;
                uint64_t h = slot >= 0 && slot < 128 ? ex->tex[NVN_STAGE_FS][slot] : 0;
                if (h != D->FK.h[j]) D->FK.h[j] = h, D->FK.r[j] = fb_handle(ex, h, D->FK.gen, memo, &locked), FKS.looked++;
                fk_m |= D->FK.r[j];
            }
        if (locked) vk_texture_unlock(), locked = 0;
        FKS.delta++;
        if (fk == 1) {
            ex->fb_fs = fs, ex->fb_serial = ex->fs_tex_serial, ex->fb_pass = ex->pass_serial, ex->fb_sampled = fk_m;
            return fk_m;
        }
        fk_hit = 1;
    }
    uint32_t m = 0, gen = vk_texture_slots_gen();   // before any lookup
    // The full scan's handles for TOTK_FB_KEY, in the order the delta scan walks them; a shader with more than FK_MAX
    // handles, or a chunk, leaves the record invalid.
    if (fk) D->FK.fs = fs, D->FK.gen = gen, D->FK.pass = ex->pass_serial, D->FK.n = 0, D->FK.ok = 1;
    else D->FK.ok = 0;
    // TOTK_DRAWREST: the handles' memo entries, cold lines, requested side by side before the loop waits for each in turn
    if (memo && vk_drawrest)
        for (int r = 0; r < n; r++)
            for (int k = 0; k < (res[r].count ? res[r].count : 1); k++) {
                int slot = res[r].slot + k;
                uint64_t h = slot >= 0 && slot < 128 ? ex->tex[NVN_STAGE_FS][slot] : 0;
                const char *f = (const char *)&D->FM[(h * 0x9E3779B97F4A7C15ull) >> 51];
                if (h) __builtin_prefetch(f), __builtin_prefetch(f + sizeof D->FM[0] - 1);
            }
    for (int r = 0; r < n; r++)
        for (int k = 0; k < (res[r].count ? res[r].count : 1); k++) {
            int slot = res[r].slot + k;
            uint64_t h = slot >= 0 && slot < 128 ? ex->tex[NVN_STAGE_FS][slot] : 0;
            uint32_t a = fb_handle(ex, h, gen, memo, &locked);
            m |= a;
            if (!fk) continue;
            if (D->FK.n < FK_MAX) D->FK.h[D->FK.n] = h, D->FK.r[D->FK.n++] = a;
            else D->FK.ok = 0;
        }
    if (locked) vk_texture_unlock();
    if (keep) {
        D->BC.checked++;
        if (m != kept) bi_mismatch(ex, BIM_FB, "sampled attachments %#x, kept %#x", m, kept);
    }
    if (fk_hit) {   // TOTK_FB_KEY=check
        FKS.checked++;
        if (m != fk_m && FKS.differ++ < 16)
            rt_log("feedback delta check: shader %p in pass %u: the delta scan gives %#x, the full scan %#x",
                   (const void *)fs, ex->pass_serial, fk_m, m);
        if (FKS.checked % 200000 == 0)
            rt_log("feedback delta check: %llu delta scans (%llu handles looked up), %llu scanned again, %llu differed",
                   (unsigned long long)FKS.delta, (unsigned long long)FKS.looked, (unsigned long long)FKS.checked,
                   (unsigned long long)FKS.differ);
    }
    ex->fb_fs = fs, ex->fb_serial = ex->fs_tex_serial, ex->fb_pass = ex->pass_serial, ex->fb_sampled = m;
    return m;
}

// True when face f (0 front, 1 back) can modify stencil under state s and write mask ex->st_wmask[f].
// vk_pipeline.c stencil_op maps values outside 2..8 (including 0 and NVN_STENCIL_OP_KEEP) to VK_STENCIL_OP_KEEP.
static int stencil_writes_face(const VkExec *ex, const VkPipeState *s, int f) {
    if (!s->ds.st || !(ex->st_wmask[f] & 0xff)) return 0;
    uint8_t fail = f ? s->ds.fail_b : s->ds.fail_f;
    uint8_t zpass = f ? s->ds.zpass_b : s->ds.zpass_f;
    uint8_t zfail = f ? s->ds.zfail_b : s->ds.zfail_f;
    return (fail >= 2 && fail <= 8) || (zpass >= 2 && zpass <= 8) || (zfail >= 2 && zfail <= 8);
}

// Before the pipeline lookup of a draw with fragment shader fs: learns and restarts as the mode says. Returns the
// sampled attachments in the feedback layout (the pipeline's feedback flag and feedback_barrier).
static uint32_t feedback_prepare(VkExec *ex, const GfxShader *fs) {
    int mode = vk_ctx()->feedback;
    ex->fb_reads = 0;
    if (mode == VK_FEEDBACK_OFF || !fs || !ex->in_pass) return 0;
    // No attachment written since the last barrier and none in the feedback layout: feedback_prepare does nothing and
    // returns 0, so skip feedback_scan.
    if (!ex->fb_dirty && !ex->fbl_mask) return ex->fb_reads = ~0u, 0;
    uint32_t m = ex->fb_reads = feedback_scan(ex, fs);
    uint32_t d = m & ex->fb_dirty;
    if (d) ex->fr.fb_draws++;
    if (d & ~(mode == VK_FEEDBACK_LAYOUT ? ex->fbl_mask : 0)) {
        if (mode == VK_FEEDBACK_LAYOUT)
            for (uint32_t i = 0; i < 9; i++) {
                const VkExecTarget *t = i < 8 ? &ex->color[i] : &ex->depth;
                if ((d >> i & 1) && t->img && t->img->fb_usage) ((VkTexImage *)t->img)->fb_learned = 1;
            }
        vk_exec_feedback_end(ex);
        vk_exec_pass_begin(ex);   // learned targets now in the feedback layout; the full barrier cleared fb_dirty
        ex->fr.fb_restarts++;
    }
    return mode == VK_FEEDBACK_LAYOUT ? m & ex->fbl_mask : 0;
}

// By-region barrier inside the pass: earlier writes of the attachments in mask (bit 8 depth/stencil) become visible to
// this draw's fragment shader reads. With TOTK_FEEDBACK_NARROW on (off by default), waits only for colour writes when only
// colour targets are requested, and for depth/stencil tests when bit 8 is requested.
static void feedback_barrier(VkExec *ex, uint32_t mask) {
    if (!mask) return;
    static int narrow_mode = -1;
    if (narrow_mode < 0) {
        narrow_mode = rt_knob("FEEDBACK_NARROW", "0");
        rt_log("vk_exec: feedback barriers: %s (TOTK_FEEDBACK_NARROW)",
               narrow_mode == 2 ? "narrow in the B blocks (TOTK_AB)" : narrow_mode ? "narrow" : "full");
    }
    if (!RT_KNOB_ON(narrow_mode)) mask = 0x1ff;
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                           .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                           .dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
    uint32_t covered = 0;
    if (mask & 0xff) {
        mb.srcStageMask |= VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        mb.srcAccessMask |= VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        covered |= 0xff;
    }
    if (mask & 0x100) {
        mb.srcStageMask |= VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        mb.srcAccessMask |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        covered |= 0x100;
    }
    // Gate VK_DEPENDENCY_FEEDBACK_LOOP_BIT_EXT on VK_FEEDBACK_LAYOUT so non-layout callers (anv_vs_barrier under
    // VK_FEEDBACK_RESTART) stay spec-valid (SavageWindRecomp 33b0869, MIT).
    VkDependencyFlags dflags = VK_DEPENDENCY_BY_REGION_BIT;
    if (vk_ctx()->feedback == VK_FEEDBACK_LAYOUT) dflags |= VK_DEPENDENCY_FEEDBACK_LOOP_BIT_EXT;
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .dependencyFlags = dflags,
                           .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(ex->cb, &di);
    ex->recorded++;
    ex->fb_dirty &= ~covered;
    ex->fr.fb_barriers++;
}

// Marks the attachments the draw with state s writes: colour targets with a nonzero effective write mask, depth with
// depth writes or a stencil face whose ops can modify stencil with a nonzero write mask. With fbl nonzero, returns
// every colour target the draw writes (feedback_split needs them); otherwise skips targets already marked and returns 0.
static uint32_t feedback_written(VkExec *ex, const VkPipeState *s, uint32_t fbl) {
    if (vk_ctx()->feedback == VK_FEEDBACK_OFF) return 0;
    if (ex->depth.image && !(ex->fb_dirty & 0x100) &&
        ((s->ds.dt && s->ds.dw) || (ex->pass_stencil && (stencil_writes_face(ex, s, 0) || stencil_writes_face(ex, s, 1)))))
        ex->fb_dirty |= 0x100;
    uint32_t w = 0;
    for (uint32_t i = 0; i < ex->pass_ncolor; i++)
        if (ex->color[i].image && (fbl || !(ex->fb_dirty >> i & 1)) && vk_pipeline_target_wmask(s, (int)i))
            w |= 1u << i;
    ex->fb_dirty |= w;
    return fbl ? w : 0;
}

// ---- feedback within one draw (DAG-layered decal split)
// Hyrule Castle's floor decals blend in the shader (sampling albedo and normal while writing them back with blending
// off and depth writes off). Overlapping pieces inside one indexed draw race across GPU tiles and flicker as 8x8-16x16
// pixel squares swapping tiles and dirt. We weld vertices into connected pieces, build per-piece 3D AABBs (from a
// single-pass local copy of the index buffer, never re-reading live guest memory), and compute each run's overlap DAG
// longest-path layer (vk_feedback_split.h). Non-overlapping interleaved pieces share a layer, so a mesh that needed
// ~1,500 barriers in draw order typically drops to 2-8 layers with a single shared cache across replay workers.
// Boxes alone are far too coarse for ground and rock, which the same shaders draw: neighbouring patches share an edge
// and their boxes meet, so every sky island paid for hundreds of layers without an overlap. TOTK_FEEDBACK_SPLIT_EXACT
// asks whether the surfaces of two pieces with meeting boxes lie on each other (fbs_runs_overlap).
enum { FBS_BATCHED = 1, FBS_EXACT = 2, FBS_BOTH_SIDES = 4 };   // FbsEnt.batched
enum { FBS_SETS = 256, FBS_WAYS = 8, FBS_MAX_VRAM = 16u << 20, FBS_STACK_ENDS = 64 };

typedef struct {
    uint64_t ibuf, vb_addr, vb_size, vb_lo, vb_len, ib_pid, vb_pid;
    uint32_t count, itype, vattr0, vb_stride, batched;
    int32_t base_vertex;
    uint32_t ib_gen, vb_gen, epoch, mem_gen_now;
    uint32_t nruns, nlayers;
    uint32_t *ends;
    VkBuffer reord_buf;
    VmaAllocation reord_alloc;
    VkIndexType reord_type;
    size_t reord_bytes;
    uint64_t last_fence;
} FbsEnt;

typedef struct {
    FbsEnt e[FBS_SETS][FBS_WAYS];
    uint8_t rr[FBS_SETS];
    FbsScratch sc;
    size_t vram_bytes;
    uint64_t considered, hits, misses, single_layer, multi_layer, skipped_layers, oom;
    uint64_t sum_runs, max_runs, sum_layers, max_layers, barriers, reord_cnt;
    uint64_t deferred_cnt;
} FbsCache;

static PlatMutex fbs_lock = PLAT_MUTEX_INIT;
static FbsCache FBS;

typedef struct { VkBuffer buf; VmaAllocation alloc; uint64_t fence; } FbsDead;

static void fbs_drop_locked(FbsEnt *e, FbsDead *dead, int *ndead, int max_dead) {
    if (e->reord_buf) {
        if (FBS.vram_bytes >= e->reord_bytes) FBS.vram_bytes -= e->reord_bytes;
        else FBS.vram_bytes = 0;
        if (dead && *ndead < max_dead) {
            dead[(*ndead)++] = (FbsDead){e->reord_buf, e->reord_alloc, e->last_fence};
        } else {
            VkCtx *c = vk_ctx();
            if (c && c->vma) vmaDestroyBuffer(c->vma, e->reord_buf, e->reord_alloc);
        }
        FBS.reord_cnt--;
    }
    free(e->ends);
    memset(e, 0, sizeof *e);
}

static void fbs_flush_dead(const FbsDead *dead, int ndead) {
    for (int i = 0; i < ndead; i++)
        vk_defer_buffer_until(dead[i].buf, dead[i].alloc, dead[i].fence);
}

void vk_fbs_release(void) {
    plat_mutex_lock(&fbs_lock);
    for (int s = 0; s < FBS_SETS; s++)
        for (int w = 0; w < FBS_WAYS; w++)
            if (FBS.e[s][w].ibuf) fbs_drop_locked(&FBS.e[s][w], NULL, NULL, 0);
    fbs_scratch_free(&FBS.sc);
    FBS.vram_bytes = 0;
    plat_mutex_unlock(&fbs_lock);
}

void vk_fbs_exit_log(void) {
    plat_mutex_lock(&fbs_lock);
    if (FBS.considered) {
        double avg_runs = FBS.misses ? (double)FBS.sum_runs / (double)FBS.misses : 0.0;
        double avg_lay = FBS.multi_layer ? (double)FBS.sum_layers / (double)FBS.multi_layer : 0.0;
        rt_log("vk_exec: feedback_split: considered %llu, hits %llu, misses %llu, single-layer %llu, multi-layer %llu "
               "(skipped >%d layers: %llu, oom %llu), avg runs %.1f (max %llu), avg layers %.1f (max %llu), "
               "barriers %llu, reordered IBs %llu (%llu KiB)",
               (unsigned long long)FBS.considered, (unsigned long long)FBS.hits, (unsigned long long)FBS.misses,
               (unsigned long long)FBS.single_layer, (unsigned long long)FBS.multi_layer, FBS_MAX_LAYERS,
               (unsigned long long)FBS.skipped_layers, (unsigned long long)FBS.oom, avg_runs,
               (unsigned long long)FBS.max_runs, avg_lay, (unsigned long long)FBS.max_layers,
               (unsigned long long)__atomic_load_n(&FBS.barriers, __ATOMIC_RELAXED), (unsigned long long)FBS.reord_cnt,
               (unsigned long long)(FBS.vram_bytes >> 10));
    }
    plat_mutex_unlock(&fbs_lock);
}

static int fbs_evict_vram_locked(size_t need, FbsDead *dead, int *ndead, int max_dead) {
    while (FBS.vram_bytes + need > FBS_MAX_VRAM && *ndead < max_dead) {
        FbsEnt *best = NULL;
        for (int s = 0; s < FBS_SETS; s++)
            for (int w = 0; w < FBS_WAYS; w++) {
                FbsEnt *cand = &FBS.e[s][w];
                if (!cand->reord_buf) continue;
                if (!best || cand->last_fence < best->last_fence) best = cand;
            }
        if (!best) break;
        fbs_drop_locked(best, dead, ndead, max_dead);
    }
    return FBS.vram_bytes + need <= FBS_MAX_VRAM;
}

// Computes per-run 3D AABBs strictly from the local index copy sc->ix[] (guaranteed within [min_v, max_v]).
// Never re-reads live guest index memory. Returns 0 when attribute 0 cannot be safely read from a CPU-imported pool.
// exact: also keeps the triangles' corners and normals for the surface test (sc->tri_pos, tri_nrm, grown by the caller).
static int fbs_run_boxes_bv(const VkExec *ex, const VkExecDraw *D, FbsScratch *sc, uint32_t nruns, int32_t base_vertex,
                            int64_t min_v, int64_t max_v, int exact, float all[6], float *ext, uint32_t ep,
                            uint64_t *vb_lo, uint64_t *vb_len, uint32_t *vb_gen, int *vb_tracked) {
    const VkPipeState *s = &D->B.st;
    va_st va;
    memcpy(&va, &s->vattr[0], sizeof va);
    uint32_t need = fbs_pos_attr_bytes(va.fmt);
    if (!need || va.stream >= 16) return 0;
    uint32_t stride = s->vstream[va.stream].stride;
    if (!stride || s->vstream[va.stream].divisor) return 0;
    const NVNbufferRange *r = &ex->vbuf[va.stream];
    if (!r->address || r->size <= 0) return 0;
    if (!(D->B.vmask & (1u << va.stream)) || !D->B.vpool[va.stream] ||
        D->B.vin[va.stream].address != r->address)
        return 0;
    if (min_v < 0 || max_v < min_v) return 0;
    uint64_t off_lo = (uint64_t)min_v * stride + va.offset;
    uint64_t off_hi = (uint64_t)max_v * stride + va.offset + need;
    if (off_hi < off_lo || off_hi > (uint64_t)r->size || off_hi > D->B.vsz[va.stream]) return 0;
    uint64_t lo = r->address + off_lo, len = off_hi - off_lo;
    if (!vk_mem_host_source(D->B.vpool[va.stream], lo, len)) return 0;
    uint32_t gen = 0;
    int tracked = vk_mem_changed_snap(lo, len, 0, ep, &gen) >= 0;
    uint32_t ntri = sc->run_end[nruns - 1];
    if (!tracked && ntri > FBS_UNWATCHED_TRIS) return 0;
    all[0] = all[1] = all[2] = 1e30f;
    all[3] = all[4] = all[5] = -1e30f;
    const uint32_t *ix = sc->ix;
    const uint8_t *base_ptr = (const uint8_t *)(uintptr_t)(r->address + va.offset);
    for (uint32_t rr = 0, i = 0; rr < nruns; rr++) {
        float *b = sc->box[rr];
        b[0] = b[1] = b[2] = 1e30f;
        b[3] = b[4] = b[5] = -1e30f;
        uint32_t end_i = 3 * sc->run_end[rr];
        for (; i < end_i; i++) {
            int64_t vi = (int64_t)ix[i] + base_vertex;
            float p[3];
            if (!fbs_decode_pos3(base_ptr + (uint64_t)vi * stride, va.fmt, p)) return 0;
            if (exact) memcpy(sc->tri_pos[i / 3][i % 3], p, sizeof p);
            for (int c = 0; c < 3; c++) {
                if (p[c] < b[c]) b[c] = p[c];
                if (p[c] > b[3 + c]) b[3 + c] = p[c];
            }
        }
        for (int c = 0; c < 3; c++) {
            if (b[c] < all[c]) all[c] = b[c];
            if (b[3 + c] > all[3 + c]) all[3 + c] = b[3 + c];
        }
    }
    for (uint32_t t = 0; exact && t < ntri; t++)
        fbs_normal((const float (*)[3])sc->tri_pos[t], sc->tri_nrm[t]);
    *ext = fmaxf(all[3] - all[0], fmaxf(all[4] - all[1], all[5] - all[2]));
    *vb_lo = lo, *vb_len = len, *vb_gen = gen, *vb_tracked = tracked;
    return 1;
}

static int feedback_split_mode(void) {
    static int mode = -1;
    if (mode < 0) {
        mode = rt_knob("FEEDBACK_SPLIT", "1");
        rt_log("vk_exec: G-buffer decal split: %s (TOTK_FEEDBACK_SPLIT)",
               mode == 2 ? "on in the B blocks (TOTK_AB)" : mode ? "on" : "off");
    }
    return mode;
}

static int feedback_split_exact(void) {
    static int mode = -1;
    if (mode < 0) {
        mode = rt_knob("FEEDBACK_SPLIT_EXACT", "1");
        rt_log("vk_exec: G-buffer decal split by %s (TOTK_FEEDBACK_SPLIT_EXACT)",
               mode == 2 ? "surface in the B blocks (TOTK_AB)" : mode ? "surface" : "bounding box");
    }
    return RT_KNOB_ON(mode);
}

// Records an indexed triangle-list draw whose fragment shader samples a colour target it writes with depth writes off
// as DAG-layered sub-draws with in-pass feedback barriers between layers. Returns 0 when left to the caller.
static int feedback_split(VkExec *ex, const p_draw_idx *d, const VkMemSpan *ib_sp, int restart, int ib_bound) {
    VkExecDraw *D = ex->draw;
    if (!D->fb_self || (D->B.st.ds.dt && D->B.st.ds.dw) || d->prim != NVN_DRAW_PRIMITIVE_TRIANGLES ||
        restart || d->instances > 1 || d->count < 6 || (d->count % 3) != 0 ||
        (uint32_t)d->count / 3 > FBS_MAX_TRIS)
        return 0;
    int mode = feedback_split_mode();
    if (!RT_KNOB_ON(mode)) return 0;
    static const uint32_t isize[3] = {1, 2, 4};
    uint32_t ntri = (uint32_t)d->count / 3;
    uint64_t ib_bytes = (uint64_t)d->count * isize[d->itype];
    uint64_t ib_pid = vk_mem_host_source(ib_sp->pool, d->ibuf, ib_bytes);
    if (!ib_pid) return 0;

    int df = D->B.st.ds.df;
    uint32_t batched = D->fb_pos && ex->depth.image && D->B.st.ds.dt &&
                       (df == NVN_DEPTH_FUNC_LESS || df == NVN_DEPTH_FUNC_EQUAL || df == NVN_DEPTH_FUNC_LEQUAL);
    va_st va;
    memcpy(&va, &D->B.st.vattr[0], sizeof va);
    if (batched && fbs_pos_float(va.fmt) && feedback_split_exact())
        batched |= FBS_EXACT | (D->B.st.poly.cull == NVN_FACE_NONE ? FBS_BOTH_SIDES : 0);
    uint32_t vb_stride = va.stream < 16 && !D->B.st.vstream[va.stream].divisor ? D->B.st.vstream[va.stream].stride : 0;
    uint64_t vb_addr = va.fmt && va.stream < 16 && vb_stride ? ex->vbuf[va.stream].address : 0;
    uint64_t vb_size = vb_addr ? (uint64_t)ex->vbuf[va.stream].size : 0;
    void *vb_pool = (vb_addr && (D->B.vmask & (1u << va.stream)) && D->B.vin[va.stream].address == vb_addr)
                        ? D->B.vpool[va.stream]
                        : NULL;
    uint64_t vb_pid = vb_pool ? vk_mem_host_source(vb_pool, vb_addr, 1) : 0;
    uint32_t ep = vk_texture_epoch();
    uint32_t cur_mgn = vk_mem_gen_now();
    uint64_t kh = d->ibuf * 0x9E3779B97F4A7C15ull ^ vb_addr * 0xBF58476D1CE4E5B9ull ^
                  ((uint64_t)(uint32_t)d->count << 32) ^ ((uint64_t)D->B.st.vattr[0] << 16) ^
                  ((uint64_t)vb_stride << 8) ^ (uint64_t)(uint32_t)d->base_vertex ^
                  (uint64_t)d->itype ^ ((uint64_t)batched << 4);
    uint32_t set = (uint32_t)((kh ^ (kh >> 32)) & (FBS_SETS - 1));

    uint32_t stack_ends[FBS_STACK_ENDS];
    uint32_t *ends = stack_ends;
    uint32_t *heap_ends = NULL;
    uint32_t nlayers = 0;
    VkBuffer reord_buf = VK_NULL_HANDLE;
    VkIndexType reord_type = d->itype == NVN_INDEX_TYPE_UNSIGNED_INT ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16;
    FbsDead dead[16];
    int ndead = 0;

    plat_mutex_lock(&fbs_lock);
    FBS.considered++;
    FbsEnt *e = NULL;
    int hit = 0;
    for (int w = 0; w < FBS_WAYS; w++) {
        FbsEnt *cand = &FBS.e[set][w];
        if (cand->ibuf == d->ibuf && cand->vb_addr == vb_addr && cand->vb_size == vb_size &&
            cand->count == (uint32_t)d->count && cand->itype == (uint32_t)d->itype &&
            cand->base_vertex == d->base_vertex && cand->vattr0 == D->B.st.vattr[0] &&
            cand->vb_stride == vb_stride && cand->ib_pid == ib_pid && cand->vb_pid == vb_pid &&
            cand->batched == batched) {
            e = cand;
            break;
        }
    }
    if (e) {
        if (e->vb_len && (!vb_pool || vk_mem_host_source(vb_pool, e->vb_lo, e->vb_len) != e->vb_pid)) {
            hit = 0;
        } else if (e->epoch == ep && e->mem_gen_now == cur_mgn) {
            hit = 1;
        } else {
            uint32_t ig = 0, vg = 0;
            int ic = vk_mem_changed_snap(d->ibuf, ib_bytes, e->ib_gen, ep, &ig);
            int vc = e->vb_len ? vk_mem_changed_snap(e->vb_lo, e->vb_len, e->vb_gen, ep, &vg) : 0;
            if (ic == 0 && vc == 0) {
                e->ib_gen = ig, e->vb_gen = vg, e->epoch = ep, e->mem_gen_now = cur_mgn;
                hit = 1;
            }
        }
    }
    if (hit) {
        FBS.hits++;
        if (ex->fence > e->last_fence) e->last_fence = ex->fence;
        nlayers = e->nlayers;
        reord_buf = e->reord_buf;
        reord_type = e->reord_type;
        if (nlayers >= 2 && nlayers <= FBS_MAX_LAYERS && e->ends) {
            if (nlayers > FBS_STACK_ENDS) {
                heap_ends = malloc(sizeof *heap_ends * nlayers);
                if (!heap_ends) {
                    FBS.oom++;
                    plat_mutex_unlock(&fbs_lock);
                    return 0;
                }
                ends = heap_ends;
            }
            memcpy(ends, e->ends, sizeof *ends * nlayers);
        } else {
            nlayers = 1;
        }
        plat_mutex_unlock(&fbs_lock);
    } else {
        FBS.misses++;
        uint32_t ib_gen = 0;
        int ib_tracked = vk_mem_changed_snap(d->ibuf, ib_bytes, 0, ep, &ib_gen) >= 0;
        if (!ib_tracked && ntri > FBS_UNWATCHED_TRIS) {
            plat_mutex_unlock(&fbs_lock);
            return 0;
        }
        FbsScratch *sc = &FBS.sc;
        int64_t min_v = 0, max_v = 0;
        if (!fbs_copy_indices(sc, (const void *)(uintptr_t)d->ibuf, d->itype, (uint32_t)d->count, d->base_vertex,
                              &min_v, &max_v)) {
            plat_mutex_unlock(&fbs_lock);
            return 0;
        }
        uint32_t nruns = fbs_piece_runs(sc, ntri);
        if (!nruns) {
            FBS.oom++;
            plat_mutex_unlock(&fbs_lock);
            return 0;
        }
        FBS.sum_runs += nruns;
        if (nruns > FBS.max_runs) FBS.max_runs = nruns;

        uint64_t vb_lo = 0, vb_len = 0;
        uint32_t vb_gen = 0;
        int vb_tracked = 1;
        int mono = 1;
        uint32_t *new_ends = NULL;
        VkBuffer new_buf = VK_NULL_HANDLE;
        VmaAllocation new_alloc = NULL;
        size_t new_bytes = 0;
        int cacheable = ib_tracked;

        if (nruns == 1) {
            nlayers = 1;
        } else if (batched) {
            float all[6], ext = 0.0f;
            int exact = (batched & FBS_EXACT) && fbs_ensure_tris(sc, ntri);   // out of memory: the boxes decide
            if ((batched & FBS_EXACT) && !exact) cacheable = 0;
            if (fbs_run_boxes_bv(ex, D, sc, nruns, d->base_vertex, min_v, max_v, exact, all, &ext, ep, &vb_lo,
                                 &vb_len, &vb_gen, &vb_tracked)) {
                float eps = ext > 0.0f ? ext / (float)FBS_EPS_DIV : 0.0f;
                if (eps > 0.0f && eps < 1e-4f) eps = 1e-4f;
                FbsSurface sf = {.touch = eps, .gap = ext / (float)FBS_NEAR_DIV,
                                 .both_sides = (batched & FBS_BOTH_SIDES) != 0, .left = FBS_SURFACE_TESTS};
                nlayers = fbs_layer_runs(sc, nruns, all, eps, exact ? &sf : NULL, &mono);
                if (!nlayers) {
                    FBS.oom++;
                    plat_mutex_unlock(&fbs_lock);
                    return 0;
                }
                if (!vb_tracked) cacheable = 0;
            } else {
                // Positions unreadable or unwatched over limit: fall back to one barrier per run in draw order.
                for (uint32_t r = 0; r < nruns; r++) sc->run_layer[r] = r;
                nlayers = nruns;
                mono = 1;
                vb_lo = 0, vb_len = 0, vb_gen = 0;
            }
        } else {
            for (uint32_t r = 0; r < nruns; r++) sc->run_layer[r] = r;
            nlayers = nruns;
            mono = 1;
        }

        if (nlayers == 1) {
            FBS.single_layer++;
        } else if (nlayers > FBS_MAX_LAYERS) {
            FBS.skipped_layers++;
            nlayers = 1;
        } else {
            new_ends = malloc(sizeof *new_ends * nlayers);
            if (!new_ends || !fbs_build_layers(sc, nruns, nlayers, mono, d->itype, new_ends, &new_bytes)) {
                free(new_ends);
                FBS.oom++;
                plat_mutex_unlock(&fbs_lock);
                return 0;
            }
            if (!mono && new_bytes) {
                if (!fbs_evict_vram_locked(new_bytes, dead, &ndead, 16)) {
                    free(new_ends);
                    plat_mutex_unlock(&fbs_lock);
                    fbs_flush_dead(dead, ndead);
                    return 0;
                }
                VkCtx *c = vk_ctx();
                VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = new_bytes,
                                         .usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT};
                VmaAllocationCreateInfo aci = {.usage = VMA_MEMORY_USAGE_AUTO,
                                               .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                                        VMA_ALLOCATION_CREATE_MAPPED_BIT};
                VmaAllocationInfo ai = {0};
                if (!c || !c->vma || vmaCreateBuffer(c->vma, &bi, &aci, &new_buf, &new_alloc, &ai) != VK_SUCCESS ||
                    !ai.pMappedData) {
                    if (new_buf && c && c->vma) vmaDestroyBuffer(c->vma, new_buf, new_alloc);
                    free(new_ends);
                    FBS.oom++;
                    plat_mutex_unlock(&fbs_lock);
                    fbs_flush_dead(dead, ndead);
                    return 0;
                }
                memcpy(ai.pMappedData, sc->reord, new_bytes);
                vmaFlushAllocation(c->vma, new_alloc, 0, VK_WHOLE_SIZE);
                reord_buf = new_buf;
            }
            FBS.multi_layer++;
            FBS.sum_layers += nlayers;
            if (nlayers > FBS.max_layers) FBS.max_layers = nlayers;
        }

        if (nlayers >= 2) {
            if (nlayers > FBS_STACK_ENDS) {
                heap_ends = malloc(sizeof *heap_ends * nlayers);
                if (!heap_ends) {
                    if (new_buf) {
                        VkCtx *c = vk_ctx();
                        if (c && c->vma) vmaDestroyBuffer(c->vma, new_buf, new_alloc);
                    }
                    free(new_ends);
                    FBS.oom++;
                    plat_mutex_unlock(&fbs_lock);
                    fbs_flush_dead(dead, ndead);
                    return 0;
                }
                ends = heap_ends;
            }
            memcpy(ends, new_ends, sizeof *ends * nlayers);
        }

        FbsDead uncached_dead = {0};
        if (cacheable) {
            if (!e) {
                int w = FBS.rr[set]++ & (FBS_WAYS - 1);
                for (int k = 0; k < FBS_WAYS; k++)
                    if (!FBS.e[set][k].ibuf) { w = k; break; }
                e = &FBS.e[set][w];
            }
            fbs_drop_locked(e, dead, &ndead, 16);
            e->ibuf = d->ibuf, e->vb_addr = vb_addr, e->vb_size = vb_size;
            e->vb_lo = vb_lo, e->vb_len = vb_len, e->ib_pid = ib_pid, e->vb_pid = vb_pid;
            e->count = (uint32_t)d->count, e->itype = (uint32_t)d->itype;
            e->base_vertex = d->base_vertex, e->vattr0 = D->B.st.vattr[0], e->vb_stride = vb_stride;
            e->ib_gen = ib_gen, e->vb_gen = vb_gen, e->epoch = ep, e->mem_gen_now = cur_mgn;
            e->nruns = nruns, e->nlayers = nlayers, e->batched = batched;
            e->ends = new_ends;
            e->reord_buf = new_buf, e->reord_alloc = new_alloc, e->reord_type = reord_type;
            e->reord_bytes = new_bytes, e->last_fence = ex->fence;
            if (new_buf) FBS.vram_bytes += new_bytes, FBS.reord_cnt++;
        } else {
            // Defer after unlock so reord_buf remains valid for vkCmdBindIndexBuffer in this draw.
            if (new_buf) uncached_dead = (FbsDead){new_buf, new_alloc, ex->fence};
            free(new_ends);
        }
        plat_mutex_unlock(&fbs_lock);
        fbs_flush_dead(dead, ndead);
        if (uncached_dead.buf) vk_defer_buffer_until(uncached_dead.buf, uncached_dead.alloc, uncached_dead.fence);
    }

    if (nlayers < 2) {
        free(heap_ends);
        return 0;
    }
    if (reord_buf != VK_NULL_HANDLE) {
        vkCmdBindIndexBuffer(ex->cb, reord_buf, 0, reord_type);
        ex->recorded++;
    } else if (!ib_bound) {
        vkCmdBindIndexBuffer(ex->cb, ib_sp->buffer, ib_sp->offset,
                             d->itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
        ex->recorded++;
    }
    for (uint32_t l = 0, start = 0; l < nlayers; start = ends[l++]) {
        if (l) {
            feedback_barrier(ex, D->fb_self);
            __atomic_fetch_add(&FBS.barriers, 1, __ATOMIC_RELAXED);
        }
        vkCmdDrawIndexed(ex->cb, 3 * (ends[l] - start), 1, 3 * start, d->base_vertex, (uint32_t)d->base_instance);
        ex->recorded++;
    }
    ex->fb_dirty |= D->fb_wr;   // the last layer wrote them after the barrier before it
    if (FBC.on && !ex->chunked && !(ex->fb_dirty & 0x100) &&
        FB.batch.fence == ex->fence && FB.batch.pass == ex->pass_serial &&
        FB.batch.next_draw == ex->fr.draws && FB.batch.n > 1) {
        FB.batch.rect[0] = FB.batch.rect[FB.batch.n - 1];
        FB.batch.n = 1;
    }
    free(heap_ends);
    return 1;
}

static void tex_info_full(VkExec *ex, const GfxShaderRes *r, uint64_t h, int storage, int separate,
                          VkDescriptorImageInfo *out, VkImage *image, const VkTexImage **ti);

// Sampled-texture descriptors per (handle, resource type, separate), kept while nothing they derive from changed: the
// slot's resolution and texture entry (slot_still) and the samplers (vk_sampler_gen); the layout is set again on every
// hit from the images in the feedback layout (in_fbl of the image kept with it). The first binding of a slot in a submission (vk_texture_epoch) still makes the slot lookup
// for its storage check; a re-upload writes the same image, so the descriptor stays. Draws bind the same textures
// thousands of times a frame (15,000 lookups a frame in the monsters fight); a hit skips the slot lookup, the view key
// with its hash probe and the sampler lookup. Storage images, which note their binding per submission, are
// not kept. Direct-mapped; the texture lock only for the lookups (tex_lock). TOTK_TEX_MEMO=0 turns it off; =check computes every hit again and stops
// on a difference.
// The texture lock, taken on the first lookup that needs it (*locked): a memo hit needs none, and the contexts of a
// chunked replay take it from several threads.
static void tex_lock(int *locked) {
    if (!*locked) vk_texture_lock(), *locked = 1;
}

static TexMemo *td_entry(VkExecDraw *D, uint64_t h, uint16_t type, int separate) {
    return &D->TD[(h * 0x9E3779B97F4A7C15ull ^ (uint64_t)type << 7 ^ (uint64_t)separate) >> 51];
}

// The memo entries of a draw's sampled textures (VkPipeInfo.tex_mask), cold lines, requested side by side before
// bind_resources' loop: each tex_info_lookup then finds its entry loaded instead of waiting for it in turn. skip: the
// bindings the draw keeps (TOTK_DRAWTRIM), whose entries it does not read.
static void td_prefetch(VkExec *ex, const VkPipeInfo *info, uint32_t skip) {
    for (uint32_t m = info->tex_mask & ~skip; m; m &= m - 1) {
        const VkPipeBinding *b = &info->bindings[__builtin_ctz(m)];
        int st = nvn_stage_of(b->stage);
        uint32_t cnt = b->count ? b->count : 1;
        for (uint32_t k = 0; k < cnt; k++) {
            int slot = b->rc.slot + (int)k;
            uint64_t h = slot >= 0 && slot < 128 ? ex->tex[st][slot] : 0;
            if (!h) continue;
            const char *e = (const char *)td_entry(ex->draw, h, b->rc.type, b->rc.separate);
            __builtin_prefetch(e), __builtin_prefetch(e + sizeof(TexMemo) - 1);
        }
    }
}

// TOTK_TEXCHK_PUSH: the memo's push fields from the entry img that a full storage check of submission ep just saw
// (texture lock held). No image, an entry never uploaded, a storage past the address limit or over 4 regions: pull.
static void tp_fill(TexMemo *m, const VkTexImage *img, uint32_t ep) {
    uint32_t wg = 0, st = VK_TEXCHK_PULL, r0 = 0, nr = 1;
    uint64_t a, sz;
    if (img) st = (uint32_t)vk_texture_push_base(img, &wg, &a, &sz);
    if (st == VK_TEXCHK_REGIONS && !sz) st = VK_TEXCHK_NONE;   // vk_mem_changed_snap: an empty range never changed
    if (st == VK_TEXCHK_REGIONS) {
        uint64_t lo = a & ~0xfffull, hi = (a + sz + 0xfff) & ~0xfffull;   // the pages make_fresh_snap asks about
        uint64_t q0 = lo >> 21, q1 = (hi - 1) >> 21;
        if (hi > RT_ADDRESS_LIMIT || q1 - q0 > 3) st = VK_TEXCHK_PULL;
        else r0 = (uint32_t)q0, nr = (uint32_t)(q1 - q0 + 1);
    }
    m->wg = wg;
    m->push = st | (nr - 1) << 2 | (ep & 127) << 4 | r0 << 11;
}

// TOTK_TEXCHK_PUSH: whether the memo hit m, bound first in submission ep, may skip its storage check (TPW_SKIP_*), or
// why it may not. m->epoch is still the submission it was bound last in. The liveness rule: a full check when the entry
// was not bound for 64 submissions or its last full check is 64 old; as each skipped binding follows the last by under
// 64, the distance to the last full check stays under 64, and its low 7 bits tell it exactly.
static int tp_decide(const TexMemo *m, uint32_t ep) {
    uint32_t p = m->push, st = p & 3;
    if (st == VK_TEXCHK_PULL) return TPW_PULL;
    if (ep - m->epoch >= 64 || ((ep - (p >> 4)) & 127) >= 64) return TPW_LIVE;
    if (st == VK_TEXCHK_NONE) return TPW_SKIP_NONE;
    int c = vk_mem_snap_clean(p >> 11, ((p >> 2) & 3) + 1, m->wg, ep);
    return c == VK_SNAP_CLEAN ? TPW_SKIP_CLEAN : c == VK_SNAP_UNSNAPPED ? TPW_UNSNAPPED
                                              : c == VK_SNAP_UNTRACKED  ? TPW_UNTRACKED : TPW_WRITTEN;
}

// TOTK_TEXCHK_PUSH=check: push skipped the check of handle h (why) with gdec the newest page generation before the
// decision; today's check runs as tex_info_lookup always ran it. An upload it makes is a push miss when the newest stamp
// on the storage is not newer than gdec, else late: stamped after the decision, which a check at that moment misses too.
static void tp_verify(TexMemo *m, uint64_t h, int why, uint32_t gdec, int *locked) {
    static volatile int32_t logged_miss, logged_late;
    int id = (int)(h & 0xfffff);
    TP.cmp++;
    if (vk_texture_slot_checked(id)) return;
    tex_lock(locked);
    uint32_t u0 = vk_texture_uploads_here();
    const VkTexImage *img = vk_texture_by_id_locked(id, NULL, NULL);
    if (!img || vk_texture_uploads_here() == u0) return;
    uint32_t wg;
    uint64_t a, sz;
    int st = vk_texture_push_base(img, &wg, &a, &sz);
    uint32_t newest = vk_mem_newest(a, sz);
    int late = newest > gdec;
    late ? TP.late++ : TP.missed++;
    if (__atomic_fetch_add(late ? &logged_late : &logged_miss, 1, __ATOMIC_RELAXED) >= (late ? 4 : 8)) return;
    rt_log("texchk check: frame %llu: %s: slot %d texture %#llx (%llu bytes, %ux%u) skipped as %s, today's check "
           "uploaded it; memo generation %u, entry now %u (state %d), newest stamp %u, generation at the decision %u, "
           "regions %u+%u",
           (unsigned long long)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), late ? "late" : "MISSED", id,
           (unsigned long long)a, (unsigned long long)sz, img->width, img->height,
           why == TPW_SKIP_NONE ? "nothing to check" : "clean", m->wg, wg, st, newest, gdec, m->push >> 11,
           ((m->push >> 2) & 3) + 1);
}

// The storage check of a memo hit at the slot's first binding in submission ep (tex_info_lookup): today's
// vk_texture_by_id_locked, which checks the slot's entry once per submission; with TOTK_TEXCHK_PUSH on, only where
// tp_decide finds a reason.
static void td_check(VkExec *ex, TexMemo *m, uint64_t h, uint32_t ep, int *locked) {
    int tp = ex->chunked ? 0 : TP.cur, id = (int)(h & 0xfffff);
    if (tp) {
        uint32_t gdec = tp == 3 ? vk_mem_gen_now() : 0;   // before the decision reads the regions
        int why = tp_decide(m, ep);
        TP.n[why]++;
        if (why <= TPW_SKIP_NONE) {
            if (tp == 3) tp_verify(m, h, why, gdec, locked);
            return;
        }
    }
    // The push fields are kept on push's side only: the off side (A blocks under ab) does exactly today's work, and the
    // first binding on push's side after it finds them stale (liveness) and takes the full check.
    if (!vk_texture_slot_checked(id)) {   // another context may have made it
        tex_lock(locked);
        const VkTexImage *img = vk_texture_by_id_locked(id, NULL, NULL);
        if (tp) tp_fill(m, img, ep);
    } else if (tp) {   // the entry was checked in this submission already: only the liveness moves
        m->push = (m->push & ~(127u << 4)) | (ep & 127) << 4;
    }
}

static void tex_info_lookup(VkExec *ex, const GfxShaderRes *r, uint64_t h, int storage, int separate,
                            VkDescriptorImageInfo *out, int *locked) {
    VkExecDraw *D = ex->draw;
    int td_on = td_mode();
    VkImage image;
    if (!h || storage || !td_on || slot_moves(ex, h))
        return tex_lock(locked), tex_info_full(ex, r, h, storage, separate, out, &image, NULL);
    uint32_t gen = vk_texture_slots_gen(), ep = vk_texture_epoch(), sg = vk_sampler_gen();   // before any lookup
    typeof(D->TD[0]) *m = td_entry(D, h, r->type, separate);
    if (m->valid && m->h == h && m->type == r->type && m->separate == separate && m->sgen == sg &&
        slot_still(&m->gen, m->tok, h, gen)) {
        if (m->epoch != ep) {   // the slot's first binding in this submission: only its storage check is due
            td_check(ex, m, h, ep, locked);
            m->epoch = ep;
        }
        *out = (VkDescriptorImageInfo){m->sampler, m->view,
                                       m->image && ex->nfbl && in_fbl(ex, m->image) ? VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT
                                                                                     : VK_IMAGE_LAYOUT_GENERAL};
        if (td_on == 2) {
            VkDescriptorImageInfo full;
            tex_lock(locked);
            tex_info_full(ex, r, h, storage, separate, &full, &image, NULL);
            if (full.sampler != out->sampler || full.imageView != out->imageView || full.imageLayout != out->imageLayout)
                rt_fatal("vk_exec: texture descriptor memo of handle %#llx type %#x differs from a lookup",
                         (unsigned long long)h, r->type);
        }
        return;
    }
    uint64_t tok = token_of(h);   // before the lookup
    const VkTexImage *ti = NULL;
    tex_lock(locked);
    tex_info_full(ex, r, h, storage, separate, out, &image, &ti);
    *m = (typeof(*m)){.h = h, .tok = tok, .gen = gen, .epoch = ep, .sgen = sg, .type = r->type,
                      .separate = (uint8_t)separate, .valid = 1, .image = image, .sampler = out->sampler,
                      .view = out->imageView};
    if (TP.cur && !ex->chunked) tp_fill(m, ti, ep);   // else push stays 0: VK_TEXCHK_PULL
}

static void tex_info_full(VkExec *ex, const GfxShaderRes *r, uint64_t h, int storage, int separate,
                          VkDescriptorImageInfo *out, VkImage *image, const VkTexImage **ti) {
    int ms = (r->type & 0x200) != 0;
    *image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler samp = VK_NULL_HANDLE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL;
    if (h) {
        view_t v;
        int hv;
        const VkTexImage *img = vk_texture_by_id_locked((int)(h & 0xfffff), &v, &hv);
        if (ti) *ti = img;
        if (img) view = get_view(ex, img, &v, hv, r->type, storage), *image = img->image;
        if (img && storage) vk_texture_storage_bound_locked(img);
        if (img && !storage && ex->nfbl && in_fbl(ex, img->image)) layout = VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT;
        if (!storage && !separate) {
            // A depth texture sampled without a compare reads one texel on the Switch, whatever the sampler's filter:
            // blending neighbouring depths puts reconstructed positions in mid-air at object edges (shadow masks).
            int sid = (int)(h >> 20 & 0xfff);
            int point = img && (img->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) && !(r->type & 0x400) &&
                        vk_exec_view_aspect(img, &v, hv) != VK_IMAGE_ASPECT_STENCIL_BIT;
            samp = point ? vk_sampler_point_by_id_locked(sid) : vk_sampler_by_id_locked(sid);
        }
    }
    if (!view) {
        int di = dummy_index(res_view_type(r->type), ms);
        view = storage ? storage_dummy(di, r->format) : Z.img[di].view;
    }
    if (!samp) samp = r->type & 0x400 ? Z.samp_shadow : Z.samp;
    *out = (VkDescriptorImageInfo){separate || storage ? VK_NULL_HANDLE : samp, view, layout};
}

// ---- depth twins: colour images under a compare sampler in a compute shader
// TotK's compute passes sample an R32_SFLOAT texture through a shadow sampler. Maxwell compares any single-channel
// float or unorm texel; Vulkan only formats with SAMPLED_IMAGE_DEPTH_COMPARISON (VUID-vkCmdDispatch-None-06479), which
// AMD's drivers do not give R32_SFLOAT, so the result there is undefined. Such an image gets a depth twin of the same
// size and bits (R32_SFLOAT -> D32_SFLOAT, R16_UNORM -> D16_UNORM), copied through a buffer right before each dispatch
// that samples it (a dispatch is outside any render pass), and the dispatch samples the twin. Draws keep the colour
// image: a copy cannot go inside their pass. Design: Savage Wind Recomp runtime/nvn/vulkan/exec.c depth_twin_update
// (https://github.com/Revivedx/SavageWindRecomp, MIT); the code is ours. TOTK_DEPTH_TWIN=0: off.
#define TWINS 8
typedef struct { VkImage src, img; VmaAllocation mem; VkImageView view[2]; uint32_t w, h, layers; VkFormat fmt; } Twin;
static PlatMutex twin_lock = PLAT_MUTEX_INIT;   // the table and the copy buffer: contexts recording chunks share them
static Twin twins[TWINS];
static unsigned twin_next;
static VkBuffer twin_buf;
static VmaAllocation twin_buf_mem;
static VkDeviceSize twin_buf_cap;

static void twin_free(void *arg) {   // completion thread, after the last submission that may sample it
    Twin *t = arg;
    VkCtx *c = vk_ctx();
    for (int k = 0; k < 2; k++)
        if (t->view[k]) vkDestroyImageView(c->device, t->view[k], NULL);
    vmaDestroyImage(c->vma, t->img, t->mem);
    free(t);
}

typedef struct { VkBuffer buf; VmaAllocation mem; } TwinBuf;
static void twin_buf_free(void *arg) {   // completion thread, after the last submission that may copy through it
    TwinBuf *b = arg;
    vmaDestroyBuffer(vk_ctx()->vma, b->buf, b->mem);
    free(b);
}

static VkFormat twin_format(const VkTexImage *img) {
    static int on = -1;
    if (on < 0) on = rt_knob("DEPTH_TWIN", "1");
    if (!on || (img->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) || img->samples > 1 || img->depth > 1) return VK_FORMAT_UNDEFINED;
    VkFormat df = img->format == VK_FORMAT_R32_SFLOAT ? VK_FORMAT_D32_SFLOAT
                : img->format == VK_FORMAT_R16_UNORM  ? VK_FORMAT_D16_UNORM : VK_FORMAT_UNDEFINED;
    if (!df) return df;
    static int compares[2] = {-1, -1};   // per source format: the driver compares it as it is
    int i = df == VK_FORMAT_D16_UNORM;
    if (compares[i] < 0) {
        VkFormatProperties3 p3 = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
        VkFormatProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext = &p3};
        vkGetPhysicalDeviceFormatProperties2(vk_ctx()->phys, img->format, &p2);
        compares[i] = (p3.optimalTilingFeatures & VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT) != 0;
        rt_log("vk_exec: %s under a compare sampler: %s", i ? "R16_UNORM" : "R32_SFLOAT",
               compares[i] ? "compared by the driver" : "sampled through a depth twin in compute passes");
    }
    return compares[i] ? VK_FORMAT_UNDEFINED : df;
}

static void twins_release(VkCtx *c) {
    for (int i = 0; i < TWINS; i++) {
        for (int k = 0; k < 2; k++)
            if (twins[i].view[k]) vkDestroyImageView(c->device, twins[i].view[k], NULL);
        if (twins[i].img) vmaDestroyImage(c->vma, twins[i].img, twins[i].mem);
    }
    memset(twins, 0, sizeof twins);
    if (twin_buf) vmaDestroyBuffer(c->vma, twin_buf, twin_buf_mem);
    twin_buf = VK_NULL_HANDLE, twin_buf_mem = NULL, twin_buf_cap = 0;
}

// The twin of img holding img's current texels, the copies recorded into ex->cb; NULL when img needs none or it cannot
// be made.
static Twin *twin_update(VkExec *ex, const VkTexImage *img) {
    VkFormat df = twin_format(img);
    if (!df) return NULL;
    VkCtx *c = vk_ctx();
    uint32_t bpp = df == VK_FORMAT_D32_SFLOAT ? 4 : 2, layers = img->layers ? img->layers : 1;
    VkDeviceSize bytes = (VkDeviceSize)img->width * img->height * layers * bpp;
    if (bytes > (64u << 20)) return NULL;
    if (bytes > twin_buf_cap) {   // one copy buffer, grown; the old one goes after the submission being recorded
        VkDeviceSize want = twin_buf_cap ? twin_buf_cap * 2 : 1u << 16;
        while (want < bytes) want *= 2;
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = want,
                                 .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        VkBuffer nb;
        VmaAllocation nm;
        if (vmaCreateBuffer(c->vma, &bi, &ai, &nb, &nm, NULL) != VK_SUCCESS) return NULL;
        if (twin_buf) {
            TwinBuf *old = malloc(sizeof *old);
            if (!old) rt_fatal("vk: out of memory (depth twin)");
            *old = (TwinBuf){twin_buf, twin_buf_mem};
            vk_completion_add_free(vk_sync_issued() + 1, twin_buf_free, old);
        }
        twin_buf = nb, twin_buf_mem = nm, twin_buf_cap = want;
    }
    Twin *t = NULL;
    for (int i = 0; i < TWINS && !t; i++)
        if (twins[i].img && twins[i].src == img->image && twins[i].w == img->width && twins[i].h == img->height &&
            twins[i].layers == layers && twins[i].fmt == df)
            t = &twins[i];
    if (!t) {
        t = &twins[twin_next++ % TWINS];
        if (t->img) {   // the submission being recorded may still sample the replaced twin
            Twin *old = malloc(sizeof *old);
            if (!old) rt_fatal("vk: out of memory (depth twin)");
            *old = *t;
            vk_completion_add_free(vk_sync_issued() + 1, twin_free, old);
        }
        *t = (Twin){.src = img->image, .w = img->width, .h = img->height, .layers = layers, .fmt = df};
        VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = df,
                                .extent = {img->width, img->height, 1}, .mipLevels = 1, .arrayLayers = layers,
                                .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateImage(c->vma, &ci, &ai, &t->img, &t->mem, NULL) != VK_SUCCESS) {
            *t = (Twin){0};
            return NULL;
        }
        for (int k = 0; k < 2; k++) {
            VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t->img,
                                        .viewType = k ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D, .format = df,
                                        .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, k ? layers : 1}};
            if (vkCreateImageView(c->device, &vi, NULL, &t->view[k]) != VK_SUCCESS) t->view[k] = VK_NULL_HANDLE;
        }
        static int nlog;
        if (nlog++ < 8)
            rt_log("vk_exec: depth twin %ux%ux%u %s for a compute pass's compare sampler", img->width, img->height,
                   layers, df == VK_FORMAT_D32_SFLOAT ? "D32_SFLOAT" : "D16_UNORM");
    }
    // The source's earlier writes and the twin's earlier readers before the copies; the twin's old texels are dropped.
    VkMemoryBarrier2 m0 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT};
    VkImageMemoryBarrier2 ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .image = t->img, .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, layers}};
    VkDependencyInfo d0 = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &m0,
                           .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &ib};
    vkCmdPipelineBarrier2(ex->cb, &d0);
    VkBufferImageCopy src = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, layers},
                             .imageExtent = {img->width, img->height, 1}};
    vkCmdCopyImageToBuffer(ex->cb, img->image, VK_IMAGE_LAYOUT_GENERAL, twin_buf, 1, &src);
    VkMemoryBarrier2 m1 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT};
    VkDependencyInfo d1 = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &m1};
    vkCmdPipelineBarrier2(ex->cb, &d1);
    VkBufferImageCopy dst = {.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, layers},
                             .imageExtent = {img->width, img->height, 1}};
    vkCmdCopyBufferToImage(ex->cb, twin_buf, t->img, VK_IMAGE_LAYOUT_GENERAL, 1, &dst);
    // The twin's texels before the dispatch; the source's next writers and the buffer's next copy after these copies.
    VkMemoryBarrier2 m2 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    VkDependencyInfo d2 = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &m2};
    vkCmdPipelineBarrier2(ex->cb, &d2);
    ex->recorded += 5;
    return t;
}

int vk_exec_draw_samples(VkExec *ex, const GfxShader *fs, const VkTexImage *img) {
    const GfxShaderRes *res;
    int n = fs && img ? gfx_shader_resources(fs, GFX_RES_TEX, &res) : 0, hit = 0;
    if (!n) return 0;
    vk_texture_lock();
    for (int i = 0; i < n && !hit; i++) {
        if (res[i].separate || res[i].slot < 0) continue;
        for (int k = 0; k < (res[i].count ? res[i].count : 1) && !hit; k++) {
            int slot = res[i].slot + k;
            uint64_t h = slot < 128 ? ex->tex[NVN_STAGE_FS][slot] : 0;
            hit = h && vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL) == img;
        }
    }
    vk_texture_unlock();
    return hit;
}

// The image descriptor of slot h; in a dispatch, a compare-sampled colour image the driver cannot compare is swapped
// for its depth twin; in a pass larger than it, the scene's light target, once DLSS scaled it this frame, for DLSS's
// output (vk_dlaa.c).
static void tex_info(VkExec *ex, const GfxShaderRes *r, uint64_t h, int storage, int separate, VkDescriptorImageInfo *out,
                     int *locked) {
    VkExecDraw *D = ex->draw;
    tex_info_lookup(ex, r, h, storage, separate, out, locked);
    if (h && !storage && vk_dlaa_swap_img && ex->in_pass && ex->pass_w > vk_dlaa_swap_img->width + 1) {
        tex_lock(locked);
        if (vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL) == vk_dlaa_swap_img)
            out->imageView = vk_dlaa_swap_view, out->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    }
    if (!D->twin_dispatch || storage || separate || !h || !(r->type & 0x400)) return;
    VkImageViewType vt = res_view_type(r->type);
    if (vt != VK_IMAGE_VIEW_TYPE_2D && vt != VK_IMAGE_VIEW_TYPE_2D_ARRAY) return;
    tex_lock(locked);
    const VkTexImage *img = vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL);
    plat_mutex_lock(&twin_lock);
    Twin *t = img ? twin_update(ex, img) : NULL;
    VkImageView v = t ? t->view[vt == VK_IMAGE_VIEW_TYPE_2D_ARRAY] : VK_NULL_HANDLE;
    plat_mutex_unlock(&twin_lock);
    if (v) out->imageView = v, out->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
}

// A set of layout from the submission's newest pool, a new pool when that one is full. *pool (may be NULL): the pool it
// came from, for TOTK_DESCWRITE=check.
static VkDescriptorSet alloc_set_from(VkExec *ex, VkDescriptorSetLayout layout, VkDescriptorPool *pool_out) {
    CbRes *r = cb_res(ex);
    VkCtx *c = vk_ctx();
    for (int attempt = 0; attempt < 2; attempt++) {
        if (r->npools) {
            VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                              .descriptorPool = r->pools[r->npools - 1], .descriptorSetCount = 1,
                                              .pSetLayouts = &layout};
            VkDescriptorSet set;
            VkResult res = vkAllocateDescriptorSets(c->device, &ai, &set);
            if (res == VK_SUCCESS) {
                if (pool_out) *pool_out = ai.descriptorPool;
                return set;
            }
            if (res != VK_ERROR_OUT_OF_POOL_MEMORY && res != VK_ERROR_FRAGMENTED_POOL) rt_fatal("vk: descriptor set allocation failed (%d)", (int)res);
        }
        static const VkDescriptorPoolSize sizes[] = {
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4096}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2048},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4096}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1024},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1024}, {VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 256},
            {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 256}};
        VkDescriptorPoolCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 256,
                                         .poolSizeCount = sizeof sizes / sizeof sizes[0], .pPoolSizes = sizes};
        if (r->npools == r->cpools) r->pools = grow(r->pools, &r->cpools, sizeof *r->pools);
        VkDescriptorPool pool = VK_NULL_HANDLE;
        plat_mutex_lock(&spare_lock);
        if (nspare_pool) pool = spare_pool[--nspare_pool];
        plat_mutex_unlock(&spare_lock);
        int spare = pool != VK_NULL_HANDLE;
        if (!pool && vkCreateDescriptorPool(c->device, &pi, NULL, &pool) != VK_SUCCESS) rt_fatal("vk: descriptor pool failed");
        pool_take(pool, r, spare);
        r->pools[r->npools++] = pool;
    }
    rt_fatal("vk: descriptor set allocation failed twice");
    return VK_NULL_HANDLE;
}

static VkDescriptorSet alloc_set(VkExec *ex, VkDescriptorSetLayout layout) { return alloc_set_from(ex, layout, NULL); }

// Sets come from the submission's pools in batches of one layout that grow 1, 2, 4, 8, 16 while the layout repeats,
// and are handed out one by one: a vkAllocateDescriptorSets per set costs the driver a lock and a free-list walk. A
// batch belongs to its submission's pools (fence) and dies with their reset; sets it leaves unused stay in the pool.
static VkDescriptorSet alloc_set_batched(VkExec *ex, VkDescriptorSetLayout layout, VkDescriptorPool *pool_out) {
    VkExecDraw *D = ex->draw;
    CbRes *r = cb_res(ex);
    ASetCache *c = &D->aset[(uint32_t)(((uintptr_t)layout >> 4) * 2654435761u) >> 28];
    if (c->layout == layout && c->fence == ex->fence && c->n > 0) {
        *pool_out = c->pool;
        return c->set[--c->n];
    }
    if (c->layout != layout) c->layout = layout, c->next = 1;
    else if (c->next < ASET_BATCH) c->next *= 2;
    c->n = 0;
    int want = c->next;
    if (want > 1 && r->npools) {
        VkDescriptorSetLayout ls[ASET_BATCH];
        VkDescriptorSet got[ASET_BATCH];
        for (int i = 0; i < want; i++) ls[i] = layout;
        VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                          .descriptorPool = r->pools[r->npools - 1], .descriptorSetCount = (uint32_t)want,
                                          .pSetLayouts = ls};
        if (vkAllocateDescriptorSets(vk_ctx()->device, &ai, got) == VK_SUCCESS) {
            for (int i = 1; i < want; i++) c->set[i - 1] = got[i];
            c->n = want - 1, c->fence = ex->fence, c->pool = ai.descriptorPool;
            __atomic_add_fetch(&aset_batches, 1, __ATOMIC_RELAXED);
            *pool_out = ai.descriptorPool;
            return got[0];
        }   // the pool is nearly full: one set, from a new pool when needed
    }
    return alloc_set_from(ex, layout, pool_out);
}

static const float *pcss_params(void);
static void pcss_cascades(const VkExec *ex, float out[8]);

// What support_fill reads: viewport size, point size, and the soft shadows' per-cascade factors (pcss_cascades).
static void support_in(const VkExec *ex, float in[SUP_IN]) {
    float k = ex->pass_scale > 1 ? (float)ex->pass_scale : 1.0f;
    in[0] = ex->in_pass && ex->has_vp ? ex->vp[0][2] * k : (float)ex->pass_w;
    in[1] = ex->in_pass && ex->has_vp ? ex->vp[0][3] * k : (float)ex->pass_h;
    in[2] = ex->point_size > 0 ? ex->point_size : 1.0f;
    pcss_cascades(ex, in + 3);
}

// TOTK_PCSS (percent, 0 = off): the pcss field of the support buffer, which translator patch 0010 reads in every
// explicit-LOD compare on a 2D array texture (the sun cascades). x: penumbra width in UV per unit of light-space depth
// between receiver and blocker (0 keeps the game's single compare), y and z: the narrowest and widest disc radius,
// w: the blocker search radius, all in UV of the second cascade's map (pcss_cascades scales them for the others).
// Radii are in UV, so they hold at any TOTK_SHADOW_SCALE.
// TOTK_PCSS_K overrides the depth-to-penumbra factor at 100 percent, for tuning.
static const float *pcss_params(void) {
    static float p[4] = {-1, 0, 0, 0};
    if (p[0] < 0) {
        int pct = cfg_int("TOTK_PCSS");
        pct = pct < 0 ? 0 : pct > 200 ? 200 : pct;
        const char *k = cfg_get("TOTK_PCSS_K");
        // 0.025 at 100 percent: in play on 1.4.3 the penumbra reaches the widest radius (pcss.z) at a factor of about
        // 0.05, so 200 percent is the softest the radius allows and the slider spreads below it. With 0.5 every setting
        // from about 20 percent up hit that radius and looked the same.
        float k100 = k && *k ? (float)atof(k) : 0.025f;
        p[0] = k100 * (float)pct / 100.0f;
        p[1] = 0.35f / 960.0f, p[2] = 5.0f / 960.0f, p[3] = 4.0f / 960.0f;
        if (pct) rt_log("vk: soft shadows (PCSS) at %d%% (depth factor %g)", pct, p[0]);
    }
    return p;
}

// The pcss_depth and pcss_scale fields (translator patch 0017): per sun cascade, what turns the pcss values into that
// cascade's. The pcss radii are in UV of whichever cascade map a pixel reads, and the game's cascades differ a lot in
// how much ground a UV spans: the measured cascades (1.4.3, Gerudo and Hyrule Field) end at about 4 to 8, 27 to 31, 120
// and 450 m, and each map spans 3.5 to 5 times the ground of the one before. With the same UV radius everywhere a shadow
// turned that much softer at every cascade step, a step that moves with the camera (issue #1291). The pcss values keep
// their meaning in the second cascade, which holds most of the shadows on screen (from a few metres in front of Link
// to about 30 m) and so is the softness players chose with pcss; the other cascades are measured against it.
//
// The lighting shaders read the cascades from the camera block c4 (fragment stage, 0x940 bytes, the block
// runtime/vk_contact.c reads): rows 42 + 4c to 45 + 4c take a view-space position to cascade c's map as a projective
// matrix (u, v, depth, w; the first cascade's w row is 0 0 0 1, the others' are not: the far maps are warped to give
// more texels near the camera), and row 58 holds the distances where the cascades end. For each cascade the
// derivatives of its u, v and depth along the ground are taken at the view axis (view space looks along -z) where the
// cascade begins and where it ends, and averaged geometrically over those two points:
//   scale = s_c / s_1, with s the geometric mean of |du/dp| and |dv/dp| (UV per metre): the search and widest radius
//           cover the same ground as in the second cascade;
//   depth = (s_c / d_c) / (s_1 / d_1), with d = |d depth/dp| (depth per metre): the same penumbra per metre between
//           blocker and receiver.
// The narrowest radius stays in texels (the shader keeps it), so the far cascades come back to about the game's own
// filter. A draw without that block, or with values that do not make a cascade, gets 1 everywhere: the same UV values in
// every cascade, as before this field.
static int pcss_measure(const float *u, int c, float dist, float *s, float *d) {
    const float *m = u + 4 * (42 + 4 * c);   // rows u, v, depth, w
    float p[3] = {0, 0, -dist}, h[4];
    for (int r = 0; r < 4; r++) h[r] = m[4 * r] * p[0] + m[4 * r + 1] * p[1] + m[4 * r + 2] * p[2] + m[4 * r + 3];
    if (!(h[3] > 1e-6f)) return 0;
    float len[3];
    for (int r = 0; r < 3; r++) {   // d(h_r / h_3)/dp = (row_r - (h_r / h_3) row_w) / h_3
        float q = h[r] / h[3], g[3];
        for (int k = 0; k < 3; k++) g[k] = (m[4 * r + k] - q * m[12 + k]) / h[3];
        len[r] = sqrtf(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
    }
    *s = sqrtf(len[0] * len[1]), *d = len[2];
    return *s > 1e-7f && *s < 1e4f && *d > 1e-7f && *d < 1e4f;
}

static void pcss_measure_all(const float *u, float out[8]) {
    const float *end = u + 4 * 58;
    float s[4], d[4];
    for (int c = 0; c < 4; c++) {
        float near = c ? end[c - 1] : 0.0f, far = end[c];
        if (!(far > near) || !(far < 1e5f)) return;
        float s0, d0, s1, d1;
        if (!pcss_measure(u, c, c ? near : 0.5f * far, &s0, &d0) || !pcss_measure(u, c, far, &s1, &d1)) return;
        s[c] = sqrtf(s0 * s1), d[c] = sqrtf(d0 * d1);
    }
    float r[8];
    for (int c = 0; c < 4; c++) {
        float sc = s[c] / s[1], dc = (s[c] / d[c]) / (s[1] / d[1]);
        if (!(sc > 1e-4f && sc < 1e2f) || !(dc > 1e-3f && dc < 1e3f)) return;
        r[c] = dc, r[4 + c] = sc;
    }
    memcpy(out, r, sizeof r);
    static volatile int32_t logged;
    if (!__atomic_exchange_n(&logged, 1, __ATOMIC_RELAXED))
        rt_log("vk: soft shadows per cascade (cascades end at %.1f, %.1f, %.1f and %.1f m): ground scale %.3f, 1, %.3f, "
               "%.3f; penumbra factor %.3f, 1, %.3f, %.3f", end[0], end[1], end[2], end[3], out[4], out[6], out[7], out[0],
               out[2], out[3]);
}

// support_in asks for every draw that binds the support buffer, twice (bind_sig and bind_resources), and the camera
// block changes once a frame: the answer is kept with the block's address and its first cascade's u row and cascade
// ends, which move whenever the camera or the sun does.
static void pcss_cascades(const VkExec *ex, float out[8]) {
    for (int i = 0; i < 8; i++) out[i] = 1.0f;
    if (!(pcss_params()[0] > 0)) return;
    const p_bind_buf *b = &ex->ubo[NVN_STAGE_FS][1];
    if (!b->addr || b->size != 0x940) return;
    const float *u = (const float *)(uintptr_t)b->addr;
    float key[8];
    memcpy(key, u + 4 * 42, 16), memcpy(key + 4, u + 4 * 58, 16);
    VkExecDraw *D = ex->draw;
    if (D && D->PCSS.valid && D->PCSS.addr == b->addr && !memcmp(key, D->PCSS.key, sizeof key)) {
        memcpy(out, D->PCSS.out, sizeof D->PCSS.out);
        return;
    }
    pcss_measure_all(u, out);
    if (D) D->PCSS.addr = b->addr, memcpy(D->PCSS.key, key, sizeof key), memcpy(D->PCSS.out, out, sizeof D->PCSS.out), D->PCSS.valid = 1;
}

// The shadow_spread field of the support buffer: the factor translator patch 0011 applies to the lighting shaders' sun
// shadow filter offset (element 56 .xy of their lighting block), 1 / TOTK_SHADOW_SCALE. The game spaces its four
// compares for its own shadow map texels; with maps TOTK_SHADOW_SCALE times larger, the same offset in UV spans that
// many more texels and the near cascade shows four separate copies of each edge. Dividing by the scale keeps the game's
// spacing in texels. The offset is in UV of the shadow map, so the output resolution plays no part. The scale is read
// once, as vk_texture.c shadow_scale reads it: the maps keep the size they were made with.
static const float *shadow_spread_params(void) {
    static float p[4] = {0, 0, 0, 0};
    if (p[0] == 0) {
        int scale = cfg_int("TOTK_SHADOW_SCALE");
        scale = scale < 1 ? 1 : scale > 4 ? 4 : scale;
        p[0] = 1.0f / (float)scale;
    }
    return p;
}

static void support_fill(uint8_t *b, const float in[SUP_IN]) {
    float w = in[0], h = in[1], point_size = in[2];
    memset(b, 0, SUPPORT_BYTES);
    float inv[4] = {w > 0 ? 2.0f / w : 0, h > 0 ? 2.0f / h : 0, 0, 0}, size[4] = {w, h, 0, 0};
    memcpy(b + 144, inv, 16);
    memcpy(b + 160, size, 16);
    const float one = 1.0f;
    memcpy(b + 1392, &point_size, 4);   // point_size (translator patch 0008): vertex shaders that write none output it
    memcpy(b + 1408, pcss_params(), 16);   // pcss (translator patch 0010): soft sun shadows in the cascade compares
    memcpy(b + 1424, shadow_spread_params(), 16);    // shadow_spread (translator patch 0011): sun shadow filter width
    memcpy(b + 1440, in + 3, 32);   // pcss_depth and pcss_scale (translator patch 0017): soft shadows per cascade
    for (int i = 0; i < 73; i++) memcpy(b + 192 + 16 * i, &one, 4);   // render scale 1: the host renders at guest size
    if (vk_hdr_wanted()) {   // read by the HDR tonemap only (shaders/hdr_tonemap.frag), which declares it past the translator's
        float hdr[4];
        vk_hdr_support(hdr);
        memcpy(b + 1472, hdr, 16);
    }
}

// TOTK_BIND_STATS=1: bindings and descriptors per draw of each stage (Task 2.2's choice of the pushed stage), and how
// often a draw repeats the previous one, logged every 20000 draws: pushes recorded and skipped, allocated sets written
// and reused, stage texture-type recomputations (answers_for), draws with the previous draw's program, bound state
// and textures (shaders and pipeline would be the same) and those that also have its buffers and viewport (all
// descriptors would be the same). BS is declared beside DS.
static int bind_stats_on(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = cfg_get("TOTK_BIND_STATS");
        on = e && *e && strcmp(e, "0");
    }
    return on;
}

static void bind_stats(VkExecDraw *D, const VkPipeInfo *info) {
    if (!bind_stats_on() || info->bind_point != VK_PIPELINE_BIND_POINT_GRAPHICS) return;
    for (uint32_t i = 0; i < info->n_bindings; i++) {
        const VkPipeBinding *b = &info->bindings[i];
        int fs = info->n_sets > 1 ? b->set : !(b->stages & VK_SHADER_STAGE_VERTEX_BIT);
        D->BS.bind[fs]++, D->BS.desc[fs] += b->count ? b->count : 1;
    }
    if (++D->BS.draws % 20000 == 0) {
        double d = (double)D->BS.draws;
        rt_log("vk_exec: per draw over %llu draws: vertex %.2f bindings %.2f descriptors, fragment %.2f bindings %.2f descriptors",
               (unsigned long long)D->BS.draws, D->BS.bind[0] / d, D->BS.desc[0] / d, D->BS.bind[1] / d, D->BS.desc[1] / d);
        rt_log("vk_exec: per draw: pushes %.3f skipped %.3f, sets written %.3f reused %.3f, texture types %.3f; "
               "same program and state as the draw before %.3f, also same buffers %.3f; descriptor builds skipped %.3f, "
               "dirty second passes %.4f",
               D->BS.push / d, D->BS.push_skip / d, D->BS.set_new / d, D->BS.set_reuse / d, D->BS.ac_miss / d, D->BS.same_prog / d,
               D->BS.same_all / d, D->BS.bind_skip / d, D->BS.dirty_pass2 / d);
    }
}

// The bound state a draw reads, compared with the previous draw's (TOTK_BIND_STATS only).
static void repeat_stats(const VkExec *ex, const VkPipeInfo *info) {
    VkExecDraw *D = ex->draw;
    static struct {
        const prog_t *prog;
        VkPipeState pipe;
        uint64_t tex[2][128], img[2][32];
        const VkPipeInfo *info;
        p_bind_buf ubo[2][18], ssbo[2][16];
        float vp[6], point_size;
    } last, cur;
    if (!bind_stats_on()) return;
    memset(&cur, 0, sizeof cur);
    cur.prog = ex->prog, cur.pipe = ex->pipe, cur.info = info;
    const int st[2] = {NVN_STAGE_VS, NVN_STAGE_FS};
    for (int k = 0; k < 2; k++) {
        memcpy(cur.tex[k], ex->tex[st[k]], sizeof cur.tex[k]), memcpy(cur.img[k], ex->img[st[k]], sizeof cur.img[k]);
        memcpy(cur.ubo[k], ex->ubo[st[k]], sizeof cur.ubo[k]), memcpy(cur.ssbo[k], ex->ssbo[st[k]], sizeof cur.ssbo[k]);
    }
    memcpy(cur.vp, ex->vp[0], sizeof cur.vp), cur.point_size = ex->point_size;
    size_t prog_part = offsetof(typeof(cur), info);
    if (!memcmp(&cur, &last, prog_part)) {
        D->BS.same_prog++;
        if (!memcmp((const char *)&cur + prog_part, (const char *)&last + prog_part, sizeof cur - prog_part)) D->BS.same_all++;
    }
    last = cur;
}

static int push_skip_on(void) {   // TOTK_PUSH_SKIP=0: every graphics draw pushes its set again
    static int on = -1;
    if (on < 0) {
        on = cfg_bool("TOTK_PUSH_SKIP");
    }
    return on;
}

// A graphics draw whose descriptor inputs equal the previous graphics draw's in this command buffer skips building its
// sets: every write would be the same, the push would be skipped and the allocated set reused without a bind (about a
// quarter of field and monsters2 draws, TOTK_BIND_STATS). The inputs, compared and stored in place, are what
// bind_resources and its helpers read beyond the pipeline info's fixed bindings and Z's stand-ins:
// - the info (bindings, layouts), the program and its serial (the compiler-constant range of UBO slot 1);
// - vk_texture_slots_gen, vk_texture_epoch (a slot's image, view and once-per-submit storage check), vk_sampler_gen;
// - in a chunk, the pass: a slot can resolve otherwise from one op to the next (vk_texture_slot_moves), at a SET_RT or a copy;
// - vk_mem_gen (buffer and offset of a span, mirror creation and per-submission sync);
// - the images in the feedback layout (the sampled layout);
// - per binding: the support inputs, c0's storage table and base instance, the bound uniform and storage ranges, the
//   texture and image handles (RsList; compared only when a bind op ran since the last draw, bind_gen);
// - storage buffer addresses read from user uniform blocks (RsList.p, ubo_ptr): compared on every draw, since the
//   block's contents change without a bind op.
// The side effects of a build repeat as no-ops in the same command buffer and submission: c0 and support buffers kept
// in B, note_written's ranges, vk_mem_gpu_wrote's write-backs, the per-submission mirror sync and dirty census note,
// the views cached per submission. The census counts are added again. A build that copied guest bytes into transient
// memory (an unaligned host range) is never skipped after: the copy may differ. B.res_valid says the sets bound hold
// the last build; vk_exec_draw_new_cb's memset clears it, and every build clears it until it ends.
// TOTK_BIND_SKIP=0 builds every draw; =check builds every draw and stops when a draw with equal inputs gets other
// writes, census counts or descriptor commands.
static int bind_skip_on(void) {   // TOTK_BIND_SKIP: 1 skip (default), 2 check, 0 off
    static int on = -1;
    if (on < 0) {
        const char *e = cfg_value("TOTK_BIND_SKIP");
        on = !strcmp(e, "check") ? 2 : strcmp(e, "0") != 0;
        if (on != 1) rt_log("vk_exec: descriptor build skip %s", on ? "check" : "off");
    }
    return on;
}

static void rs_add(RsRange *r, uint32_t *n, const VkExec *ex, const void *at, size_t len) {
    uint32_t off = (uint32_t)((const uint8_t *)at - (const uint8_t *)ex);
    if (*n && r[*n - 1].off + r[*n - 1].len == off) r[*n - 1].len += (uint32_t)len;
    else r[(*n)++] = (RsRange){off, (uint32_t)len};
}

static void bi_mask(const VkPipeInfo *info, BiMask *m) {
    memset(m, 0, sizeof *m);
    m->gfx = info->bind_point == VK_PIPELINE_BIND_POINT_GRAPHICS;
    for (uint32_t i = 0; i < info->n_bindings; i++) {
        const VkPipeBinding *b = &info->bindings[i];
        const GfxShaderRes *r = b->res;
        uint32_t cnt = b->count ? b->count : 1;
        int st = nvn_stage_of(b->stage);
        if (st != NVN_STAGE_VS && st != NVN_STAGE_FS && b->kind != VK_PIPE_SUPPORT) {
            m->gfx = 0;
            continue;
        }
        m->ndesc = (uint16_t)(m->ndesc + cnt);
        if (b->kind == GFX_RES_UBO) {
            for (uint32_t k = 0; k < cnt; k++) {
                int slot = r->slot + (int)k;
                if (slot == 0) m->c0[st] = 1;
                else if (slot == 1) m->c1[st] = 1;
                else if (slot >= 3 && slot - 3 < 18) m->ubo[st] |= 1u << (slot - 3);
            }
        } else if (b->kind == GFX_RES_SSBO) {
            int ubo, slot = ssbo_slot(r, st, &ubo);
            if (r->flags & 1) m->wr = 1;
            if ((r->flags & 1) || slot < 0 || slot >= 16 || ubo) m->always = (uint16_t)(m->always + cnt);
            else m->ssbo[st] |= 1u << slot;
        } else if ((b->kind == GFX_RES_TEX || b->kind == GFX_RES_IMG) && b->type != VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER &&
                   b->type != VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER) {
            int img = b->kind == GFX_RES_IMG;
            for (uint32_t k = 0; k < cnt; k++) {
                int slot = r->slot + (int)k;
                if (img && slot >= 0 && slot < 32) m->img[st] |= 1u << slot;
                else if (!img && slot >= 0 && slot < 128) m->tex[st][slot >> 6] |= 1ull << (slot & 63);
            }
        }
        if (b->kind == GFX_RES_TEX && st == NVN_STAGE_FS)
            for (uint32_t k = 0; k < cnt; k++) {
                int slot = r->slot + (int)k;
                if (slot >= 0 && slot < 128) m->ftex[slot >> 6] |= 1ull << (slot & 63);
            }
    }
}

enum { BI_TEX = 1, BI_BUF = 2 };   // BiTest.dep: a kept binding stays valid while G_tex / G_buf stay

// The rules of bi_plan per binding, made once per pipeline info:
// - support: always (its inputs are compared inside, 12 bytes);
// - uniform slot 0 (c0): a storage slot of the stage or the base instance changed; slot 1 (the compiler constants):
//   the program or its serial changed, or G_buf moved; slots 3..20: the slot changed or G_buf moved (snapshots,
//   overlays, pools and mirrors); other slots bind the zero buffer;
// - storage: as a uniform slot; an address held in a uniform block (ubo_ptr): always, the block changes without an op;
//   one the shaders write: always, its build has side effects every draw needs (ub_written's pass restart before
//   pending overlay copies, note_written, the snapshot drop); what they move, the other bindings see through midmv
//   and G_buf, as after any build;
// - textures and images: a handle changed or G_tex moved (slot resolution, samplers, the storage check once per
//   submission, the feedback layout, DLSS's swap); buffer textures bind the zero view.
// dep: the generations the binding's build reads, which a build of an earlier binding in the same draw may move.
static BiTest *bi_tests(const VkPipeInfo *info) {
    BiTest *t = calloc(info->n_bindings ? info->n_bindings : 1, sizeof *t);
    if (!t) rt_fatal("vk: out of memory");
    for (uint32_t i = 0; i < info->n_bindings; i++) {
        const VkPipeBinding *b = &info->bindings[i];
        const GfxShaderRes *r = b->res;
        uint32_t cnt = b->count ? b->count : 1;
        int st = nvn_stage_of(b->stage);
        BiTest *x = &t[i];
        x->st = (uint8_t)(st >= 0 && st < 6 ? st : 0);
        if (b->kind == VK_PIPE_SUPPORT) {
            x->f = BT_ALWAYS;
        } else if (b->kind == GFX_RES_UBO) {
            x->dep = BI_BUF;
            for (uint32_t k = 0; k < cnt; k++) {
                int slot = r->slot + (int)k;
                if (slot == 0) x->f |= BT_C0;
                else if (slot == 1) x->f |= BT_C1 | BT_BUF;
                else if (slot >= 3 && slot - 3 < 18) x->f |= BT_BUF, x->ubo |= 1u << (slot - 3);
            }
        } else if (b->kind == GFX_RES_SSBO) {
            x->dep = BI_BUF;
            int ubo, slot = ssbo_slot(r, st, &ubo);
            if (ubo || slot < 0 || slot >= 16 || (r->flags & 1)) x->f = BT_ALWAYS;
            else x->f = BT_BUF, x->ssbo = 1u << slot;
        } else if (b->kind == GFX_RES_TEX || b->kind == GFX_RES_IMG) {
            x->dep = BI_TEX;
            if (b->type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER || b->type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER) continue;
            int img = b->kind == GFX_RES_IMG;
            x->f = BT_TEX;
            for (uint32_t k = 0; k < cnt; k++) {
                int slot = r->slot + (int)k;
                if (img && slot >= 0 && slot < 32) x->img |= 1u << slot;
                else if (!img && slot >= 0 && slot < 128) x->tex[slot >> 6] |= 1ull << (slot & 63);
            }
        }
    }
    return t;
}

// TOTK_BIND_DIRTY: the masks and slot maps of bi_sparse_want, from bi_tests' rules (the same flags, so a binding is in
// the want mask whenever bi_again would build it).
static BiSparse *bi_sparse(const VkPipeInfo *info, const BiTest *t) {
    BiSparse *x = calloc(1, sizeof *x);
    if (!x) rt_fatal("vk: out of memory");
    memset(x->ubo, 0xff, sizeof x->ubo), memset(x->ssbo, 0xff, sizeof x->ssbo), memset(x->img, 0xff, sizeof x->img);
    memset(x->tx, 0xff, sizeof x->tx);
    x->ok = info->n_bindings <= 128;
    uint32_t nd = 0;
    for (uint32_t i = 0; i < info->n_bindings && x->ok; i++) {
        const VkPipeBinding *b = &info->bindings[i];
        uint32_t cnt = b->count ? b->count : 1;
        x->doff[i] = (uint16_t)nd, nd += cnt;
        const BiTest *e = &t[i];
        uint64_t bit = 1ull << (i & 63);
        int w = (int)(i >> 6), s = e->st == NVN_STAGE_VS ? 0 : e->st == NVN_STAGE_FS ? 1 : -1;
        if (e->f & BT_ALWAYS) x->always[w] |= bit;
        if (e->f & BT_TEX) x->tex[w] |= bit;
        if (e->f & BT_BUF) x->buf[w] |= bit;
        if (e->f & BT_C1) x->c1[w] |= bit;
        if (e->f & BT_C0) {
            x->c0[w] |= bit;
            if (s >= 0) x->c0ss[s][w] |= bit;
            else x->always[w] |= bit;
        }
        if (!(e->ubo | e->ssbo | e->img | e->tex[0] | e->tex[1])) continue;
        if (s < 0) { x->ok = 0; break; }   // bi_plan keeps nothing for other stages anyway (BiMask.gfx)
        for (int k = 0; k < 18; k++)
            if (e->ubo >> k & 1) x->ok &= x->ubo[s][k] == 0xff, x->ubo[s][k] = (uint8_t)i, x->um[s] |= 1u << k;
        for (int k = 0; k < 16; k++)
            if (e->ssbo >> k & 1) x->ok &= x->ssbo[s][k] == 0xff, x->ssbo[s][k] = (uint8_t)i, x->sm[s] |= 1u << k;
        for (int k = 0; k < 32; k++)
            if (e->img >> k & 1) x->ok &= x->img[s][k] == 0xff, x->img[s][k] = (uint8_t)i, x->im[s] |= 1u << k;
        for (int k = 0; k < 128; k++)
            if (e->tex[k >> 6] >> (k & 63) & 1) x->ok &= x->tx[s][k] == 0xff, x->tx[s][k] = (uint8_t)i, x->tm[s][k >> 6] |= 1ull << (k & 63);
    }
    x->nd = nd;
    return x;
}

// TOTK_BIND_DIRTY: the bindings bind_resources builds in a draw bi_plan allows to keep from (fl its whole-draw flags):
// every binding whose bi_again would be true. 0 when the map cannot say (BiSparse.ok).
static int bi_sparse_want(const BiSparse *x, const VkExecDirty *dt, int fl, const uint64_t volm[2], uint64_t want[2]) {
    if (!x->ok) return 0;
    for (int w = 0; w < 2; w++) {
        uint64_t m = x->always[w] | volm[w];
        if (fl & BT_TEX) m |= x->tex[w];
        if (fl & BT_BUF) m |= x->buf[w];
        if (fl & BT_C1) m |= x->c1[w];
        if (fl & BT_C0) m |= x->c0[w];
        want[w] = m;
    }
    static const int nst[2] = {NVN_STAGE_VS, NVN_STAGE_FS};
    for (int s = 0; s < 2; s++) {
        int st = nst[s];
        if (dt->ssbo[st]) want[0] |= x->c0ss[s][0], want[1] |= x->c0ss[s][1];
        for (uint32_t m = dt->ubo[st] & x->um[s]; m; m &= m - 1) {
            uint32_t i = x->ubo[s][__builtin_ctz(m)];
            want[i >> 6] |= 1ull << (i & 63);
        }
        for (uint32_t m = dt->ssbo[st] & x->sm[s]; m; m &= m - 1) {
            uint32_t i = x->ssbo[s][__builtin_ctz(m)];
            want[i >> 6] |= 1ull << (i & 63);
        }
        for (uint32_t m = dt->img[st] & x->im[s]; m; m &= m - 1) {
            uint32_t i = x->img[s][__builtin_ctz(m)];
            want[i >> 6] |= 1ull << (i & 63);
        }
        for (int h = 0; h < 2; h++)
            for (uint64_t m = dt->tex[st][h] & x->tm[s][h]; m; m &= m - 1) {
                uint32_t i = x->tx[s][h * 64 + __builtin_ctzll(m)];
                want[i >> 6] |= 1ull << (i & 63);
            }
    }
    return 1;
}

// The next binding index >= i set in want; n when none.
static inline uint32_t bi_next(const uint64_t want[2], uint32_t i, uint32_t n) {
    while (i < n && i < 128) {
        uint64_t m = want[i >> 6] & (~0ull << (i & 63));
        if (m) {
            uint32_t j = (i & ~63u) + (uint32_t)__builtin_ctzll(m);
            return j < n ? j : n;
        }
        i = (i & ~63u) + 64;
    }
    return n;
}

// TOTK_BIND_FAST: l->bf from the pipeline's bindings, tests and dirty map. The set bytes are those bind_resources'
// sparse build compares: set 1 starts at its first binding's descriptor, set 0 ends there.
static void bf_info(const VkPipeInfo *info, RsList *l) {
    BfInfo *f = &l->bf;
    memset(f, 0, sizeof *f);
    const BiSparse *x = l->sp;
    uint32_t n_sets = info->n_sets ? info->n_sets : 1, lo[2] = {0, 0}, hi[2] = {0, 0};
    f->why = !l->m.gfx ? BFL_NOTGFX : !x->ok ? BFL_SPARSE : BFL_SIZE;
    if (!l->m.gfx || !x->ok || info->n_bindings > 128 || n_sets > 2) return;
    vk_pipe_set_ranges(info, lo, hi);
    f->why = BFL_ALWAYS;
    for (uint32_t i = 0; i < info->n_bindings; i++) {
        if (!(l->t[i].f & BT_ALWAYS)) continue;
        const VkPipeBinding *b = &info->bindings[i];
        if (b->kind != VK_PIPE_SUPPORT || b->count > 1 || f->nsup >= 2) {
            int ubo = 0, st = nvn_stage_of(b->stage), slot = 0;
            if (b->kind == GFX_RES_SSBO) slot = ssbo_slot(b->res, st >= 0 && st < 6 ? st : 0, &ubo);
            f->why = b->kind != GFX_RES_SSBO ? BFL_ALWAYS : (b->res->flags & 1) ? BFL_ALWAYS_WRITTEN
                   : slot < 0 || ubo ? BFL_ALWAYS_UBOADDR : BFL_ALWAYS;
            return;
        }
        f->sup[f->nsup++] = x->doff[i];
    }
    uint32_t d1 = n_sets == 2 ? (lo[1] < info->n_bindings ? x->doff[lo[1]] : x->nd) : x->nd;
    for (uint32_t s = 0; s < n_sets; s++) {
        if (hi[s] == lo[s]) {
            f->why = BFL_EMPTY0;
            if (!s) return;   // the build pushes or writes an empty set 0 on every draw
            continue;
        }
        f->why = BFL_NOTPL;
        if (!info->tpl[s]) return;
        f->bytes[s] = (uint32_t)((s ? x->nd - d1 : d1) * sizeof(VkDescSlot));
    }
    f->ok = 1;
}

static const RsList *rs_list(const VkExec *ex, const VkPipeInfo *info) {
    VkExecDraw *D = ex->draw;
    if (info == D->rs_last) return D->rs_last_l;
    if (!D->rs_lists.klen) nvn_hm_init(&D->rs_lists, sizeof info);
    RsList *l = nvn_hm_get(&D->rs_lists, &info);
    if (!l) {
        RsRange *tmp = ex->draw->rs_tmp, *ft = ex->draw->rs_ftmp;
        RsPtr ptr[RS_PTRS];
        RsFrag f = {0};
        uint32_t n = 0, nd = 0, np = 0;
        int sup = 0, c0 = 0, ok = 1;
        // set 1 of independent sets: its bindings also go into the fragment list (ft, f)
        int two = info->n_sets == 2 && info->bind_point == VK_PIPELINE_BIND_POINT_GRAPHICS, fok = two && !info->push1;
        uint64_t fkey = 1469598103934665603ull ^ (uintptr_t)info->set_layout1;
#define RS_ADD(at, len) do { rs_add(tmp, &n, ex, at, len); if (fs) rs_add(ft, &f.fn, ex, at, len); } while (0)
        for (uint32_t i = 0; i < info->n_bindings && ok; i++) {
            const VkPipeBinding *b = &info->bindings[i];
            const GfxShaderRes *r = b->res;
            uint32_t cnt = b->count ? b->count : 1;
            if ((nd += cnt) > MAX_DESC) { ok = 0; break; }   // the build stops on it
            int st = nvn_stage_of(b->stage), fs = two && b->set == 1;
            if (fs) {
                const uint64_t k[5] = {(uintptr_t)r, (uint64_t)b->kind, (uint64_t)b->type, cnt, b->binding};
                for (int j = 0; j < 5; j++) fkey = (fkey ^ k[j]) * 1099511628211ull;
                f.fnd += cnt;
                if (b->kind != VK_PIPE_SUPPORT && st != NVN_STAGE_FS) fok = 0;
                if (b->kind == GFX_RES_SSBO && (r->flags & 1)) fok = 0;   // its build notes the writes
            }
            if (b->kind == VK_PIPE_SUPPORT) {
                sup = 1;
                if (fs) f.fsup = 1;
            } else if (b->kind == GFX_RES_UBO) {
                for (uint32_t k = 0; k < cnt; k++) {
                    int slot = r->slot + (int)k;
                    if (slot == 0 && c0_on()) {
                        c0 = 1;
                        RS_ADD(ex->ssbo[st], sizeof ex->ssbo[st]);
                        if (fs) f.fc0 = 1;
                    } else if (slot >= 3 && slot - 3 < 18) {
                        RS_ADD(&ex->ubo[st][slot - 3], sizeof(p_bind_buf));
                    } else if (slot == 1 && fs) {
                        f.fc1 = 1;
                    }
                }   // slot 1: the program (bind_sig); others: the zero buffer
            } else if (b->kind == GFX_RES_SSBO) {   // every descriptor of the binding is the same range
                int ubo, slot = ssbo_slot(r, st, &ubo);
                if (slot >= 0 && slot < 16) {
                    RS_ADD(ubo ? &ex->ubo[st][slot] : &ex->ssbo[st][slot], sizeof(p_bind_buf));
                } else if (ubo_ptr_res(r)) {
                    if (np == RS_PTRS) { ok = 0; break; }
                    RS_ADD(&ex->ubo[st][r->cbuf_slot - 3], sizeof(p_bind_buf));
                    ptr[np++] = (RsPtr){st, r};
                }
            } else if ((b->kind == GFX_RES_TEX || b->kind == GFX_RES_IMG) && b->type != VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER &&
                       b->type != VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER) {
                int img = b->kind == GFX_RES_IMG, cap = img ? 32 : 128;
                for (uint32_t k = 0; k < cnt; k++) {
                    int slot = r->slot + (int)k;
                    if (slot >= 0 && slot < cap) RS_ADD(img ? &ex->img[st][slot] : &ex->tex[st][slot], 8);
                }
            }
        }
#undef RS_ADD
        uint64_t bytes = 0;
        for (uint32_t i = 0; i < n; i++) bytes += tmp[i].len;
        BiMask m;
        bi_mask(info, &m);
        if (bytes > RS_BYTES) ok = 0;
        f.fok = (uint8_t)(fok && ok && f.fnd), f.fkey = fkey | 1;
        if (!f.fok) f.fn = 0;
        l = malloc(sizeof *l + sizeof *tmp * (n + f.fn));
        if (!l) rt_fatal("vk: out of memory");
        l->n = n, l->bytes = (uint32_t)bytes, l->sup = (uint8_t)sup, l->c0 = (uint8_t)c0, l->ok = (uint8_t)ok;
        l->np = (uint8_t)np;
        l->m = m;
        l->t = bi_tests(info);
        l->sp = bi_sparse(info, l->t);
        bf_info(info, l);
        l->f = f;
        memcpy(l->p, ptr, sizeof *ptr * np);
        memcpy(l->r, tmp, sizeof *tmp * n);
        memcpy(l->r + n, ft, sizeof *ft * f.fn);
        nvn_hm_put(&D->rs_lists, &info, l);
    }
    D->rs_last = info, D->rs_last_l = l;
    return l;
}

// The signature of a graphics draw's descriptor inputs into RS; 1 when it equals the stored one. The bound-slot bytes
// are compared only when a bind op ran since they were stored or the pipeline changed: otherwise they are the same.
// Check mode compares them anyway and stops when the bind op generation said they could not differ but they do.
static int bind_sig(const VkExec *ex, const VkPipeInfo *info) {
    VkExecDraw *D = ex->draw;
    const RsList *l = rs_list(ex, info);
    if (!l->ok) return D->RS.hn = 0, D->RS.info = NULL, 0;
    uint64_t *h = D->RS.h, diff = 0;
    uint32_t n = 0;
#define PUT(v) do { uint64_t v_ = (uint64_t)(v); diff |= h[n] ^ v_; h[n++] = v_; } while (0)
    PUT((uintptr_t)info);
    PUT((uintptr_t)ex->prog);
    PUT(prog_serial(ex));
    PUT((uint64_t)vk_texture_slots_gen() << 32 | vk_texture_epoch());
    PUT((uint64_t)vk_sampler_gen() << 32 | (uint32_t)ex->nfbl);
    PUT(ex->chunked ? ex->pass_serial : 0);
    PUT(vk_mem_gen() + vk_usnap_gen() + ex->drop_n);   // all only grow in a submission; drop_n: copies a chunk passed
    for (int i = 0; i < ex->nfbl && i < 9; i++) PUT((uintptr_t)ex->fbl_img[i]);
    D->RS.hsup = n;
    if (l->sup) {
        float in[SUP_IN + 1] = {0};
        support_in(ex, in);
        for (int i = 0; i < SUP_IN; i += 2) {
            uint64_t a;
            memcpy(&a, &in[i], 8);
            PUT(a);
        }
    }
    D->RS.hc0 = n;
    if (l->c0) PUT(D->c0_binst);
    D->RS.hptr = n;
    for (int i = 0; i < l->np; i++) PUT(ubo_ptr(ex, l->p[i].st, l->p[i].res));
    // The uniform overlays the draw's uniform and storage bindings read (op_update_ub): a draw of an updated block binds
    // other bytes after each update, every other draw is left to skip
    // ovf: the same over the fragment stage's slots alone (frag_sig)
    if (OV.n) {
        uint64_t ov = 0, ovf = 0;
        const size_t lo = offsetof(VkExec, ubo), hi = offsetof(VkExec, ssbo) + sizeof ex->ssbo;
        const size_t fu = offsetof(VkExec, ubo[NVN_STAGE_FS]), fs = offsetof(VkExec, ssbo[NVN_STAGE_FS]);
        for (uint32_t i = 0; i < l->n; i++) {
            const RsRange *r = &l->r[i];
            if (r->off + r->len <= lo || r->off >= hi) continue;
            for (uint32_t o = 0; o + sizeof(p_bind_buf) <= r->len; o += sizeof(p_bind_buf)) {
                size_t at = r->off + o;
                if (at < lo || at + sizeof(p_bind_buf) > hi) continue;
                if ((at < offsetof(VkExec, ssbo) ? at - lo : at - offsetof(VkExec, ssbo)) % sizeof(p_bind_buf)) continue;
                const p_bind_buf *b = (const p_bind_buf *)((const uint8_t *)ex + at);
                if (!b->addr) continue;
                uint64_t v = ov_at(ex, b->addr, b->size ? b->size : ov_rest(b->addr));
                ov = ov * 1099511628211ull ^ v;
                if ((at >= fu && at < fu + sizeof ex->ubo[0]) || (at >= fs && at < fs + sizeof ex->ssbo[0]))
                    ovf = ovf * 1099511628211ull ^ v;
            }
        }
        for (int i = 0; i < l->np; i++) {   // storage read through an address in a uniform block: no size either
            uint64_t a = ubo_ptr(ex, l->p[i].st, l->p[i].res);
            if (!a) continue;
            uint64_t v = ov_at(ex, a, ov_rest(a));
            ov = ov * 1099511628211ull ^ v;
            if (l->p[i].st == NVN_STAGE_FS) ovf = ovf * 1099511628211ull ^ v;
        }
        PUT(ov);
        D->RS.ovf = ovf;
    } else {
        PUT(0);
        D->RS.ovf = 0;
    }
#undef PUT
    diff |= n != D->RS.hn;
    D->RS.hn = n;
    int fast = D->RS.info == info && D->RS.gen == D->bind_gen;
    if (fast && bind_skip_on() != 2) return !diff;
    const uint8_t *e = (const uint8_t *)ex;
    uint8_t *d = D->RS.body;
    int bd = 0;
    for (uint32_t i = 0; i < l->n; i++) {
        const RsRange *r = &l->r[i];
        if (!bd && memcmp(d, e + r->off, r->len)) bd = 1;
        if (bd) memcpy(d, e + r->off, r->len);
        d += r->len;
    }
    if (fast && bd) rt_fatal("vk_exec: descriptor build skip check: bound slots changed without a bind op");
    D->RS.info = info, D->RS.gen = D->bind_gen;
    return !diff && !bd;
}

// TOTK_FRAGSKIP: a graphics draw whose fragment set (set 1 of independent sets) would be built from the same inputs as
// the last draw's keeps that draw's set (ds_last[1]) and builds only the vertex set. Half of the draws in the field
// repeat their fragment inputs while the vertex stage's per-object uniforms change (TOTK_DIAG_BIND census on 1.4.3).
// The rule is bind_sig's, for one set: the last draw of this command buffer and submission (CbState.fs_valid, cleared
// by vk_exec_draw_new_cb), the set built without a transient copy of guest bytes (RS.volatile_ during its build) and
// with its census counts recorded (RS.fcnt, counted again when kept); its inputs (frag_sig) equal: the set's bindings
// and layout (RsFrag.fkey), the program where it binds the compiler constants, the generations bind_sig reads, which
// the vertex set's build must not have moved either (fs_gens_same), the feedback images, DLAA's swap, the support and
// c0 inputs, the addresses read from uniform blocks, the overlays and the fragment stage's slot bytes.
// 0 off, 1 on (default), 2 ab, 3 check: builds every set and compares the descriptors and census counts of each set
// on would have kept with the built ones, logging the mismatches.
static int frag_skip_mode(void) {
    static int mode = -1;
    if (mode < 0) {
        const char *e = cfg_get("TOTK_FRAGSKIP");
        int m = e && !strcmp(e, "check") ? 3 : rt_knob("FRAGSKIP", "1");
        if (m != 1)
            rt_log("vk_exec: fragment set keep (TOTK_FRAGSKIP) %s",
                   m == 3 ? "check" : m == 2 ? "on in the B blocks (TOTK_AB)" : "off");
        mode = m;
    }
    return mode;
}

static struct {
    uint64_t n[4];                       // graphics draws tracked, skipped whole by bind_sig, fragment set kept, built
    uint64_t mism, logged, frame;        // check mode: mismatches; gfx_counters.frames at the last perf line
} FSC;

static void fs_count(VkExecDraw *D, int k) {
    if (++D->fs_n[k] < 256) return;
    __atomic_fetch_add(&FSC.n[k], D->fs_n[k], __ATOMIC_RELAXED);
    D->fs_n[k] = 0;
}

static void fs_perf(void) {
    uint64_t n[4], f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    for (int k = 0; k < 4; k++) n[k] = __atomic_exchange_n(&FSC.n[k], 0, __ATOMIC_RELAXED);
    double fr = f > FSC.frame ? (double)(f - FSC.frame) : 1, d = n[0] ? (double)n[0] : 1;
    FSC.frame = f;
    if (!n[0]) return;
    rt_log("perf: fragment sets per frame: %.0f draws tracked, %.0f skipped whole (%.1f%%), %.0f kept (%.1f%%), %.0f built%s",
           n[0] / fr, n[1] / fr, 100 * n[1] / d, n[2] / fr, 100 * n[2] / d, n[3] / fr,
           frag_skip_mode() == 3 ? " (check: kept means compared)" : "");
    if (frag_skip_mode() == 3)
        rt_log("perf: fragment set keep check: %llu mismatches", (unsigned long long)__atomic_load_n(&FSC.mism, __ATOMIC_RELAXED));
}

// The fragment set's inputs of this draw into RS.fh, after bind_sig filled RS.h; 1 when they equal the last draw's.
// The slot bytes are compared only when a fragment bind op ran since they were stored (fs_gen) or the key changed;
// check mode compares them anyway and counts a difference the generation missed as a mismatch.
static int frag_sig(VkExec *ex, const RsList *l) {
    VkExecDraw *D = ex->draw;
    RsState *R = &D->RS;
    const RsFrag *f = &l->f;
    const uint64_t *h = R->h;
    uint64_t *fh = R->fh, diff = 0;
    uint32_t n = 0;
#define FPUT(v) do { uint64_t v_ = (uint64_t)(v); diff |= fh[n] ^ v_; fh[n++] = v_; } while (0)
    FPUT(f->fkey);
    if (f->fc1) {   // the program and its serial
        FPUT(h[1]);
        FPUT(h[2]);
    }
    for (uint32_t i = 3; i < R->hsup; i++) FPUT(h[i]);          // generations, pass, feedback images
    FPUT((uintptr_t)vk_dlaa_swap_img);
    int swap = vk_dlaa_swap_img && ex->in_pass && ex->pass_w > vk_dlaa_swap_img->width + 1;   // tex_info's swap test
    FPUT(swap ? (uint64_t)(uintptr_t)vk_dlaa_swap_view | 1 : 0);
    if (f->fsup)
        for (uint32_t i = R->hsup; i < R->hc0; i++) FPUT(h[i]);
    if (f->fc0) FPUT(h[R->hc0]);
    for (int i = 0; i < l->np; i++)
        if (l->p[i].st == NVN_STAGE_FS) FPUT(h[R->hptr + i]);
    FPUT(R->ovf);
#undef FPUT
    diff |= n != R->fhn;
    R->fhn = n;
    int fast = R->fkey == f->fkey && R->fgen == D->fs_gen, check = frag_skip_mode() == 3;
    if (fast && !check) return !diff;
    const uint8_t *e = (const uint8_t *)ex;
    uint8_t *d = R->fbody;
    int bd = R->fkey != f->fkey;
    for (uint32_t i = 0; i < f->fn; i++) {
        const RsRange *r = &l->r[l->n + i];
        if (memcmp(d, e + r->off, r->len)) {
            if (fast) {
                if (__atomic_fetch_add(&FSC.mism, 1, __ATOMIC_RELAXED) < 16)
                    rt_log("vk_exec: fragment set keep check: the fragment slots changed without a fragment bind op "
                           "(program %llu)", (unsigned long long)ex->prog->serial);
                fast = 0;
            }
            bd = 1;
            memcpy(d, e + r->off, r->len);
        }
        d += r->len;
    }
    R->fkey = f->fkey, R->fgen = D->fs_gen;
    return !diff && !bd;
}

// The generations frag_sig took from bind_sig's words, read again before the fragment set's build: the vertex set's
// build may move them (an entry or mirror made), and the kept set was built before they moved.
static int fs_gens_same(const VkExec *ex) {
    const uint64_t *h = ex->draw->RS.h;
    return h[3] == ((uint64_t)vk_texture_slots_gen() << 32 | vk_texture_epoch()) &&
           h[4] == ((uint64_t)vk_sampler_gen() << 32 | (uint32_t)ex->nfbl) && h[6] == vk_mem_gen() + vk_usnap_gen() + ex->drop_n;
}

// check mode: the fragment set built for a draw on would have kept, against the kept one (DS.sig[1], RS.pfcnt).
static void fs_check(VkExec *ex, const VkDescSlot *d, uint32_t nd) {
    VkExecDraw *D = ex->draw;
    uint32_t n = nd * (uint32_t)sizeof *d, at = 0;
    const char *what = NULL;
    if (n != D->DS.n[1]) {
        what = "another size";
    } else if (memcmp(D->DS.sig[1], d, n)) {
        what = "other descriptors";
        while (at < nd && !memcmp((const VkDescSlot *)D->DS.sig[1] + at, d + at, sizeof *d)) at++;
    } else if (D->RS.fncnt != D->RS.pfncnt || memcmp(D->RS.fcnt, D->RS.pfcnt, sizeof D->RS.fcnt[0] * (size_t)D->RS.fncnt)) {
        what = "other census counts";
    } else if (D->RS.fvol || D->RS.fcnt_over) {
        what = "a transient copy";
    }
    if (!what) return;
    uint64_t k = __atomic_fetch_add(&FSC.mism, 1, __ATOMIC_RELAXED);
    if (k >= 16) return;
    const VkDescSlot *o = (const VkDescSlot *)D->DS.sig[1] + at;
    int in = at < nd;
    rt_log("vk_exec: fragment set keep check: mismatch %llu: program %llu gets %s (descriptor %u of %u: kept %016llx %016llx "
           "%016llx, built %016llx %016llx %016llx)", (unsigned long long)k + 1, (unsigned long long)ex->prog->serial, what,
           at, nd, in ? (unsigned long long)o->w[0] : 0ull, in ? (unsigned long long)o->w[1] : 0ull,
           in ? (unsigned long long)o->w[2] : 0ull, in ? (unsigned long long)d[at].w[0] : 0ull,
           in ? (unsigned long long)d[at].w[1] : 0ull, in ? (unsigned long long)d[at].w[2] : 0ull);
}

// TOTK_DESCWRITE (default 1, 0, ab, check): a template write of an allocated set goes to the recorder thread as a packet
// ahead of the set's bind (vk_rec.c rec_set_tpl), so the driver's descriptor write (on A ~2.4% of the render thread on
// the islands, all of it in vkUpdateDescriptorSetWithTemplate under write_set) runs off the replay. The GPU sees the
// same writes: the set is new from this submission's pools, written once before its bind in the recorder's call order,
// and its pool is reset only after the submission completed (cb_done), which follows the recorder's submit.
// check (3): on, and each packet also carries the set's pool and its CbRes; the recorder confirms in the pool journal
// before and after the write that the CbRes still holds the pool and its reset has not begun, and that it records the
// producer's command buffer and value (vk_rec.c set_tpl_check). cb_done then marks a pool's reset before making it.
static int desc_write_mode(void) {
    static int mode = -1;
    if (mode < 0) {
        const char *e = cfg_get("TOTK_DESCWRITE");
        int m = e && !strcmp(e, "check") ? 3 : rt_knob("DESCWRITE", "0");
        if (m) rt_log("vk_exec: descriptor set template writes are made by the recorder thread%s (TOTK_REC_COPY: descriptor writes)",
                      m == 2 ? " in the B blocks (TOTK_AB)"
                      : m == 3 ? ", checked against the descriptor pool journal (check)" : "");
        if (m == 3) __atomic_store_n(&desc_chk, 1, __ATOMIC_RELAXED);
        mode = m;
    }
    return mode;
}

// Writes allocated set s from its packed descriptors d (bytes of them): through the layout's update template, or with
// the write structs w[i0..i1) when it has none. With TOTK_DESCWRITE on, the template write is queued on ex->cb's
// recorder instead (made at once when the recorder does not record ex->cb); pool: the set's, for its check mode.
static void write_set(const VkExec *ex, const VkPipeInfo *info, uint32_t s, VkDescriptorSet set, VkDescriptorPool pool,
                      const VkDescSlot *d, uint32_t bytes, VkWriteDescriptorSet *w, uint32_t i0, uint32_t i1) {
    if (i1 == i0) return;
    if (info->tpl[s]) {
        int m = desc_write_mode();
        if (RT_KNOB_ON(m)) {
            const CbRes *r = ex->draw->cur;   // the CbRes alloc_set took the set from
            RecSetOwner own = {r->serial, r->fence, pool, m == 3};
            rec_set_tpl(vk_pipeline_update_tpl_fn(), ex->cb, vk_ctx()->device, set, info->tpl[s], d, bytes, &own);
        } else {
            vk_pipeline_update_tpl_fn()(vk_ctx()->device, set, info->tpl[s], d);
        }
        return;
    }
    for (uint32_t k = i0; k < i1; k++) w[k].dstSet = set;
    vkUpdateDescriptorSets(vk_ctx()->device, i1 - i0, w + i0, 0, NULL);
}

// Writes the pipeline's sets from the bound state: set 0, and set 1 with independent layouts. Each is pushed into the
// command buffer, or allocated, written and bound; a graphics set whose contents equal the last one allocated for that
// set number in this command buffer is reused, and bound again only when another layout or a push came between. A
// graphics push equal to the last one at its set number, with no other layout or bind between, is not recorded.
// The descriptors go into one packed array d, a VkDescSlot per descriptor in binding order, which a set's update
// template reads directly (VkPipeInfo.tpl); write structs are filled only when a set has no template.
static int bind_inc_mode(void);
static void bi_mismatch(VkExec *ex, int kind, const char *fmt, ...);

static void bi_gt(const VkExec *ex, uint64_t g[4]);
static void bi_gb(const VkExec *ex, uint64_t g[4]);
static int bi_moved(VkExec *ex, int want, const uint64_t bgt[4], const uint64_t bgb[4]);

// TOTK_BIND_INC: whether a graphics draw with the last prepared draw's pipeline may keep descriptors of its last build,
// and the BiTest flags that hold for every binding of this draw (*fl), from the marks since that draw and the
// generations G_tex and G_buf read right before this build (gt, gb) against those read before its build. The tests
// (bi_tests, per binding) are evaluated in bind_resources' loop. NULL when nothing can be kept: no last draw in this
// command buffer, another pipeline, a chunk, a binding of another stage. A descriptor whose last build copied guest bytes or counted more than once (BiMeta, BiDesc.vol) is always
// built again.
static const BiTest *bi_plan(VkExec *ex, const VkPipeInfo *info, const uint64_t gt[4], const uint64_t gb[4], int *fl,
                             const BiSparse **sp, int *why) {
    VkExecDraw *D = ex->draw;
    const BiLast *L = &D->BL;
    if (!D->B.bi_valid || ex->chunked || L->info != info || D->BI.info != info) {
        *why = !D->B.bi_valid ? BW_NOLAST : ex->chunked ? BW_CHUNK : L->info != info ? BW_PIPE : BW_BIINFO;
        return NULL;
    }
    const RsList *l = rs_list(ex, info);
    if (!l->m.gfx) return *why = BW_NOGFX, NULL;
    int f = BT_ALWAYS;
    if (memcmp(gt, L->gt, 4 * sizeof *gt)) f |= BT_TEX;
    if (memcmp(gb, L->gb, 4 * sizeof *gb)) f |= BT_BUF;
    if (ex->dirt.prog || ex->prog != L->prog || prog_serial(ex) != L->serial) f |= BT_C1;
    if (D->c0_binst != L->binst) f |= BT_C0;
    *fl = f;
    *sp = l->sp;
    return l->t;
}

static inline int bi_again(const BiTest *t, const VkExecDirty *dt, int fl, uint8_t vol) {
    int st = t->st;
    return vol | ((t->f & fl) != 0) | ((t->f & BT_C0) && dt->ssbo[st]) | ((t->ubo & dt->ubo[st]) != 0) |
           ((t->ssbo & dt->ssbo[st]) != 0) | ((t->img & dt->img[st]) != 0) |
           (((t->tex[0] & dt->tex[st][0]) | (t->tex[1] & dt->tex[st][1])) != 0);
}

// The first of bi_again's terms that holds for t (BW_*).
static int bi_why(const BiTest *t, const VkExecDirty *dt, int fl, uint8_t vol) {
    int st = t->st, f = t->f & fl;
    if (vol) return BW_VOL;
    if (f & BT_ALWAYS) return BW_ALWAYS;
    if (f & BT_C1) return BW_C1;
    if (f & BT_C0) return BW_C0;
    if (f & BT_BUF) return BW_BUF;
    if (f & BT_TEX) return BW_TEX;
    if ((t->f & BT_C0) && dt->ssbo[st]) return BW_C0SSBO;
    if ((t->ubo & dt->ubo[st]) || (t->ssbo & dt->ssbo[st]) || (t->img & dt->img[st]) || (t->tex[0] & dt->tex[st][0]) ||
        (t->tex[1] & dt->tex[st][1]))
        return BW_SLOT;
    return BW_OTHER;
}

static int bind_why_on(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = cfg_get("TOTK_BIND_WHY");
        on = e && *e && strcmp(e, "0") != 0;
        if (on) rt_log("vk_exec: per-descriptor rebuild reasons (TOTK_BIND_WHY) on");
    }
    return on;
}

// TOTK_BIND_WHY: the set reuse census of a draw's packed descriptors d (sets [lo, hi) from d0, nd in all).
static void bw_sets(VkExec *ex, const VkPipeInfo *info, const VkDescSlot *d, const uint32_t *d0, uint32_t nd,
                    uint32_t n_sets, const uint32_t *lo, const uint32_t *hi) {
    VkExecDraw *D = ex->draw;
    BiWhy *w = &D->BW;
    uint64_t serial = prog_serial(ex);
    for (uint32_t s = 0; s < n_sets && s < 2; s++) {
        if (hi[s] == lo[s]) continue;
        uint64_t h[3] = {14695981039346656037ull, 14695981039346656037ull, 14695981039346656037ull};
        uint64_t lay = (uint64_t)(uintptr_t)(s ? info->set_layout1 : info->set_layout);
        for (int v = 0; v < 3; v++) h[v] = (h[v] ^ lay) * 1099511628211ull;
        for (uint32_t i = lo[s], k = d0[s]; i < hi[s]; i++) {
            const VkPipeBinding *b = &info->bindings[i];
            uint32_t cnt = b->count ? b->count : 1;
            int ub = b->type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            for (uint32_t j = 0; j < cnt && k < nd; j++, k++) {
                const VkDescSlot *o = &d[k];
                for (int q = 0; q < 3; q++) {
                    h[0] = (h[0] ^ o->w[q]) * 1099511628211ull;
                    if (!ub || q == 0) h[1] = (h[1] ^ o->w[q]) * 1099511628211ull, h[2] = (h[2] ^ o->w[q]) * 1099511628211ull;
                    else if (q == 2) h[1] = (h[1] ^ o->w[q]) * 1099511628211ull;
                }
                if (ub && b->kind == GFX_RES_UBO && b->res) {   // the range per (program, stage, slot)
                    uint64_t key = serial * 131 + (uint64_t)b->stage * 37 + (uint64_t)(b->res->slot + (int)j) + 1;
                    uint64_t x = key * 0x9e3779b97f4a7c15ull;
                    __typeof__(w->rg[0]) *e = &w->rg[(x >> 40) & (BW_RG - 1)];
                    w->rng[e->key != key ? 2 : e->range == o->w[2] ? 0 : 1]++;
                    e->key = key, e->range = o->w[2];
                }
            }
        }
        uint64_t key = serial * 2 + s + 1;
        __typeof__(w->sc[0][0]) *e = &w->sc[s][((key * 0x9e3779b97f4a7c15ull) >> 40) & (BW_SC - 1)];
        w->sets[s][0]++;
        if (e->key == key)
            for (int v = 0; v < 3; v++) w->sets[s][1 + v] += e->h[v] == h[v];
        e->key = key, memcpy(e->h, h, sizeof h);
    }
}

static void bw_log(BiWhy *w) {
    static const char *const kn[BWK_N] = {"uniform", "texture", "storage", "support", "texel view"};
    static const char *const rn[BW_N] = {"kept", "gfx", "nolast", "chunk", "pipe", "biinfo", "nogfx", "needw", "vol",
                                         "always", "c1", "c0", "buf", "tex", "c0ssbo", "slot", "midmv", "other"};
    double d = w->draws ? (double)w->draws : 1;
    rt_log("bind_why: %u frames, %.0f draws a frame; descriptors per draw by kind and reason (kept, then built by the "
           "first reason)", w->frames, w->draws / (w->frames ? (double)w->frames : 1));
    for (int k = 0; k < BWK_N; k++) {
        char line[1024];
        int n = 0;
        uint64_t built = 0;
        for (int r = 1; r < BW_N; r++) built += w->c[k][r];
        n += snprintf(line + n, sizeof line - (size_t)n, "kept %.3f built %.3f:", w->c[k][0] / d, built / d);
        for (int r = 1; r < BW_N; r++)
            if (w->c[k][r]) n += snprintf(line + n, sizeof line - (size_t)n, " %s %.3f", rn[r], w->c[k][r] / d);
        rt_log("bind_why: %s: %s", kn[k], line);
    }
    for (int s = 0; s < 2; s++) {
        double n = w->sets[s][0] ? (double)w->sets[s][0] : 1;
        rt_log("bind_why: set %d: %.3f a draw; equal to the program's last set %.1f%%, without uniform offsets %.1f%%, "
               "without uniform offsets and ranges %.1f%%", s, w->sets[s][0] / d, 100 * w->sets[s][1] / n,
               100 * w->sets[s][2] / n, 100 * w->sets[s][3] / n);
    }
    uint64_t rt = w->rng[0] + w->rng[1] + w->rng[2];
    double rn_ = rt ? (double)rt : 1;
    rt_log("bind_why: uniform ranges per (program, stage, slot) against the last draw's: same %.1f%%, other %.1f%%, first "
           "%.1f%% (%.2f a draw); pushes %.3f, push skips %.3f, sets written %.3f, sets reused %.3f a draw",
           100 * w->rng[0] / rn_, 100 * w->rng[1] / rn_, 100 * w->rng[2] / rn_, rt / d, w->ps[0] / d, w->ps[1] / d,
           w->ps[2] / d, w->ps[3] / d);
    w->frames = 0, w->draws = 0;
    memset(w->c, 0, sizeof w->c), memset(w->sets, 0, sizeof w->sets), memset(w->rng, 0, sizeof w->rng),
        memset(w->ps, 0, sizeof w->ps);
}

// Adds a draw's counts (TOTK_BIND_WHY) and logs every 300 frames.
static void bw_flush(VkExecDraw *D, uint32_t (*c)[BW_N], const uint64_t ps0[4]) {
    BiWhy *w = &D->BW;
    w->ps[0] += D->BS.push - ps0[0], w->ps[1] += D->BS.push_skip - ps0[1], w->ps[2] += D->BS.set_new - ps0[2],
        w->ps[3] += D->BS.set_reuse - ps0[3];
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (f != w->frame) {
        if (w->frames >= 300) bw_log(w);
        w->frame = f, w->frames++;
    }
    w->draws++;
    for (int k = 0; k < BWK_N; k++)
        for (int r = 0; r < BW_N; r++) w->c[k][r] += c[k][r];
}

// TOTK_DRAWPLAN_CHECK=1: bind_resources compares the pipeline's copies (VkPipeBinding.rc, VkPipeInfo.set_lo/set_hi)
// with the reflection entries and the set ranges they come from, and vk_usnap_find its direct index with the binary
// search; the counts go to the log at exit (vk_drawplan_check_log). Read once.
static int drawplan_check(void) {
    static int on = -1;
    int v = __atomic_load_n(&on, __ATOMIC_RELAXED);
    if (v < 0) __atomic_store_n(&on, v = rt_knob("DRAWPLAN_CHECK", "0") != 0, __ATOMIC_RELAXED);
    return v;
}
static uint64_t plan_checked, plan_bad;

static int res_differs(const GfxShaderRes *a, const GfxShaderRes *b) {
    return a->set != b->set || a->binding != b->binding || a->slot != b->slot || a->type != b->type ||
           a->format != b->format || a->flags != b->flags || a->cbuf_slot != b->cbuf_slot || a->handle != b->handle ||
           a->count != b->count || a->separate != b->separate;
}

static void plan_check(const VkPipeInfo *info) {
    uint32_t lo[2], hi[2];
    vk_pipe_set_ranges(info, lo, hi);
    uint64_t bad = memcmp(lo, info->set_lo, sizeof lo) || memcmp(hi, info->set_hi, sizeof hi) ||
                   vk_pipe_tex_mask(info) != info->tex_mask;
    if (bad && __atomic_load_n(&plan_bad, __ATOMIC_RELAXED) < 8)
        rt_log("drawplan check: set ranges [%u, %u) [%u, %u) stored as [%u, %u) [%u, %u), texture mask %#x stored as %#x",
               lo[0], hi[0], lo[1], hi[1], info->set_lo[0], info->set_hi[0], info->set_lo[1], info->set_hi[1],
               vk_pipe_tex_mask(info), info->tex_mask);
    static const GfxShaderRes none;
    for (uint32_t i = 0; i < info->n_bindings; i++) {
        const VkPipeBinding *b = &info->bindings[i];
        if (!res_differs(&b->rc, b->res ? b->res : &none)) continue;
        if (__atomic_load_n(&plan_bad, __ATOMIC_RELAXED) + bad < 8)
            rt_log("drawplan check: binding %u (kind %d) copy slot %d flags %u type %#x differs from slot %d flags %u "
                   "type %#x", (unsigned)b->binding, (int)b->kind, b->rc.slot, b->rc.flags, b->rc.type,
                   b->res ? b->res->slot : 0, b->res ? b->res->flags : 0, b->res ? b->res->type : 0);
        bad++;
    }
    __atomic_add_fetch(&plan_checked, (uint64_t)info->n_bindings + 1, __ATOMIC_RELAXED);
    if (bad) __atomic_add_fetch(&plan_bad, bad, __ATOMIC_RELAXED);
}

void vk_drawplan_check_log(void) {
    static int32_t done;
    if (!drawplan_check() || plat_xchg32(&done, 1)) return;
    uint64_t uf, ub;
    vk_usnap_check_counts(&uf, &ub);
    rt_log("drawplan check: bind plan %llu items compared (set ranges and bindings), %llu mismatches; uniform snapshot "
           "%llu lookups compared, %llu mismatches", (unsigned long long)plan_checked, (unsigned long long)plan_bad,
           (unsigned long long)uf, (unsigned long long)ub);
    rt_log("drawplan check: shader table hits without a WT probe %llu, entry missing from WT %llu; paired shader "
           "lookups %llu, differing from shader_for %llu", (unsigned long long)wt_checked, (unsigned long long)wt_bad,
           (unsigned long long)sp_checked, (unsigned long long)sp_bad);
    uint64_t rl, rh, rb, gb[5];
    vk_mem_resolve_check_counts(&rl, &rh, &rb, gb);
    uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    rt_log("drawplan check: resolve cache %llu lookups, %llu hits (%.1f%%), %llu hits differ from the index; %llu frames; "
           "pool_gen bumps: add %llu, finalize %llu, dying %llu, map %llu, shutdown %llu", (unsigned long long)rl,
           (unsigned long long)rh, rl ? 100.0 * (double)rh / (double)rl : 0.0, (unsigned long long)rb,
           (unsigned long long)fr, (unsigned long long)gb[0], (unsigned long long)gb[1], (unsigned long long)gb[2],
           (unsigned long long)gb[3], (unsigned long long)gb[4]);
}

// ---- TOTK_SLOT_DESC (SLD, section before vk_exec_drawcut_begin)

static void sld_census(void) {
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (f == SLD.frame) return;
    SLD.frame = f;
    if (++SLD.frames % 600) return;
    rt_log("slot desc check: %llu uniform and texture bindings built in draws bind_inc keeps nothing from, %.1f%% found "
           "every slot's descriptor kept; %llu compared with the build, %llu differed, %llu more differed after their "
           "generations moved under the draw", (unsigned long long)SLD.asked,
           SLD.asked ? 100.0 * (double)SLD.found / (double)SLD.asked : 0.0, (unsigned long long)SLD.cmp,
           (unsigned long long)SLD.differ, (unsigned long long)SLD.moved);
    SLD.asked = SLD.found = 0;
}

// prepare_draw, before the descriptors of a prepared graphics draw (G_tex gt, G_buf gb): the bind marks since the last
// prepared draw void the entries of their slots (bi_done clears the marks after this draw), a new submission all of
// them, and a group whose generations differ from the last draw's gets a new version.
static void sld_begin(VkExec *ex, const uint64_t gt[4], const uint64_t gb[4]) {
    SlotDesc *S = &ex->draw->SD;
    const VkExecDirty *dt = &ex->dirt;
    if (S->fence != ex->fence) S->fence = ex->fence, memset(S->uv, 0, sizeof S->uv), memset(S->tv, 0, sizeof S->tv);
    static const int nst[2] = {NVN_STAGE_VS, NVN_STAGE_FS};
    for (int s = 0; s < 2; s++)
        S->uv[s] &= ~dt->ubo[nst[s]], S->tv[s][0] &= ~dt->tex[nst[s]][0], S->tv[s][1] &= ~dt->tex[nst[s]][1];
    if (memcmp(gt, S->gt, sizeof S->gt)) memcpy(S->gt, gt, sizeof S->gt), S->gtv++;
    if (memcmp(gb, S->gb, sizeof S->gb)) memcpy(S->gb, gb, sizeof S->gb), S->gbv++;
}

// The group a binding's kept descriptors depend on (BI_BUF uniform slots 3..20, BI_TEX sampled textures), 0 when the
// binding is of another kind or stage. *s: 0 vertex, 1 fragment.
static int sld_kind(const VkPipeBinding *b, int st, int *s) {
    *s = st == NVN_STAGE_VS ? 0 : st == NVN_STAGE_FS ? 1 : -1;
    if (*s < 0) return 0;
    if (b->kind == GFX_RES_UBO) return BI_BUF;
    if (b->kind == GFX_RES_TEX && b->type != VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER &&
        b->type != VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER)
        return BI_TEX;
    return 0;
}

// bind_resources, a binding (b, r, stage st, cnt descriptors) a draw TOTK_BIND_INC keeps nothing from would build: 1
// with every descriptor and its census in o and m when each slot's entry holds (sld_begin's rules), and the group was
// not moved by a build earlier in this draw (built, midmv: bind_resources' own, read again here as for a kept binding).
static int sld_find(VkExec *ex, const VkPipeBinding *b, const GfxShaderRes *r, int st, uint32_t cnt, VkDescSlot *o,
                    BiMeta *m, const uint64_t bgt[4], const uint64_t bgb[4], int *built, int *midmv) {
    SlotDesc *S = &ex->draw->SD;
    int s, dep = sld_kind(b, st, &s);
    if (!dep || cnt > 4) return 0;
    if (SLD.cur == 3) sld_census(), SLD.asked++;
    for (uint32_t k = 0; k < cnt; k++) {
        int slot = r->slot + (int)k;
        if (dep == BI_BUF) {
            int i = slot - 3;
            if (i < 0 || i >= 18 || !(S->uv[s] >> i & 1)) return 0;
            const SldUbo *e = &S->u[s][i];
            const p_bind_buf *bb = &ex->ubo[st][i];
            if (e->v != S->gbv || e->addr != bb->addr || e->size != bb->size) return 0;
            o[k] = e->d, m[k] = e->m;
        } else {
            if (slot < 0 || slot >= 128 || !(S->tv[s][slot >> 6] >> (slot & 63) & 1)) return 0;
            const SldTex *e = &S->t[s][slot];
            if (e->v != S->gtv || e->h != ex->tex[st][slot] || e->type != r->type || e->sep != (uint8_t)r->separate)
                return 0;
            o[k] = e->d;
            memset(&m[k], 0, sizeof m[k]);
        }
    }
    int rd = dep & *built & ~*midmv;
    if (rd) *midmv |= bi_moved(ex, rd, bgt, bgb), *built &= ~rd;
    if (dep & *midmv) return 0;
    if (SLD.cur == 3) SLD.found++;
    return 1;
}

// bind_resources, after a graphics build of binding b (descriptors o, census m): the entries of its slots. found:
// check mode's sld_find answer (kd, km), compared with the build.
static void sld_fill(VkExec *ex, const VkPipeBinding *b, const GfxShaderRes *r, int st, uint32_t cnt, const VkDescSlot *o,
                     const BiMeta *m, int found, const VkDescSlot *kd, const BiMeta *km, const uint64_t bgt[4],
                     const uint64_t bgb[4]) {
    SlotDesc *S = &ex->draw->SD;
    int s, dep = sld_kind(b, st, &s);
    if (!dep) return;
    if (found) {
        int differ = 0;
        for (uint32_t k = 0; k < cnt && !differ; k++)
            differ = memcmp(&kd[k], &o[k], sizeof *o) || memcmp(&km[k], &m[k], sizeof *m);
        SLD.cmp++;
        // moved: the group moved since the draw's start, by a game thread (a slot registered under the draw, the race
        // off mode shares) or by this build itself; logged apart, a few times
        int moved = differ && bi_moved(ex, dep, bgt, bgb) != 0;
        uint64_t nlog = !differ ? 8 : moved ? SLD.moved++ + 4 : SLD.differ++;
        if (nlog < 8)
            rt_log("slot desc check: program %llu, binding %u (stage %d, %s slot %d): kept %016llx %016llx %016llx, built "
                   "%016llx %016llx %016llx%s", (unsigned long long)prog_serial(ex), (unsigned)b->binding, st,
                   dep == BI_BUF ? "uniform" : "texture", r->slot, (unsigned long long)kd[0].w[0],
                   (unsigned long long)kd[0].w[1], (unsigned long long)kd[0].w[2], (unsigned long long)o[0].w[0],
                   (unsigned long long)o[0].w[1], (unsigned long long)o[0].w[2],
                   moved ? "; its generations moved during the draw" : "");
    }
    for (uint32_t k = 0; k < cnt; k++) {
        int slot = r->slot + (int)k;
        int keep = !m[k].vol && m[k].n <= (dep == BI_BUF ? 1 : 0);   // one count at most, nothing transient
        if (dep == BI_BUF) {
            int i = slot - 3;
            if (i < 0 || i >= 18) continue;
            if (!keep) {
                S->uv[s] &= ~(1u << i);
                continue;
            }
            const p_bind_buf *bb = &ex->ubo[st][i];
            S->u[s][i] = (SldUbo){.d = o[k], .m = m[k], .addr = bb->addr, .size = bb->size, .v = S->gbv};
            S->uv[s] |= 1u << i;
        } else {
            if (slot < 0 || slot >= 128) continue;
            uint64_t bit = 1ull << (slot & 63);
            if (!keep) {
                S->tv[s][slot >> 6] &= ~bit;
                continue;
            }
            S->t[s][slot] = (SldTex){.d = o[k], .h = ex->tex[st][slot], .v = S->gtv, .type = (uint16_t)r->type,
                                     .sep = (uint8_t)r->separate};
            S->tv[s][slot >> 6] |= bit;
        }
    }
}

static void bind_sets(VkExec *ex, const VkPipeInfo *info, const VkDescSlot *d, const uint32_t d0[2], uint32_t nd,
                      const uint32_t *lo, const uint32_t *hi, int bim, int inc, const int changed[2], int fkeep, int trim);

static void bind_resources(VkExec *ex, const VkPipeInfo *info, const uint64_t *bgt, const uint64_t *bgb) {
    VkExecDraw *D = ex->draw;
    const int dr = vk_drawrest;
    VkWriteDescriptorSet *w = ex->draw->w;
    VkBufferView *bv = ex->draw->bv;
    if (info->n_bindings > MAX_BINDINGS) rt_fatal("vk: %u descriptor bindings exceed the replay's %d", info->n_bindings, MAX_BINDINGS);
    bind_stats(ex->draw, info);
    int gfx = info->bind_point == VK_PIPELINE_BIND_POINT_GRAPHICS;
    // TOTK_BIND_INC: a graphics build writes BI's array and per-descriptor census (bgt: a prepared draw's), on builds
    // only the bindings bi_plan names, check builds everything and compares what on would have kept.
    int bim = gfx && bgt ? bind_inc_mode() : 0;
    int fl = 0, wwhole = BW_GFX;   // TOTK_BIND_WHY: why the whole draw is not incremental
    const BiSparse *bsp = NULL;
    const BiTest *bt = bim ? bi_plan(ex, info, bgt, bgb, &fl, &bsp, &wwhole) : NULL;
    int inc = bt != NULL;
    int why = bind_inc_mode() == 1 && bind_why_on() && gfx;
    // TOTK_SLOT_DESC (sld_find): its side for this prepared graphics draw; sl_d, sl_m: an entry's answer
    int sld = bim && !ex->chunked ? D->sld_side : 0;
    VkDescSlot sl_d[4];
    BiMeta sl_m[4];
    uint32_t wc[BWK_N][BW_N];
    uint64_t wps[4] = {D->BS.push, D->BS.push_skip, D->BS.set_new, D->BS.set_reuse};
    if (why) memset(wc, 0, sizeof wc);
    VkDescSlot *d = bim ? D->BI.d : ex->draw->d;
    BiMeta *meta = bim ? D->BI.meta : NULL;
    int skip = gfx && bim != 1 ? bind_skip_on() : 0, same = 0, was_valid = D->B.res_valid;
    // TOTK_FRAGSKIP (frag_skip_mode): ftrack, the fragment set's inputs are compared and its build recorded; fcand, they
    // equal the last draw's and ds_last[1] holds that draw's set; fchk, check mode builds it anyway.
    int fm = skip == 1 && !bim ? frag_skip_mode() : 0, fchk = fm == 3;
    int ftrack = fchk || RT_KNOB_ON(fm), fcand = 0, fkeep = 0, fbuilt = 0, fvol0 = 0;
    const RsList *frl = NULL;
    if (skip) {
        same = bind_sig(ex, info);
        if (ftrack) {
            frl = rs_list(ex, info);
            ftrack = frl->f.fok;
        }
        int fsame = ftrack && frag_sig(ex, frl);
        if (ftrack) fs_count(D, 0);
        if (same && was_valid && skip == 1) {
            for (int i = 0; i < D->RS.ncnt && vk_mem_counting; i++) vk_mem_count(D->RS.cnt[i].cls, D->RS.cnt[i].use, D->RS.cnt[i].bytes);
            D->BS.bind_skip++;
            ex->recorded++;
            if (ftrack) fs_count(D, 1);
            else D->B.fs_valid = 0;
            return;
        }
        fcand = fsame && D->B.fs_valid && D->B.ds_last[1] && D->B.ds_last_layout[1] == info->set_layout1 &&
                D->DS.n[1] == frl->f.fnd * (uint32_t)sizeof(VkDescSlot);
        D->B.fs_valid = 0;    // until the build below ends
        D->B.res_valid = 0;   // until the build below ends
        if (skip == 2) memcpy(D->RS.pcnt, D->RS.cnt, sizeof D->RS.cnt), D->RS.pncnt = D->RS.ncnt;
        D->RS.rec = 1, D->RS.ncnt = 0, D->RS.cnt_over = 0, D->RS.volatile_ = 0, D->RS.cmds = 0;
    }
    uint32_t n_sets = info->n_sets ? info->n_sets : 1;
    // TOTK_DRAWREST: the set ranges stored with the pipeline (VkPipeInfo.set_lo, set_hi) and the sampled textures' memo
    // entries fetched ahead (td_prefetch); off, the ranges are found from the bindings' set numbers here.
    uint32_t lo_c[2], hi_c[2], d0[2] = {0, 0};                 // bindings [lo, hi) and first descriptor per set
    const uint32_t *lo = lo_c, *hi = hi_c;
    int need_w = 0;                                             // a set without a template: fill the write structs
    // TOTK_DRAWTRIM (drawtrim): with bind_inc on, the prefetch waits for the bindings this draw builds
    int trim = gfx && bim == 1 ? drawtrim() : 0, pf_late = dr && trim && td_mode();
    if (dr) {
        lo = info->set_lo, hi = info->set_hi;
        if (drawplan_check()) plan_check(info);
        if (td_mode() && trim != 1) td_prefetch(ex, info, 0);
    } else {
        vk_pipe_set_ranges(info, lo_c, hi_c);
    }
    for (uint32_t s = 0; s < n_sets; s++)
        if (hi[s] > lo[s] && !info->tpl[s]) need_w = 1;
    if (inc && need_w) inc = 0, wwhole = BW_NEEDW;   // a set without a template reads the write structs, which only a full build fills
    // TOTK_BIND_DIRTY: on visits only the bindings in want (sparse); check visits all and verifies want covers each
    // binding bi_again builds (wchk).
    uint64_t want[2] = {0, 0};
    int sparse = 0, wchk = 0;
    if (inc && bid_sparse && bim) {
        int ok = bi_sparse_want(bsp, &ex->dirt, fl, D->BI.volm, want);
        sparse = ok && bim == 1, wchk = ok && bim == 2;
    }
    if (bim == 2 && bid_sparse) D->BC.dchk[DK_ALL]++, D->BC.dchk[DK_INC] += inc;
    if (pf_late) {   // TOTK_DRAWTRIM: the bindings the loop below keeps read no memo entry
        uint32_t keep = 0;
        if (inc)
            for (uint32_t m = info->tex_mask; m; m &= m - 1) {
                uint32_t i = (uint32_t)__builtin_ctz(m);
                if (sparse ? !(want[i >> 6] >> (i & 63) & 1) : !bi_again(&bt[i], &ex->dirt, fl, D->BI.vol[i])) keep |= 1u << i;
            }
        if (trim == 1) {
            td_prefetch(ex, info, keep);
        } else {   // check: prefetched in full above
            dt_log();
            DT.pf_all += (uint64_t)__builtin_popcount(info->tex_mask), DT.pf_skip += (uint64_t)__builtin_popcount(keep);
        }
    }
    if (sparse && n_sets == 2) d0[1] = lo[1] < info->n_bindings ? bsp->doff[lo[1]] : bsp->nd;
    if (sparse && vk_mem_counting)   // the kept bindings count again what their build counted
        for (uint32_t i = 0; i < info->n_bindings; i++) {
            if (want[i >> 6] >> (i & 63) & 1) continue;
            uint32_t c = info->bindings[i].count ? info->bindings[i].count : 1;
            for (uint32_t k = 0; k < c; k++)
                if (meta[bsp->doff[i] + k].n) vk_mem_count(meta[bsp->doff[i] + k].cls, meta[bsp->doff[i] + k].use, meta[bsp->doff[i] + k].bytes);
        }
    int changed[2] = {!inc, !inc};   // inc: a descriptor of the set differs from the last build's
    if (bim == 2 && inc) {   // check: the descriptors before the build, to compare those on would have kept
        uint32_t n = 0;
        for (uint32_t i = 0; i < info->n_bindings; i++) n += info->bindings[i].count ? info->bindings[i].count : 1;
        memcpy(D->BI.old, d, n * sizeof *d), memcpy(D->BI.mold, meta, n * sizeof *meta);
    }
    uint32_t nd = 0;
    // inc: the generations a build in this draw moved (BI_TEX, BI_BUF); per group, a binding was built since it was
    // last read. A kept binding also depends on the generations its build reads: a lookup or resolve of a binding built
    // again in this draw may move them (an entry made, a mirror created), and the bindings after it are then built too.
    int midmv = 0, built = 0;
    // check: the generation groups a kept binding's build moved (on never runs that build, so a later kept binding of
    // the group would be compared with a state on does not reach: counted apart, not as a mismatch)
    int ckmv = 0;
    const VkExecDirty *dt = &ex->dirt;
    const uint32_t nb = info->n_bindings;
    for (int pass = 0; pass < 2; pass++) {
    for (uint32_t i = sparse ? bi_next(want, 0, nb) : 0; i < nb; i = sparse ? bi_next(want, i + 1, nb) : i + 1) {
        const VkPipeBinding *b = &info->bindings[i];
        const GfxShaderRes *r = dr ? &b->rc : b->res;   // TOTK_DRAWREST: the pipeline's copy of b->res (zero for the support buffer)
        uint32_t cnt = b->count ? b->count : 1;
        if (sparse) nd = bsp->doff[i];
        if (nd + cnt > MAX_DESC) rt_fatal("vk: %u descriptors exceed the replay's %d", nd + cnt, MAX_DESC);
        if (n_sets == 2 && i == lo[1]) {
            d0[1] = nd;
            if (ftrack) {   // the fragment set: kept, or built with its census counts and transient copies recorded apart
                if (fcand && !fs_gens_same(ex)) fcand = 0;
                if (fcand && !fchk) {
                    for (int k = 0; k < D->RS.fncnt; k++) count_use(D, D->RS.fcnt[k].cls, D->RS.fcnt[k].use, D->RS.fcnt[k].bytes);
                    nd += frl->f.fnd;
                    fkeep = 1;
                    break;
                }
                if (fchk) memcpy(D->RS.pfcnt, D->RS.fcnt, sizeof D->RS.fcnt), D->RS.pfncnt = D->RS.fncnt;
                fvol0 = D->RS.volatile_;
                D->RS.volatile_ = 0, D->RS.frec = 1, D->RS.fncnt = 0, D->RS.fcnt_over = 0;
                fbuilt = 1;
            }
        }
        VkDescSlot *o = &d[nd];
        int st = nvn_stage_of(b->stage), kind = 0;   // kind: 0 buffer, 1 image, 2 texel buffer view
        uint32_t set_of = n_sets == 2 && i >= lo[1] ? 1 : 0;
        int keepb = 0;
        if (wchk) D->BC.dchk[DK_BIND]++;
        if (wchk && bi_again(&bt[i], dt, fl, D->BI.vol[i]) && !(want[i >> 6] >> (i & 63) & 1))
            D->BC.dchk[DK_MISM]++, bi_mismatch(ex, BIM_DESC, "binding %u (stage %d, kind %d): built by bi_again, not in the dirty map's set",
                        (unsigned)b->binding, st, (int)b->kind);
        if (inc && !sparse && !bi_again(&bt[i], dt, fl, D->BI.vol[i])) {
            int dep = bt[i].dep, rd = dep & built & ~midmv;
            if (rd) {
                uint64_t g[4];
                if (rd & BI_TEX) bi_gt(ex, g), midmv |= memcmp(g, bgt, sizeof g) ? BI_TEX : 0;
                else bi_gb(ex, g), midmv |= memcmp(g, bgb, sizeof g) ? BI_BUF : 0;
                built &= ~rd;
            }
            keepb = !(dep & midmv);
        }
        // TOTK_SLOT_DESC: a binding bind_inc would build in a draw it keeps nothing from takes its slots' descriptors
        // from their last build (on), or check builds it and compares (sld_fill)
        int sl_ok = sld && !inc && !why && !need_w ? sld_find(ex, b, r, st, cnt, sl_d, sl_m, bgt, bgb, &built, &midmv) : 0;
        if (sl_ok && sld == 1) {   // as a kept binding: what its build counted is counted again
            memcpy(o, sl_d, cnt * sizeof *o), memcpy(&meta[nd], sl_m, cnt * sizeof *meta);
            for (uint32_t k = 0; k < cnt; k++)
                if (meta[nd + k].n) vk_mem_count(meta[nd + k].cls, meta[nd + k].use, meta[nd + k].bytes);
            D->BI.vol[i] = 0;
            if (i < 128) D->BI.volm[i >> 6] &= ~(1ull << (i & 63));
            nd += cnt;
            continue;
        }
        if (!keepb) built = BI_TEX | BI_BUF;
        if (why) {
            int k = b->kind == VK_PIPE_SUPPORT ? BWK_SUP : b->kind == GFX_RES_UBO ? BWK_UBO : b->kind == GFX_RES_SSBO ? BWK_SSBO
                  : b->type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER || b->type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER
                      ? BWK_VIEW : BWK_TEX;
            int rsn = keepb ? BW_KEPT : !inc ? wwhole : !bi_again(&bt[i], dt, fl, D->BI.vol[i]) ? BW_MIDMV
                    : bi_why(&bt[i], dt, fl, D->BI.vol[i]);
            wc[k][rsn] += cnt;
        }
        if (bim == 1 && keepb) {   // kept: what it counted is counted again
            for (uint32_t k = 0; k < cnt; k++)
                if (meta[nd + k].n) vk_mem_count(meta[nd + k].cls, meta[nd + k].use, meta[nd + k].bytes);
            nd += cnt;
            continue;
        }
        uint64_t ckg[4];
        int ckdep = bim == 2 && keepb ? bt[i].dep : 0;   // check: the generations before a kept binding's build
        if (ckdep & BI_TEX) bi_gt(ex, ckg);
        else if (ckdep) bi_gb(ex, ckg);
        VkDescSlot prev[4];   // on: the descriptors before the build, to tell whether the set changed
        int cmp = inc && bim == 1 && cnt <= 4 && !changed[set_of];
        if (cmp) memcpy(prev, o, cnt * sizeof *o);
        else if (inc && bim == 1) changed[set_of] = 1;
        if (meta) memset(&meta[nd], 0, cnt * sizeof *meta);
#define BI_CUR(k) (D->BI.cur = meta ? &meta[nd + (k)] : NULL)
        if (b->kind == VK_PIPE_SUPPORT) {
            float in[SUP_IN];
            support_in(ex, in);
            if (!D->B.sup_valid || MX_NE(in, D->B.sup_in, sizeof in)) {   // support_fill reads only these
                uint8_t tmp[SUPPORT_BYTES];
                support_fill(tmp, in);
                MX_CPY(D->B.sup_in, in, sizeof in);
                if (!D->B.sup_valid || MX_NE(tmp, D->B.support, SUPPORT_BYTES)) {   // a new buffer only when the contents changed
                    VkBuffer sb;
                    VkDeviceSize so;
                    MX_CPY(scratch(ex, SUPPORT_BYTES, &sb, &so), tmp, SUPPORT_BYTES);
                    MX_CPY(D->B.support, tmp, SUPPORT_BYTES);
                    D->B.sup_buf = sb, D->B.sup_off = so, D->B.sup_valid = 1;
                }
            }
            o->buffer = (VkDescriptorBufferInfo){D->B.sup_buf, D->B.sup_off, SUPPORT_BYTES};
        } else if (b->kind == GFX_RES_UBO) {
            for (uint32_t k = 0; k < cnt; k++) BI_CUR(k), o[k].buffer = ubo_info(ex, st, r->slot + (int)k);
        } else if (b->kind == GFX_RES_SSBO) {
            for (uint32_t k = 0; k < cnt; k++) BI_CUR(k), o[k].buffer = ssbo_info(ex, st, r, r->flags & 1);
        } else if (b->kind == GFX_RES_TEX || b->kind == GFX_RES_IMG) {
            int img = b->kind == GFX_RES_IMG;
            if (b->type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER || b->type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER) {
                kind = 2;
                for (uint32_t k = 0; k < cnt; k++) {   // buffer textures are not replayed yet
                    o[k].w[0] = 0, o[k].w[1] = 0, o[k].w[2] = 0;
                    o[k].view = Z.zview;
                    if (need_w) bv[nd + k] = Z.zview;
                }
            } else {
                kind = 1;
                int locked = 0;   // tex_info takes the texture lock for the lookups that need it
                for (uint32_t k = 0; k < cnt; k++) {
                    int slot = r->slot + (int)k;
                    uint64_t h = 0;
                    if (img) h = slot >= 0 && slot < 32 ? ex->img[st][slot] : 0;
                    else h = slot >= 0 && slot < 128 ? ex->tex[st][slot] : 0;
                    BI_CUR(k);
                    tex_info(ex, r, h, img, r->separate, &o[k].image, &locked);
                    o[k].w[2] = (uint32_t)o[k].image.imageLayout;   // zero the tail padding
                }
                if (locked) vk_texture_unlock();
            }
        } else {
            rt_fatal("vk: binding %u has an unknown kind %d", (unsigned)b->binding, (int)b->kind);
        }
        D->BI.cur = NULL;
#undef BI_CUR
        if (meta) {
            uint8_t v = 0;
            for (uint32_t k = 0; k < cnt; k++) v |= meta[nd + k].vol;
            D->BI.vol[i] = v;
            if (i < 128) {
                if (v) D->BI.volm[i >> 6] |= 1ull << (i & 63);
                else D->BI.volm[i >> 6] &= ~(1ull << (i & 63));
            }
            if (sld) sld_fill(ex, b, r, st, cnt, o, &meta[nd], sl_ok, sl_d, sl_m, bgt, bgb);
        }
        if (cmp && memcmp(prev, o, cnt * sizeof *o)) changed[set_of] = 1;
        int ckself = 0;
        if (ckdep) {
            uint64_t g2[4];
            if (ckdep & BI_TEX) bi_gt(ex, g2);
            else bi_gb(ex, g2);
            ckself = memcmp(g2, ckg, sizeof g2) != 0;
        }
        if (bim == 2 && keepb && (bt[i].dep & ckmv)) {   // an earlier check-only build moved its generations
            D->BC.ckart++;
            keepb = 0;
        }
        if (ckself) ckmv |= ckdep;
        if (bim == 2 && keepb) {   // check: on would have kept these
            D->BC.checked++;
            for (uint32_t k = 0; k < cnt; k++) {
                const BiMeta *mo = &D->BI.mold[nd + k], *mn = &meta[nd + k];
                if (!memcmp(&D->BI.old[nd + k], &o[k], sizeof *o) && mo->n == mn->n &&
                    (!mn->n || (mo->cls == mn->cls && mo->use == mn->use && mo->bytes == mn->bytes)))
                    continue;
                // A kept texture binding implies bgt equals the last build's G_tex, so the slot generation the draw
                // read before its lookups (bgt[0] high half) is the one the kept descriptor was built under. Moved
                // since: the slot was registered again (or an entry at its storage changed) during this draw, after
                // on would have stopped looking; off mode's lookup races the same change. Not moved: a change the
                // generation missed, a real bind_inc bug.
                uint32_t g0 = (uint32_t)(bgt[0] >> 32), gnow = kind == 1 ? vk_texture_slots_gen() : g0;
                if (gnow != g0) {
                    bi_slot_moved(ex, "binding %u (stage %d, slot %d + %u, set %u): kept %016llx, built %016llx; slot "
                                  "generation %#x at the draw's read, %#x before its own lookups, %#x now", g0,
                                  (unsigned)b->binding, st, r ? r->slot : -1, k, set_of,
                                  (unsigned long long)D->BI.old[nd + k].w[0], (unsigned long long)o[k].w[0], g0,
                                  ckdep & BI_TEX ? (unsigned)(ckg[0] >> 32) : 0u, gnow);
                    break;
                }
                bi_mismatch(ex, BIM_DESC, "binding %u (stage %d, kind %d, slot %d + %u, set %u): kept %016llx %016llx %016llx, "
                            "built %016llx %016llx %016llx; census %d/%d/%llu x%u, now %d/%d/%llu x%u; its own build "
                            "moved the generations %d, the pipeline writes storage %d", (unsigned)b->binding,
                            st, (int)b->kind, b->res ? r->slot : -1, k, set_of, (unsigned long long)D->BI.old[nd + k].w[0],
                            (unsigned long long)D->BI.old[nd + k].w[1], (unsigned long long)D->BI.old[nd + k].w[2],
                            (unsigned long long)o[k].w[0], (unsigned long long)o[k].w[1], (unsigned long long)o[k].w[2],
                            mo->cls, mo->use, (unsigned long long)mo->bytes, mo->n, mn->cls, mn->use,
                            (unsigned long long)mn->bytes, mn->n, ckself, (int)rs_list(ex, info)->m.wr);
                break;
            }
        }
        if (need_w) {
            w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                          .dstBinding = b->binding, .descriptorCount = cnt, .descriptorType = b->type};
            if (kind == 0) w[i].pBufferInfo = &o->buffer;   // a VkDescSlot is as large as either info struct
            else if (kind == 1) w[i].pImageInfo = &o->image;
            else w[i].pTexelBufferView = &bv[nd];
        }
        nd += cnt;
    }
    if (wchk) {   // check: whether on would build again in a second pass (a generation moved in this draw)
        uint64_t g2[4];
        int mv2 = 0;
        bi_gt(ex, g2), mv2 |= memcmp(g2, bgt, sizeof g2) != 0;
        bi_gb(ex, g2), mv2 |= memcmp(g2, bgb, sizeof g2) != 0;
        D->BC.dchk[DK_DRAWS]++, D->BC.dchk[DK_PASS2] += mv2;
    }
    if (!sparse) break;
    nd = bsp->nd;
    if (pass) break;
    // A build in this draw moved a generation that kept bindings' builds read (an entry made, a mirror created): those
    // bindings are built too, in a second pass (bind_inc's midmv rebuilds only the ones after the move; any is safe).
    uint64_t w2[2] = {0, 0};
    int mv = bi_moved(ex, BI_TEX | BI_BUF, bgt, bgb);
    for (uint32_t j = 0; mv && j < nb && j < 128; j++)
        if (!(want[j >> 6] >> (j & 63) & 1) && (bt[j].dep & mv)) w2[j >> 6] |= 1ull << (j & 63);
    if (!(w2[0] | w2[1])) break;
    want[0] = w2[0], want[1] = w2[1];
    D->BS.dirty_pass2++;
    }
    // A pipeline without fragment bindings (no fragment shader: depth, shadow and capture passes) has an empty set 1 that
    // the loop above never reaches, so d0[1] stayed 0, set 0's size (d0[1] - d0[0]) came out 0 in the bind loop below and
    // set 0 was neither pushed nor bound: the draw read the descriptors of the draw before it, under another layout.
    // The empty set 1 starts where the descriptors end.
    if (n_sets == 2 && lo[1] >= nb) d0[1] = nd;
    if (why) bw_sets(ex, info, d, d0, nd, n_sets, lo, hi);
    if (fbuilt) {
        D->RS.frec = 0, D->RS.fvol = D->RS.volatile_;
        D->RS.volatile_ |= fvol0;
        if (fcand) fs_check(ex, &d[d0[1]], nd - d0[1]);   // check mode: what on would have kept
    }
    bind_sets(ex, info, d, d0, nd, lo, hi, bim, inc, changed, fkeep, trim);
    if (skip) {
        D->RS.rec = 0;
        // An equal next draw records nothing when every push set holds its push (TOTK_PUSH_SKIP on) and nothing made
        // the build unrepeatable; allocated sets are always bound to the one written last.
        int valid = !D->RS.volatile_ && !D->RS.cnt_over && D->RS.hn;
        for (uint32_t s = 0; s < n_sets; s++)
            if (hi[s] > lo[s] && (s ? info->push1 : info->push) && !D->B.ds_pushed[s]) valid = 0;
        if (skip == 2) {   // with the pipeline info equal (bind_sig), the packed descriptors determine every write
            uint32_t n = (uint32_t)(nd * sizeof *d);
            int wr = n != D->RS.ckn || memcmp(D->RS.ck, d, n);
            int cn = D->RS.ncnt != D->RS.pncnt || memcmp(D->RS.cnt, D->RS.pcnt, sizeof D->RS.cnt[0] * (size_t)D->RS.ncnt);
            if (same && was_valid && (wr || cn || D->RS.cmds))
                rt_fatal("vk_exec: descriptor build skip check: a draw of program %llu with the inputs of the previous one "
                         "gets %s", (unsigned long long)ex->prog->serial,
                         D->RS.cmds ? "descriptor commands" : wr ? "other writes" : "other census counts");
            if (same && was_valid) D->BS.bind_skip++;   // the draws a skip would have spared, compared instead
            D->RS.ckn = n;
            memcpy(D->RS.ck, d, n);
        }
        D->B.res_valid = valid;
        if (ftrack) {
            D->B.fs_valid = fkeep || (fbuilt && !D->RS.fvol && !D->RS.fcnt_over);
            fs_count(D, fkeep || (fchk && fcand) ? 2 : 3);
        }
    }
    if (bim) D->BI.info = info;
    if (why) bw_flush(D, wc, wps);
    ex->recorded++;
}

// The layout, push and set reuse steps of a descriptor build: the full build (bind_resources) and the uniform-only
// update (bind_uniforms) record their sets through here.
static void bind_sets(VkExec *ex, const VkPipeInfo *info, const VkDescSlot *d, const uint32_t d0[2], uint32_t nd,
                      const uint32_t *lo, const uint32_t *hi, int bim, int inc, const int changed[2], int fkeep, int trim) {
    VkExecDraw *D = ex->draw;
    VkWriteDescriptorSet *w = D->w;
    uint32_t n_sets = info->n_sets ? info->n_sets : 1;
    int gfx = info->bind_point == VK_PIPELINE_BIND_POINT_GRAPHICS;
    // Under the validation layer, a new graphics layout binds set 1 before set 0 is pushed or bound. The layer (SDK
    // 1.4.363, PipelineLayoutCompatDef::operator==) takes any two INDEPENDENT_SETS layouts as compatible, so
    // vkCmdPushDescriptorSetKHR keeps the push set it made for an earlier layout and drops writes to bindings that
    // layout lacks (false VUID-vkCmdDrawIndexed-None-08114, then an access violation inside the layer). A bind at set 1
    // disturbs set 0 by its canonical id, which drops the layer's push set: the push after it gets a new one.
    int set1_first = 0;
    if (gfx && info->layout != D->B.ds_layout) {   // another layout: sets bound before may be disturbed
        D->B.ds_layout = info->layout;
        D->B.ds_bound[0] = D->B.ds_bound[1] = VK_NULL_HANDLE;
        D->B.ds_pushed[0] = D->B.ds_pushed[1] = 0;
        set1_first = n_sets == 2 && vk_ctx()->validation;
    }
    for (uint32_t k = 0; k < n_sets; k++) {
        uint32_t s = set1_first ? 1 - k : k, i0 = lo[s], i1 = hi[s];
        const VkDescSlot *ds = &d[d0[s]];
        uint32_t dbytes = (uint32_t)(((s + 1 < n_sets ? d0[s + 1] : nd) - d0[s]) * sizeof *d);
        if (s && i1 == i0) {               // no fragment stage: set 1 is empty and unused
            if (set1_first) {              // bound only to drop the layer's push set (comment above)
                VkDescriptorSet set = alloc_set(ex, info->set_layout1);
                vkCmdBindDescriptorSets(ex->cb, info->bind_point, info->layout, 1, 1, &set, 0, NULL);
                D->B.ds_bound[1] = set, D->B.ds_pushed[1] = 0;
                D->RS.cmds++;
            }
            continue;
        }
        if (s ? info->push1 : info->push) {
            uint32_t n = gfx && push_skip_on() ? dbytes : 0;
            if (inc && bim == 1 && !changed[s] && n && D->B.ds_pushed[s] && D->DS.pn[s] == n) {   // psig holds ds
                D->BS.push_skip++;
                continue;
            }
            if (n && D->B.ds_pushed[s] && D->DS.pn[s] == n && !D->B.psig_stale[s] && MX_EQ(D->DS.psig[s], ds, n)) {
                if (D->B.psig_would[s]) DT.push_extra++;   // TOTK_DRAWTRIM=check: the trimmed psig would not skip it
                D->BS.push_skip++;
                continue;
            }
            if (info->tpl[s]) rec_push_tpl(vk_pipeline_push_tpl_fn(), ex->cb, info->tpl[s], info->layout, s, ds, dbytes);
            else rec_push(vk_pipeline_push_fn(), ex->cb, info->bind_point, info->layout, s, i1 - i0, w + i0);
            D->BS.push++;
            D->RS.cmds++;
            if (gfx) {
                D->B.ds_bound[s] = VK_NULL_HANDLE, D->B.ds_pushed[s] = n != 0;
                // TOTK_DRAWTRIM: an incremental push leaves psig (its skip above reads changed[] and pn alone)
                int lean = inc && trim && n;
                if (n && lean && trim == 1) D->DS.pn[s] = n, D->B.psig_stale[s] = 1;
                else if (n) D->DS.pn[s] = n, MX_CPY(D->DS.psig[s], ds, n), D->B.psig_stale[s] = 0;
                if (trim == 3) D->B.psig_would[s] = (uint8_t)lean, DT.push_trim += (uint64_t)lean;
            }
        } else if (!gfx || s > 1) {
            VkDescriptorPool pool = VK_NULL_HANDLE;
            VkDescriptorSet set = alloc_set_from(ex, s ? info->set_layout1 : info->set_layout, &pool);
            write_set(ex, info, s, set, pool, ds, dbytes, w, i0, i1);
            vkCmdBindDescriptorSets(ex->cb, info->bind_point, info->layout, s, 1, &set, 0, NULL);
        } else {
            VkDescriptorSetLayout sl = s ? info->set_layout1 : info->set_layout;
            VkDescriptorSet set = D->B.ds_last[s];
            int kept = (inc && bim == 1 && !changed[s] && set && D->B.ds_last_layout[s] == sl && D->DS.n[s] == dbytes) ||
                       (s == 1 && fkeep);   // fcand checked ds_last[1]
            if (!kept && (!set || D->B.ds_last_layout[s] != sl || D->DS.n[s] != dbytes || MX_NE(D->DS.sig[s], ds, dbytes))) {
                VkDescriptorPool pool = VK_NULL_HANDLE;
                set = bim == 1 && !ex->chunked && !bid_sparse ? alloc_set_batched(ex, sl, &pool) : alloc_set_from(ex, sl, &pool);
                write_set(ex, info, s, set, pool, ds, dbytes, w, i0, i1);
                D->B.ds_last[s] = set, D->B.ds_last_layout[s] = sl, D->DS.n[s] = dbytes;
                MX_CPY(D->DS.sig[s], ds, dbytes);
                D->BS.set_new++;
                D->RS.cmds++;
            } else {
                D->BS.set_reuse++;
            }
            if (D->B.ds_bound[s] != set) {
                vkCmdBindDescriptorSets(ex->cb, info->bind_point, info->layout, s, 1, &set, 0, NULL);
                D->B.ds_bound[s] = set, D->B.ds_pushed[s] = 0;
                D->RS.cmds++;
            }
        }
    }
}

// ---- draws

static void bind_pipeline(VkExec *ex, VkPipelineBindPoint bp, VkPipeline p) {
    VkExecDraw *D = ex->draw;
    int k = bp == VK_PIPELINE_BIND_POINT_COMPUTE;
    if (D->B.pipe[k] == p) return;
    vkCmdBindPipeline(ex->cb, bp, p);
    ex->recorded++;
    D->B.pipe[k] = p;
    if (!k) D->B.st_valid = 0;
}

static VkViewport draw_viewport(VkExec *ex) {
    float x = 0, y = 0, w = (float)ex->pass_w, h = (float)ex->pass_h;
    if (ex->has_vp) {
        float k = ex->pass_scale > 1 ? (float)ex->pass_scale : 1.0f;
        x = ex->vp[0][0] * k, y = ex->vp[0][1] * k, w = ex->vp[0][2] * k, h = ex->vp[0][3] * k;
    }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    VkViewport v = {x, y + h, w, -h, ex->depth_range[0], ex->depth_range[1]};   // the y flip: negative height
    vk_dlaa_viewport(ex, &v);   // the scene's draws move by the DLAA jitter
    return v;
}

// A volume mask draw records its own depth bias in place of the game's: ex->volume_bias, which prepare_draw sets from
// vk_pipeline_volume_bias where the draw's dynamic state changes.
static void record_fixed(VkExec *ex) {
    VkCommandBuffer cb = ex->cb;
    int vb = ex->volume_bias;
    if (ex->dirty & VK_EXEC_DIRTY_VIEWPORT) {
        VkViewport v = draw_viewport(ex);
        vkCmdSetViewportWithCount(cb, 1, &v);
        ex->recorded++;
    }
    if (ex->dirty & VK_EXEC_DIRTY_SCISSOR) {
        VkRect2D r = vk_exec_scissor(ex);
        vkCmdSetScissorWithCount(cb, 1, &r);
        ex->recorded++;
    }
    if (ex->dirty & VK_EXEC_DIRTY_DEPTH_BIAS) {
        if (vb) vkCmdSetDepthBias(cb, VOLUME_BIAS_UNITS * (float)vb, 0.0f, VOLUME_BIAS_SLOPE * (float)vb);
        else vkCmdSetDepthBias(cb, ex->poly_offset.units, ex->poly_offset.clamp, ex->poly_offset.factor);
        ex->recorded++;
    }
    if (ex->dirty & VK_EXEC_DIRTY_BLEND_CONST) {
        vkCmdSetBlendConstants(cb, ex->blend_color);
        ex->recorded++;
    }
    VkExecDraw *D = ex->draw;
    if (ex->dirty & VK_EXEC_DIRTY_STENCIL) {
        for (int f = 0; f < 2; f++) {
            VkStencilFaceFlags face = f ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
            // Clamp the dynamic write mask to 0 when all stencil ops are KEEP so drivers keep Early-Stencil active.
            uint32_t wm = stencil_writes_face(ex, &ex->pipe, f) ? ex->st_wmask[f] : 0;
            vkCmdSetStencilCompareMask(cb, face, ex->st_vmask[f]);
            vkCmdSetStencilWriteMask(cb, face, wm);
            vkCmdSetStencilReference(cb, face, ex->st_ref[f]);
            D->B.st_wmask[f] = wm;
            ex->recorded += 3;
        }
        D->B.st_wmask_valid = 1;
    } else if (!D->B.st_wmask_valid || ex->pipe.ds.st) {
        for (int f = 0; f < 2; f++) {
            uint32_t wm = stencil_writes_face(ex, &ex->pipe, f) ? ex->st_wmask[f] : 0;
            if (!D->B.st_wmask_valid || D->B.st_wmask[f] != wm) {
                VkStencilFaceFlags face = f ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
                vkCmdSetStencilWriteMask(cb, face, wm);
                D->B.st_wmask[f] = wm;
                ex->recorded++;
            }
        }
        D->B.st_wmask_valid = 1;
    }
    ex->dirty = 0;
}

// TOTK_VB_USED=0: every bound stream is resolved and bound, also those the draw's vertex input does not read.
static int vb_used_on(void) {
    static int on = -1;
    if (on < 0) on = cfg_bool("TOTK_VB_USED");
    return on;
}

static void bind_vertex_buffers(VkExec *ex) {
    VkExecDraw *D = ex->draw;
    int dyn = vk_pipeline_vertex_input_dynamic();
    // Only the streams the draw's vertex input reads (D->B.vmask, from vk_pipeline_set_dynamic): the game keeps about ten
    // bound and a draw reads a few. The streams it does not read keep what is bound. Giving them the zero buffer made
    // nearly every draw rebind all 17 slots, since draws in a row read different streams; the NVIDIA driver's cost
    // for those binds took more than the resolves saved (issue #974: RTX 5060 Laptop, 16 % fps back with vb_used=0).
    // A buffer left bound was bound earlier in this command buffer, so the deferred frees keep it alive until the
    // submission is done.
    uint32_t used = vb_used_on() && D->B.st_valid ? D->B.vmask : VK_PIPE_ALL_BINDINGS;
    uint32_t chg = 0;
    // TOTK_BIND_INC: the last prepared draw resolved and bound these streams, and since then no op changed one of their
    // ranges, the pools and mirrors stayed (vk_mem_gen) and, with static vertex input, the strides (pipe_gen): every
    // stream would resolve to what is bound, so the loop is skipped.
    int bim = bind_inc_mode(), keep = 0;
    if (bim && D->B.bi_valid && D->B.vb_valid && !ex->chunked && used == D->BL.vused && !(ex->dirt.vbuf & used) &&
        D->B.vgen == vk_mem_gen() && (dyn || ex->pipe_gen == D->BL.pipe_gen)) {
        if (bim == 1) return;
        keep = 1;
    }
    if (!D->B.vb_valid) {   // the command buffer's first bind sets all 17 slots, the zero buffer where nothing resolves
        for (int b = 0; b < 17; b++)
            D->B.vb[b] = Z.zbuf, D->B.vo[b] = 0, D->B.vsz[b] = ZERO_BYTES, D->B.vstr[b] = b < 16 ? ex->pipe.vstream[b].stride : 0,
            D->B.vcls[b] = 0, D->B.vpool[b] = NULL;
        D->B.vres = 0, chg = VK_PIPE_ALL_BINDINGS;
    }
    // A stream whose range is the one its bound buffer was resolved from, with no pool or mirror change since
    // (vk_mem_gen, read before any resolve), resolves to that buffer again: most draws change one stream or none. A
    // change of vk_mem_gen voids the resolutions of every slot, read by this draw or not.
    uint64_t gen = vk_mem_gen();
    if (D->B.vgen != gen) D->B.vres = 0;
    D->B.vgen = gen;
    for (int b = 0; b < 17; b++) {
        if (!(used >> b & 1)) continue;
        VkBuffer nb = Z.zbuf;
        VkDeviceSize no = 0, nsz = ZERO_BYTES, nstr = b < 16 ? ex->pipe.vstream[b].stride : 0;
        int ncls = 0;
        void *npool = NULL;
        if (b != VK_PIPE_ZERO_BINDING) {
            const NVNbufferRange *r = &ex->vbuf[b];
            if ((D->B.vres >> b & 1) && D->B.vin[b].address == r->address && D->B.vin[b].size == r->size) {
                nb = D->B.vb[b], no = D->B.vo[b], nsz = D->B.vsz[b], ncls = D->B.vcls[b], npool = D->B.vpool[b];
            } else {
                VkMemSpan sp;
                if (r->address && vk_mem_resolve(r->address, 1, &sp)) {
                    nsz = r->size && r->size < sp.avail ? r->size : sp.avail;
                    VK_MEM_USE(sp, nsz);
                    nb = sp.buffer, no = sp.offset;
                    VK_AHEAD_READ(sp, r->address, nsz, VK_MUSE_VB);
                    ncls = sp.cls, npool = sp.pool;
                }
                D->B.vin[b] = *r, D->B.vres |= 1u << b;
            }
        }
        if (nb != D->B.vb[b] || no != D->B.vo[b] || nsz != D->B.vsz[b] || (!dyn && nstr != D->B.vstr[b])) chg |= 1u << b;
        D->B.vb[b] = nb, D->B.vo[b] = no, D->B.vsz[b] = nsz, D->B.vstr[b] = nstr, D->B.vcls[b] = ncls, D->B.vpool[b] = npool;
    }
    if (keep) {
        D->BC.checked++;
        if (chg) bi_mismatch(ex, BIM_VB, "streams %#x would be bound again (used %#x)", chg, used);
    }
    if (!chg) return;
    // One bind over the changed slots; the slots between them get what they hold again.
    int lo = __builtin_ctz(chg), hi = 31 - __builtin_clz(chg);
    vkCmdBindVertexBuffers2(ex->cb, (uint32_t)lo, (uint32_t)(hi - lo + 1), &D->B.vb[lo], &D->B.vo[lo], &D->B.vsz[lo],
                            dyn ? NULL : &D->B.vstr[lo]);
    ex->recorded++;
    for (int b = lo; b <= hi; b++) {
        if (D->B.vcls[b]) vk_mem_count(D->B.vcls[b], VK_MUSE_VB, D->B.vsz[b]);
        if (vk_mem_census_on && D->B.vpool[b]) vk_mem_bound_note(D->B.vpool[b]);
    }
    D->B.vb_valid = 1;
}

// TOTK_PIPE_SKIP: which draws are skipped, rather than waited for, while their shaders or pipeline build.
// strict (0): only draws whose pass targets were all rendered in the previous presented frame; a pass with a target
//   that was not counts as one-shot and waits.
// any (1): also draws in a pass with at least one target rendered in the previous frame (a per-frame depth
//   buffer or g-buffer with a colour target the frame before did not use: half-resolution effect buffers in fights).
//   Passes with none (volumes, LUTs, shadow layers seen for the first time) still wait. A recent depth buffer
//   alone does not qualify new colour targets or, with pipe_icon_wait, square D32 passes with two or more
//   colour targets and the passes that go on with their depth buffer (including item captures, see vk_exec.c
//   vk_exec_targets_recent).
// fullscreen (2, default): as any, and full-screen draws into such passes are skipped instead of waiting from their
//   budget. A full-screen pass whose stage libraries are cold in the driver cache took 86 ms on average (up to 194 ms)
//   in a fight on an RX 9070: three frames in a row each spent the 50 ms budget, and some of the draws were skipped
//   after all. Skipping costs the pass for the frames until the pipeline is ready.
static int pipe_skip_mode(void) {
    static int mode = -1;
    if (mode < 0) {
        const char *e = cfg_value("TOTK_PIPE_SKIP");
        mode = !strcmp(e, "strict") || !strcmp(e, "0") ? 0 : !strcmp(e, "fullscreen") || !strcmp(e, "2") ? 2 : 1;
        static const char *const what[3] = {"only draws into per-frame passes (TOTK_PIPE_SKIP=strict)",
                                            "draws into passes with a target the previous frame rendered",
                                            "those and full-screen draws (TOTK_PIPE_SKIP=fullscreen)"};
        rt_log("vk_exec: draws skipped while their pipeline builds: %s", what[mode]);
    }
    return mode;
}

// The previous draw's shaders, kept while its program, bound pipeline state, the vertex and fragment stages' first 32
// texture and image handles and every slot's resolution (vk_texture_slots_gen, read unlocked: a registration racing
// with it is ordered after this draw, as answers_for's own check would order it) stay the same: answers_for reads
// nothing else, so shader_for would return the same shaders. About 65% of field draws repeat them
// (TOTK_BIND_STATS). TOTK_SHADER_MEMO=0 turns it off; =check looks the shaders up on every hit too, and every slot's
// texture type in answers_for, and stops on a difference.
// tex_serial (bumped by every texture and image bind) equal to the key's means the handles were not rebound since
// they were compared, so the 1 KiB compare is skipped; a rebind to the same handles still matches by the compare.

// mask: slot_mask_of of both stages before the lookup, used when TOTK_SHADER_KEY is on for this submission.
static void memo_key(VkExec *ex, uint32_t gen, const uint32_t mask[2], MemoKey *k) {
    k->prog = ex->prog, k->serial = prog_serial(ex), k->gen = gen, k->tex_serial = ex->tex_serial;
    k->pipe_gen = ex->pipe_gen;
    // TOTK_DRAWTRIM with TOTK_SHADER_KEY on for this submission: what memo_match_sk reads alone (MemoKey.part)
    k->part = (uint8_t)(mask && __atomic_load_n(&sk_cur, __ATOMIC_RELAXED) == 1 && drawtrim() == 1);
    if (k->part) {
        static const int st[2] = {NVN_STAGE_VS, NVN_STAGE_FS};
        memcpy(k->pipe.color_fmt, ex->pipe.color_fmt, sizeof k->pipe.color_fmt);
        for (int i = 0; i < 2; i++) {
            if (mask[i] == ~0u) {
                memcpy(k->tex[i], ex->tex[st[i]], sizeof k->tex[i]), memcpy(k->img[i], ex->img[st[i]], sizeof k->img[i]);
                continue;
            }
            for (uint32_t m = mask[i]; m; m &= m - 1) {
                int slot = __builtin_ctz(m);
                k->tex[i][slot] = ex->tex[st[i]][slot], k->img[i][slot] = ex->img[st[i]][slot];
            }
        }
    } else {
        memcpy(k->tex[0], ex->tex[NVN_STAGE_VS], sizeof k->tex[0]), memcpy(k->tex[1], ex->tex[NVN_STAGE_FS], sizeof k->tex[1]);
        memcpy(k->img[0], ex->img[NVN_STAGE_VS], sizeof k->img[0]), memcpy(k->img[1], ex->img[NVN_STAGE_FS], sizeof k->img[1]);
        MX_CPY(&k->pipe, &ex->pipe, sizeof k->pipe);
    }
    k->sk = mask != NULL;
    if (!mask) return;
    GfxShaderAnswers a;
    memset(&a, 0, sizeof a);
    pipe_answers(ex, NVN_STAGE_VS, &a);   // with TOTK_DRAWCUT the answers the lookup just kept
    memcpy(k->attr_type, a.attr_type, sizeof k->attr_type);
    memcpy(k->sk_vattr, ex->pipe.vattr, sizeof k->sk_vattr);
    k->mask[0] = mask[0], k->mask[1] = mask[1], k->sk_tex_serial = ex->tex_serial;
}

static int bind_inc_mode(void);
static void bi_mismatch(VkExec *ex, int kind, const char *fmt, ...);

// TOTK_SHADER_KEY (1 default, 0, ab, check): the shader memo compares only what the lookup reads. answers_for takes
// from the bound state the vertex attribute types (vk_pipeline_answers from pipe.vattr) and the fragment output types
// (from pipe.color_fmt), and the types of the texture and image slots in each stage's read mask (slot_mask_of: ~0u,
// every slot, while the program's translation is not known yet); shader_key adds the program's serial and stages. The
// rest of the 360-byte state (blend, depth, stencil, raster, vertex streams and strides) and the handles of slots
// outside the masks leave the shaders alone, yet the whole-state key misses on every change of them, and TOTK_BIND_INC's
// keep on every write to pipe (pipe_gen). Attribute words that differ are compared by the types derived from them, and
// a mask learned by the lookup makes the next draw miss once. Off for chunks (per-op slot resolution). check decides
// as on and looks both shaders up on every hit the whole-state key would have missed, logging a difference and using
// the lookup's shaders.
static struct { uint64_t hits, old_miss, checked, differ, frame, frames; } SK;

// The masked texture and image handles of both stages equal the key's (sk_tex_serial: not rebound since compared).
static int memo_slots_match(const VkExec *ex, MemoKey *k, int note) {
    if (k->sk_tex_serial == ex->tex_serial) return 1;
    static const int st[2] = {NVN_STAGE_VS, NVN_STAGE_FS};
    for (int i = 0; i < 2; i++) {
        uint32_t m = k->mask[i];
        if (m == ~0u) {
            if (MX_NE(k->tex[i], ex->tex[st[i]], sizeof k->tex[i]) || MX_NE(k->img[i], ex->img[st[i]], sizeof k->img[i])) return 0;
            continue;
        }
        for (; m; m &= m - 1) {
            int slot = __builtin_ctz(m);
            if (k->tex[i][slot] != ex->tex[st[i]][slot] || k->img[i][slot] != ex->img[st[i]][slot]) return 0;
        }
    }
    if (note) k->sk_tex_serial = ex->tex_serial;   // the masked handles hold at this serial; the others are not read
    return 1;
}

// The TOTK_SHADER_KEY match of key k (program, serial and slot generation already equal). *verify: check mode's hit
// that the whole-state key would have missed, for the caller to look up.
static int memo_match_sk(VkExec *ex, MemoKey *k, int km, int *verify) {
    VkExecDraw *D = ex->draw;
    if (MX_NE(k->sk_vattr, ex->pipe.vattr, sizeof k->sk_vattr)) {
        GfxShaderAnswers a;
        memset(&a, 0, sizeof a);
        pipe_answers(ex, NVN_STAGE_VS, &a);
        if (memcmp(a.attr_type, k->attr_type, sizeof k->attr_type)) return 0;
        memcpy(k->sk_vattr, ex->pipe.vattr, sizeof k->sk_vattr);   // the same types: compared raw next time
    }
    if (MX_NE(k->pipe.color_fmt, ex->pipe.color_fmt, sizeof k->pipe.color_fmt)) return 0;
    if (slot_mask_of(D, k->serial, NVN_STAGE_VS) != k->mask[0] || slot_mask_of(D, k->serial, NVN_STAGE_FS) != k->mask[1])
        return 0;
    if (km == 1) return memo_slots_match(ex, k, 1);
    if (!memo_slots_match(ex, k, 0)) return 0;
    SK.hits++;
    int old = !MX_NE(&k->pipe, &ex->pipe, sizeof k->pipe) &&
              !MX_NE(k->tex[0], ex->tex[NVN_STAGE_VS], sizeof k->tex[0]) && !MX_NE(k->tex[1], ex->tex[NVN_STAGE_FS], sizeof k->tex[1]) &&
              !MX_NE(k->img[0], ex->img[NVN_STAGE_VS], sizeof k->img[0]) && !MX_NE(k->img[1], ex->img[NVN_STAGE_FS], sizeof k->img[1]);
    if (!old) SK.old_miss++, *verify = 1;
    return 1;
}

// TOTK_BIND_INC: pipe equals the key's while pipe_gen does (no write changed it since the copy), so the 360-byte
// compare is skipped; check compares anyway and counts a difference the generation missed.
// TOTK_DRAWTRIM=check: k's bytes a trimmed key would not hold, overwritten (memo_key).
static void memo_poison(MemoKey *k) {
    int32_t cf[8];
    _Static_assert(sizeof cf == sizeof k->pipe.color_fmt, "color_fmt");
    memcpy(cf, k->pipe.color_fmt, sizeof cf);
    memset(&k->pipe, 0x5a, sizeof k->pipe);
    memcpy(k->pipe.color_fmt, cf, sizeof cf);
    for (int i = 0; i < 2; i++)
        if (k->mask[i] != ~0u)
            for (int slot = 0; slot < 32; slot++)
                if (!(k->mask[i] >> slot & 1)) k->tex[i][slot] = k->img[i][slot] = 0x5a5a5a5a5a5a5a5aull;
}

static int memo_match(VkExec *ex, uint32_t gen, MemoKey *k, int *verify) {
    *verify = 0;
    if (k->prog != ex->prog || k->serial != prog_serial(ex) || k->gen != gen) return 0;
    int km = !ex->chunked && k->sk ? __atomic_load_n(&sk_cur, __ATOMIC_RELAXED) : 0;
    if (k->part && km != 1) return 0;   // TOTK_DRAWTRIM: a trimmed key answers memo_match_sk alone
    if (km == 1 && !k->part && drawtrim() == 3) {   // check: the decision a trimmed key would give
        MemoKey c = *k;
        int v2 = 0;
        memo_poison(&c);
        int trimmed = memo_match_sk(ex, &c, 1, &v2), r = memo_match_sk(ex, k, 1, verify);
        dt_log();
        DT.sk_cmp++, DT.sk_differ += (uint64_t)(trimmed != r);
        return r;
    }
    if (km) return memo_match_sk(ex, k, km, verify);
    int bim = bind_inc_mode(), same_gen = k->pipe_gen == ex->pipe_gen;
    if (!(bim == 1 && same_gen && !ex->chunked) && MX_NE(&k->pipe, &ex->pipe, sizeof k->pipe)) {
        if (bim == 2 && same_gen && !ex->chunked) bi_mismatch(ex, BIM_PIPE, "shader memo: bound state changed without its generation");
        return 0;
    }
    k->pipe_gen = ex->pipe_gen;
    if (k->tex_serial == ex->tex_serial) return 1;
    if (MX_NE(k->tex[0], ex->tex[NVN_STAGE_VS], sizeof k->tex[0]) || MX_NE(k->tex[1], ex->tex[NVN_STAGE_FS], sizeof k->tex[1]) ||
        MX_NE(k->img[0], ex->img[NVN_STAGE_VS], sizeof k->img[0]) || MX_NE(k->img[1], ex->img[NVN_STAGE_FS], sizeof k->img[1]))
        return 0;
    k->tex_serial = ex->tex_serial;
    return 1;
}

static int shader_memo_on(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = cfg_value("TOTK_SHADER_MEMO");
        on = !strcmp(e, "check") ? 2 : strcmp(e, "0") != 0;
    }
    return on;
}

// ---- inline compares and copies (memx.h, TOTK_MEMX)
int vk_memx_mode = -1;

void vk_memx_init(void) {
    if (vk_memx_mode >= 0) return;
    const char *e = cfg_value("TOTK_MEMX");
    int m = !strcmp(e, "check") ? 2 : strcmp(e, "0") && strcmp(e, "off") ? 1 : 0;
    rt_log("vk: inline compares and copies (TOTK_MEMX) %s", m == 2 ? "check" : m ? "on" : "off");
    __atomic_store_n(&vk_memx_mode, m, __ATOMIC_RELAXED);
}

void vk_memx_bad(const char *file, int line, size_t n) {
    static int logged;
    static long total;
    long t = __atomic_add_fetch(&total, 1, __ATOMIC_RELAXED);
    if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 20 || t % 100000 == 0)
        rt_log("vk: TOTK_MEMX check: the inline compare of %zu bytes at %s:%d differs from memcmp (%ld so far)", n, file,
               line, t);
}

static int pipe_memo_on(void) {
    static int on = -1;
    if (on < 0) on = cfg_bool("TOTK_PIPE_MEMO");
    return on;
}

// barrier_merge (vk_exec.c barrier_merges). A shader that may write a storage buffer or image: a written SSBO (flags
// bit 0) or any storage image. gfx_shader_resources only reads the shader's parsed arrays.
static int shader_may_write_storage(const GfxShader *sh) {
    const GfxShaderRes *r;
    if (!sh) return 0;
    if (gfx_shader_resources(sh, GFX_RES_IMG, &r)) return 1;
    int n = gfx_shader_resources(sh, GFX_RES_SSBO, &r);
    for (int i = 0; i < n; i++)
        if (r[i].flags & 1) return 1;
    return 0;
}

// barrier_merge: a draw in a pass that went on through a game Barrier whose reads the in-pass by-region barrier
// (feedback_barrier: fragment shader sampling only, found by feedback_scan) would not order. Those are a storage image
// of either stage (an imageLoad of a target) and a vertex shader texture that is an attachment of the pass. Such a draw
// ends the pass, and the next one begins behind the full barrier, as the game's Barrier would have done. The vertex
// scan is kept while the shader, the texture bindings and the pass stay the same, as feedback_scan's.
static int merge_guard(VkExec *ex, const GfxShader *vs, const GfxShader *fs) {
    const GfxShaderRes *res;
    if (gfx_shader_resources(vs, GFX_RES_IMG, &res) || (fs && gfx_shader_resources(fs, GFX_RES_IMG, &res))) return 1;
    int n = gfx_shader_resources(vs, GFX_RES_TEX, &res);
    if (!n) return 0;
    if (ex->bm_vs == vs && ex->bm_serial == ex->tex_serial && ex->bm_pass == ex->pass_serial) return (int)ex->bm_hit;
    uint32_t m = 0;
    vk_texture_lock();
    for (int r = 0; r < n && !m; r++)
        for (int k = 0; k < (res[r].count ? res[r].count : 1) && !m; k++) {
            int slot = res[r].slot + k;
            uint64_t h = slot >= 0 && slot < 128 ? ex->tex[NVN_STAGE_VS][slot] : 0;
            if (!h) continue;
            SubRange sr = sampled_sub(h);
            m = attached_as(ex, &sr);
        }
    vk_texture_unlock();
    ex->bm_vs = vs, ex->bm_serial = ex->tex_serial, ex->bm_pass = ex->pass_serial, ex->bm_hit = m != 0;
    return m != 0;
}

// barrier_merge: the attachments of fbl (sampled in the feedback layout) that a draw with state s reads after other
// draws of the pass wrote them, without writing them itself. A read of a target the draw also writes (G-buffer bits
// ORed in, blending in the shader) is a read of its own pixel, which the by-region barrier orders. A read of a target
// the draw leaves alone is a read of what earlier draws left there, often at neighbouring pixels (blur, ambient
// occlusion, light composites over the G-buffer, depth-based effects), which only the game's Barrier, a full one,
// orders on every driver; the caller ends the pass for it. The rule is Savage Wind's (runtime/nvn/vulkan/exec.c, the
// sampled-texture loop of the draw: a colour target the draw does not write ends the pass when it was written in the
// pass, a read-only depth target when depth was), which that port runs on every GPU. A colour target counts as
// written when the pipeline's write mask for it is not zero, depth as feedback_written counts it.
static uint32_t merge_unwritten_reads(const VkExec *ex, const VkPipeState *s, uint32_t fbl) {
    uint32_t r = fbl & ex->fb_dirty;
    for (uint32_t i = 0; r & 0xff && i < ex->pass_ncolor && i < 8; i++)
        if ((r >> i & 1) && vk_pipeline_target_wmask(s, (int)i)) r &= ~(1u << i);
    if ((r & 0x100) && ((s->ds.dt && s->ds.dw) || (ex->pass_stencil && (stencil_writes_face(ex, s, 0) || stencil_writes_face(ex, s, 1)))))
        r &= ~0x100u;
    return r;
}

// ---- incremental draw preparation (TOTK_BIND_INC)
// A draw is prepared from what changed since the context's last prepared draw in the same command buffer: the bind
// ops mark the slots whose bytes they changed (VkExec.dirt, vk_exec_bind), every write that changes the pipeline state
// bumps VkExec.pipe_gen, and the global inputs are read as two groups of generations, G_tex (bi_gt: texture slots,
// samplers, the submission's storage epoch, the images in the feedback layout, DLSS's swap) and G_buf (bi_gb: pool
// index and mirrors, uniform snapshots, uniform overlays, the submission). A step whose inputs are all unchanged keeps
// the last draw's result. A new command buffer or a replaced bound state (vk_exec_draw_new_cb, copy_state) sets every
// mark, the CbState memset drops BL, and a chunk of a chunked replay never keeps anything (its slots resolve per op).
// off: as before. on: the kept results. check: prepares every draw as before, takes every decision of on beside it,
// compares what on would have kept with what the full path gave, logs each kind of difference once with its marks and
// counts them; it also counts the decisions (bi_census) and logs them every 300 frames.
// 0 off, 1 on, 2 check. "ab" (measurement only): on in the B blocks, latched per submission by
// vk_exec_drawcut_begin, so a submission never mixes the two; cb_res clears CbState (bi_valid) at each new submission,
// so the first draw after a switch builds everything.
// TOTK_BIND_DIRTY (0 off, 1 on, ab, check; default 1): per-binding dirty tracking. It runs TOTK_BIND_INC's machinery
// (the bind ops' marks, bi_plan's whole-draw tests, the shader, pipeline, feedback and vertex keeps) with two changes:
// bind_resources visits only the bindings the marks name (BiSparse, bi_sparse_want) instead of testing every binding
// of the draw, and graphics sets are allocated one at a time as without bind_inc (alloc_set_batched was in use when
// bind_inc lost the device on NVIDIA, cause not found). check runs bind_inc's check (every binding built, kept ones
// compared) and counts a binding bi_again rebuilds that the dirty map would have skipped as a mismatch.
// Its value is the group switch TOTK_BIND_FAST's (bind_dirty, bind_fast, slot_desc; cfg.c GROUPS), read here as is
// with one change: check on the group means bind_dirty's check only under TOTK_BIND_INC=check, which also turns 1 into
// check; otherwise the group's check runs bind_dirty on, because bind_fast compares its skip only where bind_dirty's
// sparse path runs on (prepare_draw: bim 1), and bind_inc's check prepares every draw in full.
static int bind_inc_base(void) {
    if (bim_base < 0) {
        const char *dv = cfg_value("TOTK_BIND_FAST"), *iv = cfg_value("TOTK_BIND_INC");
        int gm = !strcmp(dv, "check") ? 2 : !strcmp(dv, "ab") ? 3 : *dv && strcmp(dv, "0") && strcmp(dv, "off") ? 1 : 0;
        int dm = gm == 3 ? 3 : gm ? (!strcmp(iv, "check") ? 2 : 1) : 0;
        if (dm) {
            // ab with TOTK_BIND_INC=1: the A blocks run bind_inc as TOTK_BIND_INC=1 alone does (every binding tested,
            // graphics sets allocated in batches), the B blocks add the dirty map; without it the A blocks run neither.
            // Both sides keep the same per-draw state (the marks, BI's descriptors and volatile mask, the pipeline's
            // BiSparse), so a submission may take either.
            bid_ab_inc = dm == 3 && (!strcmp(iv, "1") || !strcmp(iv, "on"));
            bid_sparse = !bid_ab_inc, bim_base = dm;
            rt_log("vk_exec: per-binding dirty tracking (TOTK_BIND_FAST: bind dirty) %s%s",
                   dm == 3 ? "in the B blocks (TOTK_AB)" : dm == 2 ? "check (TOTK_BIND_INC=check)" : "on",
                   bid_ab_inc ? ", incremental draw preparation (TOTK_BIND_INC) on in both blocks"
                   : gm == 2 && dm == 1 ? "; its own check runs under TOTK_BIND_INC=check" : "");
            vk_texture_note_registers(dm == 2);
            return bim_base;
        }
        const char *e = cfg_value("TOTK_BIND_INC");
        int m = !strcmp(e, "off") || !strcmp(e, "0") ? 0 : !strcmp(e, "check") ? 2 : !strcmp(e, "ab") ? 3 : 1;
        rt_log("vk_exec: incremental draw preparation (TOTK_BIND_INC) %s",
               m == 3 ? "in the B blocks (TOTK_AB)" : m == 2 ? "check" : m ? "on" : "off");
        bim_base = m;
        vk_texture_note_registers(m == 2);
    }
    return bim_base;
}

static int bind_inc_mode(void) {
    int m = bim_base < 0 ? bind_inc_base() : bim_base;
    return m == 3 ? bim_cur : m;
}

// G_tex's words 2 and 3: DLSS's swap image and tex_info's swap test, which reads the context's pass.
static void bi_swap(const VkExec *ex, uint64_t g[4]) {
    g[2] = (uintptr_t)vk_dlaa_swap_img;
    int swap = vk_dlaa_swap_img && ex->in_pass && ex->pass_w > vk_dlaa_swap_img->width + 1;   // tex_info's swap test
    g[3] = swap ? (uint64_t)(uintptr_t)vk_dlaa_swap_view | 1 : 0;
}

static void bi_gt(const VkExec *ex, uint64_t g[4]) {
    g[0] = (uint64_t)vk_texture_slots_gen() << 32 | vk_sampler_gen();
    g[1] = (uint64_t)vk_texture_epoch() << 32 | ex->fbl_serial;
    bi_swap(ex, g);
}

static void bi_gb(const VkExec *ex, uint64_t g[4]) {
    g[0] = vk_mem_gen(), g[1] = vk_usnap_gen(), g[2] = OV.gen, g[3] = ex->fence;
}

// ---- TOTK_BIND_FAST (BF, section before vk_exec_drawcut_begin)
VkBindEpoch vk_bind_epoch = {.v = 1};   // 0 never: BiLast.ep 0 means no epoch was read

// G_tex and G_buf as bi_gt and bi_gb read them, with the words vk_bind_epoch covers (slots and samplers, the submit
// epoch, pools and mirrors, uniform snapshots) taken from rt and rb, read under the same epoch; the context's own words
// (feedback layout serial, DLSS swap and its test, overlay generation, submission) read now. DLSS's swap image and view
// are covered too, but the test reads the pass, so bi_swap reads them.
static void bi_from(const VkExec *ex, const uint64_t rt[4], const uint64_t rb[4], uint64_t gt[4], uint64_t gb[4]) {
    gt[0] = rt[0], gt[1] = (rt[1] & ~0xffffffffull) | ex->fbl_serial;
    bi_swap(ex, gt);
    gb[0] = rb[0], gb[1] = rb[1], gb[2] = OV.gen, gb[3] = ex->fence;
}

static void bf_census(void) {
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (f == BF.frame) return;
    BF.frame = f;
    if (++BF.frames % 600) return;
    double d = BF.draws ? 100.0 / (double)BF.draws : 0;
    rt_log("bind fast check: %llu draws prepared incrementally, %.1f%% with the epoch unchanged, %.1f%% would skip their "
           "descriptor build; epoch: %llu generation reads compared, %llu missed a change, %llu raced; skip: %llu draws "
           "built and compared, %llu differed", (unsigned long long)BF.draws, BF.eq * d, BF.would * d,
           (unsigned long long)BF.ep_cmp, (unsigned long long)BF.ep_missed, (unsigned long long)BF.ep_raced,
           (unsigned long long)BF.f_cmp, (unsigned long long)BF.f_differ);
    BF.draws = BF.eq = BF.would = 0;
}

// check: the generations read in full against gt and gb, which the epoch e gave; gt and gb become the full reads, as
// the path without the switch has them. where: the step, for the log.
static void bf_epoch_check(const VkExec *ex, uint64_t gt[4], uint64_t gb[4], uint64_t e, const char *where) {
    uint64_t ft[4], fb[4];
    bi_gt(ex, ft), bi_gb(ex, fb);
    BF.ep_cmp++;
    if (memcmp(ft, gt, sizeof ft) || memcmp(fb, gb, sizeof fb)) {
        // A writer between its generation store and its epoch bump: the epoch moves right after. The writer may be
        // preempted between the two stores, so wait for the bump up to 50 ms (check mode only) before calling the
        // change missed: missed then means a generation that moved with no bump behind it.
        uint64_t t0 = plat_now_ns(), now;
        while ((now = __atomic_load_n(&vk_bind_epoch.v, __ATOMIC_ACQUIRE)) == e && plat_now_ns() - t0 < 50000000u)
            plat_yield();
        if (now != e) {
            BF.ep_raced++;
        } else if (BF.ep_missed++ < 8) {
            rt_log("bind fast check: %s: the epoch %llu did not move, yet G_tex %llx %llx %llx %llx / G_buf %llx %llx %llx "
                   "%llx read as %llx %llx %llx %llx / %llx %llx %llx %llx", where, (unsigned long long)e,
                   (unsigned long long)gt[0], (unsigned long long)gt[1], (unsigned long long)gt[2], (unsigned long long)gt[3],
                   (unsigned long long)gb[0], (unsigned long long)gb[1], (unsigned long long)gb[2], (unsigned long long)gb[3],
                   (unsigned long long)ft[0], (unsigned long long)ft[1], (unsigned long long)ft[2], (unsigned long long)ft[3],
                   (unsigned long long)fb[0], (unsigned long long)fb[1], (unsigned long long)fb[2], (unsigned long long)fb[3]);
        }
    }
    memcpy(gt, ft, sizeof ft), memcpy(gb, fb, sizeof fb);
}

// G_tex and G_buf right before a prepared graphics draw's descriptors (bf: its TOTK_BIND_FAST side); returns the epoch
// read before them (0: none, bf off). The last prepared draw's words are taken while its epoch (BiLast.ep) is the
// one read now: every bump that ended before this read had ended before that draw's reads too, so they saw its
// generation. A bump still in flight orders after this draw, as a bump racing the full read's loads would.
static uint64_t bi_gens(VkExec *ex, int bf, uint64_t gt[4], uint64_t gb[4]) {
    if (!bf) return bi_gt(ex, gt), bi_gb(ex, gb), 0;
    VkExecDraw *D = ex->draw;
    const BiLast *L = &D->BL;
    uint64_t e = __atomic_load_n(&vk_bind_epoch.v, __ATOMIC_ACQUIRE);
    int eq = D->B.bi_valid && L->ep == e;
    if (bf == 3) bf_census(), BF.draws++, BF.eq += (uint64_t)eq;
    if (!eq) return bi_gt(ex, gt), bi_gb(ex, gb), e;
    bi_from(ex, L->gt, L->gb, gt, gb);
    if (bf == 3) bf_epoch_check(ex, gt, gb, e, "draw");
    return e;
}

// The generation groups among want (BI_TEX, BI_BUF) that moved since bgt and bgb, read at the draw's start: a build
// earlier in the draw may have moved them (an entry made, a mirror created). TOTK_BIND_FAST: the epoch words of bgt and
// bgb stand while the epoch read with them (VkExecDraw.bf_e0) has not moved.
static int bi_moved(VkExec *ex, int want, const uint64_t bgt[4], const uint64_t bgb[4]) {
    VkExecDraw *D = ex->draw;
    uint64_t gt[4], gb[4];
    int bf = D->bf_side;
    if (bf && D->bf_e0 && __atomic_load_n(&vk_bind_epoch.v, __ATOMIC_ACQUIRE) == D->bf_e0) {
        bi_from(ex, bgt, bgb, gt, gb);
        if (bf == 3) bf_epoch_check(ex, gt, gb, D->bf_e0, "build");
    } else {
        if (want & BI_TEX) bi_gt(ex, gt);
        if (want & BI_BUF) bi_gb(ex, gb);
    }
    return ((want & BI_TEX) && memcmp(gt, bgt, sizeof gt) ? BI_TEX : 0) |
           ((want & BI_BUF) && memcmp(gb, bgb, sizeof gb) ? BI_BUF : 0);
}

// TOTK_BIND_FAST: the draw's pipeline list when bind_resources would keep every descriptor and record no set command,
// with the generations gt and gb of the draw (bi_plan's flags only BT_ALWAYS, the dirty map's want set only the support
// buffer, which equals the last build's, and every set as the build's set step finds it); NULL otherwise. why (NULL:
// not asked): the first test that failed, BFW_* (drawcut_perf_lines). ign_ubo: a changed uniform slot does not fail
// (the census's "uniform only" class and the candidates for bind_uniforms).
#define BF_FAIL(w) do { if (why) *why = (w); return NULL; } while (0)
static const RsList *bind_fast_ok(VkExec *ex, const VkPipeInfo *info, const uint64_t gt[4], const uint64_t gb[4], int *why,
                                  int ign_ubo) {
    VkExecDraw *D = ex->draw;
    const BiLast *L = &D->BL;
    if (!D->B.bi_valid) BF_FAIL(BFW_NOBUILD);
    if (L->info != info || D->BI.info != info) BF_FAIL(BFW_PIPE);
    if (D->BI.volm[0] | D->BI.volm[1]) BF_FAIL(BFW_TRANSIENT);
    if (vk_mem_counting) BF_FAIL(BFW_COUNTING);
    const RsList *l = rs_list(ex, info);
    if (!l->bf.ok) BF_FAIL(BFW_LIST);
    if (memcmp(gt, L->gt, 4 * sizeof *gt)) BF_FAIL(BFW_GTEX);
    if (memcmp(gb, L->gb, 4 * sizeof *gb)) BF_FAIL(BFW_GBUF);
    const VkExecDirty *dt = &ex->dirt;
    if (dt->prog || ex->prog != L->prog || prog_serial(ex) != L->serial) BF_FAIL(BFW_PROG);
    const BiSparse *x = l->sp;
    // A new base instance changes only c0. Shader identity and the storage table
    // still have to pass their own tests, even for a uniform-only update.
    if (D->c0_binst != L->binst) {
        if (!UL.cur || ex->chunked) BF_FAIL(BFW_PROG);
        if (!ign_ubo && (x->c0[0] | x->c0[1])) BF_FAIL(BFW_UBO);
    }
    static const int nst[2] = {NVN_STAGE_VS, NVN_STAGE_FS};
    uint32_t um = ign_ubo ? 0 : ~0u;
    for (int s = 0; s < 2; s++) {   // bi_sparse_want's terms
        int st = nst[s];
        if ((dt->ubo[st] & x->um[s] & um) | (dt->ssbo[st] & x->sm[s]) | (dt->img[st] & x->im[s]) |
            ((dt->tex[st][0] & x->tm[s][0]) | (dt->tex[st][1] & x->tm[s][1])) != 0)
            BF_FAIL(dt->ubo[st] & x->um[s] & um ? BFW_UBO : dt->ssbo[st] & x->sm[s] ? BFW_SSBO
                    : dt->img[st] & x->im[s] ? BFW_IMG : BFW_TEX);
        if (dt->ssbo[st] && (x->c0ss[s][0] | x->c0ss[s][1])) BF_FAIL(BFW_C0SS);
    }
    if (bind_why_on() || bind_stats_on() || drawtrim() == 3) BF_FAIL(BFW_MODES);   // their counts need the build
    if (l->bf.nsup) {   // the support buffer's build: the same inputs give the buffer the last build bound
        float in[SUP_IN];
        support_in(ex, in);
        if (!D->B.sup_valid || MX_NE(in, D->B.sup_in, sizeof in)) BF_FAIL(BFW_SUPPORT);
        VkDescriptorBufferInfo sb = {D->B.sup_buf, D->B.sup_off, SUPPORT_BYTES};
        for (uint8_t k = 0; k < l->bf.nsup; k++)
            if (memcmp(&D->BI.d[l->bf.sup[k]].buffer, &sb, sizeof sb)) BF_FAIL(BFW_SUPPORT);
    }
    if (info->layout != D->B.ds_layout) BF_FAIL(BFW_LAYOUT);
    uint32_t n_sets = info->n_sets ? info->n_sets : 1;
    for (uint32_t s = 0; s < n_sets; s++) {
        uint32_t n = l->bf.bytes[s];
        if (!n) continue;
        if (s ? info->push1 : info->push) {   // the push skip of an unchanged set
            if (!push_skip_on() || !D->B.ds_pushed[s] || D->DS.pn[s] != n) BF_FAIL(BFW_SETS);
        } else {   // the allocated set kept and still bound
            VkDescriptorSet set = D->B.ds_last[s];
            if (!set || D->B.ds_last_layout[s] != (s ? info->set_layout1 : info->set_layout) || D->DS.n[s] != n ||
                D->B.ds_bound[s] != set)
                BF_FAIL(BFW_SETS);
        }
    }
    if (why) *why = BFW_OK;
    return l;
}
#undef BF_FAIL

// Under the perf trace count the first failed test and the draws that fail only on uniform slots.
// When requested, pass that second result to bind_uniforms. With tracing off one test suffices.
static const RsList *bind_fast_counted(VkExec *ex, const VkPipeInfo *info, const uint64_t gt[4], const uint64_t gb[4],
                                       const RsList **uniforms) {
    if (!(rt_trace & RT_TRACE_PERF)) {
        const RsList *l = bind_fast_ok(ex, info, gt, gb, NULL, uniforms != NULL);
        if (uniforms && l && (((ex->dirt.ubo[NVN_STAGE_VS] & l->sp->um[0]) | (ex->dirt.ubo[NVN_STAGE_FS] & l->sp->um[1])) ||
            (ex->draw->c0_binst != ex->draw->BL.binst && (l->sp->c0[0] | l->sp->c0[1])))) {
            *uniforms = l;
            return NULL;
        }
        return l;
    }
    int why = BFW_OK;
    const RsList *l = bind_fast_ok(ex, info, gt, gb, &why, 0);
    BW.bound++, BW.why[why]++;
    if (why == BFW_LIST) BW.list[rs_list(ex, info)->bf.why]++;
    if (why == BFW_UBO) {
        const RsList *u = bind_fast_ok(ex, info, gt, gb, NULL, 1);
        if (u) BW.ubo_only++;
        if (uniforms) *uniforms = u;
    }
    return l;
}

// TOTK_BIND_FAST: what bind_resources does for a draw bind_fast_ok passed: counts the set steps and the plan check.
static void bind_fast_take(VkExec *ex, const VkPipeInfo *info, const RsList *l) {
    VkExecDraw *D = ex->draw;
    if (vk_drawrest && drawplan_check()) plan_check(info);
    uint32_t n_sets = info->n_sets ? info->n_sets : 1;
    for (uint32_t s = 0; s < n_sets; s++)
        if (l->bf.bytes[s]) {
            if (s ? info->push1 : info->push) D->BS.push_skip++;
            else D->BS.set_reuse++;
        }
    ex->recorded++;
}

// check: a draw bind_fast_ok passed (l) runs bind_resources, which must leave what the skip leaves.
static VkDescSlot bf_d[MAX_DESC];
static BiMeta bf_m[MAX_DESC];
static void bind_fast_check(VkExec *ex, const VkPipeInfo *info, const uint64_t gt[4], const uint64_t gb[4],
                            const RsList *l) {
    VkExecDraw *D = ex->draw;
    if (!l) {
        bind_resources(ex, info, gt, gb);
        return;
    }
    BF.would++;
    uint32_t nd = l->sp->nd;
    memcpy(bf_d, D->BI.d, nd * sizeof *bf_d), memcpy(bf_m, D->BI.meta, nd * sizeof *bf_m);
    uint64_t push = D->BS.push, set_new = D->BS.set_new, rec = ex->recorded;
    int cmds = D->RS.cmds;
    VkDescriptorSet b0 = D->B.ds_bound[0], b1 = D->B.ds_bound[1];
    bind_resources(ex, info, gt, gb);
    BF.f_cmp++;
    const char *why = memcmp(bf_d, D->BI.d, nd * sizeof *bf_d)     ? "descriptors"
                      : memcmp(bf_m, D->BI.meta, nd * sizeof *bf_m) ? "descriptor census"
                      : D->BS.push != push || D->BS.set_new != set_new || D->RS.cmds != cmds ||
                              ex->recorded != rec + 1               ? "set commands"
                      : D->B.ds_bound[0] != b0 || D->B.ds_bound[1] != b1 ? "bound sets"
                      : (D->BI.volm[0] | D->BI.volm[1])             ? "transient copies"
                                                                    : NULL;
    if (why && BF.f_differ++ < 8)
        rt_log("bind fast check: program %llu: the build of a draw the skip would take changed its %s",
               (unsigned long long)prog_serial(ex), why);
}

// After bind_fast_ok passed with only the uniform marks ignored. BiSparse gives one binding per
// marked slot. Only take scalar uniform bindings whose entire range is in the current submission's
// snapshot, with no inline uniform update over it. These are the side-effect-free cases of ubo_info.
// Gather all answers before changing any descriptor so a miss can use the ordinary incremental build.
static int bind_uniforms(VkExec *ex, const VkPipeInfo *info, const RsList *l, const uint64_t gt[4], const uint64_t gb[4]) {
    VkExecDraw *D = ex->draw;
    if (!vk_drawrest || D->UC.mode != 1 || D->UC.fence != ex->fence || !D->UC.ok || mo_ovr_on ||
        !LIM.ubo_max || D->sld_side == 3 || drawplan_check()) return 0;
    const BiSparse *x = l->sp;
    struct { VkDescriptorBufferInfo bi; uint16_t pos; uint8_t s, slot; } upd[8];
    unsigned n = 0;
    for (unsigned s = 0; s < 2; s++) {
        int st = s ? NVN_STAGE_FS : NVN_STAGE_VS;
        for (uint32_t mask = ex->dirt.ubo[st] & x->um[s]; mask; mask &= mask - 1) {
            unsigned k = __builtin_ctz(mask), i = x->ubo[s][k];
            if (info->bindings[i].count > 1 || n == sizeof upd / sizeof *upd) return 0;
            const p_bind_buf *b = &ex->ubo[st][k];
            const UbSlot *u = &D->US[st][k];
            uint64_t size = b->size < LIM.ubo_max ? b->size : LIM.ubo_max;
            if (!size || u->rserial != D->UC.serial || u->raddr != b->addr ||
                (OV.n && OV.fence == ex->fence && b->addr < OV.hi && b->addr + size > OV.lo) ||
                !vk_usnap_peek_reg(u->reg, b->addr, size, UINT32_MAX, LIM.ubo_align, &upd[n].bi)) return 0;
            upd[n].pos = x->doff[i], upd[n].s = (uint8_t)s, upd[n].slot = (uint8_t)k;
            n++;
        }
    }
    // Leave the uniform slot cache and the snapshot census to the guest bindings.
    // A c0 binding is driver scratch and has no per-slot metadata.
    unsigned nu = n;
    if (D->c0_binst != D->BL.binst) {
        for (unsigned w = 0; w < 2; w++) {
            for (uint64_t bits = x->c0[w]; bits; bits &= bits - 1) {
                unsigned i = 64 * w + __builtin_ctzll(bits);
                const VkPipeBinding *b = &info->bindings[i];
                int st = nvn_stage_of(b->stage);
                if (n == sizeof upd / sizeof *upd || b->kind != GFX_RES_UBO || b->count > 1 || b->res->slot != 0 ||
                    (st != NVN_STAGE_VS && st != NVN_STAGE_FS) || !c0_on()) return 0;
                upd[n].bi = c0_info(ex, st);
                upd[n++].pos = x->doff[i];
            }
        }
    }
    if (!n) return 0;
    int check = UL.cur == 3;
    VkDescSlot *d = check ? bf_d : D->BI.d;
    BiMeta *meta = check ? bf_m : D->BI.meta;
    if (check) {
        memcpy(d, D->BI.d, x->nd * sizeof *d);
        memcpy(meta, D->BI.meta, x->nd * sizeof *meta);
    }
    uint32_t d0[2] = {0, l->bf.bytes[0] / sizeof *d};
    int changed[2] = {0, 0};
    for (unsigned j = 0; j < n; j++) {
        unsigned pos = upd[j].pos;
        if (memcmp(&d[pos].buffer, &upd[j].bi, sizeof upd[j].bi)) changed[info->n_sets == 2 && pos >= d0[1]] = 1;
        d[pos].buffer = upd[j].bi;
        if (j >= nu) {
            memset(&meta[pos], 0, sizeof meta[pos]);   // c0_info does not call count_use
            continue;
        }
        unsigned s = upd[j].s, k = upd[j].slot;
        meta[pos] = (BiMeta){.n = 1, .cls = VK_MCLS_SCRATCH, .use = VK_MUSE_UBO, .bytes = upd[j].bi.range};
        if (!check && D->sld_side) {   // the per-slot copy sld_fill keeps across pipelines
            SlotDesc *S = &D->SD;
            const p_bind_buf *b = &ex->ubo[s ? NVN_STAGE_FS : NVN_STAGE_VS][k];
            S->u[s][k] = (SldUbo){.d = d[pos], .m = meta[pos], .addr = b->addr, .size = b->size, .v = S->gbv};
            S->uv[s] |= 1u << k;
        }
    }
    // Match the sparse build's generation check after all updates. If a game thread registered a texture
    // in the meantime, discard the tentative descriptors and rebuild without reusing the per-slot memo.
    if (bi_moved(ex, BI_TEX | BI_BUF, gt, gb)) {
        UL.retries++;
        D->B.bi_valid = 0;
        D->sld_side = 0;
        return 0;
    }
    UL.draws++;
    if (check) {
        bind_resources(ex, info, gt, gb);
        if (memcmp(d, D->BI.d, x->nd * sizeof *d) || memcmp(meta, D->BI.meta, x->nd * sizeof *meta) ||
            D->BI.volm[0] || D->BI.volm[1]) {
            // The reference has its own, later generation check. Only classify a texture as raced if the
            // texture generation changed during that second build. Always compare the uniform descriptors.
            int moved = bi_moved(ex, BI_TEX, gt, gb), raced = 0, differ = 0;
            for (unsigned i = 0; i < info->n_bindings; i++) {
                unsigned j = x->doff[i], k = i + 1 < info->n_bindings ? x->doff[i + 1] : x->nd;
                if (!memcmp(d + j, D->BI.d + j, (k - j) * sizeof *d) &&
                    !memcmp(meta + j, D->BI.meta + j, (k - j) * sizeof *meta) && !D->BI.vol[i]) continue;
                if (moved && (l->t[i].dep & BI_TEX)) raced = 1;
                else differ = 1;
            }
            UL.raced += raced;
            if (differ && UL.differ++ < 8)
                rt_log("ubo lean check: program %llu differs from the incremental build", (unsigned long long)prog_serial(ex));
        }
    } else {
        D->usnap_hits += nu;
        bind_sets(ex, info, d, d0, x->nd, info->set_lo, info->set_hi, 1, 1, changed, 0, drawtrim());
        ex->recorded++;
    }
    return 1;
}

// prepare_draw: the descriptors of a prepared graphics draw (bf: its TOTK_BIND_FAST side).
static void bind_draw(VkExec *ex, const VkPipeInfo *info, int bf, const uint64_t gt[4], const uint64_t gb[4]) {
    if (bf == 1) {
        const RsList *u = NULL;
        const RsList *l = bind_fast_counted(ex, info, gt, gb, UL.cur ? &u : NULL);
        if (l) bind_fast_take(ex, info, l);
        else if (!u || !bind_uniforms(ex, info, u, gt, gb)) bind_resources(ex, info, gt, gb);
    } else if (bf == 3) {
        bind_fast_check(ex, info, gt, gb, bind_fast_counted(ex, info, gt, gb, NULL));
    } else {
        bind_resources(ex, info, gt, gb);
    }
}

// check mode: a decision of on would have kept a result that differs from the full path's. Counted; the first of each
// kind is logged with the marks, generations and counters it was taken under.
static void bi_mismatch(VkExec *ex, int kind, const char *fmt, ...) {
    static const char *const name[BIM_N] = {"pipeline state", "recorded dynamic state", "shaders", "feedback scan",
                                            "vertex buffers", "descriptor"};
    static volatile int32_t seen[BIM_N];
    VkExecDraw *D = ex->draw;
    D->BC.mism++, D->BC.mism_total++, D->BC.mism_frame++;
    if (__atomic_exchange_n(&seen[kind], 1, __ATOMIC_RELAXED)) return;
    char msg[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    const VkExecDirty *d = &ex->dirt;
    const BiLast *L = &D->BL;
    uint64_t gt[4], gb[4];
    bi_gt(ex, gt), bi_gb(ex, gb);
    rt_log("bind_inc check: kept %s differs from the full path: %s; program %llu (last %llu), marks prog %u ubo %#x/%#x "
           "ssbo %#x/%#x tex %016llx:%016llx/%016llx:%016llx img %#x/%#x vbuf %#x, pipe_gen %llu (last %llu); G_tex "
           "%llx %llx %llx %llx (last %llx %llx %llx %llx), G_buf %llx %llx %llx %llx (last %llx %llx %llx %llx); "
           "pass %u (last %u), draw %llu of the census window, bi_valid %d",
           name[kind], msg, ex->prog ? (unsigned long long)ex->prog->serial : 0ull, (unsigned long long)L->serial,
           d->prog, d->ubo[0], d->ubo[1], d->ssbo[0], d->ssbo[1], (unsigned long long)d->tex[0][1],
           (unsigned long long)d->tex[0][0], (unsigned long long)d->tex[1][1], (unsigned long long)d->tex[1][0], d->img[0],
           d->img[1], d->vbuf, (unsigned long long)ex->pipe_gen, (unsigned long long)L->pipe_gen,
           (unsigned long long)gt[0], (unsigned long long)gt[1], (unsigned long long)gt[2], (unsigned long long)gt[3],
           (unsigned long long)L->gt[0], (unsigned long long)L->gt[1], (unsigned long long)L->gt[2],
           (unsigned long long)L->gt[3], (unsigned long long)gb[0], (unsigned long long)gb[1], (unsigned long long)gb[2],
           (unsigned long long)gb[3], (unsigned long long)L->gb[0], (unsigned long long)L->gb[1],
           (unsigned long long)L->gb[2], (unsigned long long)L->gb[3], ex->pass_serial, L->pass_serial,
           (unsigned long long)D->BC.draws, D->B.bi_valid);
}

// check mode: a kept texture descriptor differs from the full path, but the slot generation moved after the draw read
// it (since): counted apart from the mismatches, the first 8 logged with the registrations made since.
static void bi_slot_moved(VkExec *ex, const char *fmt, uint32_t since, ...) {
    static volatile int32_t logged;
    VkExecDraw *D = ex->draw;
    D->BC.slot_mv++, D->BC.slot_mv_total++;
    if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) >= 8) return;
    char msg[320], regs[512];
    va_list ap;
    va_start(ap, since);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    vk_texture_registers(regs, sizeof regs, since);
    rt_log("bind_inc check: frame %llu: kept descriptor differs, slot moved during the draw: %s; registrations since: %s",
           (unsigned long long)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), msg, regs[0] ? regs : "none");
}

static double bi_pct(uint64_t n, uint64_t of) { return of ? 100.0 * (double)n / (double)of : 0; }

static void bi_log(BiCensus *c) {
    double fr = c->frames ? (double)c->frames : 1, d = c->draws ? (double)c->draws : 1;
    rt_log("bind_inc: %u frames, %.0f draws a frame: nothing changed %.1f%%, uniforms only %.1f%% (%.1f%% of draws with a "
           "buffer generation moved), other slots %.1f%%, another pipeline or nothing kept %.1f%%; descriptors %.2f a draw, "
           "to rebuild per draw of each class %.2f %.2f %.2f %.2f, always %.2f",
           c->frames, d / fr, bi_pct(c->cls[0], c->draws), bi_pct(c->cls[1], c->draws), bi_pct(c->b_gen, c->draws),
           bi_pct(c->cls[2], c->draws), bi_pct(c->cls[3], c->draws), c->desc / d,
           c->cls[0] ? c->rec[0] / (double)c->cls[0] : 0, c->cls[1] ? c->rec[1] / (double)c->cls[1] : 0,
           c->cls[2] ? c->rec[2] / (double)c->cls[2] : 0, c->cls[3] ? c->rec[3] / (double)c->cls[3] : 0, c->always / d);
    rt_log("bind_inc: moved since the draw before (%% of draws): slots %.1f, samplers %.1f, epoch %.1f, feedback layout "
           "%.1f, dlss swap %.1f, pools %.1f, uniform snapshots %.1f, overlays %.1f, submission %.1f, pass %.1f; changed "
           "slots read per draw: uniform %.2f, storage %.2f, texture %.2f, image %.2f, vertex %.2f",
           bi_pct(c->mv[0], c->draws), bi_pct(c->mv[1], c->draws), bi_pct(c->mv[2], c->draws), bi_pct(c->mv[3], c->draws),
           bi_pct(c->mv[4], c->draws), bi_pct(c->mv[5], c->draws), bi_pct(c->mv[6], c->draws), bi_pct(c->mv[7], c->draws),
           bi_pct(c->mv[8], c->draws), bi_pct(c->mv[9], c->draws), c->slots[0] / d, c->slots[1] / d, c->slots[2] / d,
           c->slots[3] / d, c->slots[4] / d);
    rt_log("bind_inc: kept (%% of draws): shaders %.1f (memo today %.1f), pipeline state %.1f, vertex buffers %.1f, "
           "feedback scan %.1f of %.1f (today %.1f); mismatches %.2f a frame, %llu in all; slot moved during the draw %.2f a "
           "frame, %llu in all; %.0f kept results checked a frame, %.2f not compared (a check-only build moved their "
           "generations)",
           bi_pct(c->sh_keep, c->draws), bi_pct(c->sh_memo, c->draws), bi_pct(c->pg_hit, c->draws),
           bi_pct(c->vb_skip, c->draws), bi_pct(c->fb_keep, c->draws), bi_pct(c->fb_n, c->draws),
           bi_pct(c->fb_memo, c->draws), c->mism / fr, (unsigned long long)c->mism_total, c->slot_mv / fr,
           (unsigned long long)c->slot_mv_total, c->checked / fr, c->ckart / fr);
    const uint64_t *k = c->dchk;
    if (bid_sparse)
        rt_log("bind_dirty check: %llu graphics draws, %llu keep from the last (%.1f%%), %llu compared with the dirty map "
               "(%.1f%% of those), %llu bindings; %llu mismatches (bindings bi_again builds that the map leaves out); "
               "%llu draws would take a second pass (%.2f%% of compared, %.2f%% of all)",
               (unsigned long long)k[DK_ALL], (unsigned long long)k[DK_INC], bi_pct(k[DK_INC], k[DK_ALL]),
               (unsigned long long)k[DK_DRAWS], bi_pct(k[DK_DRAWS], k[DK_INC]), (unsigned long long)k[DK_BIND],
               (unsigned long long)k[DK_MISM], (unsigned long long)k[DK_PASS2], bi_pct(k[DK_PASS2], k[DK_DRAWS]),
               bi_pct(k[DK_PASS2], k[DK_ALL]));
    uint64_t total = c->mism_total, mvtotal = c->slot_mv_total, dk[6];
    memcpy(dk, c->dchk, sizeof dk);
    uint32_t lines = c->frame_lines;
    memset(c, 0, sizeof *c);
    c->mism_total = total, c->slot_mv_total = mvtotal, c->frame_lines = lines;
    memcpy(c->dchk, dk, sizeof dk);
}

static int popc64(uint64_t v) { return __builtin_popcountll(v); }

// Counts what the draw about to be bound (state s, pipeline info) could keep from the last prepared draw, before
// bind_resources; gt and gb were read right before it, slots_gen before shader_for. sm_hit: today's shader memo hit.
static void bi_census(VkExec *ex, const VkPipeInfo *info, const VkPipeState *s, const uint64_t gt[4],
                      const uint64_t gb[4], uint32_t slots_gen, int sm_hit) {
    VkExecDraw *D = ex->draw;
    BiCensus *c = &D->BC;
    const BiLast *L = &D->BL;
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (f != c->frame) {
        if (c->mism_frame && c->frame_lines < 200)
            c->frame_lines++, rt_log("bind_inc check: frame %llu: %u mismatches", (unsigned long long)c->frame, c->mism_frame);
        c->mism_frame = 0;
        if (c->frames >= 300) bi_log(c);
        c->frame = f, c->frames++;
    }
    c->draws++;
    c->sh_memo += sm_hit;
    const RsList *l = rs_list(ex, info);
    const BiMask *m = &l->m;
    const VkExecDirty *dt = &ex->dirt;
    if (!D->B.bi_valid || ex->chunked) {
        c->cls[3]++, c->desc += m->ndesc, c->rec[3] += m->ndesc, c->always += m->always;
        return;
    }
    int mv[BI_MV] = {(uint32_t)(gt[0] >> 32) != (uint32_t)(L->gt[0] >> 32), (uint32_t)gt[0] != (uint32_t)L->gt[0],
                     (uint32_t)(gt[1] >> 32) != (uint32_t)(L->gt[1] >> 32), (uint32_t)gt[1] != (uint32_t)L->gt[1],
                     gt[2] != L->gt[2] || gt[3] != L->gt[3], gb[0] != L->gb[0], gb[1] != L->gb[1], gb[2] != L->gb[2],
                     gb[3] != L->gb[3], ex->pass_serial != L->pass_serial};
    for (int i = 0; i < BI_MV; i++) c->mv[i] += (uint64_t)mv[i];
    int tmv = mv[0] || mv[1] || mv[2] || mv[3] || mv[4], bmv = mv[5] || mv[6] || mv[7] || mv[8];
    int prog = dt->prog || ex->prog != L->prog || prog_serial(ex) != L->serial;
    int binst = D->c0_binst != L->binst;
    uint32_t du = 0, ds = 0, di = 0, c0d = 0;
    int ndt = 0;
    for (int k = 0; k < 2; k++) {
        du += (uint32_t)__builtin_popcount(dt->ubo[k] & m->ubo[k]);
        ds += (uint32_t)__builtin_popcount(dt->ssbo[k] & m->ssbo[k]);
        di += (uint32_t)__builtin_popcount(dt->img[k] & m->img[k]);
        ndt += popc64(dt->tex[k][0] & m->tex[k][0]) + popc64(dt->tex[k][1] & m->tex[k][1]);
        c0d += m->c0[k] && (dt->ssbo[k] || binst);
    }
    c->slots[0] += du, c->slots[1] += ds, c->slots[2] += (uint64_t)ndt, c->slots[3] += di;
    c->slots[4] += (uint64_t)__builtin_popcount(dt->vbuf & D->B.vmask);
    int same = L->info == info && m->gfx;
    int cls = !same ? 3 : !prog && !tmv && !bmv && !du && !ds && !di && !ndt && !c0d ? 0
                        : !prog && !tmv && !ds && !di && !ndt && !c0d ? 1 : 2;
    c->cls[cls]++;
    if (cls == 1 && bmv) c->b_gen++;
    c->desc += m->ndesc;
    c->always += m->always;
    uint32_t rec = m->ndesc;
    if (same) {
        int nubo = 0, nssbo = 0, ntex = 0, nimg = 0;
        for (int k = 0; k < 2; k++)
            nubo += __builtin_popcount(m->ubo[k]), nssbo += __builtin_popcount(m->ssbo[k]),
                nimg += __builtin_popcount(m->img[k]), ntex += popc64(m->tex[k][0]) + popc64(m->tex[k][1]);
        rec = m->always + c0d + (uint32_t)(prog || bmv) * (uint32_t)(m->c1[0] + m->c1[1]) +
              (bmv ? (uint32_t)(nubo + nssbo) : du + ds) + (tmv ? (uint32_t)(ntex + nimg) : (uint32_t)ndt + di);
    }
    c->rec[cls] += rec;
    // Step candidates: shaders (the masked slots of both stages), pipeline state (the generation and the per-draw
    // fields), vertex buffers (the streams the state reads), feedback scan (the fragment stage's textures).
    if (!dt->prog && ex->prog == L->prog && prog_serial(ex) == L->serial && ex->pipe_gen == L->pipe_gen &&
        slots_gen == L->slots_gen) {
        int keep = 1;
        for (int k = 0; k < 2 && keep; k++) {
            uint32_t sm = slot_mask_of(D, prog_serial(ex), k);
            keep = !((uint32_t)dt->tex[k][0] & sm) && !(dt->img[k] & sm);
        }
        c->sh_keep += (uint64_t)keep;
    }
    uint8_t sx[4] = {s->prim, s->prim_restart, s->feedback, s->depth_minus_w};
    c->pg_hit += ex->pipe_gen == L->pipe_gen && s->vs == L->vs && s->fs == L->fs && !memcmp(sx, L->sx, 4);
    c->vb_skip += !(dt->vbuf & D->B.vmask) && D->B.vmask == L->vmask && vk_mem_gen() == L->vgen &&
                  ex->pipe_gen == L->pipe_gen && D->B.vb_valid;
    if (s->fs && ex->in_pass) {
        c->fb_n++;
        int fsame = s->fs == L->fs && ex->pass_serial == L->pass_serial;
        c->fb_keep += fsame && !(dt->tex[1][0] & m->tex[1][0]) && !(dt->tex[1][1] & m->tex[1][1]) && slots_gen == L->slots_gen;
        c->fb_memo += fsame && ex->tex_serial == L->tex_serial;
    }
}

// A graphics draw was prepared: it becomes the one the next draw compares with, and the marks start again.
// slots_gen (shaders, feedback scan) and gt (descriptors) are two reads of the slot generation on purpose, each taken
// before the lookups whose results it guards: a registration between them makes the next draw redo the later step. One
// snapshot for both would stamp the shaders with a generation newer than their lookups, or the descriptors with one older
// than the shaders they must match.
// ep: vk_bind_epoch read before gt and gb (TOTK_BIND_FAST, bi_gens; 0 none).
static void bi_done(VkExec *ex, const VkPipeInfo *info, const VkPipeState *s, const uint64_t gt[4], const uint64_t gb[4],
                    uint32_t slots_gen, uint64_t ep) {
    VkExecDraw *D = ex->draw;
    BiLast *L = &D->BL;
    L->info = info, L->prog = ex->prog, L->serial = prog_serial(ex), L->pipe_gen = ex->pipe_gen;
    memcpy(L->gt, gt, sizeof L->gt), memcpy(L->gb, gb, sizeof L->gb), L->ep = ep;
    L->binst = D->c0_binst, L->slots_gen = slots_gen, L->pass_serial = ex->pass_serial, L->tex_serial = ex->tex_serial;
    L->vs = s->vs, L->fs = s->fs;
    L->sx[0] = s->prim, L->sx[1] = s->prim_restart, L->sx[2] = s->feedback, L->sx[3] = s->depth_minus_w;
    L->vmask = D->B.vmask, L->vgen = D->B.vgen;
    L->vused = vb_used_on() && D->B.st_valid ? D->B.vmask : VK_PIPE_ALL_BINDINGS;
    L->sm_ok = (uint8_t)(D->SM.valid && D->SM.vs == s->vs && D->SM.fs == s->fs && D->SM.k.prog == ex->prog);
    L->fb_ok = (uint8_t)(s->fs && ex->fb_fs == s->fs && ex->fb_serial == ex->fs_tex_serial && ex->fb_pass == ex->pass_serial);
    memset(&ex->dirt, 0, sizeof ex->dirt);
    D->B.bi_valid = 1;
}

// Mesa ANV (Intel iGPU, Linux): a draw whose vertex shader reads a storage buffer reads stale data inside a pass unless
// the sampler cache is invalidated first: the half-resolution particle pass drew campfire smoke and clouds as white or
// dark blobs and turned the sky white for single frames (#927). A by-region barrier before such a draw removes it
// (0 of 1460 frames broken against 57 of 779, about 2 fps of 40 on an Iris Xe); a stall alone or the attachment flush
// alone does not. The barrier costs about 5% of the frame rate on an Iris Xe and was only tested there, so it is off
// on every GPU by default; TOTK_ANV_VS_BARRIER=1 (ini: anv_vs_barrier = 1) turns it on, 0 keeps it off.
static int anv_vs_barrier(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = cfg_get("TOTK_ANV_VS_BARRIER");
        on = e && *e && strcmp(e, "0") != 0;
        rt_log("vk_exec: barrier before vertex-stage storage reads in a pass %s", on ? "on" : "off");
    }
    return on;
}

// ---- program objects (ProgObj, TOTK_PROG_OBJ)
// TOTK_PROG_OBJ (1 default, 0, ab, check): after the previous-draw shader memo (SM) missed, the bound program's
// object (ProgObj) gives the shaders when one of its last variants was chosen by inputs equal to the bound state's
// (po_shaders); otherwise the lookups run and their pair becomes the newest variant (po_learn). Not in a chunk (its
// slots resolve per op). check: every hit also looks both shaders up and compares (a difference is logged, counted,
// the lookup's pair used and the program's variants dropped), the facts kept with a variant are compared with the
// shaders', and a census of the misses that reached the objects goes to the log every 600 frames.
// Adapted from the program-object part of task/progobj (5da10128): the stage table is no longer kept, the bind op
// carries it (TOTK_DRAWCUT), and the inputs come from the same slot memo and kept answers as the lookup's.
static int prog_obj_mode(void) {
    if (POS.mode < 0) {
        const char *e = cfg_get("TOTK_PROG_OBJ");
        POS.mode = e && !strcmp(e, "check") ? 3 : rt_knob("PROG_OBJ", "0");
        if (POS.mode) rt_log("vk_exec: shaders chosen by program objects (TOTK_PROG_TRIM: program objects) %s", knob_side(POS.mode));
    }
    return POS.mode == 3 ? 3 : RT_KNOB_ON(POS.mode);
}

static void po_census(void) {
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (f == POS.frame) return;
    POS.frame = f;
    if (++POS.frames % 600) return;
    rt_log("prog obj check: %llu shader memo misses asked the program objects, %llu found a variant, %llu variants made; "
           "%llu hits looked up again, %llu differed; %llu kept facts differed from the shaders'",
           (unsigned long long)POS.asked, (unsigned long long)POS.hits, (unsigned long long)POS.made,
           (unsigned long long)POS.checked, (unsigned long long)POS.differ, (unsigned long long)POS.facts);
    POS.asked = POS.hits = POS.made = 0;
}

_Static_assert(PO_SETS == 256, "po_get indexes the sets with the serial hash's top 8 bits");

// The object of the bound program (serial, ex->prog), made in place of its set's least recently used way when
// missing, without variants.
static ProgObj *po_get(VkExecDraw *D, const prog_t *p, uint64_t serial) {
    ProgObj *set = D->PO[(serial * 0x9E3779B97F4A7C15ull) >> 56], *o = NULL;
    for (int w = 0; w < PO_WAYS && !o; w++)
        if (set[w].serial == serial && set[w].prog == p) o = &set[w];
    if (!o) {
        o = &set[0];
        for (int w = 1; w < PO_WAYS; w++)
            if (set[w].use < o->use) o = &set[w];   // an empty way has use 0
        memset(o, 0, sizeof *o);
        o->serial = serial, o->prog = p;
        o->mask[0] = o->mask[1] = ~0u;
    }
    o->use = ++D->po_tick;
    return o;
}

// The inputs a variant is chosen by, as the bound state gives them and as the lookups read them: the kept vertex and
// fragment answers (pipe_answers) and the read slots' types through the slot memo (slot_types, as answers_for).
static void po_key(VkExec *ex, const ProgObj *o, const uint32_t m[2], PoKey *k) {
    GfxShaderAnswers a;
    memset(k, 0, sizeof *k);
    pipe_answers(ex, NVN_STAGE_VS, &a), memcpy(k->atype, a.attr_type, sizeof k->atype);
    pipe_answers(ex, NVN_STAGE_FS, &a), memcpy(k->ftype, a.frag_out_type, sizeof k->ftype);
    static const int st[2] = {NVN_STAGE_VS, NVN_STAGE_FS};
    for (int i = 0; i < 2; i++)
        if (o->has[i]) slot_types(ex, st[i], m[i], k->tt[i], k->it[i]);
}

// After the shader memo missed: the bound program's shaders from its object (1), when one of its variants was chosen
// under the read masks the lookups would use now (m, slot_mask_of before any lookup) by inputs equal to the bound
// state's. -1: no such variant (po_learn may add the lookups' pair); 0: off, in a chunk or without a serial.
static int po_shaders(VkExec *ex, const GfxShader **vs, const GfxShader **fs, int *has_vs, int *has_fs, uint32_t m[2]) {
    VkExecDraw *D = ex->draw;
    int mode = !ex->chunked ? prog_obj_mode() : 0;
    uint64_t serial = mode ? prog_serial(ex) : 0;
    if (!serial) return 0;
    m[0] = slot_mask_of(D, serial, NVN_STAGE_VS), m[1] = slot_mask_of(D, serial, NVN_STAGE_FS);
    if (mode == 3) po_census(), POS.asked++;
    ProgObj *o = po_get(D, ex->prog, serial);
    if (!o->v[0].vs || o->mask[0] != m[0] || o->mask[1] != m[1]) return -1;
    PoKey k;
    po_key(ex, o, m, &k);
    for (int i = 0; i < PO_VARS && o->v[i].vs; i++) {
        if (MX_NE(&o->v[i].k, &k, sizeof k)) continue;
        if (i) {   // to the front
            PoVar hit = o->v[i];
            memmove(&o->v[1], &o->v[0], (size_t)i * sizeof *o->v);
            o->v[0] = hit;
        }
        const PoVar *v = &o->v[0];
        *vs = v->vs, *fs = v->fs, *has_vs = 1, *has_fs = o->has[1];
        // the shader table's lookups record the pair for a chunked replay's scan (WT) when one may run
        wt_learn(serial, NVN_STAGE_VS, v->vs), wt_learn(serial, NVN_STAGE_FS, v->fs);
        if (mode == 3) {
            int hv, hf, wv, wf;
            const GfxShader *v2 = shader_for(ex, NVN_STAGE_VS, &hv, &wv, 0), *f2 = shader_for(ex, NVN_STAGE_FS, &hf, &wf, 0);
            POS.hits++;
            if (!wv && !wf) {
                POS.checked++;
                if (v2 != *vs || f2 != *fs || hv != 1 || hf != *has_fs) {
                    if (POS.differ++ < 16)
                        rt_log("prog obj check: program %llu: the object gives vs %p fs %p (fs %d), the lookup %p %p (%d %d)",
                               (unsigned long long)serial, (const void *)*vs, (const void *)*fs, *has_fs,
                               (const void *)v2, (const void *)f2, hv, hf);
                    *vs = v2, *fs = f2, *has_vs = hv, *has_fs = hf;
                    memset(o->v, 0, sizeof o->v);
                    D->pv = NULL;
                    return 1;
                }
            }
        }
        D->pv = v;
        return 1;
    }
    return -1;
}

// prepare_draw, after the lookups found the bound program's shaders (po_shaders gave -1): they become the newest
// variant of its object, under the inputs the lookups used: the kept answers and the read slots' types as answers_for
// left them in the slot memo (AC). m: the read masks before the lookups. Kept only when both shaders are there (none
// still translating or failed) and the lookups did not learn new masks (a program's first translation does); variants
// made under other masks are dropped.
static int shader_may_write_storage(const GfxShader *sh);
static void po_learn(VkExec *ex, const GfxShader *vs, const GfxShader *fs, int has_vs, int has_fs, int waits,
                     const uint32_t m[2]) {
    VkExecDraw *D = ex->draw;
    uint64_t serial = prog_serial(ex);
    ProgObj *o = po_get(D, ex->prog, serial);
    if (o->mask[0] != m[0] || o->mask[1] != m[1]) {
        memset(o->v, 0, sizeof o->v);
        o->mask[0] = m[0], o->mask[1] = m[1];
    }
    if (!has_vs || !vs || waits || (has_fs && !fs)) return;
    if (slot_mask_of(D, serial, NVN_STAGE_VS) != m[0] || slot_mask_of(D, serial, NVN_STAGE_FS) != m[1]) return;
    o->has[0] = 1, o->has[1] = (uint8_t)(has_fs != 0);
    memmove(&o->v[1], &o->v[0], (PO_VARS - 1) * sizeof *o->v);
    PoVar *v = &o->v[0];
    memset(v, 0, sizeof *v);
    GfxShaderAnswers a;
    pipe_answers(ex, NVN_STAGE_VS, &a), memcpy(v->k.atype, a.attr_type, sizeof v->k.atype);
    pipe_answers(ex, NVN_STAGE_FS, &a), memcpy(v->k.ftype, a.frag_out_type, sizeof v->k.ftype);
    static const int st[2] = {NVN_STAGE_VS, NVN_STAGE_FS};
    for (int i = 0; i < 2; i++)
        if (o->has[i])
            for (uint32_t b = m[i]; b; b &= b - 1) {
                int slot = __builtin_ctz(b);
                v->k.tt[i][slot] = D->AC[st[i]].tt[slot], v->k.it[i][slot] = D->AC[st[i]].it[slot];
            }
    v->vs = vs, v->fs = has_fs ? fs : NULL;
    v->writes = (uint8_t)(shader_may_write_storage(vs) || shader_may_write_storage(v->fs));
    v->nftex = v->fs ? gfx_shader_resources(v->fs, GFX_RES_TEX, &v->ftex) : 0;
    D->pv = v;
    if (POS.mode == 3) POS.made++;
}

// barrier_merge's test (shader_may_write_storage of either stage), from the last variant when it holds these shaders.
static int draw_may_write_storage(VkExecDraw *D, const GfxShader *vs, const GfxShader *fs) {
    const PoVar *v = D->pv;
    if (!v || !v->vs || v->vs != vs || v->fs != fs || !prog_obj_mode()) return shader_may_write_storage(vs) || shader_may_write_storage(fs);
    if (POS.mode == 3 && v->writes != (shader_may_write_storage(vs) || shader_may_write_storage(fs))) {
        POS.facts++;
        return shader_may_write_storage(vs) || shader_may_write_storage(fs);
    }
    return v->writes;
}

// TOTK_PIPE_KEYGEN (1 default, 0, ab, check): the pipeline memo (PM) answers a draw whose bound state changed since
// the memo only in fields the pipeline key leaves out, the depth and stencil state and the cull mode, front face and
// polygon offset enables (VkExec.pipe_dyn counts those writes; vk_pipeline.c gkey_fill reads none of them), when its
// shaders and draw fields equal the memo's: the cache lookup of that state finds the memo's pipeline, since equal keys
// are one cache entry (vk_pipeline.c pipe_find). The memo's state takes the two fields from pipe, which makes it the
// state a full build gives (nothing else of pipe changed: the key generation would have moved), so the 360-byte copy,
// the compare with the memo, the hash and the per-context cache probe are skipped; and the recorded dynamic state,
// equal to the memo's before, is compared and patched in those two fields alone. check: takes the full path, compares
// the state and pipeline the memo would have given with it, and counts the census in PK (how many draws the memo
// would answer this way).
static int pk_keygen(void) {
    if (PK.mode < 0) {
        const char *e = cfg_get("TOTK_PIPE_KEYGEN");
        PK.mode = e && !strcmp(e, "check") ? 3 : rt_knob("PIPE_KEYGEN", "0");
        if (PK.mode) rt_log("vk_exec: pipeline memo across dynamic-state-only changes (TOTK_PIPE_KEEP: pipeline keygen) %s", knob_side(PK.mode));
    }
    return PK.mode == 3 ? 3 : RT_KNOB_ON(PK.mode);
}

// TOTK_PIPE_VI (1 default, 0, ab, check): the vertex input description a draw records comes from the pipeline instance
// it uses (PipeCache.vi, built the first time that entry's state needed one) instead of being built from the vertex
// shader's inputs and the attribute and stream states, which the entry's state holds (vk_pipeline_set_dynamic_delta).
// check: built every time and compared with the kept one (vk_pipeline_vi_log).
static int pk_vi(void) {
    if (PK.vi_mode < 0) {
        const char *e = cfg_get("TOTK_PIPE_VI");
        PK.vi_mode = e && !strcmp(e, "check") ? 3 : rt_knob("PIPE_VI", "0");
        if (PK.vi_mode) rt_log("vk_exec: vertex input kept with the pipeline instance (TOTK_PIPE_KEEP: vertex input) %s", knob_side(PK.vi_mode));
    }
    return PK.vi_mode == 3 ? 3 : RT_KNOB_ON(PK.vi_mode);
}

static void pk_census(void) {
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (f == PK.frame) return;
    PK.frame = f;
    if (++PK.frames % 600) return;
    double s = PK.steps ? (double)PK.steps : 1.0;
    rt_log("pipe keygen check: %llu draws at the pipeline step: memo by pipe_gen %.1f%%, dynamic fields only %.1f%%, a key "
           "field written %.1f%%, other shaders or draw fields %.1f%%, no memo %.1f%%; %llu compared with the full path, "
           "%llu states and %llu pipelines differed, %llu pending there; recorded state: %llu compared, %llu where the "
           "two-field compare differed from the full one, %llu where the two-field patch left another state",
           (unsigned long long)PK.steps, 100.0 * PK.take / s, 100.0 * PK.dyn / s, 100.0 * PK.key / s,
           100.0 * PK.fields / s, 100.0 * PK.nomemo / s, (unsigned long long)PK.checked,
           (unsigned long long)PK.st_differ, (unsigned long long)PK.info_differ, (unsigned long long)PK.pending,
           (unsigned long long)PK.st_checked, (unsigned long long)PK.st_short, (unsigned long long)PK.st_patch);
    if (PK.vi_mode == 3) vk_pipeline_vi_log();
    PK.steps = PK.take = PK.dyn = PK.key = PK.fields = PK.nomemo = 0;
}

// TOTK_PIPE_KEYGEN=check, at the dynamic state step of a draw the on side would take with kg_st set: its two-field
// compare against the memo's patched state m (kck) and, when that says "changed", the recorded state with only those two
// fields patched (what the on side keeps in B.st), each against the full path's state sp and full compare (full).
static void pk_st_check(const VkExec *ex, const VkPipeState *m, const VkPipeState *sp, int full) {
    const VkExecDraw *D = ex->draw;
    int sh = D->B.st_valid && !memcmp(&D->B.st.poly, &m->poly, sizeof m->poly) && !memcmp(&D->B.st.ds, &m->ds, sizeof m->ds);
    int pd = 0;
    if (!sh) {
        VkPipeState t = D->B.st;
        memcpy(&t.poly, &m->poly, sizeof m->poly), memcpy(&t.ds, &m->ds, sizeof m->ds);
        pd = memcmp(&t, sp, sizeof t) != 0;
    }
    PK.st_checked++;
    if ((sh != full || pd) && PK.st_short + PK.st_patch < 16)
        rt_log("pipe keygen check: program %llu: %s%s%s", (unsigned long long)prog_serial(ex),
               sh != full ? "the two-field compare of the recorded state differs from the full compare" : "",
               sh != full && pd ? "; " : "", pd ? "the recorded state patched in two fields is not the full state" : "");
    PK.st_short += (uint64_t)(sh != full), PK.st_patch += (uint64_t)pd;
}

static int draw_skipped(const GfxShader *vs, const GfxShader *fs);   // TOTK_SKIP_VS, TOTK_SKIP_FS: defined beside cs_skipped

// TOTK_FEEDBACK_BOUNDS. A draw that samples an attachment of its own pass needs a by-region barrier after the draws
// before it that wrote one (feedback_barrier). Many small draws of the terrain and surface detail passes sample and
// write attachments only inside their own screen rectangle. For the exact programs below the rectangle can be bounded
// from the vertex data and the camera and model constants: consecutive draws whose padded rectangles miss every earlier
// one in their group share the group's first barrier (vk_feedback_bounds.h fb_append). Anything not proven takes its
// own barrier. The vertex programs transform packed XYZ with c7 and c4 and pass ((W + X) / 2, (W - Y) / 2, ..., W) on at
// one location (at); the fragment programs divide the XY of that input by its W when they read their attachments, and
// read them nowhere else. A pair must agree on the location. The modules are matched whole (length and FNV-1a hash of
// the translated SPIR-V), so another translation or material keeps the barrier. fbl: the attachments a fragment program
// reads (the draw's feedback mask), 0 for a vertex program.
typedef struct FbProgram { uint16_t words, fbl; uint8_t at; uint64_t hash; } FbProgram;
static const FbProgram *draw_program(const GfxShader *s) {
    if (!s) return NULL;
    const uint8_t *id = gfx_shader_input_id(s);
    // A collision only costs a new hash of the whole module. 2,048 slots hold the alternating vertex and fragment
    // programs of a long feedback pass.
    unsigned slot = id[0] | ((id[1] & 7u) << 8);
    if (FB.program[slot].s == s) return FB.program[slot].p;
    static const FbProgram programs[] = {
        {4127, 0, 5, 0xdc1f3b3928651ca6ull}, {4178, 0, 5, 0xabb3f8decc2f5b3bull}, {4277, 0, 5, 0xffa3b84ad91e8591ull},
        {4204, 0, 5, 0x0cce0f6a99117373ull}, {4236, 0, 5, 0x2790d2b9b10e7efcull}, {4378, 0, 5, 0xf31bd8057dae75d7ull},
        {4060, 0, 5, 0x3cb0115765136078ull}, {4137, 0, 5, 0xb388e14a16d860c6ull}, {4439, 0, 6, 0x9b05103d359e15eeull},
        {3314, 0, 3, 0xdb3d548332e32c8eull}, {2796, 0, 4, 0x55ecd01c172a94b6ull}, {4060, 0, 4, 0x2200183ac75512a6ull},
        // The same with exact storage buffer offsets, as on AMD (vk_caps.sbuf_align 0), where a program reads one. The
        // position still comes from attribute 0, c4 and c7. (0x55ecd01c172a94b6 reads none.)
        {3954, 0, 5, 0xdcc45e858440eeedull}, {4005, 0, 5, 0xeffc5c40067cf8dbull}, {4104, 0, 5, 0x4033b702cd38bed6ull},
        {4031, 0, 5, 0x335baa4525215adbull}, {4063, 0, 5, 0xef8a6ec4dcc6eb87ull}, {4205, 0, 5, 0x7837793543e3cd1aull},
        {3887, 0, 5, 0xb6cf775cbed80c90ull}, {3964, 0, 5, 0xff5d6c692c06a8fcull}, {4266, 0, 6, 0x5c753eadbfd03b7cull},
        {3141, 0, 3, 0xc7db6f8f4d50679aull}, {3887, 0, 4, 0xd6b8e9588f790b1eull},
        {4043, 0x0a, 5, 0x08d90d77ef4c07dfull}, {4147, 0x0a, 5, 0x59411c7aae366ef6ull}, {3975, 0x0a, 5, 0x9227b162aca00d33ull},
        {3964, 0x0a, 5, 0xadcdc043c21ff486ull}, {4092, 0x0a, 5, 0xeca3008f8dd6b919ull}, {4132, 0x0a, 5, 0x7139768b51379c27ull},
        {3136, 0x0a, 3, 0x255063bf2166aa25ull}, {3727, 0x0a, 4, 0x53bfe59f4a322ebfull}, {3938, 0x0a, 4, 0x567b80a93846feefull},
        {3658, 0x0a, 4, 0xabe6c026eda8627cull},   // 0x53bfe59f4a322ebf with exact storage buffer offsets
        {4619, 0x2a, 5, 0xedb6b644b425a7bdull}, {4738, 0x2a, 5, 0x951951b3ac95f901ull},
        {5717, 0x8a, 5, 0x7225355f4cf9e02cull}, {5557, 0x8a, 5, 0xffe19084493f9587ull}, {4611, 0x8a, 5, 0x9b2f0410c3d0ed7full},
        {5674, 0x8a, 5, 0x131508153257e6d2ull}, {4483, 0x8a, 5, 0x397e77193888ff69ull}, {4937, 0x8a, 6, 0x3ce21ecdbeef787bull},
    };
    uint64_t n;
    const uint8_t *p = (const uint8_t *)gfx_shader_spirv(s, &n);
    const FbProgram *found = NULL;
    for (unsigned i = 0; i < sizeof programs / sizeof *programs; i++) {
        if (n != programs[i].words || !p) continue;
        uint64_t h = 0xcbf29ce484222325ull;
        for (uint64_t k = 0; k < n * 4; k++) h = (h ^ p[k]) * 0x100000001b3ull;
        if (h == programs[i].hash) found = &programs[i];
    }
    FB.program[slot].s = s, FB.program[slot].p = found;
    return found;
}

// Index streams have two-byte elements, position streams six or twelve.
static uint32_t fb_measure(FbBox *box, uint64_t addr, uint32_t n, uint32_t stride) {
    const void *data = (const void *)(uintptr_t)addr;
    return stride == 2 ? fb_index_end(data, n) : fb_vertex_limit(box, data, n, stride);
}

// The bounds of a vertex or index range, measured once and reused while its write-watched mirror keeps its page stamps.
// A new range qualifies only after it survived a whole submission unchanged.
static const FbMesh *fb_stable(VkBuffer buf, uint64_t addr, uint32_t n, uint32_t stride, uint32_t mirror) {
    uint32_t epoch = vk_texture_epoch();
    if (!mirror || !epoch) return NULL;
    // Four entries per set, the oldest replaced. A hit still has to pass the page stamp test below.
    FbMesh *set = FB.mesh[(addr * 0x9e3779b97f4a7c15ull) >> 54], *m = set;
    int same = 0;
    for (unsigned i = 0; i < 4; i++) {
        FbMesh *q = set + i;
        if (q->buf == buf && q->addr == addr && q->size == n && q->stride == stride && q->mirror == mirror) {
            m = q, same = 1;
            break;
        }
        if (!q->buf || (m->buf && q->epoch < m->epoch)) m = q;
    }
    if (!same || m->epoch != epoch || m->stamp != vk_mem_gen_now()) {
        uint32_t stamp;
        int changed = vk_mem_changed_snap(addr, n, same ? m->stamp : 0, epoch, &stamp);
        if (changed < 0) { m->buf = VK_NULL_HANDLE; return NULL; }
        if (!same || changed) {
            *m = (FbMesh){.buf = buf, .addr = addr, .size = n, .stride = stride, .mirror = mirror};
            m->limit = fb_measure(&m->box, addr, n, stride);
        } else if (m->epoch != epoch) m->ready = 1;
        m->epoch = epoch, m->stamp = stamp;
    }
    if (!m->ready || !m->limit) return NULL;
    if (FBC.on == 3) {
        FbBox now = {0};
        if (fb_measure(&now, addr, n, stride) != m->limit || memcmp(&now, &m->box, sizeof now)) {
            if (FBC.differ++ < 8) rt_log("feedback bounds check: cached vertex or index data changed");
            m->buf = VK_NULL_HANDLE;
            return NULL;
        }
    }
    return m;
}

// The direct indexed draw being prepared (op_draw_idx). used: fb_indices resolved and counted its index buffer into
// span, which op_draw_idx then binds instead of resolving it again.
typedef struct {
    const p_draw_idx *cmd;
    VkMemSpan *span;
    int used;
    int probe;       // check: rect is this draw's rectangle, for fb_probe
    FbRect rect;
} DrawIndex;

// Only a position stream with an unbounded tail needs the index range: the 16-bit indices plus the base vertex must
// stay below the vertices the box covers.
static int fb_indices(DrawIndex *idx, uint32_t limit) {
    if (!idx) return 0;
    const p_draw_idx *d = idx->cmd;
    if (d->itype != NVN_INDEX_TYPE_UNSIGNED_SHORT || d->count <= 0 || d->count > 32768 || d->base_vertex < 0) return 0;
    uint32_t bytes = 2u * (uint32_t)d->count;
    VkMemSpan *sp = idx->span;
    if (!vk_mem_resolve(d->ibuf, bytes, sp)) return 0;
    VK_MEM_USE(*sp, bytes);
    idx->used = 1;
    if (sp->cls != VK_MCLS_HOST_CACHED) return 0;
    uint32_t mirror = vk_mem_geometry_source(sp->pool, sp->buffer, sp->offset, d->ibuf, bytes);
    const FbMesh *indices = fb_stable(sp->buffer, d->ibuf, bytes, 2, mirror);
    return indices && fb_within(indices->limit, d->base_vertex, limit);
}

// The box of the vertex binding actually bound, size included. A new mesh, a remap or a write takes the barrier while
// fb_stable learns the new bounds.
static int fb_model(VkExec *ex, const VkPipeState *s, FbBox *box, DrawIndex *idx) {
    VkExecDraw *D = ex->draw;
    const NVNbufferRange *v = ex->vbuf;
    uint32_t stride = s->vstream[0].stride;
    va_st a;
    memcpy(&a, s->vattr, sizeof a);
    if (!((a.fmt == NVN_FORMAT_RGBA16F && stride == 6) || (a.fmt == NVN_FORMAT_RGB32F && stride == 12))) return 0;
    if (a.offset || a.stream || s->vstream[0].divisor ||
        !(D->B.vmask & 1) || D->B.vcls[0] != VK_MCLS_HOST_CACHED || !v->address || v->size <= 0 ||
        v->size > 65536 || D->B.vsz[0] != (uint64_t)v->size) return 0;
    uint64_t addr = v->address;
    uint32_t n = (uint32_t)v->size;
    VkBuffer buf = D->B.vb[0];
    uint32_t mirror = vk_mem_geometry_source(D->B.vpool[0], buf, D->B.vo[0], addr, n);
    const FbMesh *m = fb_stable(buf, addr, n, stride, mirror);
    if (!m) return 0;
    *box = m->box;   // the index lookup can replace this cache entry
    return m->limit == UINT32_MAX || fb_indices(idx, m->limit);
}

// Only point or bilinear sampling of one clamped mip. The sampler in the actual descriptor must match; the memo
// follows the sampler registrations.
static int fb_sampler(uint64_t h, VkSampler sampler) {
    int sid = (int)(h >> 20 & 0xfff);
    uint32_t gen = vk_sampler_gen(), i = sid & 15;
    if (!sampler) return 0;
    if (FB.sampler[i].gen == gen && FB.sampler[i].sampler == sampler) return 1;
    samp_par p;
    if (!vk_sampler_params(sid, &p) || p.ws != NVN_WRAP_MODE_CLAMP_TO_EDGE || p.wt != NVN_WRAP_MODE_CLAMP_TO_EDGE ||
        p.minf > NVN_MIN_FILTER_LINEAR || p.magf > NVN_MAG_FILTER_LINEAR || p.cmp_mode || !(p.aniso <= 1.f) ||
        vk_sampler_by_id(sid) != sampler || vk_sampler_gen() != gen) return 0;
    FB.sampler[i].gen = gen, FB.sampler[i].sampler = sampler;
    return 1;
}

// The padded screen rectangle of this draw's reads and writes (FB_RECT), FB_NOTHING when it misses the screen, or
// FB_UNKNOWN (0) when any part of it is not proven: the pass, the programs, the viewport, the attachments, the bindings
// actually built, the samplers and the constants the snapshot holds for exactly these descriptors.
// With a scene upscaler the camera carries a jitter of less than a pixel (vk_dlaa.c, "jitter in the game's camera"). The
// snapshot read here has it too; after the upscaler's point cam_unjitter takes it off the GPU's copy alone, which the
// four pixels of padding cover. On the other game versions the viewport moves instead, and the test below refuses it.
static int fb_rect(VkExec *ex, const VkPipeState *s, const VkPipeInfo *info, uint32_t fbl, FbRect *rect, DrawIndex *idx) {
    VkExecDraw *D = ex->draw;
    if (!ex->in_pass || ex->pass_layers != 1 || ex->pass_samples != 1 || ex->pass_scale != 1 ||
        s->prim != NVN_DRAW_PRIMITIVE_TRIANGLES || s->poly.mode != NVN_POLYGON_MODE_FILL ||
        ex->fb_sampled != fbl || D->BI.info != info || bind_inc_mode() != 1) return 0;
    if (fbl != 0x0a && fbl != 0x2a && fbl != 0x8a) return 0;
    const FbProgram *vs = draw_program(s->vs), *fs = draw_program(s->fs);
    if (!vs || !fs || vs->fbl || fs->fbl != fbl || vs->at != fs->at) return 0;
    VkViewport v = draw_viewport(ex);
    if (v.x != 0 || v.y != ex->pass_h || v.width != ex->pass_w || v.height != -(float)ex->pass_h) return 0;
    for (uint32_t bits = fbl; bits; bits &= bits - 1) {
        unsigned k = __builtin_ctz(bits);
        const VkExecTarget *t = k == 8 ? &ex->depth : &ex->color[k];
        if ((k != 8 && k >= ex->pass_ncolor) || !t->image || !t->img || t->blocks || t->is3d || t->level || t->base_layer ||
            t->img->width != ex->pass_w || t->img->height != ex->pass_h || t->img->levels != 1 ||
            t->img->layers != 1 || t->img->samples != 1) return 0;
    }
    const RsList *l = rs_list(ex, info);
    if (!l->sp || !l->sp->ok || l->m.wr) return 0;
    FbBox box;
    if (!fb_model(ex, s, &box, idx)) return 0;
    const float *camera = NULL, *base = NULL;
    unsigned seen = 0;
    for (unsigned i = 0; i < info->n_bindings; i++) {
        const VkPipeBinding *b = &info->bindings[i];
        const GfxShaderRes *r = b->res;
        const VkDescSlot *d = &D->BI.d[l->sp->doff[i]];
        if (b->kind == GFX_RES_UBO && nvn_stage_of(b->stage) == NVN_STAGE_VS) {
            if (r->slot == 4) camera = vk_usnap_bound_floats(ex->ubo[NVN_STAGE_VS][1].addr, 176, &d->buffer);
            if (r->slot == 7) base = vk_usnap_bound_floats(ex->ubo[NVN_STAGE_VS][4].addr, 48, &d->buffer);
        }
        if (b->kind != GFX_RES_TEX) continue;
        if (b->count > 1 || b->type != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) return 0;
        if (d->image.imageLayout != VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT) continue;
        if (nvn_stage_of(b->stage) != NVN_STAGE_FS || r->type != 3 || r->separate ||
            (unsigned)r->slot > 24 || r->handle != 8 + 2 * r->slot ||
            !fb_sampler(ex->tex[NVN_STAGE_FS][r->slot], d->image.sampler)) return 0;
        seen |= 1u << r->slot;
    }
    if (!camera || !base) return 0;
    unsigned slots = 3u | (fbl == 0x2a ? 1u << 3 : fbl == 0x8a ? 1u << 4 : 0);
    if (seen != slots) return 0;
    int on = fb_project(rect, box, base, camera, ex->pass_w, ex->pass_h);
    // AMD's colour compression works on blocks of up to 8x8 pixels. No fault was seen without this (Radeon 680M), but
    // with it two draws never meet in a block, whatever a driver does in the feedback layout; it costs 6 to 15% of the
    // shared barriers.
    if (on == FB_RECT && vk_caps.amd) fb_blocks(rect, ex->pass_w, ex->pass_h);
    return on;
}

// The feedback dependency of a draw with bounds: it shares the group's barrier when its rectangle misses every earlier
// one in the group (fb_append), else it records its own. A draw that misses the screen needs none; it goes out whole
// (fb_self), as pieces that cover no pixel have no order either. check keeps every barrier and counts what would be
// shared.
static int fb_order(VkExec *ex, const VkPipeState *s, const VkPipeInfo *info, uint32_t fbl, DrawIndex *idx) {
    FBC.considered++;
    FbRect r = {0};   // empty when the draw misses the screen: check then probes all of it
    int on = fb_rect(ex, s, info, fbl, &r, idx), share = on == FB_NOTHING;
    if (share) fb_skip(&FB.batch, ex->fr.draws);
    else share = fb_append(&FB.batch, on ? &r : NULL, ex->fence, ex->pass_serial, ex->fr.draws, ex->fr.clears);
    FBC.bounded += on != FB_UNKNOWN;
    FBC.shared += share;
    if (!share || FBC.on == 3) feedback_barrier(ex, fbl & ex->fb_dirty);
    if (on && idx && FBC.on == 3) idx->probe = 1, idx->rect = r;
    return on == FB_NOTHING && FBC.on != 3;
}

static int fb_probe_ready(void) {
    if (FBP.state) return FBP.state > 0;
    VkCtx *c = vk_ctx();
    VkPhysicalDeviceVulkan12Features f12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 f2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f12};
    vkGetPhysicalDeviceFeatures2(c->phys, &f2);   // vk_device.c enables every feature the device reports
    VkQueryPoolCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_OCCLUSION,
                                .queryCount = FBP_N};
    FBP.state = f12.hostQueryReset && vkCreateQueryPool(c->device, &qi, NULL, &FBP.pool) == VK_SUCCESS ? 1 : -1;
    if (FBP.state > 0) vkResetQueryPool(c->device, FBP.pool, 0, FBP_N);
    else rt_log("feedback bounds check: no occlusion queries, the rectangles are not probed");
    return FBP.state > 0;
}

static void fb_probe_cb(void *arg) {
    uint32_t q = (uint32_t)(uintptr_t)arg;
    uint64_t v[2] = {0};
    VkDevice dev = vk_ctx()->device;
    vkGetQueryPoolResults(dev, FBP.pool, q, 1, sizeof v, v, sizeof v, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    vkResetQueryPool(dev, FBP.pool, q, 1);
    if (v[1]) plat_inc64(&FBP.probed);
    if (v[1] && v[0]) {
        plat_add64(&FBP.samples, (int64_t)v[0]);
        if (plat_inc64(&FBP.outside) <= 8)
            rt_log("feedback bounds check: a draw covered %llu samples outside its rectangle", (unsigned long long)v[0]);
    }
    __atomic_store_n(&FBP.busy[q], 0, __ATOMIC_RELEASE);
}

// check: does a bounded draw rasterize anything outside its rectangle? The same draw with the scissor on the up to four
// strips around it, without the depth and stencil tests, so occluded parts count too. A correct rectangle passes no
// sample and leaves the picture alone. Writes only: the fragment programs sample the attachments at the same position.
static void fb_probe(VkExec *ex, const p_draw_idx *d, FbRect r) {
    if (ex->oq_counting || ex->oq_open >= 0 || !fb_probe_ready()) return;   // one occlusion query at a time
    VkRect2D g = vk_exec_scissor(ex);
    int gx1 = g.offset.x + (int)g.extent.width, gy1 = g.offset.y + (int)g.extent.height;
    float cx = ex->pass_w * .5f, cy = ex->pass_h * .5f;   // the rectangle is centred, Y up; the viewport is inverted
    int x0 = (int)floorf(cx + r.left), x1 = (int)ceilf(cx + r.right), y0 = (int)floorf(cy - r.top), y1 = (int)ceilf(cy - r.bottom);
    int s[4][4] = {{0, 0, x0, (int)ex->pass_h}, {x1, 0, (int)ex->pass_w, (int)ex->pass_h}, {x0, 0, x1, y0}, {x0, y1, x1, (int)ex->pass_h}};
    uint32_t q = FBP.next % FBP_N;
    if (FBP.busy[q]) return;
    FBP.busy[q] = 1, FBP.next++;
    VkCommandBuffer cb = ex->cb;
    vkCmdSetDepthTestEnable(cb, VK_FALSE);
    vkCmdSetStencilTestEnable(cb, VK_FALSE);
    vkCmdBeginQuery(cb, FBP.pool, q, 0);
    for (int i = 0; i < 4; i++) {
        int a = s[i][0] > g.offset.x ? s[i][0] : g.offset.x, b = s[i][1] > g.offset.y ? s[i][1] : g.offset.y;
        int e = s[i][2] < gx1 ? s[i][2] : gx1, f = s[i][3] < gy1 ? s[i][3] : gy1;
        if (e <= a || f <= b) continue;
        VkRect2D z = {{a, b}, {(uint32_t)(e - a), (uint32_t)(f - b)}};
        vkCmdSetScissorWithCount(cb, 1, &z);
        vkCmdDrawIndexed(cb, (uint32_t)d->count, d->instances > 0 ? (uint32_t)d->instances : 1, 0, d->base_vertex,
                         (uint32_t)d->base_instance);
    }
    vkCmdEndQuery(cb, FBP.pool, q);
    vkCmdSetScissorWithCount(cb, 1, &g);
    vk_pipeline_set_dynamic(cb, &ex->draw->B.st);   // the draw's own state, depth and stencil tests included
    vk_completion_add(ex->fence, fb_probe_cb, (void *)(uintptr_t)q);
}

// Pass, shaders, pipeline, fixed state and resources for a draw. 0: the draw is skipped. idx: a direct indexed draw.
static int prepare_draw(VkExec *ex, int prim, int32_t count, int restart, DrawIndex *idx) {
    VkExecDraw *D = ex->draw;
    if (ex->render_disabled) return 0;
    cb_res(ex);
    dummies_init();
    if (ex->pass_noatt) {   // no attachment: the pass covers this draw's viewport or scissor, reopened when it needs more
        uint32_t w, h;
        vk_exec_noatt_dims(ex, &w, &h);
        if (ex->in_pass && (w > ex->pass_w || h > ex->pass_h)) vk_exec_pass_end(ex);
        if (!ex->in_pass) ex->rt_resolved = 0;
    }
    if (!ex->in_pass) {
        ex->dirty |= VK_EXEC_DIRTY_VIEWPORT | VK_EXEC_DIRTY_SCISSOR;
        vk_exec_pass_begin(ex);
    }
    if (vk_dlaa_fg_on) vk_dlaa_hud(ex);   // frame generation: the picture before the HUD's first draw (vk_dlaa.c)
    VkRect2D sc = vk_exec_scissor(ex);
    if (!sc.extent.width || !sc.extent.height) return 0;
    if (!ex->prog) return warn_once(W_PROGRAM, "a draw without a bound program is skipped"), 0;
    int has_vs, has_fs, vs_wait = 0, fs_wait = 0, memo = shader_memo_on();
    const GfxShader *vs, *fs;
    // Before shader_for, whose lookups may bump it. In a chunk per pass too, as in bind_sig.
    uint32_t gen = memo ? vk_texture_slots_gen() + (ex->chunked ? ex->pass_serial : 0) : 0;
    int bim = bind_inc_mode(), sm_hit = 0, sk_verify = 0;
    uint64_t bgt[4], bgb[4];   // TOTK_BIND_INC: G_tex and G_buf right before the descriptors are built
    uint32_t bsg = bim ? vk_texture_slots_gen() : 0;   // the shaders' slot generation, before shader_for
    // TOTK_BIND_INC: the shader memo holds the last prepared draw's shaders (BL.sm_ok), and since then no op changed the
    // program, its serial, the bound state, the slot generation, or a texture or image slot of either stage whose type
    // the program's translation reads (slot_mask_of; ~0u while unknown): shader_for would answer the same.
    int sh_keep = 0;
    if (bim && memo && D->SM.valid && D->B.bi_valid && D->BL.sm_ok && !ex->chunked && !ex->dirt.prog &&
        ex->prog == D->BL.prog && prog_serial(ex) == D->BL.serial && ex->pipe_gen == D->BL.pipe_gen &&
        bsg == D->BL.slots_gen) {
        uint32_t m0 = slot_mask_of(D, prog_serial(ex), NVN_STAGE_VS), m1 = slot_mask_of(D, prog_serial(ex), NVN_STAGE_FS);
        sh_keep = !((uint32_t)ex->dirt.tex[NVN_STAGE_VS][0] & m0) && !(ex->dirt.img[NVN_STAGE_VS] & m0) &&
                  !((uint32_t)ex->dirt.tex[NVN_STAGE_FS][0] & m1) && !(ex->dirt.img[NVN_STAGE_FS] & m1);
    }
    if (sh_keep && bim == 1) {
        vs = D->SM.vs, fs = D->SM.fs, has_vs = 1, has_fs = D->SM.has_fs;
        sm_hit = 1;
    } else if (memo && D->SM.valid && memo_match(ex, gen, &D->SM.k, &sk_verify)) {
        vs = D->SM.vs, fs = D->SM.fs, has_vs = 1, has_fs = D->SM.has_fs;
        sm_hit = 1;
        if (memo == 2) {
            int hv, hf, wv, wf;
            const GfxShader *v2 = shader_for(ex, NVN_STAGE_VS, &hv, &wv, 0), *f2 = shader_for(ex, NVN_STAGE_FS, &hf, &wf, 0);
            if (v2 != vs || f2 != fs || hf != has_fs || wv || wf)
                rt_fatal("vk_exec: shader memo of program %llu differs from the lookup", (unsigned long long)ex->prog->serial);
        } else if (sk_verify) {   // TOTK_SHADER_KEY=check: a hit the whole-state key would have missed
            int hv, hf, wv, wf;
            const GfxShader *v2 = shader_for(ex, NVN_STAGE_VS, &hv, &wv, 0), *f2 = shader_for(ex, NVN_STAGE_FS, &hf, &wf, 0);
            if (!wv && !wf) {
                SK.checked++;
                if (v2 != vs || f2 != fs || hf != has_fs) {
                    if (SK.differ++ < 16)
                        rt_log("shader key check: program %llu: kept vs %p fs %p (fs %d), the lookup gives %p %p (fs %d)",
                               (unsigned long long)prog_serial(ex), (const void *)vs, (const void *)fs, has_fs,
                               (const void *)v2, (const void *)f2, hf);
                    vs = v2, fs = f2, has_fs = hf, D->SM.valid = 0;
                }
            }
        }
    } else {
        D->SM.valid = 0;
        // TOTK_SHADER_KEY: the read masks the lookups below start from (a lookup that translates learns a new one)
        int skc = !ex->chunked && __atomic_load_n(&sk_cur, __ATOMIC_RELAXED);
        uint32_t km[2] = {skc ? slot_mask_of(D, prog_serial(ex), NVN_STAGE_VS) : 0, skc ? slot_mask_of(D, prog_serial(ex), NVN_STAGE_FS) : 0};
        uint32_t pom[2];   // TOTK_PROG_OBJ: the read masks before the lookups
        int po = po_shaders(ex, &vs, &fs, &has_vs, &has_fs, pom);
        if (po > 0) {
            // the program object's pair (po_shaders)
        } else if (vk_drawrest) {   // TOTK_DRAWREST
            ShaderKey kv, kf;   // both keys first: the two table sets load side by side (shader_key)
            int vmiss, fmiss;
            shader_key(ex, NVN_STAGE_VS, &kv);
            shader_key(ex, NVN_STAGE_FS, &kf);
            vs = shader_find(ex, NVN_STAGE_VS, &kv, &has_vs, &vs_wait, 0, &vmiss);
            if (vmiss) shader_key(ex, NVN_STAGE_FS, &kf);   // made again after what the vertex lookup changed, as in order
            fs = shader_find(ex, NVN_STAGE_FS, &kf, &has_fs, &fs_wait, 0, &fmiss);
            if (drawplan_check() && !vmiss && !fmiss) shader_pair_check(ex, vs, fs, has_vs, has_fs, vs_wait, fs_wait);
        } else {
            vs = shader_for(ex, NVN_STAGE_VS, &has_vs, &vs_wait, 0);
            fs = shader_for(ex, NVN_STAGE_FS, &has_fs, &fs_wait, 0);
        }
        if (po < 0) po_learn(ex, vs, fs, has_vs, has_fs, vs_wait || fs_wait, pom);
        if (memo && vs && !vs_wait && !fs_wait && (!has_fs || fs))
            memo_key(ex, gen, skc ? km : NULL, &D->SM.k), D->SM.vs = vs, D->SM.fs = fs, D->SM.has_fs = has_fs, D->SM.valid = 1;
    }
    if (__atomic_load_n(&sk_cur, __ATOMIC_RELAXED) == 3) {   // TOTK_SHADER_KEY=check
        uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        if (f != SK.frame && ++SK.frames % 600 == 0)
            rt_log("shader key check: %llu memo hits, %llu of them the whole-state key would have missed, %llu looked up, "
                   "%llu differed", (unsigned long long)SK.hits, (unsigned long long)SK.old_miss,
                   (unsigned long long)SK.checked, (unsigned long long)SK.differ);
        SK.frame = f;
    }
    if (sh_keep && bim == 2) {
        D->BC.checked++;
        if (vs != D->BL.vs || fs != D->BL.fs || vs_wait || fs_wait)
            bi_mismatch(ex, BIM_SHADER, "vs %p fs %p (kept %p %p), pending %d %d", (const void *)vs, (const void *)fs,
                        (const void *)D->BL.vs, (const void *)D->BL.fs, vs_wait, fs_wait);
    }
    if (!has_vs) return warn_once(W_NO_VS, "a draw with a program that has no vertex stage is skipped"), 0;
    // A draw into a target the previous frame did not render (or into none) waits for a pending shader or pipeline:
    // one-shot draws (volumes and LUTs generated once, later only sampled) would leave their target empty for the
    // session. A draw into per-frame targets is skipped until they are ready and comes back next frame.
    int oneshot = -1, skip = pipe_skip_mode();   // -1: not looked up
    if (vs_wait || fs_wait) {
        if (!(oneshot = !vk_exec_targets_recent(ex, skip >= 1))) return perf_count(PERF_CNT_SHADER_SKIP), 0;   // skipped until ready
        perf_count(PERF_CNT_ONESHOT_WAIT);
        if (vs_wait) vs = shader_for(ex, NVN_STAGE_VS, &has_vs, NULL, 1);
        if (fs_wait) fs = shader_for(ex, NVN_STAGE_FS, &has_fs, NULL, 1);
    }
    if (!vs || (has_fs && !fs)) return 0;
    if (draw_skipped(vs, fs)) return perf_count(PERF_CNT_SHADER_SKIP), 0;   // TOTK_SKIP_VS, TOTK_SKIP_FS
    // The game's FXAA off or replaced by a copy (fs; the shader memo keeps the game's), or its scaling replaced by DLSS.
    if (vk_dlaa_skip_draw(ex, &fs)) return 0;
    if (ex->pass_merged && merge_guard(ex, vs, fs)) {   // barrier_merge: the full barrier the merged Barrier skipped
        vk_exec_pass_end(ex);
        vk_exec_pass_begin(ex);
        ex->fr.barrier_undone++;
    }
    uint32_t fbl = feedback_prepare(ex, fs);
    uint8_t fb = (uint8_t)((fbl & 0xff ? 1 : 0) | (fbl & 0x100 ? 2 : 0)), dmw = (uint8_t)(nvn_depth_minus_w() != 0);
    // TOTK_BIND_INC: the pipeline memo's state is this draw's when pipe was not written since the memo's state was built
    // from it and the fields a draw sets are the same (y_flip is always 1): its pipeline is taken without building the
    // state and comparing it with the memo's and the recorded one (3 x 360 bytes). check builds and compares as before.
    int pg = pipe_memo_on() && !ex->chunked ? bim : 0;
    int pm_same = D->PM.valid && D->PM.s.vs == vs && D->PM.s.fs == fs && D->PM.s.feedback == fb &&
                  D->PM.s.prim == (uint8_t)prim && D->PM.s.depth_minus_w == dmw &&
                  D->PM.s.prim_restart == (uint8_t)(restart != 0);
    int pg_hit = pg && pm_same && D->PM.gen == ex->pipe_gen;
    VkPipeState s;   // built from pipe unless the generation hit
    const VkPipeState *sp = &s;
    uint64_t pgen = ex->pipe_gen, pkgen = ex->pipe_gen - ex->pipe_dyn;
    // TOTK_PIPE_KEYGEN (pk_keygen): the memo's pipeline when only dynamic fields were written since it was found
    int kg = !(pg_hit && pg == 1) && pipe_memo_on() && !ex->chunked ? pk_keygen() : 0;
    int kg_hit = kg && pm_same && D->PM.kgen == pkgen && D->PM.gen != pgen;
    int kg_take = kg_hit && kg == 1, kg_st = 0, kck_st = 0;
    VkPipeState kck;   // check: the state and pipeline the memo would have given; kck_st: kg_st as the on side sets it
    const VkPipeInfo *kck_info = NULL;
    if (kg == 3) {
        pk_census();
        PK.steps++;
        if (!D->PM.valid) PK.nomemo++;
        else if (!pm_same) PK.fields++;
        else if (D->PM.gen == pgen) PK.take++;
        else if (kg_hit) PK.dyn++;
        else PK.key++;
    }
    if (pg_hit && pg == 1) {
        sp = &D->PM.s;
    } else if (kg_take) {
        // The recorded state equals the memo's before the patch (st_pm): after it, they can differ in these fields only.
        kg_st = D->B.st_pm && D->B.st_valid;
        memcpy(&D->PM.s.poly, &ex->pipe.poly, sizeof ex->pipe.poly), memcpy(&D->PM.s.ds, &ex->pipe.ds, sizeof ex->pipe.ds);
        D->PM.gen = pgen, D->B.st_pm = 0;
        sp = &D->PM.s;
    } else {
        MX_CPY(&s, &ex->pipe, sizeof s);
        s.vs = vs, s.fs = fs;
        s.feedback = fb;
        s.prim = (uint8_t)prim;
        s.depth_minus_w = dmw;
        s.y_flip = 1;
        s.prim_restart = (uint8_t)(restart != 0);
        if (pg_hit) {   // check
            D->BC.checked++;
            if (memcmp(&s, &D->PM.s, sizeof s)) bi_mismatch(ex, BIM_PIPE, "pipeline memo: state differs from the memo its generation matched");
        }
        if (kg_hit) {   // TOTK_PIPE_KEYGEN=check
            kck_st = D->B.st_pm && D->B.st_valid;
            kck = D->PM.s;
            memcpy(&kck.poly, &ex->pipe.poly, sizeof kck.poly), memcpy(&kck.ds, &ex->pipe.ds, sizeof kck.ds);
            kck_info = D->PM.info;
        }
    }
    // barrier_merge: a read of a target this draw does not write, made after a merged Barrier, ends the pass; nothing of
    // the draw is recorded yet, and the new pass keeps the targets and their feedback layout, so fbl and the state hold.
    if (ex->pass_merged && fbl & ex->fb_dirty) {
        uint32_t r = merge_unwritten_reads(ex, sp, fbl);
        if (r) {
            vk_exec_pass_end(ex);
            vk_exec_pass_begin(ex);
            ex->fr.barrier_undone++;
            if (r & 0xff) ex->fr.undone_color++;
            else ex->fr.undone_depth++;
        }
    }
    const VkPipeInfo *info = NULL;
    int pending;
    // A draw of at most 6 vertices over half the render area or more (a full-screen triangle or quad, a tile) waits for
    // its pipeline: skipping it can leave a black tile. The waits share 50 ms per presented frame
    // (TOTK_PIPE_SKIP=fullscreen skips them instead). A one-shot draw waits without that budget. Everything else is
    // skipped while its pipeline is built.
    uint32_t wait_ms = 0;
    uint64_t t0 = 0;
    if (oneshot > 0) {
        wait_ms = ONESHOT_WAIT_MS;
    } else if (skip < 2 && count <= 6 && (uint64_t)sc.extent.width * sc.extent.height * 2 >= (uint64_t)ex->pass_w * ex->pass_h) {
        uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        if (f != D->wait_frame) D->wait_frame = f, D->wait_left_ns = 50000000;
        wait_ms = (uint32_t)(D->wait_left_ns / 1000000);
        if (wait_ms) t0 = kern_now_ns();
    }
    // The previous draw's pipeline while its state repeats (PM, TOTK_PIPE_MEMO=0 turns it off): the cache key is made
    // from the state alone, and a pipeline once found only changes from its fast link to its optimised build, read
    // from the info the cache entry keeps.
    VkPipeline p;
    const char *why = NULL;
    uint64_t w0 = 0;
    PipeCache *pc = NULL;
    int pg_take = (pg_hit && pg == 1) || kg_take;   // the memo's pipeline without building or comparing the state
    if (!pg_take && pipe_memo_on() && !(D->PM.valid && MX_EQ(&D->PM.s, &s, sizeof s)))
    {
        pc = RT_KNOB_ON(pipe_ways_mode()) ? &D->PC[pc_slot(D->groups, pc_hash(&s))]
                                          : &D->PC[nvn_hm_hash(&s, sizeof s) & (PC_N / 2 - 1)];
        if (!ex->chunked) PCW.looks++;
    }
    if (pg_take) {
        info = D->PM.info, pending = 0;
        p = vk_pipe_current(&info);
    } else if (pipe_memo_on() && (!pc || pc_match(pc, &s))) {
        info = pc ? pc->info : D->PM.info, pending = 0;
        p = vk_pipe_current(&info);
        if (pc) D->PM.valid = 1, MX_CPY(&D->PM.s, &s, sizeof s), D->PM.info = info, D->PM.pc = pc, D->B.st_pm = 0;
        D->PM.gen = pgen, D->PM.kgen = pkgen;   // s equals PM.s: built from pipe as it is now
    } else {
        if (pc && !ex->chunked) PCW.misses++;
        w0 = t0 ? t0 : wait_ms ? kern_now_ns() : 0;   // the clock is read only for draws that may wait
        p = vk_pipeline_graphics_async(&s, &info, &pending, wait_ms);
        if (t0) {
            uint64_t spent = kern_now_ns() - t0;
            D->wait_left_ns = spent < D->wait_left_ns ? D->wait_left_ns - spent : 0;
        }
        why = oneshot > 0 ? "one-shot, shader" : wait_ms ? "full-screen" : NULL;
        if (pending && oneshot < 0 && !vk_exec_targets_recent(ex, skip >= 1)) {
            perf_count(PERF_CNT_ONESHOT_WAIT);
            why = "one-shot";
            if (!w0) w0 = kern_now_ns();
            p = vk_pipeline_graphics_async(&s, &info, &pending, ONESHOT_WAIT_MS);
        }
        D->PM.valid = !pending && p && info, D->B.st_pm = 0;
        if (D->PM.valid) MX_CPY(&D->PM.s, &s, sizeof s), D->PM.info = info, D->PM.gen = pgen, D->PM.kgen = pkgen, D->PM.pc = pc;
        if (D->PM.valid && pc) MX_CPY(&pc->s, &s, sizeof s), pc->info = info, free(pc->vi), pc->vi = NULL;
    }
    if (kck_info) {   // TOTK_PIPE_KEYGEN=check: the full path's answer against the memo's
        PK.checked++;
        if (pending || !info) {
            PK.pending++;
        } else {
            int sd = memcmp(&kck, &s, sizeof s) != 0;
            int id = info != kck_info && (!kck_info || info != __atomic_load_n(&kck_info->packed, __ATOMIC_ACQUIRE));
            if ((sd || id) && PK.st_differ + PK.info_differ < 16)
                rt_log("pipe keygen check: program %llu: the memo across dynamic fields gives %s%s%s than the full path",
                       (unsigned long long)prog_serial(ex), sd ? "another state" : "", sd && id ? " and " : "",
                       id ? "another pipeline" : "");
            PK.st_differ += (uint64_t)sd, PK.info_differ += (uint64_t)id;
        }
    }
    uint64_t waited = w0 ? kern_now_ns() - w0 : 0;
    static int wait_logs;
    if (why && waited >= 2000000 && wait_logs < 200) {
        char tg[512];
        wait_logs++;
        vk_exec_targets_describe(ex, tg, sizeof tg);
        rt_log("vk_exec: frame %llu: a draw waited %.1f ms for its pipeline (%s%s): %u vertices, pass %ux%u, %s",
               (unsigned long long)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1, waited / 1e6, why,
               pending ? ", skipped after all" : "", count, ex->pass_w, ex->pass_h, tg);
    }
    if (pending) return 0;   // a background worker is building it: the draw is skipped until it is ready
    if (!p || !info) return warn_once(W_PIPELINE, "a graphics pipeline could not be created: draws with it are skipped"), 0;
    bind_pipeline(ex, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    // On a generation hit the state recorded last is the memo's when st_pm says so (both were the last draw's).
    // TOTK_PIPE_KEYGEN: st equalled the memo's state before its patch (kg_st), so only the patched fields can differ.
    int st_same = kg_st ? D->B.st_valid && !memcmp(&D->B.st.poly, &sp->poly, sizeof sp->poly) &&
                              !memcmp(&D->B.st.ds, &sp->ds, sizeof sp->ds)
                        : D->B.st_valid && (pg_take && D->B.st_pm ? 1 : MX_EQ(&D->B.st, sp, sizeof *sp));
    if (pg_hit && pg == 2 && D->B.st_valid && D->B.st_pm && !st_same)
        bi_mismatch(ex, BIM_DYN, "the recorded dynamic state differs from the pipeline memo's");
    if (kck_st) pk_st_check(ex, &kck, sp, st_same);   // TOTK_PIPE_KEYGEN=check: the on side's two-field shortcuts
    if (!st_same) {
        // TOTK_DYN_DELTA: only the dynamic states whose values changed since the last call in this command buffer. A
        // pipeline bind clears st_valid but not dyn_valid: every pipeline here declares the same dynamic states, which
        // the bind leaves as they were (the viewport, scissor and stencil values of record_fixed rely on that too).
        // dyn_valid is per context and cleared with D->B for every new command buffer (vk_exec_draw_new_cb).
        if (DD.mode < 0) DD.mode = rt_knob("DYN_DELTA", "1");
        uint32_t cmds = 1;
        if (RT_KNOB_ON(DD.mode)) {
            // TOTK_PIPE_VI: PM holds this draw's state after the lookup whenever it is valid, and PM.pc an entry whose
            // vertex shader, attribute and stream states equal it
            int vm = !ex->chunked ? pk_vi() : 0;
            VkVtxIn **vip = vm && D->PM.valid && D->PM.pc ? &D->PM.pc->vi : NULL;
            D->B.vmask = vk_pipeline_set_dynamic_delta(ex->cb, sp, D->B.dyn_valid, vip, vm == 3, &cmds);
            D->B.dyn_valid = 1;
        } else {
            D->B.vmask = vk_pipeline_set_dynamic(ex->cb, sp);
            D->B.dyn_valid = 0;   // the delta's record is stale from here on
        }
        if (vk_drawrest) {   // TOTK_DRAWREST: into DD at vk_exec_draw_flush, no atomic per draw
            D->dd_calls++, D->dd_cmds += cmds, D->dd_empty += !cmds;
        } else {
            __atomic_fetch_add(&DD.calls, 1, __ATOMIC_RELAXED), __atomic_fetch_add(&DD.cmds, cmds, __ATOMIC_RELAXED);
            if (!cmds) __atomic_fetch_add(&DD.empty, 1, __ATOMIC_RELAXED);
        }
        ex->recorded += cmds != 0;
        // The volume bias follows the state alone, so it is decided here, once per state change, and a draw with the
        // state recorded last keeps it. A new command buffer or a pipeline bind clears st_valid and comes here.
        int vb = vk_pipeline_volume_bias(sp);
        if (vb != ex->volume_bias) ex->dirty |= VK_EXEC_DIRTY_DEPTH_BIAS, ex->volume_bias = (int8_t)vb;
        if (kg_st) memcpy(&D->B.st.poly, &sp->poly, sizeof sp->poly), memcpy(&D->B.st.ds, &sp->ds, sizeof sp->ds);   // the rest equals sp
        else MX_CPY(&D->B.st, sp, sizeof *sp);
        D->B.st_valid = 1;
        if (ex->mark && ex->fr.draws == ex->mark_draws0) ex->mark->first[0] = vs, ex->mark->first[1] = fs;
    }
    D->B.st_pm = D->PM.valid;   // st is this draw's state, which PM holds while valid
    vk_dlaa_draw(ex);
    int mo = ex->chunked && vk_objmv_wanted();
    if (mo) plat_mutex_lock(&mo_lock);
    vk_mvsurvey_draw(ex);
    vk_mvprev_draw(ex);
    if (mo) plat_mutex_unlock(&mo_lock);
    record_fixed(ex);
    repeat_stats(ex, info);
    // TOTK_BIND_FAST (BF): this draw's side, where TOTK_BIND_DIRTY's sparse visits run
    int bf = bim == 1 && bid_sparse && !ex->chunked ? BF.cur : 0;
    uint64_t bep = bim ? bi_gens(ex, bf, bgt, bgb) : 0;
    D->bf_side = bf, D->bf_e0 = bep;
    // TOTK_SLOT_DESC (SLD): on takes entries under TOTK_BIND_INC=1 only; check also runs under its check
    int sl = bim && !ex->chunked ? SLD.cur : 0;
    D->sld_side = sl == 1 && bim != 1 ? 0 : sl;
    if (D->sld_side) sld_begin(ex, bgt, bgb);
    if (bim == 2) bi_census(ex, info, sp, bgt, bgb, bsg, sm_hit);   // on counts nothing: it is what gets timed
    if (!ex->chunked) BW.draws++;   // TOTK_TRACE=perf's bind fast census (drawcut_perf_lines)
    if (bim) bind_draw(ex, info, bf, bgt, bgb);
    else bind_resources(ex, info, NULL, bgb);
    if ((fbl & ex->fb_dirty) && FBC.on && !ex->chunked) {
        bind_vertex_buffers(ex);   // fb_model checks the buffer and range actually bound
        if (fb_order(ex, sp, info, fbl, idx)) fbl = 0;   // no pixel: nothing in it to order
        D->fb_wr = feedback_written(ex, sp, fbl);
    } else {
        if (fbl & ex->fb_dirty) feedback_barrier(ex, fbl & ex->fb_dirty);
        else if (ex->in_pass && anv_vs_barrier() && gfx_shader_resources(vs, GFX_RES_SSBO, &(const GfxShaderRes *){0}))
            { uint32_t keep = ex->fb_dirty; feedback_barrier(ex, 0x1ff); ex->fb_dirty = keep; }   // keep fb_dirty: feedback_prepare learns from it
        D->fb_wr = feedback_written(ex, sp, fbl);
        bind_vertex_buffers(ex);
    }
    D->fb_self = fbl & D->fb_wr;
    if (D->fb_self) {
        GfxShaderIo io[32];
        D->fb_pos = (gfx_shader_inputs(vs, io) & 1) && io[0].type == GFX_TYPE_FLOAT && io[0].comps >= 3;
    }
    if (vk_dump_armed) vk_dump_draw(ex, sp, p, info);
    if (vk_hdr_track) vk_hdr_draw(ex, info);
    vk_exec_oq_draw(ex);
    if (bim) bi_done(ex, info, sp, bgt, bgb, bsg, bep);
    // barrier_merge: noted last, in the pass the draw is recorded in (bind_resources may restart the pass, ub_written)
    if (ex->bmerge && !ex->pass_storage && draw_may_write_storage(D, vs, fs)) ex->pass_storage = 1;
    return 1;
}

// ---- per-object motion
// The camera pass (vk_dlaa.c mv_pass) gives everything the camera's motion, so a character that moves with the camera,
// or on its own, gets the wrong one and DLSS throws its history away there. Each solid scene draw whose position reads
// an object's own uniform blocks (bones c5, place c7, c6; mvobj_draw_ says which are left out and why) is therefore
// drawn a second time (listed during the replay, MQ, and recorded by mv_pass) with its vertex shader's last-frame
// variant (translator patch 0015: the position again from last frame's blocks, bound at slot bank + 15, and last
// frame's camera, written to a spare output) and the fragment shader of vk_mvobj_fs.h, which writes last frame's window
// position minus this frame's. The draw keeps everything else of the original: vertex and index buffers, the other
// uniform blocks, the jittered viewport and the scene depth, tested with the game's own test and its equal case
// (LEQUAL, GEQUAL) without writes, so only the visible surface writes its vector. Last frame's blocks:
// vk_mvprev_find and mo_prev_block; the camera: vk_dlaa_prev_camera. A draw whose variant or pipeline is still
// building, or whose last-frame blocks are not in the snapshot, keeps the camera's motion. TOTK_DLAA_OBJMV=0 turns it
// off (vk_mvprev.c).
#include "vk_mvobj_fs.h"
static const char MO_FS_RES[] = "{\"key\":\"mvobj\",\"stage\":\"ps\",\"notes\":[],\"cbufs\":[{\"binding\":1,\"slot\":3}],"
                                "\"sbufs\":[],\"textures\":[],\"images\":[]}";
// the variant that reads the solid scene's depth: a combined 2D texture at binding 2 (mo_desc puts the copy there)
static const char MO_FS_SOLID_RES[] = "{\"key\":\"mvobj\",\"stage\":\"ps\",\"notes\":[],\"cbufs\":[{\"binding\":1,\"slot\":3}],"
                                      "\"sbufs\":[],\"textures\":[{\"binding\":2,\"type\":4,\"handle\":8}],\"images\":[]}";
static struct {
    const GfxShader *fs[2][16];  // without and with the solid depth, per input Location
    int failed;
    uint64_t cand, still, draws, nodata, building, ran, dropped;
    uint64_t ns_check, ns_rec, n_rec, ns_emit, ns_still;
    uint64_t ns_part[3], n_part[3], misses, cyc[3], ncyc, big;   // checks: filter, data and stillness (memo misses), variant and pipeline   // time spent: checks and lookups of every candidate; recording the draws again   // cand: draws whose vertex shader reads c5 or c7
    uint64_t why[5];             // nodata by cause: camera, bones, place, bones copy, place copy
    uint64_t no_out, storage, no_fs;   // variant without the extra output, with storage resources; no fs
    uint64_t other_cam;          // listed draws left out: their camera block is not the scene camera
    uint64_t no_solid;           // lists dropped: the copy they were made to read was made again or not taken
    uint64_t lk[14][5];          // last-frame lookups per binding index: none, self, side, nearer, refused (another object)
    uint64_t pv_cmp, pv_diff;    // TOTK_MVPREV_CHECK: last-frame copies compared with this snapshot's neighbour, differing
    uint64_t e_draws, e_pipe, e_dyn, e_push, e_pushw, e_sets, e_vb, e_setw, e_setreuse;   // emitted commands (summary)
} MO;

// TOTK_MVOBJ_TIMES=1: periodic object-motion summary, logs, and clock/rdtsc reads. Returns v != 0 (matching
// vk_mvprev.c) so "ab" does not toggle timing mid-run and corrupt cumulative frame averages.
static int mo_times(void) {
    static int m = -1;
    int v = __atomic_load_n(&m, __ATOMIC_ACQUIRE);
    if (v < 0) {
        v = rt_knob("MVOBJ_TIMES", "0");
        __atomic_store_n(&m, v, __ATOMIC_RELEASE);
    }
    return v != 0;
}

// The motion draws of the frame, kept as a list while the scene replays and recorded into the replay's own command
// buffer by vk_mvobj_execute, through the recorder thread (vk_rec.h) like every other draw: recording them straight
// into a secondary command buffer made the driver's work for each one on the replay thread. What a draw shares with
// the one before it (pipeline, dynamic state, viewport, buffers, descriptors) is recorded once; a push descriptor set
// is pushed again only where a binding changed (pushes update the set in place while its layout stays bound).
typedef struct {
    VkPipeline pipe;
    const VkPipeInfo *info;
    uint32_t st, desc, vb;       // indices into MQ.st, MQ.desc (the draw's packed descriptors) and MQ.vb
    VkDescriptorSet set[2];      // allocated sets; VK_NULL_HANDLE for a pushed one
    VkViewport v;
    VkRect2D sc;
    float bias[3];
    VkBuffer ib;
    VkDeviceSize ib_off;
    VkIndexType it;
    uint32_t count, instances, base_instance;
    int32_t base_vertex;
    uint64_t cam;                // the draw's camera block (c4), this frame's
} MoDraw;
typedef struct { VkBuffer b[17]; VkDeviceSize o[17], sz[17], str[17]; } MoVb;
static struct {
    uint64_t frame, fence;       // the frame and submission the list belongs to
    VkFormat depth_fmt;
    MoDraw *d;
    VkPipeState *st;
    VkDescSlot *desc;
    MoVb *vb;
    int n, cap, nst, cst, nvb, cvb;
    uint32_t ndesc, cdesc;
    NVNbufferRange vin[17];      // the vertex ranges MQ.vb[nvb - 1] was resolved from, under vk_mem_gen vgen
    uint64_t vgen;
    float sup_in[SUP_IN];        // the support buffer last filled for the list and its inputs
    VkDescriptorBufferInfo sup;
    uint32_t solid_gen;          // the copy the list reads (vk_dlaa_solid_depth), 0: none
    VkDescriptorImageInfo solid;
    float par_in[4];             // the fragment shader's parameters last written and their inputs
    VkDescriptorBufferInfo par;
    VkDescriptorSetLayout aset_layout[2];   // the last allocated set per set number, with its descriptors
    VkDescriptorSet aset[2];
    uint32_t aset_n[2];
    VkDescSlot aset_d[2][MAX_DESC];
} MQ;

static void *mo_grow(void *p, int *cap, int need, size_t elem) {
    if (need <= *cap) return p;
    int c = *cap ? *cap : 256;
    while (c < need) c *= 2;
    if (!(p = realloc(p, elem * (size_t)c))) rt_fatal("vk_exec: out of memory");
    *cap = c;
    return p;
}

// The position bank masks of the draws considered (gfx_shader_mvprev_banks), with counts, for the summary.
static struct { uint32_t mask; uint64_t n; int ubo, ssbo, tex; } MM[32];   // ubo, ssbo, tex: the first vertex shader's
static void mo_mask_note(uint32_t banks, const GfxShader *vs) {
    for (int i = 0; i < 32; i++)
        if (MM[i].mask == banks || !MM[i].n) {
            if (!MM[i].n) {
                const GfxShaderRes *r;
                MM[i].ubo = gfx_shader_resources(vs, GFX_RES_UBO, &r), MM[i].ssbo = gfx_shader_resources(vs, GFX_RES_SSBO, &r);
                MM[i].tex = gfx_shader_resources(vs, GFX_RES_TEX, &r);
            }
            MM[i].mask = banks, MM[i].n++;
            return;
        }
}

static void mo_drop(void) {
    if (MQ.n) MO.dropped++;
    MQ.n = MQ.nst = MQ.nvb = 0, MQ.ndesc = 0, MQ.frame = 0;
}

static uint64_t mo_gen = 1;   // the list's snapshot (mo_prev_cached), bumped by mo_begin
static struct { uint32_t mask, chg, n; } MF[16];   // this list's draws per position banks and changed banks
static char fm_last[400];                          // the last executed list's, formatted (vk_mvobj_frame_masks)

// Starts this frame's list (the old one, never executed, is dropped).
static void mo_begin(VkExec *ex, uint64_t frame) {
    mo_drop();
    mo_gen++;
    memset(MF, 0, sizeof MF);
    MQ.frame = frame, MQ.fence = ex->fence, MQ.depth_fmt = ex->depth.format;
    memset(MQ.vin, 0, sizeof MQ.vin);
    MQ.vgen = 0, MQ.sup.buffer = MQ.par.buffer = VK_NULL_HANDLE;
    MQ.solid_gen = vk_dlaa_solid_depth(&MQ.solid);
    memset(MQ.aset, 0, sizeof MQ.aset);
}

static const GfxShader *mo_fs(int loc, int solid) {
    if (loc < 0 || loc >= 16) return NULL;
    const GfxShader **fs = &MO.fs[solid][loc];
    if (!*fs) {
        uint32_t w[sizeof mvobj_fs_solid_spv / 4];   // the larger of the two
        size_t bytes = solid ? sizeof mvobj_fs_solid_spv : sizeof mvobj_fs_spv;
        memcpy(w, solid ? mvobj_fs_solid_spv : mvobj_fs_spv, bytes);
        w[solid ? MVOBJ_FS_SOLID_LOCATION_WORD : MVOBJ_FS_LOCATION_WORD] = (uint32_t)loc;
        *fs = gfx_shader_own(w, bytes / 4, solid ? MO_FS_SOLID_RES : MO_FS_RES);
        if (!*fs) {
            __atomic_store_n(&MO.failed, 1, __ATOMIC_RELAXED);
            rt_log("vk_exec: the per-object motion fragment shader is malformed: off");
        }
    }
    return *fs;
}

// The write of binding b from its packed descriptors.
static VkWriteDescriptorSet mo_write(const VkPipeBinding *b, const VkDescSlot *d) {
    VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = b->binding,
                              .descriptorCount = b->count ? b->count : 1, .descriptorType = b->type};
    if (b->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER || b->type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE ||
        b->type == VK_DESCRIPTOR_TYPE_SAMPLER)
        w.pImageInfo = &d->image;
    else
        w.pBufferInfo = &d->buffer;   // VkDescSlot is 24 bytes, as VkDescriptorBufferInfo: arrays line up
    return w;
}

// The descriptors of a motion draw, packed into MQ.desc at q->desc without the binding caches of the command buffer
// being replayed (B, DS, RS), which then stay true for its next draw: uniform buffers (through ubo_info, so with
// mo_ovr), the support buffer and sampled textures. An allocated set is written here (or the last one reused when it
// would hold the same); a pushed set is pushed by mo_emit. 0 for a pipeline with storage buffers, images or texel
// buffers (not drawn again).
static int mo_desc(VkExec *ex, const VkPipeInfo *info, MoDraw *q) {
    if (info->n_bindings > MAX_BINDINGS) return 0;
    uint32_t total = 0;
    for (uint32_t i = 0; i < info->n_bindings; i++) total += info->bindings[i].count ? info->bindings[i].count : 1;
    if (total > MAX_DESC) return 0;
    int cdesc = (int)MQ.cdesc;
    MQ.desc = mo_grow(MQ.desc, &cdesc, (int)(MQ.ndesc + total), sizeof *MQ.desc);
    MQ.cdesc = (uint32_t)cdesc;
    VkDescSlot *d = MQ.desc + MQ.ndesc;
    memset(d, 0, total * sizeof *d);   // unused bytes zero: equal descriptors compare equal
    for (uint32_t i = 0, nd = 0; i < info->n_bindings; i++) {
        const VkPipeBinding *b = &info->bindings[i];
        const GfxShaderRes *r = b->res;
        uint32_t cnt = b->count ? b->count : 1;
        VkDescSlot *o = &d[nd];
        int st = nvn_stage_of(b->stage);
        if (b->kind == VK_PIPE_SUPPORT) {
            float in[SUP_IN];
            support_in(ex, in);
            if (!MQ.sup.buffer || memcmp(in, MQ.sup_in, sizeof in)) {
                VkBuffer sb;
                VkDeviceSize so;
                support_fill(scratch(ex, SUPPORT_BYTES, &sb, &so), in);
                MQ.sup = (VkDescriptorBufferInfo){sb, so, SUPPORT_BYTES};
                memcpy(MQ.sup_in, in, sizeof in);
            }
            o->buffer = MQ.sup;
        } else if (b->kind == GFX_RES_UBO) {
            for (uint32_t k = 0; k < cnt; k++) o[k].buffer = ubo_info(ex, st, r->slot + (int)k);
        } else if (b->kind == GFX_RES_SSBO && !(r->flags & 1)) {   // read only: instance data of foliage and such
            for (uint32_t k = 0; k < cnt; k++) o[k].buffer = ssbo_info(ex, st, r, 0);
        } else if (b->kind == GFX_RES_TEX && st == NVN_STAGE_FS) {   // the motion shader's only texture
            o->image = MQ.solid;
        } else if (b->kind == GFX_RES_TEX && b->type != VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER) {
            int locked = 0;   // tex_info takes the texture lock for the lookups that need it
            for (uint32_t k = 0; k < cnt; k++) {
                int slot = r->slot + (int)k;
                tex_info(ex, r, slot >= 0 && slot < 128 ? ex->tex[st][slot] : 0, 0, r->separate, &o[k].image, &locked);
            }
            if (locked) vk_texture_unlock();
        } else {
            return 0;
        }
        nd += cnt;
    }
    uint32_t n_sets = info->n_sets ? info->n_sets : 1;
    q->set[0] = q->set[1] = VK_NULL_HANDLE;
    for (uint32_t s = 0, i0 = 0, k0 = 0; s < n_sets && s < 2; s++) {
        uint32_t i1 = i0, k1 = k0;
        while (i1 < info->n_bindings && (n_sets == 1 || info->bindings[i1].set == s))
            k1 += info->bindings[i1].count ? info->bindings[i1].count : 1, i1++;
        if (i1 > i0 && !(s ? info->push1 : info->push)) {
            VkDescriptorSetLayout sl = s ? info->set_layout1 : info->set_layout;
            if (MQ.aset[s] && MQ.aset_layout[s] == sl && MQ.aset_n[s] == k1 - k0 &&
                !memcmp(MQ.aset_d[s], d + k0, (k1 - k0) * sizeof *d)) {
                q->set[s] = MQ.aset[s];
                MO.e_setreuse++;
            } else {
                static VkWriteDescriptorSet w[MAX_BINDINGS];
                VkDescriptorSet set = alloc_set(ex, sl);
                for (uint32_t i = i0, k = k0; i < i1; k += info->bindings[i].count ? info->bindings[i].count : 1, i++)
                    w[i - i0] = mo_write(&info->bindings[i], d + k), w[i - i0].dstSet = set;
                vkUpdateDescriptorSets(vk_ctx()->device, i1 - i0, w, 0, NULL);
                q->set[s] = MQ.aset[s] = set, MQ.aset_layout[s] = sl, MQ.aset_n[s] = k1 - k0;
                memcpy(MQ.aset_d[s], d + k0, (k1 - k0) * sizeof *d);
                MO.e_setw++;
            }
        }
        i0 = i1, k0 = k1;
    }
    q->desc = MQ.ndesc;
    MQ.ndesc += total;
    return 1;
}

// The draw's vertex buffers as bind_vertex_buffers resolves them, into MQ.vb; the previous entry again while the
// ranges and vk_mem_gen are the same (most motion draws in a row are one model's parts).
static uint32_t mo_vertex_buffers(VkExec *ex) {
    uint64_t gen = vk_mem_gen();
    if (MQ.nvb && MQ.vgen == gen && !memcmp(MQ.vin, ex->vbuf, sizeof MQ.vin)) {
        const MoVb *l = &MQ.vb[MQ.nvb - 1];
        int same = 1;
        if (!vk_pipeline_vertex_input_dynamic())
            for (int b = 0; b < 16 && same; b++) same = l->str[b] == ex->pipe.vstream[b].stride;
        if (same) return (uint32_t)MQ.nvb - 1;
    }
    MQ.vb = mo_grow(MQ.vb, &MQ.cvb, MQ.nvb + 1, sizeof *MQ.vb);
    MoVb *v = &MQ.vb[MQ.nvb];
    for (int b = 0; b < 17; b++) {
        v->b[b] = Z.zbuf, v->o[b] = 0, v->sz[b] = ZERO_BYTES, v->str[b] = b < 16 ? ex->pipe.vstream[b].stride : 0;
        if (b == VK_PIPE_ZERO_BINDING) continue;
        const NVNbufferRange *r = &ex->vbuf[b];
        VkMemSpan sp;
        if (!r->address || !vk_mem_resolve(r->address, 1, &sp)) continue;
        v->sz[b] = r->size && r->size < sp.avail ? r->size : sp.avail;
        VK_MEM_USE(sp, v->sz[b]);
        v->b[b] = sp.buffer, v->o[b] = sp.offset;
        VK_AHEAD_READ(sp, r->address, v->sz[b], VK_MUSE_VB);
    }
    memcpy(MQ.vin, ex->vbuf, sizeof MQ.vin);
    MQ.vgen = gen;
    return (uint32_t)MQ.nvb++;
}

// Records the list into cb (the replay's command buffer, inside the motion pass's rendering), skipping what the draw
// before already set.
static void mo_emit(VkCommandBuffer cb) {
    int dyn_vi = vk_pipeline_vertex_input_dynamic();
    VkPipeline pipe = VK_NULL_HANDLE;
    uint32_t st = UINT32_MAX, vb = UINT32_MAX;
    VkPipelineLayout lay[2] = {0};
    const VkPipeInfo *pinfo[2] = {0};
    int pdesc[2] = {-1, -1};      // the pushed set's descriptors (MQ.desc index) under lay/pinfo, -1 none
    VkDescriptorSet bound[2] = {0};
    const MoDraw *p = NULL;
    for (int n = 0; n < MQ.n; p = &MQ.d[n++]) {
        const MoDraw *q = &MQ.d[n];
        const VkPipeInfo *info = q->info;
        if (q->pipe != pipe) vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, q->pipe), pipe = q->pipe, MO.e_pipe++;
        if (q->st != st) vk_pipeline_set_dynamic(cb, &MQ.st[q->st]), st = q->st, MO.e_dyn++;
        if (!p || memcmp(&q->v, &p->v, sizeof q->v)) vkCmdSetViewportWithCount(cb, 1, &q->v);
        if (!p || memcmp(&q->sc, &p->sc, sizeof q->sc)) vkCmdSetScissorWithCount(cb, 1, &q->sc);
        if (!p || memcmp(q->bias, p->bias, sizeof q->bias)) vkCmdSetDepthBias(cb, q->bias[0], q->bias[1], q->bias[2]);
        uint32_t n_sets = info->n_sets ? info->n_sets : 1;
        const VkDescSlot *d = MQ.desc + q->desc;
        // Another layout at set 0 disturbs set 1 too, so neither set's binding carries over. A list can mix layouts with
        // one set (gpl_push: vk_pipeline.c build_optimized) and two; without this a two-set draw after a one-set draw would
        // keep a set 1 bound under the earlier two-set layout, which the one-set push disturbed.
        if (lay[0] != info->layout) bound[0] = bound[1] = VK_NULL_HANDLE, lay[1] = VK_NULL_HANDLE, pdesc[1] = -1;
        // Under the validation layer, a new layout binds set 1 before set 0 is pushed, as the replay's draws do
        // (bind_descriptors, the comment at set1_first): the layer (SDK 1.4.363) keeps the push set it made for an
        // earlier INDEPENDENT_SETS layout and drops writes to bindings that layout lacks, then reports the motion draw's
        // last-frame banks as missing (VUID-vkCmdDrawIndexed-None-08114, "vp_c20") and faults inside the layer. The bind
        // at set 1 disturbs set 0, so the push below gets a new push set.
        if (n_sets == 2 && lay[0] != info->layout && info->push && !info->push1 && q->set[1] && vk_ctx()->validation) {
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, info->layout, 1, 1, &q->set[1], 0, NULL);
            bound[1] = q->set[1], lay[1] = info->layout, pinfo[1] = info, pdesc[1] = -1, MO.e_sets++;
        }
        for (uint32_t s = 0, i0 = 0, k0 = 0; s < n_sets && s < 2; s++) {
            uint32_t i1 = i0, k1 = k0;
            while (i1 < info->n_bindings && (n_sets == 1 || info->bindings[i1].set == s))
                k1 += info->bindings[i1].count ? info->bindings[i1].count : 1, i1++;
            if (i1 > i0) {
                if (s ? info->push1 : info->push) {
                    // the bindings that differ from the last push of this layout and pipeline (all after another)
                    int same = lay[s] == info->layout && pinfo[s] == info && pdesc[s] >= 0;
                    const VkDescSlot *pd = same ? MQ.desc + pdesc[s] : NULL;
                    VkWriteDescriptorSet w[MAX_BINDINGS];
                    uint32_t nw = 0;
                    for (uint32_t i = i0, k = k0; i < i1; i++) {
                        uint32_t cnt = info->bindings[i].count ? info->bindings[i].count : 1;
                        if (!same || memcmp(d + k, pd + k, cnt * sizeof *d)) w[nw++] = mo_write(&info->bindings[i], d + k);
                        k += cnt;
                    }
                    if (nw) rec_push(vk_pipeline_push_fn(), cb, VK_PIPELINE_BIND_POINT_GRAPHICS, info->layout, s, nw, w);
                    MO.e_push += nw != 0, MO.e_pushw += nw;
                    lay[s] = info->layout, pinfo[s] = info, pdesc[s] = (int)q->desc, bound[s] = VK_NULL_HANDLE;
                } else if (q->set[s] != bound[s] || lay[s] != info->layout) {
                    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, info->layout, s, 1, &q->set[s], 0, NULL);
                    bound[s] = q->set[s], lay[s] = info->layout, pinfo[s] = info, pdesc[s] = -1, MO.e_sets++;
                }
            }
            i0 = i1, k0 = k1;
        }
        if (q->vb != vb) {
            const MoVb *v = &MQ.vb[q->vb];
            vkCmdBindVertexBuffers2(cb, 0, 17, v->b, v->o, v->sz, dyn_vi ? NULL : v->str);
            vb = q->vb, MO.e_vb++;
        }
        if (!p || q->ib != p->ib || q->ib_off != p->ib_off || q->it != p->it) vkCmdBindIndexBuffer(cb, q->ib, q->ib_off, q->it);
        vkCmdDrawIndexed(cb, q->count, q->instances, 0, q->base_vertex, q->base_instance);
        MO.e_draws++;
    }
}

static void mvobj_draw_(VkExec *ex, const p_draw_idx *d, VkBuffer ib, VkDeviceSize ib_off, uint64_t t0);
static void mvobj_draw(VkExec *ex, const p_draw_idx *d, VkBuffer ib, VkDeviceSize ib_off) {
    VkExecDraw *D = ex->draw;
    if (__atomic_load_n(&MO.failed, __ATOMIC_RELAXED) || !vk_mvprev_on() || !D->B.st_valid) return;
    int timed = mo_times();
    if (ex->chunked) plat_mutex_lock(&mo_lock);
    uint64_t t0 = timed ? kern_now_ns() : 0;
    mvobj_draw_(ex, d, ib, ib_off, t0);
    if (timed) MO.ns_check += kern_now_ns() - t0;
    if (ex->chunked) plat_mutex_unlock(&mo_lock);
}

// TOTK_MVOBJ_BANKS=1 (test): for scene draws, the words of each other uniform bank (c3, c6, c8-c16) that changed
// since the same shader's draw last frame, logged at frame 3000: where the time that moves wind and water lives
static void mvobj_banks(VkExec *ex) {
    VkExecDraw *D = ex->draw;
    static int on = -1;
    if (on < 0) on = rt_knob("MVOBJ_BANKS", "0");
    if (!on || !D->B.st_valid) return;
    uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (frame < 2999 || frame > 3000) return;
    static struct { const GfxShader *vs; int bank; uint64_t frame; float w[64]; int n; } tab[4096];
    static int logged;
    const GfxShaderRes *ur;
    int nu = gfx_shader_resources(D->B.st.vs, GFX_RES_UBO, &ur);
    for (int i = 0; i < nu; i++) {
        int bank = ur[i].slot;
        if (bank < 3 || bank == 4 || bank == 5 || bank == 7 || bank > 16) continue;
        const p_bind_buf *u = &ex->ubo[NVN_STAGE_VS][bank - 3];
        uint32_t n = u->size < 256 ? (uint32_t)u->size / 4 : 64;
        const float *now = n ? (const float *)vk_usnap_bytes(u->addr, n * 4) : NULL;
        if (!now) continue;
        uint32_t k = (uint32_t)(((uintptr_t)D->B.st.vs ^ (uint64_t)bank * 0x9E3779B97F4A7C15ull) * 0xff51afd7ed558ccdull >> 52);
        if (frame == 2999) {
            tab[k].vs = D->B.st.vs, tab[k].bank = bank, tab[k].frame = frame, tab[k].n = (int)n;
            memcpy(tab[k].w, now, n * 4);
        } else if (tab[k].vs == D->B.st.vs && tab[k].bank == bank && tab[k].frame == 2999 && logged < 80) {
            char line[700];
            int o = 0, nd = 0;
            for (int j = 0; j < tab[k].n && j < (int)n && o < 600; j++)
                if (memcmp(&tab[k].w[j], &now[j], 4)) nd++, o += snprintf(line + o, sizeof line - o, " [%d] %g>%g", j, tab[k].w[j], now[j]);
            if (nd) logged++, rt_log("mvbanks: vs %p c%d size %#llx: %d words%s", (const void *)D->B.st.vs, bank,
                                     (unsigned long long)u->size, nd, line);
            tab[k].frame = 0;
        }
    }
}

// 1: old is cur a little changed or the same (every float within 10 %, at least 1.0 and at most 4.0); *changed: not
// the same. The cap: TotK's world positions are in the thousands, and 10 % of them let another object's block a few
// units away pass as this one moved; nothing moves 4 units in a frame.
static int mo_similar(const uint8_t *cur, const uint8_t *old, uint64_t n, int *changed) {
    *changed = 0;
    if (!memcmp(cur, old, n)) return 1;
    // word by word as integers; float arithmetic only on two normal floats (the blocks hold integers too, and
    // denormal arithmetic took this loop 1.9 million cycles a block)
    const uint32_t *x = (const uint32_t *)cur, *y = (const uint32_t *)old;
    for (uint64_t w = 0; w < n / 4; w++) {
        if (x[w] == y[w]) continue;
        uint32_t ex = x[w] >> 23 & 0xff, ey = y[w] >> 23 & 0xff;
        if (!ex || ex == 0xff || !ey || ey == 0xff) continue;   // not both normal floats: an integer or a tiny value
        float fx, fy;
        memcpy(&fx, &x[w], 4), memcpy(&fy, &y[w], 4);
        float dd = fabsf(fx - fy), tol = 0.1f * fabsf(fy);
        if (dd > (tol < 1.0f ? 1.0f : tol > 4.0f ? 4.0f : tol)) return 0;
    }
    *changed = 1;
    return 1;
}

// The banks mo_prev_block leaves at this frame's block (TOTK_MVPREV_SKIP, bit n: cn; default c9 and c11, see there).
static uint32_t mo_skip(void) {
    static long skip = -2;
    if (skip == -2) {
        const char *e = cfg_get("TOTK_MVPREV_SKIP");
        skip = e && *e ? strtol(e, NULL, 16) : 1L << 9 | 1L << 11;
    }
    return (uint32_t)skip;
}

// Last frame's copy of a block, accepted when it is this frame's block a little changed (mo_similar,
// which see): a block of another object the address rule found would make motion up. 1 and *out: found (the block itself
// when it is unchanged, *changed 0); 0: none, the draw keeps this frame's block there.
static int mo_prev_block(int index, const p_bind_buf *u, VkDescriptorBufferInfo *out, int *changed) {
    uint64_t max = LIM.ubo_max, n = u->size < max ? u->size : max, pa;
    int how;
    *changed = 0;
    // c9 and c11 keep this frame's block. With the copies the address rule finds for c11 and last frame's c9, the
    // c4 c7 c9 c11 draws (walls, cliffs, arches) got several pixels of motion under a still camera (TOTK_MV_CHECK,
    // those draws alone: 34 % of the picture moving; with c11 kept, 0.8 %). With c11 kept, their c9 still changes every
    // frame while nothing moves (the check's per-draw line: about 120 such draws a frame changed in c9 alone), the
    // object scale the picture shows is 0.6-0.8 of theirs, and with Link stopped against a cliff 40-77 % of the picture
    // got 1-3 px of motion that flipped direction, three times the warp error of the camera's vectors. With c9 kept too,
    // the turning run is as good (object warp error 0.46 of the camera's). Why their copies are wrong is not known.
    // TOTK_MVPREV_SKIP=<hex bank mask> (test) replaces the default a00 (bit n: cn).
    if (mo_skip() >> (index + 3) & 1) return 0;
    int timed = mo_times();
    uint64_t c0 = timed ? __builtin_ia32_rdtsc() : 0;
    int found = vk_mvprev_find(index, u->addr, u->size, &pa, &how);
    uint64_t c1 = timed ? __builtin_ia32_rdtsc() : 0;
    if (timed) MO.cyc[0] += c1 - c0, MO.ncyc++, MO.big += n;
    if (index >= 0 && index < 14) MO.lk[index][found ? how : MVPREV_NONE]++;
    if (!found) return 0;
    // bound at the same address last frame: not written again, this frame's copy
    if (how == MVPREV_SELF) return vk_usnap_find(pa, n, UINT32_MAX, LIM.ubo_align, out, NULL);
    const uint8_t *old, *cur;   // last frame's from last frame's snapshot (vk_usnap_prev), this frame's
    if (!vk_usnap_prev(pa, n, LIM.ubo_align, out, &old)) return 0;
    if (vk_mvprev_checking()) {   // the neighbour copy the snapshot took before last frame's was kept: the same bytes?
        const uint8_t *nb = vk_usnap_bytes(pa, n);
        if (nb) MO.pv_cmp++, MO.pv_diff += memcmp(nb, old, n) != 0;
    }
    cur = vk_usnap_bytes(u->addr, n);
    uint64_t c2 = timed ? __builtin_ia32_rdtsc() : 0;
    if (timed) MO.cyc[1] += c2 - c1;
    if (!cur) return 0;
    static long trust = -2;   // TOTK_MVPREV_TRUST=<hex bank mask> (test): the copy found is taken without the check
    if (trust == -2) {
        const char *e = cfg_get("TOTK_MVPREV_TRUST");
        trust = e && *e ? strtol(e, NULL, 16) : 0;
    }
    if (trust >> (index + 3) & 1) {
        *changed = memcmp(cur, old, n) != 0;
        return 1;
    }
    int r = mo_similar(cur, old, n, changed);
    if (timed) MO.cyc[2] += __builtin_ia32_rdtsc() - c2;
    if (!r && index >= 0 && index < 14) MO.lk[index][4]++;
    return r;
}

// mo_prev_block once per block and list: many draws share their blocks (the scene's c14, a model's c7 and c9 across
// its parts), and the lookup with its comparison was most of the checks' time.
static int mo_prev_cached(int index, const p_bind_buf *u, VkDescriptorBufferInfo *out, int *changed) {
    static struct { uint64_t gen, addr, size; int index, r, changed; VkDescriptorBufferInfo out; } bc[4096];
    static int addr_slot = -1;
    if (addr_slot < 0) addr_slot = vk_mv_addr_slot();
    uint32_t i = addr_slot ? vk_mv_slot(u->addr) & 4095
                           : (uint32_t)((u->addr ^ (uint64_t)index << 56 ^ u->size << 40) * 0x9E3779B97F4A7C15ull >> 52);
    if (bc[i].gen == mo_gen && bc[i].addr == u->addr && bc[i].size == u->size && bc[i].index == index) {
        *out = bc[i].out, *changed = bc[i].changed;
        return bc[i].r;
    }
    int r = mo_prev_block(index, u, out, changed);
    bc[i].gen = mo_gen, bc[i].addr = u->addr, bc[i].size = u->size, bc[i].index = index;
    bc[i].r = r, bc[i].changed = *changed, bc[i].out = *out;
    return r;
}

// ---- last frame's blocks by identity (vk_mvid.h)
// TOTK_MVPREV_ID (default 0, read once; "ab" alternates): 1 takes last frame's bones, c6 and place blocks from the draw
// that showed the same object last frame, whatever their values: a horse's legs and a rider's head turn 60-120 degrees
// between two drawn frames, which mo_similar refuses, and those parts kept the camera's motion (frame generation drew
// them twice, #1689). A pair seen MVID_SURE times is taken as it is, up to MO_ID_JUMP units a frame (nothing in the
// game moves faster: 480 m/s at 30 fps; what jumped further was another object's copy or a teleport); a newer one
// must also pass mo_similar. Without an answer the draw takes the lookup by address and values, as with 0.
// TOTK_MVPREV_ID_LOG=1 (test): counts what identity, mo_similar and the address rule say of each other, with 0 too.
#include "vk_mvid.h"
#define MO_ID_JUMP 16.0f
static Mvid mo_ids;   // under mo_lock, as MO
static const int8_t mo_id_bank[MVID_BANKS] = {5, 6, 7};
static struct {
    uint64_t draws, res[MVID_RESULTS], unsure, unsure_ok, jump, gone;
    // per bank and how the address rule found its copy (side, nearer): [identity: none, agrees, differs][mo_similar]
    uint64_t x[MVID_BANKS][2][3][2];
    uint64_t dist[MVID_BANKS][3][8];   // translation change of the address rule's copy, by the same identity verdict
    uint64_t idist[MVID_BANKS][8];     // and of identity's own sure pairs
    int samples;
} MI;

static int mo_id_log(void) {
    static int on = -1;
    if (on < 0) on = rt_knob("MVPREV_ID_LOG", "0") != 0;
    return on;
}

// How far the translation of a block's first 3x4 matrix moved; a value that is no number counts as infinitely far.
static float mo_moved(const uint8_t *cur, const uint8_t *old) {
    float x[12], y[12];
    memcpy(x, cur, sizeof x), memcpy(y, old, sizeof y);
    float a = x[3] - y[3], b = x[7] - y[7], c = x[11] - y[11], d = sqrtf(a * a + b * b + c * c);
    return d < INFINITY ? d : INFINITY;
}
static int mo_dist_bin(float d) {
    static const float lim[7] = {0.01f, 1, 4, 16, 30, 300, 1000};
    int i = 0;
    while (i < 7 && !(d < lim[i])) i++;
    return i;
}

static void mo_id_measure(VkExec *ex, uint32_t banks, int r, uint32_t turns, const uint64_t prev[MVID_BANKS]) {
    MI.draws++, MI.res[r]++;
    int sure = r == MVID_SELF || (r == MVID_PAIR && turns >= MVID_SURE);
    for (int i = 0; i < MVID_BANKS; i++) {
        const p_bind_buf *u = &ex->ubo[NVN_STAGE_VS][mo_id_bank[i] - 3];
        uint64_t n = u->size < LIM.ubo_max ? u->size : LIM.ubo_max, pa;
        int how, ch;
        if (!(banks >> mo_id_bank[i] & 1) || !u->addr || n < 48) continue;
        const uint8_t *cur = vk_usnap_bytes(u->addr, n), *old;
        VkDescriptorBufferInfo bi;
        if (!cur) continue;
        float d = -1;
        if (sure && prev[i] != u->addr && vk_usnap_prev(prev[i], n, LIM.ubo_align, &bi, &old))
            d = mo_moved(cur, old), MI.idist[i][mo_dist_bin(d)]++;
        if (d >= 16 && MI.samples < 60) {   // what is a sure pair that jumps: a place, or something else?
            float x[12], y[12];
            memcpy(x, cur, sizeof x), memcpy(y, old, sizeof y);
            MI.samples++;
            rt_log("mvid: c%d %#llx <- %#llx size %#llx banks %#x turns %u moved %g: now [%g %g %g %g | %g %g %g %g | %g %g %g %g] "
                   "last [%g %g %g %g | %g %g %g %g | %g %g %g %g]", mo_id_bank[i], (unsigned long long)u->addr,
                   (unsigned long long)prev[i], (unsigned long long)u->size, banks, turns, d, x[0], x[1], x[2], x[3], x[4], x[5],
                   x[6], x[7], x[8], x[9], x[10], x[11], y[0], y[1], y[2], y[3], y[4], y[5], y[6], y[7], y[8], y[9], y[10], y[11]);
        }
        if (!vk_mvprev_find(mo_id_bank[i] - 3, u->addr, u->size, &pa, &how) || how == MVPREV_SELF) continue;
        if (!vk_usnap_prev(pa, n, LIM.ubo_align, &bi, &old)) continue;
        int v = !sure ? 0 : prev[i] == pa ? 1 : 2;
        MI.x[i][how == MVPREV_NEARER][v][mo_similar(cur, old, n, &ch)]++;
        MI.dist[i][v][mo_dist_bin(mo_moved(cur, old))]++;
    }
}

static void mo_id_summary(void) {
    if (!mo_id_log() || !MI.draws) return;
    rt_log("mvid: %llu draws looked up: no candidate %llu, new draw %llu, unmoved %llu, only one %llu, known pair %llu, "
           "ambiguous %llu; too new to be sure %llu (values agree %llu), jumped %llu, not in the snapshot %llu; notes lost %llu",
           (unsigned long long)MI.draws, (unsigned long long)MI.res[MVID_NONE], (unsigned long long)MI.res[MVID_NEW_DRAW],
           (unsigned long long)MI.res[MVID_SELF], (unsigned long long)MI.res[MVID_ONLY], (unsigned long long)MI.res[MVID_PAIR],
           (unsigned long long)MI.res[MVID_AMBIG], (unsigned long long)MI.unsure, (unsigned long long)MI.unsure_ok,
           (unsigned long long)MI.jump, (unsigned long long)MI.gone, (unsigned long long)mo_ids.lost);
    static const char *const verdict[3] = {"unknown", "same object", "another object"};
    for (int i = 0; i < MVID_BANKS; i++) {
        for (int h = 0; h < 2; h++) {
            const uint64_t (*x)[2] = MI.x[i][h];
            if (!(x[0][0] | x[0][1] | x[1][0] | x[1][1] | x[2][0] | x[2][1])) continue;
            rt_log("mvid: c%d %s: values refused/taken: same object %llu/%llu, another object %llu/%llu, unknown %llu/%llu",
                   mo_id_bank[i], h ? "nearer of two" : "one neighbour", (unsigned long long)x[1][0], (unsigned long long)x[1][1],
                   (unsigned long long)x[2][0], (unsigned long long)x[2][1], (unsigned long long)x[0][0], (unsigned long long)x[0][1]);
        }
        for (int v = 0; v < 4; v++) {
            const uint64_t *q = v < 3 ? MI.dist[i][v] : MI.idist[i];
            uint64_t t = 0;
            for (int k = 0; k < 8; k++) t += q[k];
            if (t) rt_log("mvid: c%d moved (%s): <0.01 %llu, <1 %llu, <4 %llu, <16 %llu, <30 %llu, <300 %llu, <1000 %llu, more %llu",
                          mo_id_bank[i], v < 3 ? verdict[v] : "identity's sure pairs", (unsigned long long)q[0], (unsigned long long)q[1],
                          (unsigned long long)q[2], (unsigned long long)q[3], (unsigned long long)q[4], (unsigned long long)q[5],
                          (unsigned long long)q[6], (unsigned long long)q[7]);
        }
    }
}

// The draw's identity: its shader, mesh and index range. Vertex stream 0 only: the others may hold what an earlier draw
// bound.
static void mo_id_note(VkExec *ex, const p_draw_idx *d, uint32_t banks, uint32_t frame, uint64_t *draw, uint64_t a[MVID_BANKS],
                       uint64_t step[MVID_BANKS]) {
    uint64_t h = mvid_mix((uintptr_t)ex->draw->B.st.vs, ex->vbuf[0].address);
    h = mvid_mix(h, d->ibuf), h = mvid_mix(h, (uint64_t)(uint32_t)d->count << 32 | (uint32_t)d->base_vertex);
    *draw = mvid_mix(h, (uint64_t)(uint32_t)d->prim << 8 | (uint32_t)d->itype);
    for (int i = 0; i < MVID_BANKS; i++) {
        const p_bind_buf *u = &ex->ubo[NVN_STAGE_VS][mo_id_bank[i] - 3];
        int on = banks >> mo_id_bank[i] & 1 && u->addr && u->size;
        a[i] = on ? u->addr : 0, step[i] = on ? (u->size + 255) & ~(uint64_t)255 : 0;
    }
    mvid_note(&mo_ids, frame, *draw, a);
}

// Last frame's object blocks of a noted draw into prevb. 0: no safe answer (nothing written); else the banks found, and
// the changed ones into *moving.
static uint32_t mo_id_blocks(VkExec *ex, uint32_t banks, uint32_t frame, uint64_t draw, const uint64_t a[MVID_BANKS],
                             const uint64_t step[MVID_BANKS], int use, VkDescriptorBufferInfo prevb[17], int *moving) {
    uint64_t prev[MVID_BANKS] = {0};
    uint32_t turns, have = 0;
    int r = mvid_pick(&mo_ids, frame, draw, a, step, prev, &turns), chg = 0;
    if (mo_id_log()) mo_id_measure(ex, banks, r, turns, prev);
    if (!use || (r != MVID_SELF && r != MVID_ONLY && r != MVID_PAIR)) return 0;
    int sure = r == MVID_SELF || (r == MVID_PAIR && turns >= MVID_SURE);
    MI.unsure += !sure;
    VkDescriptorBufferInfo out[MVID_BANKS];
    for (int i = 0; i < MVID_BANKS; i++) {   // all of them or none: bones of one frame with a place of another tear
        if (!a[i]) continue;
        const p_bind_buf *u = &ex->ubo[NVN_STAGE_VS][mo_id_bank[i] - 3];
        uint64_t n = u->size < LIM.ubo_max ? u->size : LIM.ubo_max;
        const uint8_t *old, *cur;
        int ch;
        have |= 1u << mo_id_bank[i];
        if (prev[i] == a[i]) {
            if (!vk_usnap_find(a[i], n, UINT32_MAX, LIM.ubo_align, &out[i], NULL)) return MI.gone++, 0;
            continue;
        }
        if (!vk_usnap_prev(prev[i], n, LIM.ubo_align, &out[i], &old) || !(cur = vk_usnap_bytes(a[i], n))) return MI.gone++, 0;
        if (!sure && !mo_similar(cur, old, n, &ch)) return 0;
        if (n >= 48 && !(mo_moved(cur, old) <= MO_ID_JUMP)) return MI.jump++, 0;
        if (memcmp(cur, old, n)) chg |= 1 << mo_id_bank[i];
    }
    MI.unsure_ok += !sure;
    for (int i = 0; i < MVID_BANKS; i++)
        if (a[i]) prevb[mo_id_bank[i]] = out[i];
    *moving |= chg;
    return have;
}

static void mvobj_draw_(VkExec *ex, const p_draw_idx *d, VkBuffer ib, VkDeviceSize ib_off, uint64_t t0) {
    VkExecDraw *D = ex->draw;
    mvobj_banks(ex);
    const VkExecTarget *z = &ex->depth;
    if (!z->image || z->width < DLAA_SCENE_MIN_W || z->format != VK_FORMAT_D32_SFLOAT || D->B.st.samples > 1 || D->B.st.raster_discard)
        return;
    // solid geometry only, which tests and writes the scene depth: effects, particles and screen quads write none, and
    // drawn again they would put their motion on the surfaces behind them (DLSS takes those from the surface)
    if (!D->B.st.ds.dt || !D->B.st.ds.dw) return;
    // per vertex shader, kept: whether it reads a user bank besides the camera's (c4), so may move on its own; its
    // variant (the translation of the same code and answers) with the banks the position depends on; whether the
    // filters below take it (pass); and the binding indices whose last-frame blocks it looks up (look, bit n: index n =
    // bank n + 3). The memo comes first: most scene draws are not candidates, and the shader's resource list was read for
    // each of them.
    static struct { const GfxShader *of, *vs; uint32_t banks, look; uint8_t reads, pass; } vmemo[4096];
    const GfxShader *of = D->B.st.vs;
    uint32_t vi = (uint32_t)((uintptr_t)of * 0x9E3779B97F4A7C15ull >> 52);
    if (vmemo[vi].of == of && !vmemo[vi].reads) return;
    if (vmemo[vi].of != of) {
        const GfxShaderRes *ur;
        int nu = gfx_shader_resources(of, GFX_RES_UBO, &ur), reads = 0;
        for (int i = 0; i < nu; i++) reads |= ur[i].slot >= 3 && ur[i].slot <= 16 && ur[i].slot != 4;
        if (!reads) {
            vmemo[vi].of = of, vmemo[vi].vs = NULL, vmemo[vi].banks = vmemo[vi].look = 0, vmemo[vi].reads = 0;
            return;
        }
    }
    MO.cand++;
    uint64_t tp = t0 ? kern_now_ns() : 0;
    if (t0) MO.ns_part[0] += tp - t0, MO.n_part[0]++;
    uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (MQ.frame != frame || MQ.fence != ex->fence || MQ.depth_fmt != z->format) mo_begin(ex, frame);
    if (!__atomic_load_n(&LIM.ubo_max, __ATOMIC_ACQUIRE)) limits_init();
    if (vmemo[vi].of != of) {
        int has, pending = 0;
        sf_mvprev = 1;
        const GfxShader *v = shader_for(ex, NVN_STAGE_VS, &has, &pending, 0);
        sf_mvprev = 0;
        if (!v || pending) {
            MO.building++;
            return;
        }
        GfxShaderIo io[32];
        uint32_t extra = gfx_shader_outputs(v, io) & ~gfx_shader_outputs(of, io);
        uint32_t banks = extra ? gfx_shader_mvprev_banks(v) & 0x1fff8u : 0;
        // a position without the scene camera (c4) has a view of its own (c8 c9 c10 [c13]: its c8 is at a new address
        // every frame, last frame's is never found): drawn again it would get this frame's view and no camera motion
        // (TOTK_MV_CHECK while turning: 6.2 px end-point error against the camera vectors' 1.7)
        static int noc4 = -1;
        if (noc4 < 0) noc4 = rt_knob("MVOBJ_NOC4", "0");   // TOTK_MVOBJ_NOC4=1 (test): drawn again all the same
        // only positions that read an object's own blocks: bones (c5), place (c7) or c6. The rest (terrain and grass:
        // c14 c15 c16, with or without c9) measured no better than the camera's motion (TOTK_MV_CHECK, turning, those
        // draws alone: object warp error 0.112 against the camera's 0.113, the object part 0.4 of what the picture
        // shows) and were half the draws checked and listed. TOTK_MVOBJ_ALL=1 (test) takes them again.
        static int all = -1;
        if (all < 0) all = rt_knob("MVOBJ_ALL", "0");
        int pass = banks & ~(1u << 4) && (banks >> 4 & 1 || noc4) && (all || banks & (1u << 5 | 1u << 6 | 1u << 7));
        uint32_t look = pass ? (banks & ~(1u << 4) & ~mo_skip()) >> 3 : 0;   // binding index = bank - 3
        vmemo[vi].of = of, vmemo[vi].vs = v, vmemo[vi].banks = banks, vmemo[vi].look = look;
        vmemo[vi].reads = 1, vmemo[vi].pass = (uint8_t)pass;
        vk_mvprev_want(look);
    }
    if (!vmemo[vi].pass) {
        MO.no_out++;
        return;
    }
    const GfxShader *vs = vmemo[vi].vs;
    uint32_t banks = vmemo[vi].banks;
    // TOTK_MVOBJ_ONLY=<hex bank mask> (test): only draws whose position reads no bank outside the mask (bit n: cn)
    static long only = -2;
    if (only == -2) {
        const char *e = cfg_get("TOTK_MVOBJ_ONLY");
        only = e && *e ? strtol(e, NULL, 16) : -1;
    }
    if (only >= 0 && banks & ~(uint32_t)only & ~(1u << 4)) return;
    static long exact = -2;   // TOTK_MVOBJ_EXACT=<hex bank mask> (test): only draws with exactly these position banks
    if (exact == -2) {
        const char *e = cfg_get("TOTK_MVOBJ_EXACT");
        exact = e && *e ? strtol(e, NULL, 16) : -1;
    }
    if (exact >= 0 && banks != (uint32_t)exact) return;
    if (t0) mo_mask_note(banks, D->B.st.vs);
    // last frame's camera and blocks; held still when none of the position's blocks changed (most of the scenery)
    VkDescriptorBufferInfo cam, prevb[17];
    float jit[2];
    if (!vk_dlaa_prev_camera(&cam, jit)) {
        MO.nodata++, MO.why[0]++;
        return;
    }
    // 16 bytes an entry, read for every candidate; the blocks of a moving one are kept apart (memo_b)
    static struct { uint64_t key; uint32_t frame, moving; } memo[8192];
    static struct { VkDescriptorBufferInfo b[17]; uint32_t have; } memo_b[8192];
    static uint8_t memo_id[8192];   // TOTK_MVPREV_ID: identity had no answer; the object's next part may have one
    static int id_knob = -1;
    if (id_knob < 0) id_knob = rt_knob("MVPREV_ID", "0");
    int id_use = RT_KNOB_ON(id_knob) != 0, id_on = id_knob || mo_id_log();
    uint64_t id_draw = 0, id_a[MVID_BANKS], id_step[MVID_BANKS];
    if (id_on) mo_id_note(ex, d, banks, (uint32_t)frame, &id_draw, id_a, id_step);
    uint64_t key = banks;
    for (int b = 3; b <= 16; b++)
        if (banks >> b & 1 && b != 4) key = (key ^ ex->ubo[NVN_STAGE_VS][b - 3].addr) * 0x100000001b3ull;
    // the slot from the address of the object's own block (place, else bones, else c6): vk_mv_slot
    static int addr_slot = -1;
    if (addr_slot < 0) addr_slot = vk_mv_addr_slot();
    const p_bind_buf *vu = ex->ubo[NVN_STAGE_VS];
    uint64_t own = !addr_slot ? 0 : banks >> 7 & 1 ? vu[4].addr : banks >> 5 & 1 ? vu[2].addr : banks >> 6 & 1 ? vu[3].addr : 0;
    uint32_t mi = own ? vk_mv_slot(own) & 8191 : (uint32_t)(key * 0xff51afd7ed558ccdull >> 51);
    uint32_t have = 0;
    if (memo[mi].frame == (uint32_t)frame && memo[mi].key == key && !(id_use && memo_id[mi])) {
        if (!memo[mi].moving) {
            if (t0) MO.ns_still += kern_now_ns() - tp;
            return (void)MO.still++;
        }
        memcpy(prevb, memo_b[mi].b, sizeof prevb), have = memo_b[mi].have;
    } else {
        MO.misses++;
        int moving = 0;
        if (id_on) have = mo_id_blocks(ex, banks, (uint32_t)frame, id_draw, id_a, id_step, id_use, prevb, &moving);
        memo_id[mi] = id_use && !have;
        for (int b = 3; b <= 16; b++) {
            if (!(banks >> b & 1) || b == 4 || have >> b & 1) continue;
            const p_bind_buf *u = &ex->ubo[NVN_STAGE_VS][b - 3];
            int changed;
            if (u->addr && u->size && mo_prev_cached(b - 3, u, &prevb[b], &changed))
                have |= 1u << b, moving |= changed << b;   // the banks whose block changed
        }
        memo[mi].frame = (uint32_t)frame, memo[mi].key = key, memo[mi].moving = (uint32_t)moving;
        if (moving) memcpy(memo_b[mi].b, prevb, sizeof prevb), memo_b[mi].have = have;
        if (!moving) {
            if (t0) MO.ns_still += kern_now_ns() - tp;
            return (void)MO.still++;
        }
    }
    if (t0) MO.ns_part[1] += kern_now_ns() - tp, MO.n_part[1]++, tp = kern_now_ns();
    GfxShaderIo io[32];
    uint32_t extra = gfx_shader_outputs(vs, io) & ~gfx_shader_outputs(D->B.st.vs, io);
    const GfxShaderRes *r;
    if (gfx_shader_resources(vs, GFX_RES_IMG, &r)) {
        MO.storage++;
        return;
    }
    const GfxShader *fs = mo_fs(31 - __builtin_clz(extra), MQ.solid_gen != 0);
    if (!fs) {
        MO.no_fs++;
        return;
    }
    VkPipeState ms = D->B.st;
    ms.vs = vs, ms.fs = fs, ms.feedback = 0;
    memset(ms.color_fmt, 0, sizeof ms.color_fmt);
    ms.color_fmt[0] = NVN_FORMAT_RG16F;
    // blending off (blend_en below); the factors stay the game's, valid NVN values
    ms.color.blend_en = 0, ms.color.logic_op = 0;
    ms.chmask.mask = 0x3;   // r and g of target 0
    ms.ms.a2c = 0;
    // the game's own test with its equal case (LESS -> LEQUAL, GREATER -> GEQUAL): the surface the draw left in the
    // scene depth passes, anything nearer hides it (TOTK_MVOBJ_EQUAL=1: EQUAL, for comparison)
    static int eq = -1;
    if (eq < 0) eq = rt_knob("MVOBJ_EQUAL", "0");
    int df = D->B.st.ds.df;
    df = eq ? NVN_DEPTH_FUNC_EQUAL : df == NVN_DEPTH_FUNC_LESS ? NVN_DEPTH_FUNC_LEQUAL
       : df == NVN_DEPTH_FUNC_GREATER ? NVN_DEPTH_FUNC_GEQUAL : df == NVN_DEPTH_FUNC_LEQUAL || df == NVN_DEPTH_FUNC_GEQUAL ? df
       : NVN_DEPTH_FUNC_EQUAL;
    ms.ds.dt = 1, ms.ds.dw = 0, ms.ds.df = (uint64_t)df, ms.ds.st = 0;
    // the pipeline per state, kept: the lookup hashes and locks the whole state
    static struct { VkPipeState st; VkPipeline p; const VkPipeInfo *info; int used; } pmemo[64];
    static int plast = -1;   // the entry of the last draw: a model's parts in a row share the state, no hash then
    uint32_t pi;
    if (plast >= 0 && pmemo[plast].used && !memcmp(&pmemo[plast].st, &ms, sizeof ms)) {
        pi = (uint32_t)plast;
    } else {
        uint64_t ph = 0xcbf29ce484222325ull;
        for (size_t i = 0; i < sizeof ms; i += 8) {
            uint64_t w8;
            memcpy(&w8, (const uint8_t *)&ms + i, sizeof ms - i < 8 ? sizeof ms - i : 8);
            ph = (ph ^ w8) * 0x100000001b3ull;
        }
        pi = (uint32_t)(ph >> 58);
    }
    const VkPipeInfo *info = NULL;
    VkPipeline pipe;
    int pending = 0;
    if (pmemo[pi].used && !memcmp(&pmemo[pi].st, &ms, sizeof ms)) {
        info = pmemo[pi].info;
        pipe = vk_pipe_current(&info);   // its optimised build once swapped in
        if (!pipe) return;
    } else {
        pipe = vk_pipeline_graphics_async(&ms, &info, &pending, 0);
        if (pending || !pipe || !info) {
            MO.building += pending != 0;
            return;
        }
        pmemo[pi].st = ms, pmemo[pi].p = pipe, pmemo[pi].info = info, pmemo[pi].used = 1;
    }
    plast = (int)pi;
    uint64_t t1 = t0 ? kern_now_ns() : 0;
    if (t0) MO.ns_part[2] += t1 - tp, MO.n_part[2]++;
    if (t0) MO.ns_check -= t1 - t0;   // counted as recording below
    // into the frame's list, past the primary's binding caches (mo_desc); mo_emit records it
    MQ.d = mo_grow(MQ.d, &MQ.cap, MQ.n + 1, sizeof *MQ.d);
    MoDraw *q = &MQ.d[MQ.n];
    float par_in[4] = {(float)z->width, (float)z->height, jit[0], jit[1]};
    if (!MQ.par.buffer || memcmp(par_in, MQ.par_in, sizeof par_in)) {
        VkBuffer pbuf;
        VkDeviceSize poff;
        memcpy(scratch(ex, 16, &pbuf, &poff), par_in, sizeof par_in);
        MQ.par = (VkDescriptorBufferInfo){pbuf, poff, 16};
        memcpy(MQ.par_in, par_in, sizeof par_in);
    }
    memset(mo_ovr, 0, sizeof mo_ovr);
    for (int bk = 3; bk <= 16; bk++)   // last frame's block, or this frame's where none was found
        mo_ovr[NVN_STAGE_VS][bk + 15] = bk == 4 ? cam : have >> bk & 1 ? prevb[bk] : ubo_info(ex, NVN_STAGE_VS, bk);
    mo_ovr[NVN_STAGE_FS][3] = MQ.par;
    mo_ovr_on = 1;
    int bound = mo_desc(ex, info, q);
    mo_ovr_on = 0;
    if (!bound) {
        MO.storage++;
        return;
    }
    q->pipe = pipe, q->info = info;
    if (!MQ.nst || memcmp(&MQ.st[MQ.nst - 1], &ms, sizeof ms)) {
        MQ.st = mo_grow(MQ.st, &MQ.cst, MQ.nst + 1, sizeof *MQ.st);
        MQ.st[MQ.nst++] = ms;
    }
    q->st = (uint32_t)MQ.nst - 1;
    q->v = draw_viewport(ex), q->sc = vk_exec_scissor(ex);
    q->bias[0] = ex->poly_offset.units, q->bias[1] = ex->poly_offset.clamp, q->bias[2] = ex->poly_offset.factor;
    q->vb = mo_vertex_buffers(ex);
    q->ib = ib, q->ib_off = ib_off;
    q->it = d->itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    q->count = (uint32_t)d->count, q->instances = d->instances > 0 ? (uint32_t)d->instances : 1;
    q->base_vertex = d->base_vertex, q->base_instance = (uint32_t)d->base_instance;
    q->cam = ex->ubo[NVN_STAGE_VS][1].addr;
    MQ.n++;
    MO.draws++;
    for (int i = 0; i < 16; i++)   // the frame's draws per position banks and changed banks (vk_mvobj_frame_masks)
        if (!MF[i].n || (MF[i].mask == banks && MF[i].chg == (uint32_t)memo[mi].moving)) {
            MF[i].mask = banks, MF[i].chg = (uint32_t)memo[mi].moving, MF[i].n++;
            break;
        }
    if (t0) MO.ns_rec += kern_now_ns() - t1, MO.n_rec++;
}

int vk_mvobj_execute(VkExec *ex, uint64_t cam, VkImageView mv, VkImageView depth, VkFormat depth_fmt, uint32_t w,
                     uint32_t h, uint32_t solid_gen) {
    static uint64_t frames;
    frames++;
    int timed = mo_times();
    if (timed) {
        if (frames % 60 == 0)
            rt_log("vk_exec: per-object motion: %.2f ms a frame checking, %.2f ms listing (%.1f us a draw), %.2f ms recording",
                   MO.ns_check / 1e6 / (frames ? frames : 1), MO.ns_rec / 1e6 / (frames ? frames : 1),
                   MO.n_rec ? MO.ns_rec / 1e3 / MO.n_rec : 0.0, MO.ns_emit / 1e6 / (frames ? frames : 1));
        if (frames % 600 == 0) {
            char l[1400];
            int o = 0;
            for (int i = 0; i < 32 && MM[i].n && o < 1300; i++)
                o += snprintf(l + o, sizeof l - o, " %#x:%llu (u%d s%d t%d)", MM[i].mask, (unsigned long long)MM[i].n, MM[i].ubo,
                              MM[i].ssbo, MM[i].tex);
            if (o) rt_log("vk_exec: per-object motion position banks (bit n: cn) and draws:%s", l);
            o = 0;
            for (int i = 0; i < 14 && o < 1300; i++)
                if (MO.lk[i][0] + MO.lk[i][1] + MO.lk[i][2] + MO.lk[i][3])
                    o += snprintf(l + o, sizeof l - o, " c%d %llu/%llu/%llu/%llu/%llu", i + 3, (unsigned long long)MO.lk[i][0],
                                  (unsigned long long)MO.lk[i][1], (unsigned long long)MO.lk[i][2],
                                  (unsigned long long)MO.lk[i][3], (unsigned long long)MO.lk[i][4]);
            if (o) rt_log("vk_exec: per-object motion last-frame lookups (none/self/side/nearer/refused):%s", l);
        }
        if (frames % 60 == 0 && MO.ran)
            rt_log("vk_exec: per-object motion recorded a frame: %.0f draws, %.0f pipeline binds, %.0f dynamic states, %.0f "
                   "pushes of %.1f bindings, %.0f set binds, %.0f vertex buffer binds; sets written %.0f, reused %.0f",
                   (double)MO.e_draws / MO.ran, (double)MO.e_pipe / MO.ran, (double)MO.e_dyn / MO.ran, (double)MO.e_push / MO.ran,
                   MO.e_push ? (double)MO.e_pushw / MO.e_push : 0.0, (double)MO.e_sets / MO.ran, (double)MO.e_vb / MO.ran,
                   (double)MO.e_setw / MO.ran, (double)MO.e_setreuse / MO.ran);
        if (frames % 60 == 0)
            rt_log("vk_exec: per-object motion checks: filter %.2f ms (%.0f a frame), data %.2f ms (%.0f), variant and "
                   "pipeline %.2f ms (%.0f); %.0f objects looked up; still draws %.2f ms", MO.ns_part[0] / 1e6 / frames,
                   (double)MO.n_part[0] / frames,
                   MO.ns_part[1] / 1e6 / frames, (double)MO.n_part[1] / frames, MO.ns_part[2] / 1e6 / frames,
                   (double)MO.n_part[2] / frames, (double)MO.misses / frames, MO.ns_still / 1e6 / frames);
        if (frames % 60 == 0 && MO.ncyc)
            rt_log("vk_exec: per-object motion lookups: %llu cycles finding last frame's, %llu the copies, %llu comparing, "
                   "a lookup; %llu bytes a lookup", (unsigned long long)(MO.cyc[0] / MO.ncyc),
                   (unsigned long long)(MO.cyc[1] / MO.ncyc), (unsigned long long)(MO.cyc[2] / MO.ncyc),
                   (unsigned long long)(MO.big / MO.ncyc));
        if (frames % 60 == 0)
            rt_log("vk_exec: per-object motion: %llu draws read place or bones, %llu of them still, %llu drawn again, %llu without last frame's data, %llu "
                   "waiting for a shader or pipeline; %llu frames ran, %llu dropped (no data: camera %llu, bones %llu, place %llu, "
                   "bones copy %llu, place copy %llu; uniform alignment %llu; variant without its output %llu, with storage %llu, "
                   "no fragment shader %llu; another camera %llu; no solid depth %llu)",
                   (unsigned long long)MO.cand, (unsigned long long)MO.still, (unsigned long long)MO.draws, (unsigned long long)MO.nodata,
                   (unsigned long long)MO.building,
                   (unsigned long long)MO.ran, (unsigned long long)MO.dropped, (unsigned long long)MO.why[0],
                   (unsigned long long)MO.why[1], (unsigned long long)MO.why[2], (unsigned long long)MO.why[3],
                   (unsigned long long)MO.why[4], (unsigned long long)LIM.ubo_align, (unsigned long long)MO.no_out,
                   (unsigned long long)MO.storage, (unsigned long long)MO.no_fs, (unsigned long long)MO.other_cam,
                   (unsigned long long)MO.no_solid);
    }
    if (frames % 600 == 0) mo_id_summary();
    if (frames % 600 == 0 && MO.pv_cmp)
        rt_log("vk_exec: per-object motion last-frame copies against the neighbour copies: %llu compared, %llu differ",
               (unsigned long long)MO.pv_cmp, (unsigned long long)MO.pv_diff);
    if (!MQ.n) return 0;
    static int exec = -1;
    if (exec < 0) exec = rt_knob("MVOBJ_EXEC", "1");   // TOTK_MVOBJ_EXEC=0: listed, never recorded (test)
    if (!exec) {
        mo_drop();
        return 0;
    }
    uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (MQ.frame != frame || MQ.fence != ex->fence || MQ.depth_fmt != depth_fmt) {
        mo_drop();
        return 0;
    }
    // The solid scene's depth (vk_dlaa.c "motion depth") is from before the game draws what the camera is inside or right
    // behind, faded, over the scene. Such a draw is listed as any other and nothing in that depth hides it: a person the
    // camera passed through put its own motion on everything seen through it (TOTK_MV_CHECK in Lookout Landing: 53-88 %
    // of the picture, warp error 0.243 against 0.027 with the camera's), and frame generation showed the scene twice. The
    // upscalers read the same motion. So the motion shader keeps only the pixels where that depth holds the surface it
    // draws (mvobj_fs_solid_spv; holes a cut-out material leaves go with them). TOTK_MVOBJ_SURFACE=0 (test): every pixel
    // nothing nearer hides, as before.
    if (MQ.solid_gen && MQ.solid_gen != solid_gen) {
        MO.no_solid++;
        mo_drop();
        return 0;
    }
    int fo = 0;
    for (int i = 0; i < 16 && MF[i].n && fo < (int)sizeof fm_last - 40; i++)
        fo += snprintf(fm_last + fo, sizeof fm_last - fo, " %#x/%#x:%u", MF[i].mask, MF[i].chg, MF[i].n);
    if (!fo) fm_last[0] = 0;
    // only draws with the scene camera block (vk_dlaa.c mv_pass's): last frame's camera they get is that block's, and
    // a draw of another view would move by the difference between the two views
    int kept = 0;
    for (int i = 0; i < MQ.n; i++)
        if (MQ.d[i].cam == cam) MQ.d[kept++] = MQ.d[i];
        else MO.other_cam++;
    MQ.n = kept;
    if (!MQ.n) {
        mo_drop();
        return 0;
    }
    uint64_t t0 = timed ? kern_now_ns() : 0;
    VkCommandBuffer cb = ex->cb;
    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = mv,
                                    .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingAttachmentInfo da = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = depth,
                                    .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                                    .storeOp = MQ.solid_gen ? VK_ATTACHMENT_STORE_OP_NONE   // read by the shader too
                                                            : VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {w, h}}, .layerCount = 1,
                          .colorAttachmentCount = 1, .pColorAttachments = &ca, .pDepthAttachment = &da};
    vkCmdBeginRendering(cb, &ri);   // through the recorder (vk_rec.h), in order with the draws and the end
    mo_emit(cb);
    vkCmdEndRendering(cb);
    // the draws left their pipeline, descriptors, buffers and dynamic state bound: the next game draw sets everything
    vk_exec_draw_new_cb(ex);
    ex->dirty = VK_EXEC_DIRTY_ALL;
    ex->recorded += MQ.n;
    MQ.n = MQ.nst = MQ.nvb = 0, MQ.ndesc = 0, MQ.frame = 0;
    MO.ran++;
    if (timed) MO.ns_emit += kern_now_ns() - t0;
    return 1;
}

static void bind_index(VkExec *ex, const void *data, uint64_t bytes, VkIndexType type) {
    VkBuffer b;
    VkDeviceSize o;
    MX_CPY(scratch(ex, bytes, &b, &o), data, bytes);
    vkCmdBindIndexBuffer(ex->cb, b, o, type);
    ex->recorded++;
}

// Whether the draw takes the shader variants of a fading grass draw (p_draw_idx.grass_fade)
static inline void grass_fade_state(VkExec *ex, uint8_t on) {
    if (ex->pipe.grass_fade != on) ex->pipe.grass_fade = on, ex->pipe_gen++;
}

static void op_draw(VkExec *ex, const p_draw *d) {
    grass_fade_state(ex, 0);
    VkExecDraw *D = ex->draw;
    D->c0_binst = (uint32_t)d->base_instance;
    if (d->count <= 0 || !prepare_draw(ex, d->prim, d->count, 0, NULL)) return;
    ex->fr.draws++;
    uint32_t inst = d->instances > 0 ? (uint32_t)d->instances : 1, first = (uint32_t)d->first, n = (uint32_t)d->count;
    if (d->prim == NVN_DRAW_PRIMITIVE_QUADS && n >= 4) {   // quads become two triangles each
        uint32_t q = n / 4;
        uint32_t *ix = malloc(sizeof *ix * 6 * q);
        if (!ix) rt_fatal("vk: out of memory");
        for (uint32_t i = 0; i < q; i++) {
            uint32_t v = first + 4 * i, k[6] = {0, 1, 2, 0, 2, 3};
            for (int j = 0; j < 6; j++) ix[6 * i + j] = v + k[j];
        }
        bind_index(ex, ix, sizeof *ix * 6 * q, VK_INDEX_TYPE_UINT32);
        free(ix);
        vkCmdDrawIndexed(ex->cb, 6 * q, inst, 0, 0, (uint32_t)d->base_instance);
    } else if (d->prim == NVN_DRAW_PRIMITIVE_LINE_LOOP && n >= 2) {   // a strip that returns to its first vertex
        uint32_t *ix = malloc(sizeof *ix * (n + 1));
        if (!ix) rt_fatal("vk: out of memory");
        for (uint32_t i = 0; i < n; i++) ix[i] = first + i;
        ix[n] = first;
        bind_index(ex, ix, sizeof *ix * (n + 1), VK_INDEX_TYPE_UINT32);
        free(ix);
        vkCmdDrawIndexed(ex->cb, n + 1, inst, 0, 0, (uint32_t)d->base_instance);
    } else {
        vkCmdDraw(ex->cb, n, inst, first, (uint32_t)d->base_instance);
    }
    ex->recorded++;
}

// Primitive restart of an indexed draw. NVN restarts strips wherever an index equals the SetPrimitiveRestart value;
// Vulkan restarts only at the all-ones value of the bound index type, and only strips and fans without
// primitiveTopologyListRestart. Byte indices are widened to 16 bits, so their restart value becomes 0xffff
// (op_draw_idx). Without restart the 0xffff entries of TOTK's terrain and cliff strips fetch vertex 65535 + base and
// the triangles around them drop out.
static int restart_for(const VkExec *ex, int prim, int itype) {
    if (!ex->prim_restart.enable) return 0;
    switch (vk_pipeline_topology(prim)) {
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP: case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP: case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN:
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY: case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY: break;
    default: return 0;   // lists: a restart index only drops the unfinished primitive
    }
    static const uint32_t all_ones[3] = {0xffu, 0xffffu, 0xffffffffu};
    if (ex->prim_restart.index == all_ones[itype]) return 1;
    warn_once(W_RESTART, "primitive restart index %#x with %d-byte indices is not replayed: strips drawn without restart",
              ex->prim_restart.index, 1 << itype);
    return 0;
}

// TotK's soft materials (shrine floors, ground and rock detail) fade into the colours that are already there by the
// distance between their own depth and the one in the R32F linear depth target at the same pixel, and they write that
// target and those colours too. On the console such a draw most likely reads what was there before it, as nothing makes
// the texture cache see the draw's own writes (docs/maxwell.md 1.9). Vulkan gives no order inside one draw: where two of
// its triangles overlap, the front one could read the depth the back one had just written, found a distance near 0 and
// left a dark block of 4x4 to 8x8 pixels, somewhere else each frame. So the draw is recorded twice with the same
// pipeline, its depth alone and then all of it where the depth is equal. Only the visible fragment then writes a pixel,
// after it read what the draws before left there; triangles at exactly the same depth all write, as before. (A copy of
// the target before each such draw means hundreds of copies a frame, and one copy for all of them cuts the fade between
// two floor pieces.)
// Terrain also samples and writes the linear depth, but samples no colour it writes: it only drops pixels that lie
// behind the depth it finds, so the pixel ends up the same whichever of its triangles wrote that. It goes out once. (Not
// checked: holes in the terrain, where its shader writes the depth of a plane.)
// Step 0 returns 0 for a draw that goes out once; steps 1 and 2 follow the two draws. TOTK_FEEDBACK_DEPTH_FIRST=0: off.
static int depth_first(VkExec *ex, int step) {
    const VkPipeState *s = &ex->draw->B.st;
    if (step) return vk_pipeline_depth_first(ex->cb, s, step);
    uint32_t reads = ex->fb_reads, own = 0, mixed = 0;   // the linear depth and the colour targets this draw writes
    if (!(reads & 0xff)) return 0;
    for (uint32_t i = 0; i < ex->pass_ncolor; i++) {
        if (!ex->color[i].img || !vk_pipeline_target_wmask(s, (int)i)) continue;
        if (ex->color[i].img->format == VK_FORMAT_R32_SFLOAT) own |= 1u << i;
        else mixed |= 1u << i;
    }
    if (!(reads & own) || !(reads & mixed)) return 0;
    static int mode = -1;
    if (mode < 0) {
        const char *env = cfg_get("TOTK_FEEDBACK_DEPTH_FIRST");
        if ((!env || !*env) && vk_caps.anv_preempt_bug) {
            mode = 0;
            rt_log("vk_exec: draws that read the linear depth and a colour they write: drawn once (default off on Mesa "
                   "ANV iGPU before 26.2.8 / 26.3.2; set feedback_depth_first = 1 to force)");
        } else {
            mode = rt_knob("FEEDBACK_DEPTH_FIRST", "1");
            rt_log("vk_exec: draws that read the linear depth and a colour they write: %s (TOTK_FEEDBACK_DEPTH_FIRST)",
                   mode == 2 ? "depth first in the B blocks (TOTK_AB)" : mode ? "depth first" : "drawn once");
        }
    }
    if (!RT_KNOB_ON(mode)) return 0;
    // feedback_prepare does not look at the first draw of a pass outside the feedback layout. With feedback = restart
    // nearly all of these draws are one, as the game's barriers end the pass before them.
    if (reads == ~0u) {
        reads = feedback_scan(ex, s->fs);
        if (!(reads & own) || !(reads & mixed)) return 0;
    }
    // Drawn twice, these could come out different: blended layers and logic operations, stencil writes, a draw that
    // also samples the depth buffer, counted samples, storage writes. So could other depth tests: LESS rejects a
    // fragment at the depth already there, EQUAL takes it. None of the game's draws seen here does any of it.
    if (s->color.blend_en || s->color.logic_op != NVN_LOGIC_OP_COPY || s->ds.st || (reads & 0x100) || ex->oq_counting ||
        ex->oq_open >= 0 || draw_may_write_storage(ex->draw, s->vs, s->fs)) return 0;
    if (!s->ds.dt || !s->ds.dw || (s->ds.df != NVN_DEPTH_FUNC_LEQUAL && s->ds.df != NVN_DEPTH_FUNC_GEQUAL)) return 0;
    if (!vk_pipeline_depth_first(ex->cb, s, 0))
        return warn_once(W_DEPTH_FIRST, "no dynamic colour write mask: dark blocks can flicker on shrine floors"), 0;
    ex->fr.fb_first++;
    return 1;
}

static void op_draw_idx(VkExec *ex, const p_draw_idx *d) {
    VkExecDraw *D = ex->draw;
    D->c0_binst = d->grass_fade ? 0 : (uint32_t)d->base_instance;
    grass_fade_state(ex, d->grass_fade != 0);
    static const uint32_t isize[3] = {1, 2, 4};
    if (d->itype < 0 || d->itype > 2) return warn_once(W_INDEX, "index type %d is unknown: draw skipped", d->itype);
    int restart = restart_for(ex, d->prim, d->itype);
    VkMemSpan sp;
    DrawIndex idx = {.cmd = d, .span = &sp};   // fb_indices may resolve the index buffer into sp first
    if (d->count <= 0 || !prepare_draw(ex, d->prim, d->count, restart, &idx)) return;
    ex->fr.draws++;
    uint64_t bytes = (uint64_t)d->count * isize[d->itype];
    if (!idx.used && !vk_mem_resolve(d->ibuf, bytes, &sp)) return warn_once(W_INDEX, "index buffer %#llx is not backed: draws with it are skipped", (unsigned long long)d->ibuf);
    int ib_bound = 1;
    if (d->itype == NVN_INDEX_TYPE_UNSIGNED_BYTE) {   // no uint8 index type here: widen (host-readable backing only)
        if (sp.alloc) return warn_once(W_INDEX, "byte indices in device-local memory: draw skipped");
        vk_mem_count(sp.cls, VK_MUSE_CPU_READ, bytes);
        vk_mem_count(VK_MCLS_SCRATCH, VK_MUSE_IB, 2 * bytes);
        uint16_t *ix = malloc(sizeof *ix * (size_t)d->count);
        if (!ix) rt_fatal("vk: out of memory");
        for (int i = 0; i < d->count; i++) {
            uint8_t v = ((const uint8_t *)(uintptr_t)d->ibuf)[i];
            ix[i] = restart && v == 0xff ? 0xffff : v;
        }
        bind_index(ex, ix, sizeof *ix * (size_t)d->count, VK_INDEX_TYPE_UINT16);
        free(ix);
    } else if (sp.offset % isize[d->itype]) {
        return warn_once(W_INDEX, "index buffer %#llx is not aligned to its index size: draw skipped", (unsigned long long)d->ibuf);
    } else {
        if (!idx.used) VK_MEM_USE(sp, bytes);
        VK_AHEAD_READ(sp, d->ibuf, bytes, VK_MUSE_IB);
        if (idx.probe) {
            vkCmdBindIndexBuffer(ex->cb, sp.buffer, sp.offset, d->itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
            ex->recorded++;
        } else {
            ib_bound = 0;
        }
        vk_mem_count(sp.cls, VK_MUSE_IB, bytes);
        VK_MEM_BOUND(sp);
    }
    if (idx.probe) fb_probe(ex, d, idx.rect);
    if (!feedback_split(ex, d, &sp, restart, ib_bound)) {
        if (!ib_bound) {
            vkCmdBindIndexBuffer(ex->cb, sp.buffer, sp.offset, d->itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
            ex->recorded++;
        }
        uint32_t inst = d->instances > 0 ? (uint32_t)d->instances : 1;
        int twice = depth_first(ex, 0);
        if (twice) {
            vkCmdDrawIndexed(ex->cb, (uint32_t)d->count, inst, 0, d->base_vertex, (uint32_t)d->base_instance);
            depth_first(ex, 1);
        }
        vkCmdDrawIndexed(ex->cb, (uint32_t)d->count, inst, 0, d->base_vertex, (uint32_t)d->base_instance);
        if (twice) depth_first(ex, 2);
        ex->recorded += twice ? 8 : 1;
    }
    if (d->itype != NVN_INDEX_TYPE_UNSIGNED_BYTE) mvobj_draw(ex, d, sp.buffer, sp.offset);
}

// DrawElementsIndirect: the arguments are read by the GPU from the pool buffer (they are often written by an earlier
// dispatch), as nxnative nvn_mtl.m does. The base instance stays out of c0 (0x644): c0 cannot be patched by a transfer
// inside a pass; gl_BaseInstance of the Vulkan draw is the argument's. Byte indices need the count to be widened: skipped.
static void op_draw_idx_ind(VkExec *ex, const p_draw_idx_ind *d) {
    grass_fade_state(ex, 0);
    VkExecDraw *D = ex->draw;
    D->c0_binst = 0;
    if (d->itype != NVN_INDEX_TYPE_UNSIGNED_SHORT && d->itype != NVN_INDEX_TYPE_UNSIGNED_INT)
        return warn_once(W_INDEX, "indirect draw with index type %d: skipped", d->itype);
    VkMemSpan ib, ip;
    if (!vk_mem_resolve(d->ind, sizeof(VkDrawIndexedIndirectCommand), &ip) || ip.offset % 4)
        return warn_once(W_INDIRECT, "indirect draw arguments at %#llx are not backed or not aligned: draws skipped", (unsigned long long)d->ind);
    if (!vk_mem_resolve(d->ibuf, 1, &ib) || ib.offset % (d->itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? 2 : 4))
        return warn_once(W_INDEX, "index buffer %#llx is not backed or not aligned: indirect draws skipped", (unsigned long long)d->ibuf);
    if (!prepare_draw(ex, d->prim, 0x7fffffff, restart_for(ex, d->prim, d->itype), NULL)) return;
    ex->fr.draws++;
    VK_MEM_USE(ip, sizeof(VkDrawIndexedIndirectCommand));
    VK_MEM_USE(ib, ib.avail);   // the index count is the GPU's: the rest of the pool
    VK_AHEAD_READ(ip, d->ind, sizeof(VkDrawIndexedIndirectCommand), VK_MUSE_IND);
    VK_AHEAD_READ(ib, d->ibuf, ib.avail < 0x10000 ? ib.avail : 0x10000, VK_MUSE_IB);   // the count is the GPU's: 64 KiB
    vkCmdBindIndexBuffer(ex->cb, ib.buffer, ib.offset, d->itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexedIndirect(ex->cb, ip.buffer, ip.offset, 1, sizeof(VkDrawIndexedIndirectCommand));
    ex->recorded += 2;
    vk_mem_count(ip.cls, VK_MUSE_IND, sizeof(VkDrawIndexedIndirectCommand));
    VK_MEM_BOUND(ip);
    VK_MEM_BOUND(ib);
}

// ---- dispatch and uniform buffer updates

// TOTK_SKIP_CS, TOTK_SKIP_VS, TOTK_SKIP_FS: shaders whose dispatches or draws are left out, named by the id the pass
// marks print ("cs 75be3722f62cb67e", "first vs ... fs ...": the first 8 bytes of the shader's input id, vk_crumbs.c
// shader_id). Each takes up to SKIP_MAX ids of 1 to 16 hex digits, separated by commas or spaces; an id shorter than 16
// digits matches every shader whose id starts with it. When the pass marks put a GPU hang in one dispatch or pass, as
// on Intel GPUs on game 1.2.1 after the startup logo (#1402), this takes that shader's work out: the device survives
// if the shader was the cause, at the cost of whatever the shader would have written. A bisecting tool and a stopgap,
// not a fix. Each list is read once; an unset one costs a dispatch or draw one load and a branch.
#define SKIP_MAX 16
typedef struct {
    struct { unsigned long long id, mask; } e[SKIP_MAX];
    int n;
    uint32_t logged;   // bit i: entry i's first skip was logged
    const char *key, *stage, *what;
} SkipList;
enum { SKIP_CS, SKIP_VS, SKIP_FS, SKIP_N };
static SkipList skips[SKIP_N] = {{.key = "TOTK_SKIP_CS", .stage = "cs", .what = "dispatches of compute shaders"},
                                 {.key = "TOTK_SKIP_VS", .stage = "vs", .what = "draws of vertex shaders"},
                                 {.key = "TOTK_SKIP_FS", .stage = "fs", .what = "draws of fragment shaders"}};
static int skip_draws = -1;   // TOTK_SKIP_VS or TOTK_SKIP_FS names an id; -1: not read yet
static PlatOnce skip_once = PLAT_ONCE_INIT;

static void skip_list_read(SkipList *l) {
    const char *v = cfg_get(l->key);
    if (!v) return;
    for (const char *p = v; *p;) {
        while (*p == ',' || *p == ' ' || *p == '\t') p++;
        if (!*p) break;
        unsigned long long id = 0;
        int digits = 0;
        const char *entry = p;
        for (; *p && *p != ',' && *p != ' ' && *p != '\t'; p++) {
            int c = (unsigned char)*p, h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                                                                              : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (h < 0 || digits == 16) {   // not an id: skip the rest of this entry
                digits = -1;
                while (*p && *p != ',' && *p != ' ' && *p != '\t') p++;
                break;
            }
            id = id << 4 | (unsigned)h, digits++;
        }
        if (digits <= 0) {
            int len = 0;
            while (entry[len] && entry[len] != ',' && entry[len] != ' ' && entry[len] != '\t') len++;
            rt_log("vk: skip_%s: \"%.*s\" is not 1 to 16 hex digits; ignored", l->stage, len, entry);
            continue;
        }
        if (l->n == SKIP_MAX) {
            rt_log("vk: skip_%s: more than %d ids; the rest are ignored", l->stage, SKIP_MAX);
            break;
        }
        int shift = 4 * (16 - digits);   // 0..60: digits is 1..16
        l->e[l->n].id = id << shift;
        l->e[l->n].mask = ~0ull << shift;
        l->n++;
    }
    for (int i = 0; i < l->n; i++)
        rt_log("vk: skip_%s: %s whose id starts with %0*llx are skipped (%s)", l->stage, l->what,
               16 - __builtin_ctzll(l->e[i].mask) / 4, l->e[i].id >> __builtin_ctzll(l->e[i].mask), l->key);
}

static void skips_read(void *arg) {
    (void)arg;
    for (int i = 0; i < SKIP_N; i++) skip_list_read(&skips[i]);
    __atomic_store_n(&skip_draws, skips[SKIP_VS].n || skips[SKIP_FS].n, __ATOMIC_RELEASE);
}

// 1 when list k names s; logs the first skip of each listed id.
static int skip_match(int k, const GfxShader *s) {
    SkipList *l = &skips[k];
    if (!l->n || !s) return 0;
    const uint8_t *iid = gfx_shader_input_id(s);
    unsigned long long v = 0;
    for (int i = 0; i < 8; i++) v = v << 8 | iid[i];
    for (int i = 0; i < l->n; i++) {
        if ((v & l->e[i].mask) != l->e[i].id) continue;
        if (!(__atomic_fetch_or(&l->logged, 1u << i, __ATOMIC_RELAXED) & 1u << i))
            rt_log("vk: skip_%s: skipped a %s of %s %016llx (%s); later ones are not logged", l->stage,
                   k == SKIP_CS ? "dispatch" : "draw", l->stage, v, l->key);
        return 1;
    }
    return 0;
}

static int cs_skipped(const GfxShader *cs) {
    plat_once(&skip_once, skips_read, NULL);
    return skip_match(SKIP_CS, cs);
}

// prepare_draw: 1 when TOTK_SKIP_VS or TOTK_SKIP_FS names the draw's vertex or fragment shader.
static int draw_skipped(const GfxShader *vs, const GfxShader *fs) {
    int on = __atomic_load_n(&skip_draws, __ATOMIC_ACQUIRE);
    if (__builtin_expect(!on, 1)) return 0;
    if (on < 0) {
        plat_once(&skip_once, skips_read, NULL);
        if (!__atomic_load_n(&skip_draws, __ATOMIC_ACQUIRE)) return 0;
    }
    return skip_match(SKIP_VS, vs) || skip_match(SKIP_FS, fs);
}

static void op_dispatch(VkExec *ex, const p_dispatch *d) {
    VkExecDraw *D = ex->draw;
    if (d->x <= 0 || d->y <= 0 || d->z <= 0) return;
    if (!ex->prog) return warn_once(W_PROGRAM, "a dispatch without a bound program is skipped");
    vk_contact_flush(ex);
    cb_res(ex);
    dummies_init();
    int present;
    const GfxShader *cs = shader_for(ex, NVN_STAGE_CS, &present, NULL, 0);   // synchronous: a skipped dispatch changes results
    if (!cs || cs_skipped(cs)) return;
    const VkPipeInfo *info = NULL;
    VkPipeline p = vk_pipeline_compute(cs, &info);
    if (!p || !info) return warn_once(W_PIPELINE, "a compute pipeline could not be created: dispatches with it are skipped");
    vk_exec_barrier(ex);   // ends the pass; earlier writes are visible to the shader
    bind_pipeline(ex, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    D->c0_dim[0] = (uint32_t)d->x, D->c0_dim[1] = (uint32_t)d->y, D->c0_dim[2] = (uint32_t)d->z;
    D->twin_dispatch = 1;
    bind_resources(ex, info, NULL, NULL);
    D->twin_dispatch = 0;
    VkPassMark *m = dispatch_mark(ex, cs, (uint32_t)d->x, (uint32_t)d->y, (uint32_t)d->z);
    vkCmdDispatch(ex->cb, (uint32_t)d->x, (uint32_t)d->y, (uint32_t)d->z);
    vk_pass_mark_end(ex->cb, m);
    ex->recorded++;
    if (vk_dump_armed) vk_dump_dispatch(ex, cs, p, info, d);
    else if (d->x == 1 && d->y == 1 && d->z == 1) vk_exec_visibility_split(ex, cs);
}

// DispatchComputeIndirect: vkCmdDispatchIndirect from the pool buffer. The shader reads the group counts from c0 0x200,
// so they are copied there on the GPU, into a c0 range no other dispatch uses, before the dispatch.
static void op_dispatch_ind(VkExec *ex, const p_dispatch_ind *d) {
    VkExecDraw *D = ex->draw;
    if (!ex->prog) return warn_once(W_PROGRAM, "a dispatch without a bound program is skipped");
    VkMemSpan ip;
    if (!vk_mem_resolve(d->ind, sizeof(VkDispatchIndirectCommand), &ip) || ip.offset % 4)
        return warn_once(W_INDIRECT, "indirect dispatch arguments at %#llx are not backed or not aligned: skipped", (unsigned long long)d->ind);
    cb_res(ex);
    dummies_init();
    int present;
    const GfxShader *cs = shader_for(ex, NVN_STAGE_CS, &present, NULL, 0);
    if (!cs || cs_skipped(cs)) return;
    const VkPipeInfo *info = NULL;
    VkPipeline p = vk_pipeline_compute(cs, &info);
    if (!p || !info) return warn_once(W_PIPELINE, "a compute pipeline could not be created: dispatches with it are skipped");
    vk_exec_barrier(ex);
    VK_MEM_USE(ip, sizeof(VkDispatchIndirectCommand));
    VK_AHEAD_READ(ip, d->ind, sizeof(VkDispatchIndirectCommand), VK_MUSE_IND);
    bind_pipeline(ex, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    D->c0_dim[0] = D->c0_dim[1] = D->c0_dim[2] = 0;
    D->B.c0_valid[2] = 0;   // a fresh c0 range: the copy below must not change one an earlier dispatch reads
    D->twin_dispatch = 1;
    bind_resources(ex, info, NULL, NULL);
    D->twin_dispatch = 0;
    if (D->B.c0_valid[2]) {   // the shader binds c0
        VkBufferCopy cp = {ip.offset, D->B.c0_off[2] + 0x200, sizeof(VkDispatchIndirectCommand)};
        vkCmdCopyBuffer(ex->cb, ip.buffer, D->B.c0_buf[2], 1, &cp);
        ex->recorded++;
        vk_exec_barrier(ex);
        D->B.c0_valid[2] = 0;   // the range no longer holds B.c0[2]
    }
    VkPassMark *m = dispatch_mark(ex, cs, 0, 0, 0);
    vkCmdDispatchIndirect(ex->cb, ip.buffer, ip.offset);
    vk_pass_mark_end(ex->cb, m);
    ex->recorded++;
    vk_mem_count(ip.cls, VK_MUSE_IND, sizeof(VkDispatchIndirectCommand));
    VK_MEM_BOUND(ip);
    if (vk_dump_armed) vk_dump_dispatch(ex, cs, p, info, &(p_dispatch){0, 0, 0, d->caller});
}

// ---- UpdateUniformBuffer inside a pass (TOTK_UB_OVERLAY)
// nvnCommandBufferUpdateUniformBuffer writes a few hundred bytes of constants between draws: the draws recorded after
// it read the new bytes, those before it the old ones. Replayed as a buffer copy at that point it needs a barrier
// against the earlier draws, and a barrier ends the open pass; the terrain and the sky islands' meshes update before
// most of their draws, about 200 updates inside passes in a field submission, each a pass end, a full barrier and a
// pass begin. Here an update inside a pass, and with TOTK_UB_OVERLAY_OUT one between passes, goes into the scratch
// buffer as an overlay: the later bindings of a range it covers bind the scratch bytes (ub_bind, from ubo_info and
// bind_range), and the copies into the real buffers wait for the next full barrier, where the pass has ended anyway
// (vk_exec_ub_flush from vk_exec.c barrier_to: a pass end, a dispatch, a transfer, the end of the submission), behind
// one barrier of their own. Each draw reads the bytes it would have read with the copy in between.
// - A GPU write of another kind (a copy, a fill, a shader's storage write) is ordered with the copies only by the
//   command buffer. vk_exec_ub_foreign notes it and retires the overlays it touches; an update over such bytes takes
//   the old path. A shader that writes a range with copies pending gets them first (ub_written: the pass restarts).
// - An update that takes the old path (outside a pass, a full list) retires the overlays it covers (ov_retire).
// - A binding an overlay covers only in part, or at an offset the binding's alignment refuses, gets a merged scratch
//   copy: the snapshot's bytes (vk_usnap.c) or guest memory, with every update of the submission so far (UPD) on top.
// - The descriptor build skip (bind_sig) hashes the overlay each uniform and storage binding of the draw reads
//   (ov_at), so a draw of an updated block binds the newest bytes and the other draws still skip. The lists are per submission and keep one entry per range (ov_add), and a binding outside their span is
//   answered in one comparison; when one is full, updates take the old path.
// - A chunked replay (vk_exec.c) takes the old path for every update: OV is one list in replay order, which the chunks
//   recording on several threads at once neither share nor could fill in order. Its fence never matches OV.fence, so
//   ub_bind, ub_written, ov_at and vk_exec_ub_flush leave its chunks alone.

static int ov_on(void) {
    if (OV.mode < 0) OV.mode = rt_knob("UB_OVERLAY", "1");
    return RT_KNOB_ON(OV.mode);
}

// TOTK_UB_OVERLAY_OUT: updates between passes become overlays too. Copied at once, each needs a full barrier of its
// own, and the copy it records makes the next update or pass begin need another: a run of k updates before a pass cost
// k + 1 barriers. Every GPU reader of the real buffer after them comes behind barrier_to, which records the copies
// first (a pass begin, a dispatch, a transfer, the end of the submission), so they cost one barrier for the run.
static int ov_out_on(void) {
    static int mode = -1;
    if (mode < 0) mode = rt_knob("UB_OVERLAY_OUT", "1");
    return RT_KNOB_ON(mode);
}

static void ov_sub(const VkExec *ex) {   // the submission being replayed
    if (OV.fence == ex->fence) return;
    if (OV.np)   // barrier_to records them at the latest at the submission's closing barrier
        rt_log("vk: %u overlaid uniform updates of submission %llu were never copied into their buffers", OV.np,
               (unsigned long long)OV.fence);
    OV.fence = ex->fence, OV.n = OV.np = OV.nf = 0, OV.f_over = 0, OV.lo = UINT64_MAX, OV.hi = 0;
    OV.gen++;
}

static void ov_span(void) {
    OV.lo = UINT64_MAX, OV.hi = 0;
    for (uint32_t i = 0; i < OV.n; i++) {
        if (OV.o[i].lo < OV.lo) OV.lo = OV.o[i].lo;
        if (OV.o[i].hi > OV.hi) OV.hi = OV.o[i].hi;
    }
}

// A new overlay of [lo, hi), and its copy. An older overlay or pending copy of exactly that range is dropped: the new
// one covers it, and the terrain rewrites one block before each draw, so the lists stay as short as the blocks.
static void ov_add(uint64_t lo, uint64_t hi, VkBuffer b, VkDeviceSize o, const VkMemSpan *sp) {
    for (uint32_t i = 0; i < OV.n; i++)
        if (OV.o[i].lo == lo && OV.o[i].hi == hi) {
            memmove(&OV.o[i], &OV.o[i + 1], sizeof OV.o[0] * (OV.n - i - 1));
            OV.n--;
            break;
        }
    for (uint32_t i = 0; i < OV.np; i++)
        if (OV.p[i].dst == lo && OV.p[i].size == hi - lo) {
            memmove(&OV.p[i], &OV.p[i + 1], sizeof OV.p[0] * (OV.np - i - 1));
            OV.np--;
            break;
        }
    OV.o[OV.n++] = (typeof(OV.o[0])){lo, hi, ++OV.serial, b, o};
    OV.gen++;
    OV.p[OV.np++] = (typeof(OV.p[0])){lo, b, o, *sp, hi - lo};
    if (lo < OV.lo) OV.lo = lo;
    if (hi > OV.hi) OV.hi = hi;
}

static int ov_foreign_hits(uint64_t lo, uint64_t hi) {
    if (OV.f_over) return 1;
    for (uint32_t i = 0; i < OV.nf; i++)
        if (lo < OV.f[i].hi && hi > OV.f[i].lo) return 1;
    return 0;
}

// The overlays over [lo, hi) no longer hold the newest bytes: the real buffer does. Their copies were recorded already
// (the write came after a barrier, or ub_written brought them forward), so they only stop serving bindings.
static void ov_retire(uint64_t lo, uint64_t hi) {
    if (!OV.n || lo >= OV.hi || hi <= OV.lo) return;
    uint32_t k = 0;
    for (uint32_t i = 0; i < OV.n; i++)
        if (!(lo < OV.o[i].hi && hi > OV.o[i].lo)) OV.o[k++] = OV.o[i];
    if (k == OV.n) return;
    OV.n = k;
    OV.gen++;
    ov_span();
}

// A GPU write of another kind into [addr, addr+n) in this submission (vk_exec_xfer.c note_gpu_write, storage bindings).
void vk_exec_ub_foreign(VkExec *ex, uint64_t addr, uint64_t n) {
    if (OV.mode <= 0 || !n || ex->chunked) return;
    ov_sub(ex);
    if (OV.nf == OV_FOREIGN) OV.f_over = 1;
    else OV.f[OV.nf].lo = addr, OV.f[OV.nf].hi = addr + n, OV.nf++;
    ov_retire(addr, addr + n);
}

int vk_exec_ub_pending(const VkExec *ex) { return OV.np && OV.fence == ex->fence; }

// Records the copies of the updates overlaid so far, behind a barrier against the draws that read the old bytes.
void vk_exec_ub_flush(VkExec *ex) {
    if (!OV.np || OV.fence != ex->fence) return;
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                           .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                           .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(ex->cb, &di);
    ex->recorded++;
    // Copies without a barrier between them may run in any order, and ov_add only drops an older copy of exactly the
    // same range: a copy that overlaps one recorded since the last barrier waits for it, so the newer bytes land last.
    VkMemoryBarrier2 ww = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                           .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                           .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT};
    VkDependencyInfo wdi = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &ww};
    uint32_t since = 0;   // the first copy recorded after the last barrier
    for (uint32_t i = 0; i < OV.np; i++) {
        for (uint32_t k = since; k < i; k++)
            if (OV.p[i].dst < OV.p[k].dst + OV.p[k].size && OV.p[k].dst < OV.p[i].dst + OV.p[i].size) {
                vkCmdPipelineBarrier2(ex->cb, &wdi);
                ex->recorded++;
                OV.c_order++;
                since = i;
                break;
            }
        VkBufferCopy cp = {OV.p[i].soff, OV.p[i].sp.offset, OV.p[i].size};
        vkCmdCopyBuffer(ex->cb, OV.p[i].src, OV.p[i].sp.buffer, 1, &cp);
        ex->recorded++;
    }
    OV.np = 0;
    OV.gen++;
    // The full barrier barrier_to records next makes the copied bytes visible: later bindings read the real buffer,
    // as after an update copied at once, and need no overlay lookups or merged copies (ov_at answers 0 for them, so
    // the descriptor build skip rebuilds the draws that bound an overlay)
    OV.n = 0;
    ov_span();
    OV.c_flush++;
}

// TOTK_UB_REUSE: a merged copy (ub_bind) is bound again while nothing it was made from changed. In a sky island frame
// about 160 bindings a submission take a merged copy, each the whole 64 KiB the caller clamps the range to (the
// translator declares every uniform block as 64 KiB, so the bytes a shader reads are not known); four in five repeat
// an earlier copy of the same range: the other stage of the same draw, or the next draws until the next update of
// the block. The key holds what the copy's bytes come from:
// - the command buffer's resources (CbRes serial): the copy lives in their scratch memory, freed at their fence;
// - the range, and the newest overlay over it (serial): an update of this submission that reaches the range after
//   the copy is a newer overlay over it, or takes the old path, whose barrier ends the overlays (vk_exec_ub_flush);
// - where the base bytes came from (snapshot, guest memory, none), vk_usnap_gen (a snapshot region dropped) and
//   vk_mem_gen (a span resolving otherwise);
// - the update ring still holding every update of the submission (upd_apply reads at most UPD_N).
// Under the same key a fresh copy reads the same snapshot bytes and applies the same updates; from guest memory it
// differs only by what the game's threads wrote into the block after the submit call since the earlier copy, bytes
// the draw should not see anyway (vk_usnap.c). So the draw after a keyed copy may skip its descriptor build
// (RS.volatile_ stays clear): bind_sig's inputs hold the key's (ov_at, vk_mem_gen, vk_usnap_gen, B per CbRes).
// 0: a fresh copy every time, and the build after it is never skipped; check: a fresh copy beside every reuse, the
// reuses whose bytes differ counted on the perf line and the first ones logged.
#define UBR_N 256
static struct {
    int mode;   // 0 off, 1 on, 2 check; -1 unread
    struct { uint64_t cbres, addr, n, serial, ugen, mgen; int src; VkBuffer buf; VkDeviceSize off; const uint8_t *p; } m[UBR_N];
    uint64_t check_n, diff_n, diff_bytes, logged;
} UBR = {.mode = -1};

static int ub_reuse_mode(void) {
    if (UBR.mode < 0) {
        const char *e = cfg_get("TOTK_UB_REUSE");
        UBR.mode = !e || !*e ? 1 : !strcmp(e, "check") ? 2 : strcmp(e, "0") != 0;
        if (UBR.mode != 1) rt_log("vk_exec: merged uniform copy reuse %s", UBR.mode ? "check" : "off");
    }
    return UBR.mode;
}

// The bytes of [addr, addr+n) at this point of the replay into dst: base (the snapshot) or guest memory (src 1) or
// zeros, then this submission's updates.
static void ub_merge(const VkExec *ex, uint8_t *dst, const uint8_t *base, int src, uint64_t addr, uint64_t n) {
    if (base) MX_CPY(dst, base, n);
    else if (src == 1) MX_CPY(dst, (const void *)(uintptr_t)addr, n);
    else memset(dst, 0, n);
    upd_apply(ex, addr, dst, n);
}

// TOTK_BIND_STATS: ub_bind's merged copies, logged with the perf lines every 300 submissions: sizes, where the bytes
// came from, and how many repeat an earlier copy of the same range in the same command buffer with the same newest
// overlay (same source; a snapshot source also with the same snapshot generation), of them how many are byte-equal to
// it and how many come from the same draw (another stage binding the block).
#define UBS_N 1024
static struct {
    uint64_t subs, n, bytes, sz[5], src[3], ubsnap, ubsnap_host, rep, rep_bytes, rep_eq, rep_draw;
    struct { uint64_t cbres, addr, n, serial, ugen, draw; const uint8_t *p; int src; } m[UBS_N];
} UBS;

static void ub_stats(VkExec *ex, uint64_t addr, uint64_t n, uint64_t serial, int src, const uint8_t *dst) {
    VkExecDraw *D = ex->draw;
    UBS.n++, UBS.bytes += n, UBS.src[src]++;
    UBS.sz[n <= 256 ? 0 : n <= 4096 ? 1 : n <= 16384 ? 2 : n < 65536 ? 3 : 4]++;
    int host = 0;
    if (src == 1 && vk_usnap_bytes_ub(addr, n, &host)) UBS.ubsnap++, UBS.ubsnap_host += host;
    uint32_t k = (uint32_t)((addr ^ n << 40) * 0x9E3779B97F4A7C15ull >> 54) & (UBS_N - 1);
    typeof(UBS.m[0]) *e = &UBS.m[k];
    uint64_t cb = D->cur ? D->cur->serial : 0, ugen = src == 0 ? vk_usnap_gen() : 0;
    if (e->cbres == cb && e->addr == addr && e->n == n && e->serial == serial && e->src == src && e->ugen == ugen) {
        UBS.rep++, UBS.rep_bytes += n;
        if (!memcmp(e->p, dst, n)) UBS.rep_eq++;
        if (e->draw == D->BS.draws) UBS.rep_draw++;
    }
    *e = (typeof(UBS.m[0])){cb, addr, n, serial, ugen, D->BS.draws, dst, src};
}

static void ub_stats_log(void) {
    if (!bind_stats_on() || ++UBS.subs % 300) return;
    const double k = 1 / 300.0, b = UBS.bytes ? (double)UBS.bytes : 1.0;
    rt_log("perf: ub_bind merged copies per submission %.1f, %.1f KiB (<=256 B %.1f, <=4 KiB %.1f, <=16 KiB %.1f, <64 KiB "
           "%.1f, 64 KiB %.1f); from the snapshot %.1f, guest memory %.1f (%.1f of them in a snapshot region only "
           "uniform updates dropped, %.1f in host memory), zero %.1f; repeats %.1f (%.0f%% of the bytes), byte-equal %.1f, "
           "in the same draw %.1f",
           UBS.n * k, UBS.bytes * k / 1024.0, UBS.sz[0] * k, UBS.sz[1] * k, UBS.sz[2] * k, UBS.sz[3] * k, UBS.sz[4] * k,
           UBS.src[0] * k, UBS.src[1] * k, UBS.ubsnap * k, UBS.ubsnap_host * k, UBS.src[2] * k, UBS.rep * k,
           100.0 * UBS.rep_bytes / b, UBS.rep_eq * k, UBS.rep_draw * k);
    uint64_t subs = UBS.subs;
    memset(&UBS, 0, offsetof(typeof(UBS), m));
    UBS.subs = subs;
}

// TOTK_TRACE=perf, every 600 submissions: per submission, the updates and how many stayed in their pass.
void vk_exec_ub_perf(void) {
    static unsigned subs, dsubs, fsubs;
    ub_stats_log();
    if (++fsubs % 600 == 0) fs_perf();
    if (DD.mode >= 0 && ++dsubs % 600 == 0 && DD.calls) {
        rt_log("perf: dynamic state per submission: %.1f calls, %.1f commands (a full set counts 1), %.1f calls with "
               "nothing changed%s", DD.calls / 600.0, DD.cmds / 600.0, DD.empty / 600.0,
               DD.mode == 2 ? " (TOTK_DYN_DELTA=ab)" : DD.mode ? "" : " (TOTK_DYN_DELTA=0)");
        DD.calls = DD.cmds = DD.empty = 0;
    }
    if (OV.mode <= 0 || ++subs % 600) return;
    const double k = 1 / 600.0;
    rt_log("perf: uniform updates per submission %.1f: %.1f overlaid (%.1f of them between passes; copied in %.2f "
           "batches), %.1f copied in a pass, %.1f outside one; bindings from an overlay %.1f (%.1f merged, %.1f of them "
           "an earlier merged copy again, %.1f over other GPU writes), %.2f batches brought forward for a storage write, "
           "%.2f barriers between overlapping copies",
           OV.c_update * k, OV.c_overlaid * k, OV.c_overlaid_out * k, OV.c_flush * k, OV.c_inpass * k, OV.c_outside * k,
           OV.c_bind * k, OV.c_merged * k, OV.c_reused * k, OV.c_mixed * k, OV.c_early * k, OV.c_order * k);
    if (UBR.mode == 2)
        rt_log("perf: merged uniform copy reuse check: %llu reuses compared with a fresh copy, %llu differ (%llu bytes)",
               (unsigned long long)UBR.check_n, (unsigned long long)UBR.diff_n, (unsigned long long)UBR.diff_bytes);
    UBR.check_n = UBR.diff_n = UBR.diff_bytes = 0;
    OV.c_update = OV.c_overlaid = OV.c_overlaid_out = OV.c_flush = OV.c_bind = OV.c_merged = OV.c_reused = OV.c_mixed = 0;
    OV.c_inpass = OV.c_outside = OV.c_early = OV.c_order = 0;
}

// The scratch bytes of a uniform or storage binding [addr, addr+n) an overlay of this submission touches: 1 with *out
// set, 0 when none does.
static int ub_bind(VkExec *ex, uint64_t addr, uint64_t n, uint64_t align, VkDescriptorBufferInfo *out) {
    if (OV.mode <= 0 || OV.fence != ex->fence || !OV.n || addr >= OV.hi || addr + n <= OV.lo) return 0;
    uint64_t hi = addr + n;
    int newest = -1;
    for (int i = (int)OV.n; i-- > 0;)
        if (addr < OV.o[i].hi && hi > OV.o[i].lo) { newest = i; break; }
    if (newest < 0) return 0;
    OV.c_bind++;
    if (OV.o[newest].lo <= addr && OV.o[newest].hi >= hi) {
        VkDeviceSize off = OV.o[newest].off + (addr - OV.o[newest].lo);
        if (off % align == 0) {
            *out = (VkDescriptorBufferInfo){OV.o[newest].buf, off, n};
            return 1;
        }
    }
    // Merged: the bytes as of the submit call (the snapshot, else guest memory), then this submission's updates in
    // order. A transient copy, so the descriptor build skip leaves the draw after it alone (RS.volatile_). Bytes a copy
    // or a storage write of this submission produced are not in either source: counted.
    VkExecDraw *D = ex->draw;
    VkBuffer b;
    VkDeviceSize o;
    if (D->BI.cur) D->BI.cur->vol = 1;   // TOTK_BIND_INC keeps its own rule: never kept
    const uint8_t *base = vk_usnap_bytes(addr, n);
    VkMemSpan sp;
    int src = base ? 0 : vk_mem_resolve(addr, n, &sp) ? 1 : 2, mode = ub_reuse_mode();
    if (ov_foreign_hits(addr, hi)) OV.c_mixed++;
    OV.c_merged++;
    int keyed = mode && D->UPD.fence == ex->fence && D->UPD.n <= UPD_N;
    uint64_t cbres = cb_res(ex)->serial, serial = OV.o[newest].serial, ugen = vk_usnap_gen(), mgen = vk_mem_gen();
    typeof(UBR.m[0]) *e = &UBR.m[(uint32_t)((addr ^ n << 40) * 0x9E3779B97F4A7C15ull >> 56) & (UBR_N - 1)];
    if (keyed && e->cbres == cbres && e->addr == addr && e->n == n && e->serial == serial && e->src == src &&
        e->ugen == ugen && e->mgen == mgen) {
        OV.c_reused++;
        if (mode == 2) {   // the copy the reuse replaces, compared
            uint8_t *chk = scratch(ex, n, &b, &o);
            ub_merge(ex, chk, base, src, addr, n);
            UBR.check_n++;
            if (memcmp(chk, e->p, n)) {
                uint64_t d = 0, first = n;
                for (uint64_t i = 0; i < n; i++)
                    if (chk[i] != e->p[i]) d++, first = first < n ? first : i;
                UBR.diff_n++, UBR.diff_bytes += d;
                if (UBR.logged++ < 16)
                    rt_log("vk_exec: merged uniform copy reuse check: [%#llx, +%llu) from %s differs in %llu bytes, the "
                           "first at +%llu", (unsigned long long)addr, (unsigned long long)n,
                           src == 0 ? "the snapshot" : src == 1 ? "guest memory" : "nothing", (unsigned long long)d,
                           (unsigned long long)first);
            }
        }
        *out = (VkDescriptorBufferInfo){e->buf, e->off, n};
        return 1;
    }
    uint8_t *dst = scratch(ex, n, &b, &o);
    ub_merge(ex, dst, base, src, addr, n);
    if (bind_stats_on()) ub_stats(ex, addr, n, serial, src, dst);
    if (keyed) *e = (typeof(UBR.m[0])){cbres, addr, n, serial, ugen, mgen, src, b, o, dst};
    else D->RS.volatile_ = 1;   // a rebuild makes another copy, which may differ
    *out = (VkDescriptorBufferInfo){b, o, n};
    return 1;
}

// Before a binding the shader writes: overlaid updates whose copies are still pending go to the buffer first, behind a
// barrier, and the pass restarts, so the shader's writes land after them as they did when every update was copied at
// once.
static void ub_written(VkExec *ex, uint64_t addr, uint64_t n) {
    if (OV.mode <= 0 || OV.fence != ex->fence || !OV.np) return;
    for (uint32_t i = 0; i < OV.np; i++)
        if (addr < OV.p[i].dst + OV.p[i].size && OV.p[i].dst < addr + n) {
            int reopen = ex->in_pass;
            vk_exec_barrier(ex);   // records the pending copies (vk_exec_ub_flush) before its barrier
            if (reopen) vk_exec_pass_begin(ex);
            OV.c_early++;
            return;
        }
}

static void op_update_ub(VkExec *ex, const p_update_ub *u) {
    if (!u->size) return;
    VkMemSpan sp;
    if (!vk_mem_resolve(u->dst, u->size, &sp)) return warn_once(W_UB, "UpdateUniformBuffer to %#llx is not backed: dropped", (unsigned long long)u->dst);
    cb_res(ex);
    VkBuffer b;
    VkDeviceSize o;
    if (!ex->chunked && ov_on()) {
        ov_sub(ex);
        OV.c_update++;
        int here = ex->in_pass || ov_out_on();
        if (here && OV.n < OV_N && OV.np < OV_N && !ov_foreign_hits(u->dst, u->dst + u->size)) {
            uint8_t *d = scratch(ex, u->size, &b, &o);
            MX_CPY(d, u->data, u->size);
            VK_MEM_PICK(sp, u->size);
            VK_AHEAD_READ(sp, u->dst, u->size, VK_MUSE_GPU_WRITE);
            ov_add(u->dst, u->dst + u->size, b, o, &sp);
            vk_mem_gpu_wrote(&sp, u->size);
            vk_usnap_drop_ub(u->dst, u->size);
            vk_mem_count(sp.cls, VK_MUSE_GPU_WRITE, u->size);
            note_written(ex, u->dst, u->size);
            upd_note(ex, u);
            OV.c_overlaid++;
            if (!ex->in_pass) OV.c_overlaid_out++;
            return;
        }
        if (ex->in_pass) OV.c_inpass++;
        else OV.c_outside++;
        ov_retire(u->dst, u->dst + u->size);
    }
    vk_exec_barrier(ex);   // earlier draws finished with the old contents; overlaid updates' copies go first
    MX_CPY(scratch(ex, u->size, &b, &o), u->data, u->size);
    VK_MEM_PICK(sp, u->size);
    VK_AHEAD_READ(sp, u->dst, u->size, VK_MUSE_GPU_WRITE);
    VkBufferCopy cp = {o, sp.offset, u->size};
    vkCmdCopyBuffer(ex->cb, b, sp.buffer, 1, &cp);
    vk_mem_gpu_wrote(&sp, u->size);
    if (!ex->chunked) vk_usnap_drop_ub(u->dst, u->size);   // a chunk: the scan dropped it in its place
    ex->recorded++;
    vk_mem_count(sp.cls, VK_MUSE_GPU_WRITE, u->size);
    note_written(ex, u->dst, u->size);
    upd_note(ex, u);
}

// ---- bind ops

// Writes the handles of b into dst; returns the slots whose handle changed (bit i: slot b->first + i).
static uint32_t bind_handles(uint64_t *dst, int cap, const p_bind_handles *b) {
    if (b->stage < 0 || b->stage >= 6 || b->first < 0 || b->n < 0 || b->n > 32 || b->first + b->n > cap) {
        warn_once(W_BIND, "a bind of %d handles at %d of stage %d is out of range: ignored", b->n, b->first, b->stage);
        return 0;
    }
    uint32_t chg = 0;
    for (int i = 0; i < b->n; i++)
        if (dst[b->first + i] != b->h[i]) dst[b->first + i] = b->h[i], chg |= 1u << i;
    return chg;
}

// Writes n bytes at dst; 1 when they differ from what they replace.
static int put_changed(void *dst, const void *src, size_t n) {
    if (!memcmp(dst, src, n)) return 0;
    memcpy(dst, src, n);
    return 1;
}

// A write of n bytes of ex->pipe; one that changes them bumps ex->pipe_gen, so a state object bound again with the same
// values leaves the draws after it on the generation's fast path.
static void pipe_put(VkExec *ex, void *dst, const void *src, size_t n) {
    if (put_changed(dst, src, n)) ex->pipe_gen++;
}

// pipe_put of a field the pipeline key may leave out: dyn 1 says this write changes nothing gkey_fill reads
// (VkExec.pipe_dyn).
static void pipe_put_dyn(VkExec *ex, void *dst, const void *src, size_t n, int dyn) {
    if (put_changed(dst, src, n)) ex->pipe_gen++, ex->pipe_dyn += (uint64_t)dyn;
}

// The changed handle slots chg of a bind at first into a 128-bit dirty mask.
static void dirty_slots(uint64_t m[2], int first, uint32_t chg) {
    if (!chg) return;
    uint64_t c = (uint64_t)chg;
    if (first < 64) m[0] |= c << first, m[1] |= first ? c >> (64 - first) : 0;
    else m[1] |= c << (first - 64);
}

// The bind ops: writes into ex alone, so the state scan (vk_exec.c) applies them too. 1 when the op changed the bytes
// of ex->prog, ubo, ssbo, tex or img (VkExecDraw.bind_gen), so a rebind of equal values leaves bind_sig on its fast
// path. Each op marks in ex->dirt the slots whose bytes it changed and bumps ex->pipe_gen when it changed pipe
// (TOTK_BIND_INC); a rebind of the same values marks nothing.
static inline __attribute__((always_inline)) int apply_bind(VkExec *ex, uint32_t op, const void *payload) {
    int gen = 0;
    switch (op) {
    case OP_BIND_PROGRAM: {
        const p_bind_program *b = payload;
        if (ex->prog != b->prog || ex->prog_stages != b->stages || ex->prog_serial != b->serial)
            ex->dirt.prog = 1, gen = 1;
        ex->prog = b->prog, ex->prog_stages = b->stages, ex->prog_serial = b->serial;
        memcpy(ex->prog_st, b->st, sizeof ex->prog_st);
        break;
    }
    case OP_BIND_STATE: {
        const p_bind_state *b = payload;
        blend_st bs;
        switch (b->kind) {
        case 0:
            memcpy(&bs, b->bytes, sizeof bs);
            if (bs.target < 8) pipe_put(ex, &ex->pipe.blend[bs.target], &bs, sizeof bs);
            break;
        case 1: pipe_put(ex, &ex->pipe.color, b->bytes, sizeof ex->pipe.color); break;
        case 2: pipe_put(ex, &ex->pipe.chmask, b->bytes, sizeof ex->pipe.chmask); break;
        case 3: pipe_put(ex, &ex->pipe.ms, b->bytes, sizeof ex->pipe.ms); break;
        case 4: {
            poly_st p;
            memcpy(&p, b->bytes, sizeof p);
            pipe_put_dyn(ex, &ex->pipe.poly, &p, sizeof p, p.mode == ex->pipe.poly.mode);
            break;
        }
        case 5: pipe_put_dyn(ex, &ex->pipe.ds, b->bytes, sizeof ex->pipe.ds, 1); break;
        case 6: memcpy(&ex->point_size, b->bytes, sizeof ex->point_size); break;   // a support input: compared per draw
        }
        break;
    }
    case OP_BIND_VATTR: {
        const p_bind_vattr *b = payload;
        if (b->first < 0 || b->n < 0 || b->first + b->n > 16) break;
        uint32_t v[16] = {0};   // MNG: the new list replaces the old one
        MX_CPY(&v[b->first], b->st, sizeof(uint32_t) * (size_t)b->n);
        if (put_changed(ex->pipe.vattr, v, sizeof v)) ex->pipe_gen++, ex->ans_ok &= (uint8_t)~1u;
        break;
    }
    case OP_BIND_VSTREAM: {
        const p_bind_vstream *b = payload;
        if (b->first < 0 || b->n < 0 || b->first + b->n > 16) break;
        vs_st v[16];
        memset(v, 0, sizeof v);
        MX_CPY(&v[b->first], b->st, sizeof(vs_st) * (size_t)b->n);
        pipe_put(ex, ex->pipe.vstream, v, sizeof v);
        break;
    }
    case OP_BIND_VBUF: {
        const p_bind_vbuf *b = payload;
        if (b->first < 0 || b->n < 0 || b->first + b->n > 16) break;
        for (int i = 0; i < b->n; i++)
            if (put_changed(&ex->vbuf[b->first + i], &b->r[i], sizeof(NVNbufferRange))) ex->dirt.vbuf |= 1u << (b->first + i);
        break;
    }
    case OP_BIND_UBO: {
        const p_bind_buf *b = payload;
        if (b->stage >= 0 && b->stage < 6 && b->index >= 0 && b->index < 18 &&
            put_changed(&ex->ubo[b->stage][b->index], b, sizeof *b))
            ex->dirt.ubo[b->stage] |= 1u << b->index, gen = 1;
        break;
    }
    case OP_BIND_SSBO: {
        const p_bind_buf *b = payload;
        if (b->stage >= 0 && b->stage < 6 && b->index >= 0 && b->index < 16 &&
            put_changed(&ex->ssbo[b->stage][b->index], b, sizeof *b))
            ex->dirt.ssbo[b->stage] |= 1u << b->index, gen = 1;
        break;
    }
    case OP_BIND_TEX: {
        const p_bind_handles *b = payload;
        uint32_t chg = bind_handles(b->stage >= 0 && b->stage < 6 ? ex->tex[b->stage] : NULL, 128, b);
        if (chg) {
            dirty_slots(ex->dirt.tex[b->stage], b->first, chg), gen = 1;
            ex->tex_serial++;
            if (b->stage == NVN_STAGE_FS) ex->fs_tex_serial++;
        }
        break;
    }
    case OP_BIND_SAMP: {   // not read by the bind path: a texture handle carries its sampler id (h >> 20)
        const p_bind_handles *b = payload;
        bind_handles(b->stage >= 0 && b->stage < 6 ? ex->samp[b->stage] : NULL, 128, b);
        break;
    }
    case OP_BIND_IMG: {
        const p_bind_handles *b = payload;
        uint32_t chg = bind_handles(b->stage >= 0 && b->stage < 6 ? ex->img[b->stage] : NULL, 32, b);
        if (chg) ex->dirt.img[b->stage] |= chg << b->first, gen = 1, ex->tex_serial++;
        break;
    }
    default: rt_fatal("vk: op %s is not a bind op", nvn_op_name(op));
    }
    return gen;
}

int vk_exec_bind(VkExec *ex, uint32_t op, const void *payload) {
    return apply_bind(ex, op, payload);
}

// With run (sequential replay), a run of draws and binds inside an open pass needs neither vk_exec.c walk's dispatch nor
// its split check (maybe_split splits only between passes), so it goes on here until a record leaves the pass closed.
// Each record still gets its own handler and counters. Any other op, and a malformed header, go back to walk, which
// follows calls and jumps and reports corrupt records.
const op_hdr *vk_exec_op_draw(VkExec *ex, const op_hdr *h, int run) {
    VkExecDraw *D = ex->draw ? ex->draw : draw_new(ex);
    const op_hdr *last = NULL;
    for (;;) {
        uint32_t op = h->op;
        const void *payload = nvn_op_payload(h);
        switch (op) {
        case OP_BIND_PROGRAM: case OP_BIND_STATE: case OP_BIND_VATTR: case OP_BIND_VSTREAM: case OP_BIND_VBUF:
        case OP_BIND_UBO: case OP_BIND_SSBO: case OP_BIND_TEX: case OP_BIND_SAMP: case OP_BIND_IMG:
            if (op == OP_BIND_UBO && !ex->chunked) ub_cursor(ex, payload);   // TOTK_USNAP_BINDS
            if (apply_bind(ex, op, payload)) {
                D->bind_gen++;
                // The stage is the payload's first field for the slot ops (p_bind_buf, p_bind_handles)
                if (op == OP_BIND_UBO || op == OP_BIND_SSBO || op == OP_BIND_TEX || op == OP_BIND_IMG) {
                    int32_t st;
                    memcpy(&st, payload, sizeof st);
                    if (st == NVN_STAGE_FS) D->fs_gen++;
                }
            }
            break;
        case OP_UPDATE_UB: op_update_ub(ex, payload); break;
        case OP_DRAW:
            if (ex->rb_pending && !ex->in_pass && !ex->clear_pending) vk_exec_readback_split(ex);
            ex->fr.draws_seen++, ex->split_draws++;
            op_draw(ex, payload);
            break;
        case OP_DRAW_IDX:
            if (ex->rb_pending && !ex->in_pass && !ex->clear_pending) vk_exec_readback_split(ex);
            ex->fr.draws_seen++, ex->split_draws++;
            op_draw_idx(ex, payload);
            break;
        case OP_DISPATCH: {
            const p_dispatch *d = payload;
            if (ex->rb_pending && !ex->in_pass && (d->x > 1 || d->y > 1 || d->z > 1)) vk_exec_readback_split(ex);
            ex->fr.dispatches++, ex->split_draws++;
            op_dispatch(ex, payload);
            break;
        }
        case OP_DRAW_IDX_IND:
            if (ex->rb_pending && !ex->in_pass && !ex->clear_pending) vk_exec_readback_split(ex);
            ex->fr.draws_seen++, ex->split_draws++;
            op_draw_idx_ind(ex, payload);
            break;
        case OP_DISPATCH_IND:
            if (ex->rb_pending && !ex->in_pass) vk_exec_readback_split(ex);
            ex->fr.dispatches++, ex->split_draws++;
            op_dispatch_ind(ex, payload);
            break;
        default:
            if (last) return last;
            rt_fatal("vk: op %s is not a draw op", nvn_op_name(op));
        }
        if (!run || !ex->in_pass) return h;
        last = h;
        h = nvn_op_next(h);
        if (h->size < sizeof *h || (h->size & 7)) return last;
    }
}

// The last executed list's draws as " <position banks>/<changed banks>:<draws>" (bit n: cn), for TOTK_MV_CHECK's lines.
const char *vk_mvobj_frame_masks(void) { return fm_last; }
