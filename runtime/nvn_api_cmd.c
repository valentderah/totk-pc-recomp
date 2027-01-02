// NVN front end, command-buffer slice: command buffers, their memory, recording
// as op records (nvn_obj.h), recording copies behind command handles, and the submit-time resolution of deferred binds
// (nvn_submit_prepare, called by nvnQueueSubmitCommands in nvn_api_core.c). Ported from MacNativeGames
// games/totk/third_party/d2r_gfx/gfx/nvn/hle_nvn.c @ b75be8cf (MIT, Copyright (c) 2026 jhaizhou; origin d2r-mobile),
// lines 647-1062, 1261-1286, 1486-1760 and 1975-1990, and the *Deferred and memory-callback entry points of
// totk_nvn_ext.c in the same directory. Metal, mach, the translation thread, Apple diagnostics, the per-frame
// statistics and the copy marks in control memory dropped; the texture pin sweep replaced by counting (texture pins).
//
// Records are written into a growable host buffer per command buffer, never into the game's command memory: games hand
// the same command memory to several command buffers recording at once (budgeted for real NVN encodings), and our
// records are larger. The game's command and control memory is accounted only. EndRecording copies the finished
// recording into host memory, or with TOTK_ENDHAND hands the recording buffer itself over (hand_over); the handle is
// that copy (a flat OP_BEGIN ... OP_END sequence) and lives until the game adds the same control memory again.
// CallCommands and CopyCommands inline the called recording, so copies hold no OP_CALL or OP_JUMP, except the calls
// TOTK_MAINCOPY makes by reference (inline_recording).
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "nvn_hmap.h"
#include "platform/platform.h"

#define CMD_MAGIC MAGIC('C', 'M', 'D', 'B')
#define COPY_MAGIC 0x59504f43444d43ull     // "CMDCOPY": prefix of a live recording copy
#define COPY_CANARY 0x4b4c42594f504f43ull   // "COPYBLK": copy_prefix.canary from copy_finish until the block is freed
#define COPY_FREED 0x44454552465f4b42ull    // copy_prefix.canary of a block copy_unref gave back
#define OP_RESERVE 24                       // room always kept at the end of the recording buffer
#define MIN_COMMAND_SIZE 512                // NVN_DEVICE_INFO_COMMAND_BUFFER_MIN_COMMAND_SIZE (nvn_api_core.c devinfo)
#define MIN_CONTROL_SIZE 256                // NVN_DEVICE_INFO_COMMAND_BUFFER_MIN_CONTROL_SIZE
#define CTL_PER_RECORDING 64                // control memory one recording is reported to use
#define CTL_PER_CALL 24                     // control memory one called handle is reported to use (CallCommands)
#define COPY_PAGE_SHIFT 16                  // recording copy index granularity (release_copies)
// TOTK_MAINCOPY calls by reference (inline_recording): the deepest nesting of OP_CALL a copy may reach (the replay's
// walks stop or end the game at 8, vk_exec.c CALL_DEPTH), and the least body a called recording needs to go by
// reference: below it the copy costs less than the ref, the record and the list entry.
#define CALL_LIMIT 4
#define CALL_MIN_BYTES 256

static cmd_t *cmd_of(const Cpu *c) { return arg_p(c, 0); }

// ---------- memory callbacks
// NVN calls the game's memory callback when a recording needs command or control memory and none is left. Records
// live in host memory here, so the callback is called only where the hardware certainly would: a recording starts
// without any command memory, or ends without any control memory. It runs on the calling guest thread through
// rt_call; whatever memory it adds is accounted. Set{Command,Control}MemoryCallbackEnabled(false) suppress it.
enum { CB_NO_COMMAND = 1, CB_NO_CONTROL = 2 };
static PlatMutex cb_lock = PLAT_MUTEX_INIT;
static nvn_hmap cb_off = {.klen = 8};       // command buffer -> disabled callback kinds | 0x100

static unsigned cb_disabled(const cmd_t *o) {
    plat_mutex_lock_shared(&cb_lock);
    uintptr_t v = (uintptr_t)nvn_hm_get(&cb_off, &o);
    plat_mutex_unlock_shared(&cb_lock);
    return (unsigned)v & 0xff;
}

static void cb_set_disabled(const cmd_t *o, unsigned kind, int disabled) {
    plat_mutex_lock(&cb_lock);
    unsigned v = (unsigned)(uintptr_t)nvn_hm_get(&cb_off, &o) & 0xff;
    v = disabled ? v | kind : v & ~kind;
    if (v) nvn_hm_put(&cb_off, &o, (void *)(uintptr_t)(v | 0x100));
    else nvn_hm_del(&cb_off, &o);
    plat_mutex_unlock(&cb_lock);
}

static void memory_event(Cpu *c, cmd_t *o, int event, uint64_t min) {
    if (!o->cb || (cb_disabled(o) & (event == NVN_COMMAND_BUFFER_MEMORY_EVENT_OUT_OF_COMMAND_MEMORY ? CB_NO_COMMAND
                                                                                                     : CB_NO_CONTROL)))
        return;
    NVN_LOG("command buffer %p: memory callback %p (%s memory, %llu bytes)", (void *)o, (void *)o->cb,
            event == NVN_COMMAND_BUFFER_MEMORY_EVENT_OUT_OF_COMMAND_MEMORY ? "command" : "control",
            (unsigned long long)min);
    rt_call(c, (uint64_t)(uintptr_t)o->cb, 4, (uint64_t)(uintptr_t)o, (uint64_t)event, min,
            (uint64_t)(uintptr_t)o->cb_data);
}

// ---------- recording buffer
static void put_hdr(uint8_t *p, uint32_t op, uint32_t size) {
    op_hdr h = {op, size};
    memcpy(p, &h, sizeof h);
}

// 1.4.3 initializes and finalizes command buffers about 2000 times a second while a scene loads and several times a
// frame in play, and its two largest per-frame recordings take 1-2 MiB. Freeing the recording buffer at Finalize made
// every new recording grow again from 64 KiB through up to five reallocations and copies, the last ones fresh 1-2 MiB
// blocks the heap takes from the system: new commit and zero-filled pages twice a frame. Those growths were most of the
// process's new commit requests, so when the system ran short for a moment (a Depths load at render scale 200 on 16 GB)
// a 1 MiB growth was the allocation that failed. Finalized buffers therefore wait in a small pool for the next
// recording, and a failed allocation waits for memory instead of ending the game (realloc_wait).
#define POOL_SLOTS 16
#define POOL_MAX_BYTES ((size_t)4 << 20)   // a larger buffer (a recording that inlined a big one) goes back to the heap
static PlatMutex pool_lock = PLAT_MUTEX_INIT;
static struct { uint8_t *p; size_t size; } pool[POOL_SLOTS];
static uint32_t npool;

// TOTK_ENDHAND (hand_over): while the switch is set, every recording buffer keeps its first rec_off bytes free, so the
// buffer can become a recording copy as it stands, with the copy's prefix in front of the records. While the buffer is
// a command buffer's, those bytes hold a rec_tag naming the owner: a buffer whose tag names another object (a game
// that copied the command buffer object, which NVN does not allow, and whose other copy handed the buffer over or
// finalized it) is never written, grown or pooled through this object (seg_owned). rec_off is 0 with the switch off,
// and no tag is read or written then.
static size_t rec_off;
typedef struct { uint64_t magic; uintptr_t owner; } rec_tag;
#define REC_TAG 0x4655424345524448ull   // "HDRECBUF"

static void seg_stamp(cmd_t *o) {
    if (!rec_off) return;
    rec_tag t = {REC_TAG, (uintptr_t)o};
    memcpy(o->seg, &t, sizeof t);
}

static int seg_owned(const cmd_t *o) {
    if (!rec_off || !o->seg) return 1;
    rec_tag t;
    memcpy(&t, o->seg, sizeof t);
    return t.magic == REC_TAG && t.owner == (uintptr_t)o;
}

// The largest pooled buffer and its size, or NULL: the largest, so the big per-frame recordings stop growing once the
// pool holds enough buffers of their size.
static uint8_t *pool_take(size_t *size) {
    uint8_t *p = NULL;
    plat_mutex_lock(&pool_lock);
    if (npool) {
        uint32_t best = 0;
        for (uint32_t i = 1; i < npool; i++)
            if (pool[i].size > pool[best].size) best = i;
        p = pool[best].p;
        *size = pool[best].size;
        pool[best] = pool[--npool];
    }
    plat_mutex_unlock(&pool_lock);
    return p;
}

// The smallest pooled buffer of min to 2 * min bytes and its size, or NULL: the buffer that replaces one EndRecording
// handed over (hand_over), of the size the command buffer's recordings grew to, without taking a large buffer from a
// command buffer that records large ones.
static uint8_t *pool_take_fit(size_t min, size_t *size) {
    uint8_t *p = NULL;
    plat_mutex_lock(&pool_lock);
    uint32_t best = POOL_SLOTS;
    for (uint32_t i = 0; i < npool; i++)
        if (pool[i].size >= min && pool[i].size / 2 <= min && (best == POOL_SLOTS || pool[i].size < pool[best].size))
            best = i;
    if (best < POOL_SLOTS) {
        p = pool[best].p;
        *size = pool[best].size;
        pool[best] = pool[--npool];
    }
    plat_mutex_unlock(&pool_lock);
    return p;
}

// Keeps a finalized buffer when the pool has room or holds a smaller one (which is freed instead). A pooled buffer has
// no owner: its tag is cleared.
static void pool_put(uint8_t *p, size_t size) {
    if (!p) return;
    if (rec_off) memset(p, 0, sizeof(rec_tag));
    if (size <= POOL_MAX_BYTES) {
        plat_mutex_lock(&pool_lock);
        if (npool < POOL_SLOTS) {
            pool[npool].p = p;
            pool[npool++].size = size;
            p = NULL;
        } else {
            uint32_t small = 0;
            for (uint32_t i = 1; i < npool; i++)
                if (pool[i].size < pool[small].size) small = i;
            if (pool[small].size < size) {
                uint8_t *drop = pool[small].p;
                pool[small].p = p;
                pool[small].size = size;
                p = drop;
            }
        }
        plat_mutex_unlock(&pool_lock);
    }
    free(p);
}

static void pool_drain(void) {
    plat_mutex_lock(&pool_lock);
    while (npool) free(pool[--npool].p);
    plat_mutex_unlock(&pool_lock);
}

// realloc that waits out a short commit shortage: Windows refuses commit beyond the current limit while it grows a
// system-managed page file, so the same request succeeds a moment later, and a stall of some frames is better than
// ending the game. Frees the pooled buffers first. NULL only after about 30 s without memory; the caller ends the game.
// Never called with a lock held.
static void big_drain(void);

static void *realloc_wait(void *old, size_t n, const char *what) {
    void *p = realloc(old, n);
    if (p) return p;
    pool_drain();
    big_drain();
    rt_oom_request();   // the Vulkan back end gives memory back at its next submit (oom.c)
    static uint32_t reports;
    int report = __atomic_fetch_add(&reports, 1, __ATOMIC_RELAXED) < 8;
    if (report) {
        double proc, used, limit;
        plat_commit_info(&proc, &used, &limit);
        rt_log("nvn: %s of %zu bytes failed (memory commit: this process %.0f MB, the system %.0f of %.0f MB); waiting "
               "for memory", what, n, proc, used, limit);
    }
    uint64_t t0 = plat_now_ms();
    while (plat_now_ms() - t0 < 30000) {
        plat_sleep_ms(10);
        if ((p = realloc(old, n))) {
            if (report)
                rt_log("nvn: %s of %zu bytes succeeded after %llu ms", what, n,
                       (unsigned long long)(plat_now_ms() - t0));
            return p;
        }
    }
    return NULL;
}

static void endhand_init(void);

static void cmd_reserve(cmd_t *o, size_t need) {
    if (o->seg && o->cur + need + OP_RESERVE <= o->end) return;
    int fresh = !o->seg;
    if (fresh) {   // the first record since Initialize: a pooled buffer when one waits
        endhand_init();   // rec_off is known before any buffer holds records
        size_t size = 0;
        uint8_t *p = pool_take(&size);
        if (p) {
            o->seg = p;
            o->cur = p + rec_off;
            o->end = p + size;
            seg_stamp(o);
            if (o->cur + need + OP_RESERVE <= o->end) return;
            fresh = 0;
        }
    }
    size_t used = o->seg ? (size_t)(o->cur - o->seg) : rec_off;
    size_t cap = o->seg ? (size_t)(o->end - o->seg) : 0;
    if (!cap) cap = 64 << 10;
    while (used + need + OP_RESERVE > cap) cap *= 2;
    uint8_t *b = realloc_wait(o->seg, cap, "command recording buffer");
    // Still failing after the wait: the system has no commit left (the fatal report states it), or seg is no block of
    // ours: a command buffer object the game overwrote or copied shows a wrong magic or more used than its old size.
    if (!b)
        rt_fatal("nvn: command recording buffer of %zu bytes (command buffer %p, magic %#x, buffer %p of %zu bytes, %zu "
                 "used, %zu asked)", cap, (void *)o, o->magic, (void *)o->seg, o->seg ? (size_t)(o->end - o->seg) : 0,
                 used, need);
    o->seg = b;
    o->cur = b + used;
    o->end = b + cap;
    if (fresh) seg_stamp(o);   // a grown buffer keeps its tag
}

// Space for one record (header included); the header's op is filled by the caller.
static uint8_t *cmd_alloc(cmd_t *o, uint32_t size) {
    size = (size + 7) & ~7u;
    cmd_reserve(o, size);
    uint8_t *p = o->cur;
    o->cur += size;
    o->cmd_used += size;
    o->hw_used += size;
    o->last_rec = size;
    put_hdr(p, 0, size);
    return p;
}

// The game sums nvnCommandBufferGetCommandMemoryUsed over recordings to size resource heaps, so usage must be what the
// real NVN push-buffer encoding takes, not our record size. Known encodings (Maxwell methods, from a real recording):
// DrawElements 12 words, DrawElementsBaseVertex 11, BindVertexAttribState 1+16, BindVertexStreamState 16+n,
// BindVertexBuffer 6 words each.
static void hw_fix(cmd_t *o, size_t bytes) {
    o->hw_used += bytes;
    o->hw_used -= o->last_rec;
    o->last_rec = bytes;
}

// A zeroed payload of one record.
static void *rec(cmd_t *o, uint32_t op, size_t payload) {
    uint32_t sz = (uint32_t)((8 + payload + 7) & ~(size_t)7);
    uint8_t *p = cmd_alloc(o, sz);
    put_hdr(p, op, sz);
    memset(p + 8, 0, sz - 8);
    return p + 8;
}
#define REC(o, OP, T) ((T *)rec((o), (OP), sizeof(T)))
// Array-carrying binds take the prefix fields plus n elements; the replay reads only the first n.
#define RECN(o, OP, T, ARR, N) ((T *)rec((o), (OP), offsetof(T, ARR) + sizeof(((T *)0)->ARR[0]) * (size_t)(N)))

static void copy_view(view_t *dst, uint8_t *has, const NVNtextureView *v) {
    *has = v != NULL;
    if (v) *dst = *(const view_t *)v;
}

// ---------- texture pins
// Recordings refer to textures by pointer, but the game may finalize or reuse an NVNtexture after recording and before
// the submit (NVN itself captured only GPU state). Records therefore point at an immutable host copy per texture
// initialization (tex_t.serial). The game initializes its transient targets again every frame, about 29 new serials a
// frame on 1.4.3, so copies kept for the run grew the heap by about 44 MiB per minute of play, standing still too, until
// the commit limit ended the game after a few hours. A copy is freed once nothing can read it any more:
// - refs counts the recording copies whose ops name it: live ones, released ones a queued submission still reads, and
//   per-submission clones (pin_refs, at copy_finish and wherever such a copy is freed or cloned);
// - a recording in progress holds pins no copy counts yet, through its own tex_pin calls and through ops inlined from a
//   copy that was released since: a pin goes only NVN_PIN_AGE submits after its last tex_pin and after refs fell to 0;
// - the replay's current render targets carry over to later submissions and are compared by pointer (vk_exec.c set_rt),
//   so a freed address reused by a new pin would read as the same target: nvn_pins_sweep runs between submissions on
//   the thread that replays them and keeps the pins it is given.
// MacNativeGames hit the same growth (3.16 million copies, 405 MB after 27 minutes) and marks pins by walking every live
// recording each window (hle_nvn.c pin_scan); counting at copy and release walks each copy's ops once more, when it is
// freed. TOTK_PIN_SWEEP=0 keeps every copy.
typedef struct {
    tex_t t;              // first: ops hold pins as tex_t pointers
    uint64_t last_use;    // nsubmits at the last tex_pin or the last drop of refs
    uint32_t refs;
    uint8_t queued;       // in pin_q
} pin_t;
_Static_assert(offsetof(pin_t, t) == 0, "ops hold pins as tex_t pointers");
typedef struct { pin_t *p; uint64_t at; } pin_due;
static PlatMutex pin_lock = PLAT_MUTEX_INIT;   // lock order: copy_lock, then pin_lock
static nvn_hmap pins = {.klen = 8};         // serial -> pin_t
static pin_due *pin_q;                      // pins with no counted copy, oldest first: [pin_qh, pin_qn)
static size_t pin_qh, pin_qn, pin_qcap;
static uint64_t pins_live, pins_freed;
static uint64_t nsubmits;                   // QueueSubmitCommands calls so far

static void pin_queue(pin_t *p, uint64_t at) {   // pin_lock held
    if (p->queued) return;
    if (pin_qh && pin_qh * 2 >= pin_qn) {
        memmove(pin_q, pin_q + pin_qh, sizeof *pin_q * (pin_qn - pin_qh));
        pin_qn -= pin_qh, pin_qh = 0;
    }
    if (pin_qn == pin_qcap) {
        pin_qcap = pin_qcap ? pin_qcap * 2 : 4096;
        if (!(pin_q = realloc(pin_q, sizeof *pin_q * pin_qcap))) rt_fatal("nvn: out of memory (texture pin queue)");
    }
    pin_q[pin_qn++] = (pin_due){p, at};
    p->queued = 1;
}

static const tex_t *tex_pin(const NVNtexture *nt) {
    const tex_t *t = (const tex_t *)nt;
    if (!t) return NULL;
    uint64_t serial = t->serial;
    if (!serial) rt_fatal("nvn: a recording references the uninitialized texture object %p", (const void *)t);
    uint64_t now = __atomic_load_n(&nsubmits, __ATOMIC_RELAXED);
    plat_mutex_lock_shared(&pin_lock);   // nvn_pins_sweep frees under the exclusive lock
    pin_t *r = nvn_hm_get(&pins, &serial);
    if (r) __atomic_store_n(&r->last_use, now, __ATOMIC_RELAXED);
    plat_mutex_unlock_shared(&pin_lock);
    if (r) return &r->t;
    plat_mutex_lock(&pin_lock);
    r = nvn_hm_get(&pins, &serial);
    if (!r) {
        if (!(r = malloc(sizeof *r))) rt_fatal("nvn: texture pin copy");
        *r = (pin_t){.t = *t};
        nvn_hm_put(&pins, &serial, r);
        pins_live++;
        pin_queue(r, now);   // freed like any other if no copy ever names it
    }
    __atomic_store_n(&r->last_use, now, __ATOMIC_RELAXED);
    plat_mutex_unlock(&pin_lock);
    return &r->t;
}

// The pins an op's payload names, into out (at most 9); returns how many.
static int op_pins(uint32_t op, const void *a, const tex_t *out[9]) {
    int k = 0;
    switch (op) {
    case OP_SET_RT: {
        const p_set_rt *r = a;
        int n = r->n < 0 ? 0 : r->n > 8 ? 8 : r->n;
        for (int i = 0; i < n; i++)
            if (r->color[i]) out[k++] = r->color[i];
        if (r->depth) out[k++] = r->depth;
        break;
    }
    case OP_COPY_B2T: case OP_COPY_T2B:
        if (((const p_copy_b2t *)a)->tex) out[k++] = ((const p_copy_b2t *)a)->tex;
        break;
    case OP_CLEAR_TEX:
        if (((const p_clear_tex *)a)->tex) out[k++] = ((const p_clear_tex *)a)->tex;
        break;
    case OP_COPY_T2T: {
        const p_copy_t2t *c = a;
        if (c->src) out[k++] = c->src;
        if (c->dst) out[k++] = c->dst;
        break;
    }
    default: break;
    }
    return k;
}

static void pin_ref(const tex_t *t, int delta, uint64_t now) {
    pin_t *p = (pin_t *)(uintptr_t)t;
    if (delta > 0) {
        __atomic_add_fetch(&p->refs, 1, __ATOMIC_RELAXED);
        return;
    }
    __atomic_store_n(&p->last_use, now, __ATOMIC_RELAXED);
    if (__atomic_sub_fetch(&p->refs, 1, __ATOMIC_ACQ_REL)) return;
    plat_mutex_lock(&pin_lock);
    pin_queue(p, now);
    plat_mutex_unlock(&pin_lock);
}

// Counts (delta 1) or uncounts (-1) the pins named by the copy at handle, OP_BEGIN to OP_END; returns how many.
static uint32_t pin_refs(const uint8_t *copy, int delta) {
    uint64_t now = __atomic_load_n(&nsubmits, __ATOMIC_RELAXED);
    uint32_t n = 0;
    for (const op_hdr *h = nvn_op_first((uintptr_t)copy); h->op != OP_END; h = nvn_op_next(h)) {
        const tex_t *p[9];
        int k = op_pins(h->op, nvn_op_payload(h), p);
        for (int i = 0; i < k; i++) pin_ref(p[i], delta, now);
        n += (uint32_t)k;
    }
    return n;
}

void nvn_pins_sweep(uint64_t now, const tex_t *const *keep, int nkeep) {
    if (now < NVN_PIN_AGE) return;
    static int on = -1;
    if (on < 0) {
        const char *s = cfg_get("TOTK_PIN_SWEEP");
        on = !(s && !strcmp(s, "0"));
        if (!on) rt_log("nvn: TOTK_PIN_SWEEP=0: texture pin copies are kept for the run (the heap grows in long sessions)");
    }
    if (!on) return;
    static uint64_t logged;
    plat_mutex_lock(&pin_lock);
    for (int budget = 1024; pin_qh < pin_qn && budget; budget--) {
        pin_due d = pin_q[pin_qh];
        if (d.at > now - NVN_PIN_AGE) break;
        pin_qh++;
        pin_t *p = d.p;
        p->queued = 0;
        if (__atomic_load_n(&p->refs, __ATOMIC_ACQUIRE)) continue;   // queued again when the count falls to 0
        uint64_t last = __atomic_load_n(&p->last_use, __ATOMIC_RELAXED);
        int kept = 0;
        for (int i = 0; i < nkeep; i++) kept |= keep[i] == &p->t;
        if (kept || last > now - NVN_PIN_AGE) {
            pin_queue(p, kept ? now : last);
            continue;
        }
        nvn_hm_del(&pins, &p->t.serial);
        free(p);
        pins_live--, pins_freed++;
    }
    if (now / 7200 != logged) {
        logged = now / 7200;
        rt_log("nvn: texture pins at submit %llu: %llu live, %llu waiting, %llu freed so far", (unsigned long long)now,
               (unsigned long long)pins_live, (unsigned long long)(pin_qn - pin_qh), (unsigned long long)pins_freed);
    }
    plat_mutex_unlock(&pin_lock);
}

void nvn_pins_stats(uint64_t *live, uint64_t *freed) {
    plat_mutex_lock_shared(&pin_lock);
    *live = pins_live, *freed = pins_freed;
    plat_mutex_unlock_shared(&pin_lock);
}

// ---------- recording copies
// A handle points just past a copy_prefix. Copies are indexed by the 64 KiB block of their control-memory position, so
// adding control memory again releases the copies recorded there without walking every live copy. 4 KiB pages cost
// about 500 lookups per AddControlMemory under the exclusive lock (1.4.3 field: 53 calls a frame, 2 MiB ranges, 3.7
// copies per page), and the recording threads waited on it.
// deferred: 0 unknown, 1 none, 2 some; pins: texture pins its ops name, counted in their refs; pin_v: those pins, in
// record order, or NULL (then pin_refs walks the records); cap: bytes of the block from the large-block cache
// (copy_block), 0 for a plain heap block; hw: the recording's command memory as the real driver counts it (set at
// EndRecording), what CopyCommands of it adds to nvnCommandBufferGetCommandMemoryUsed (inline_recording); fsync: 1 when
// the records hold an OP_FENCE_SYNC (copy_finish), which nvn_submit_fence_syncs signals at submit.
// Calls by reference (TOTK_MAINCOPY, inline_recording): refs counts who holds the copy: 1 for its owner (the live map,
// then the zombie or dead list) and 1 per OP_CALL record naming it, in another copy or in a recording in progress; the
// block is freed when it falls to 0 (copy_unref). calls/call_v: the copies this one's OP_CALL records name, one entry
// per record, each holding one of their refs; depth: how deep its calls nest (0 without OP_CALL); has_def: its records
// hold a deferred bind, which nvn_submit_prepare writes into the copy at every submit. canary: COPY_CANARY while the
// block is a copy, COPY_FREED once copy_unref gave it back (magic drops to 0 already when the copy is retired, while
// OP_CALL records may still name it); sum: TOTK_MAINCOPY=check's hash of the records, taken at the first call by
// reference (0 before); seen_at: the submission whose OP_CALL records named it last (maincopy_submit).
// A copy EndRecording made of the recording buffer itself (TOTK_ENDHAND, hand_over) has HAND_BIT set in cap, with the
// buffer's size below it: the block goes back to the recording buffer pool, not to the heap or the large-block cache
// (copy_block_free). hsum: TOTK_ENDHAND=check's hash of such a copy's records at EndRecording (hand_sum), 0 otherwise.
#define HAND_BIT ((uint64_t)1 << 63)
#define SUB_TAG_SHIFT 30
#define SUB_VAL_MASK ((1u << SUB_TAG_SHIFT) - 1u)
#define SUBIDX_INLINE_UBOS 2u
enum { SUB_UBO = 0, SUB_CALL = 1, SUB_DEF = 2 };
typedef struct copy_prefix {
    uint64_t magic, bytes, made_at, used_at, deferred, pins, cap, hw, fsync, refs, calls, depth, has_def;
    uint64_t canary, sum, seen_at, hsum;
    const tex_t **pin_v;
    struct copy_prefix **call_v;
    p_bind_buf *ubo_v;
    uint32_t *sub_v;
    uint32_t ubo_n, sub_n, sub_ok, sub_pad_;
    p_bind_buf ubo_in[SUBIDX_INLINE_UBOS];
} copy_prefix;
_Static_assert(sizeof(copy_prefix) % 8 == 0, "records stay 8-byte aligned");
typedef struct { uintptr_t lo, hi; uint8_t *copy; } cmd_copy;
typedef struct { cmd_copy *v; uint32_t n, cap; } copy_bucket;
static PlatMutex copy_lock = PLAT_MUTEX_INIT;    // guards the two maps, the counters and every prefix
static nvn_hmap copy_pages = {.klen = 8};   // page -> copy_bucket
static nvn_hmap copy_live = {.klen = 8};    // handle -> copy_prefix of a live copy
static uint64_t ncopies, copy_bytes, copies_made;
static int fence_sync_recorded;   // 1 once nvnCommandBufferFenceSync recorded an op (never set by the game itself)
// Asynchronous replay: copies released by the game, and per-submission clones, that a queued submission still reads.
// Freed once gfx_replayed_submits() reaches their used_at. Empty with synchronous replay.
static copy_prefix **zombies;
static uint32_t nzombies, cap_zombies;

static void big_drain(void);

// copy_lock held. Never sleep or wait for replay to advance while growing an index (xc2-recomp c8641e0, MIT).
static void *copy_resize(void *old, uint32_t count, size_t stride) {
    if (!count || stride > SIZE_MAX / count) rt_fatal("nvn: recording index capacity overflow");
    void *p = realloc(old, count * stride);
    if (!p) {
        big_drain();
        p = realloc(old, count * stride);
        if (!p) rt_fatal("nvn: out of memory (recording index)");
    }
    return p;
}

static void copy_reserve_entry(nvn_hmap *map) {
    if (nvn_hm_reserve_one(map)) return;
    big_drain();
    if (!nvn_hm_reserve_one(map)) rt_fatal("nvn: out of memory (recording map)");
}

static void zombie_add(copy_prefix *pf) {   // copy_lock held
    if (nzombies == cap_zombies) {
        uint32_t cap = cap_zombies ? cap_zombies * 2 : 64;
        zombies = copy_resize(zombies, cap, sizeof *zombies);
        cap_zombies = cap;
    }
    zombies[nzombies++] = pf;
}

// Blocks of large copies are kept for the next ones. 1.4.3 makes two copies of 0.5-2 MiB a frame (the per-frame
// recordings that inline many others); above the heap's direct-allocation threshold (about 512 KiB) every malloc mapped
// fresh zero-filled pages and every free unmapped them, so the copy ran at half the speed of a small one and the free
// held copy_lock for tens of microseconds. A block is reused for a copy that fills at least half of it.
#define BIG_MIN ((size_t)256 << 10)        // smaller blocks come from the heap and go back to it
#define BIG_MAX ((size_t)16 << 20)         // a larger block is never kept
#define BIG_SLOTS 8
static PlatMutex big_lock = PLAT_MUTEX_INIT;   // lock order: copy_lock, then big_lock
static struct { copy_prefix *p; size_t cap; } big[BIG_SLOTS];
static uint32_t nbig;

static void big_drain(void) {
    plat_mutex_lock(&big_lock);
    while (nbig) free(big[--nbig].p);
    plat_mutex_unlock(&big_lock);
}

// A block for a copy of n bytes after its prefix; prefix.cap says where it goes back (copy_block_free). wait: a failed
// allocation waits for memory (realloc_wait), which is never done with a lock held; else it ends the game at once.
static copy_prefix *copy_block(size_t n, int wait, const char *what) {
    size_t total = sizeof(copy_prefix) + n, cap = 0;
    copy_prefix *pf = NULL;
    if (total >= BIG_MIN && total <= BIG_MAX) {
        plat_mutex_lock(&big_lock);
        uint32_t best = BIG_SLOTS;
        for (uint32_t i = 0; i < nbig; i++)
            if (big[i].cap >= total && big[i].cap / 2 <= total && (best == BIG_SLOTS || big[i].cap < big[best].cap))
                best = i;
        if (best < BIG_SLOTS) {
            pf = big[best].p;
            cap = big[best].cap;
            big[best] = big[--nbig];
        }
        plat_mutex_unlock(&big_lock);
        if (!pf) cap = (total + total / 8 + 0xffff) & ~(size_t)0xffff;   // room for the next frame's slightly larger one
    }
    if (!pf) pf = wait ? realloc_wait(NULL, cap ? cap : total, what) : malloc(cap ? cap : total);
    if (!pf) rt_fatal("nvn: %s allocation (%zu bytes)", what, cap ? cap : total);
    pf->cap = cap;
    return pf;
}

static void hand_verify(const copy_prefix *pf, const char *where);

static void copy_block_free(copy_prefix *pf) {
    size_t cap = pf->cap;
    if (cap & HAND_BIT) {   // a recording buffer EndRecording handed over: back to the recording buffer pool
        if (nvn_endhand_checking) hand_verify(pf, "free");
        pool_put((uint8_t *)pf, (size_t)(cap & ~HAND_BIT));
        return;
    }
    if (cap) {
        plat_mutex_lock(&big_lock);
        if (nbig < BIG_SLOTS) {
            big[nbig].p = pf;
            big[nbig++].cap = cap;
            pf = NULL;
        } else {
            uint32_t small = 0;
            for (uint32_t i = 1; i < nbig; i++)
                if (big[i].cap < big[small].cap) small = i;
            if (big[small].cap < cap) {
                copy_prefix *drop = big[small].p;
                big[small].p = pf;
                big[small].cap = cap;
                pf = drop;
            }
        }
        plat_mutex_unlock(&big_lock);
    }
    free(pf);
}

// Counts (delta 1) or uncounts (-1) the pins a copy names: from its list, without walking its records. A copy of a
// per-frame recording is 0.5-2 MiB of records naming a few pins; walking them again at every free cost about 40 us.
static void copy_pins_ref(const copy_prefix *pf, int delta) {
    if (!pf->pins) return;
    if (!pf->pin_v) {
        pin_refs((const uint8_t *)(pf + 1), delta);
        return;
    }
    uint64_t now = __atomic_load_n(&nsubmits, __ATOMIC_RELAXED);
    for (uint64_t i = 0; i < pf->pins; i++) pin_ref(pf->pin_v[i], delta, now);
}

static uint64_t copies_freed;   // blocks copy_unref gave back (nvn_maincopy_stats)
int nvn_maincopy_checking;      // TOTK_MAINCOPY=check (maincopy_on)
int nvn_endhand_checking;       // TOTK_ENDHAND=check (endhand_init)
// TOTK_ENDHAND: copies made of their recording buffer that are not freed yet, and the bytes of their blocks past the
// prefix and the records (hand_over, copy_unref)
static uint64_t eh_live, eh_live_slack;

// TOTK_MAINCOPY=check: freed copies that were called by reference wait here, marked COPY_FREED, before their block goes
// back, so a record that still names one finds the mark instead of a block reused by another copy. At most QUAR_SLOTS
// blocks and QUAR_BYTES; the oldest goes first, after quar_lock is released (copy_block_free takes big_lock).
#define QUAR_SLOTS 256
#define QUAR_BYTES ((uint64_t)64 << 20)
static PlatMutex quar_lock = PLAT_MUTEX_INIT;
static copy_prefix *quar[QUAR_SLOTS];
static uint32_t quar_head, quar_n;
static uint64_t quar_bytes;

static void quarantine(copy_prefix *pf) {
    copy_prefix *out[QUAR_SLOTS];
    uint32_t nout = 0;
    plat_mutex_lock(&quar_lock);
    while (quar_n && (quar_n == QUAR_SLOTS || quar_bytes + pf->bytes > QUAR_BYTES)) {
        copy_prefix *old = quar[quar_head];
        quar_head = (quar_head + 1) % QUAR_SLOTS;
        quar_n--;
        quar_bytes -= old->bytes;
        out[nout++] = old;
    }
    quar[(quar_head + quar_n++) % QUAR_SLOTS] = pf;
    quar_bytes += pf->bytes;
    plat_mutex_unlock(&quar_lock);
    for (uint32_t i = 0; i < nout; i++) copy_block_free(out[i]);
}

// Drops one ref of a copy. The owner's ref goes once the copy is in no map and no zombie list; the copy is freed when
// no OP_CALL record names it either, and its own calls drop their refs in turn (nesting is at most CALL_LIMIT deep).
// Takes no copy_lock: nothing that can still reach the copy holds no ref. Lock order kept: pin_lock and big_lock only.
static void copy_unref(copy_prefix *pf) {
    if (__atomic_sub_fetch(&pf->refs, 1, __ATOMIC_ACQ_REL)) return;
    copy_pins_ref(pf, -1);
    free((void *)pf->pin_v);
    for (uint64_t i = 0; i < pf->calls; i++) copy_unref(pf->call_v[i]);
    free(pf->call_v);
    if (pf->ubo_v != pf->ubo_in) free(pf->ubo_v);
    pf->pin_v = NULL, pf->call_v = NULL, pf->calls = 0;
    pf->ubo_v = NULL, pf->sub_v = NULL, pf->ubo_n = 0, pf->sub_n = 0, pf->sub_ok = 0;
    __atomic_store_n(&pf->canary, COPY_FREED, __ATOMIC_RELEASE);
    int hand = (pf->cap & HAND_BIT) != 0;
    if (hand) {
        __atomic_sub_fetch(&eh_live, 1, __ATOMIC_RELAXED);
        __atomic_sub_fetch(&eh_live_slack, (pf->cap & ~HAND_BIT) - sizeof *pf - pf->bytes, __ATOMIC_RELAXED);
    }
    // In the check modes a freed block waits in the quarantine: a late write into it is found when it leaves
    // (hand_verify in copy_block_free), and a late read of a called copy finds COPY_FREED
    if ((nvn_maincopy_checking && __atomic_load_n(&pf->sum, __ATOMIC_RELAXED)) || (nvn_endhand_checking && hand))
        quarantine(pf);
    else copy_block_free(pf);
    __atomic_fetch_add(&copies_freed, 1, __ATOMIC_RELAXED);
}

// A copy in no map and no zombie list: its owner lets it go.
static void copy_free(copy_prefix *pf) { copy_unref(pf); }

// Copies retired under copy_lock and freed after it is released: the frees, the unpinning walk over their records and
// the large blocks kept the lock exclusive for most of release_copies, while the game's other recording threads waited
// for it in copy_touch (1.4.3 town: three threads, 0.6 ms a frame of waiting).
typedef struct { copy_prefix **v; uint32_t n, cap; } dead_list;
static __thread dead_list dead;

static void dead_add(copy_prefix *pf) {
    if (dead.n == dead.cap) {
        uint32_t cap = dead.cap ? dead.cap * 2 : 256;
        copy_prefix **v = realloc(dead.v, sizeof *v * cap);
        if (!v) { copy_free(pf); return; }   // out of memory: free it here, under the lock, as before
        dead.v = v;
        dead.cap = cap;
    }
    dead.v[dead.n++] = pf;
}

static void dead_free(void) {   // copy_lock not held
    for (uint32_t i = 0; i < dead.n; i++) copy_free(dead.v[i]);
    dead.n = 0;
}

static void zombie_sweep(uint64_t replayed) {   // copy_lock held; the swept copies go to the dead list
    for (uint32_t i = 0; i < nzombies;) {
        if (zombies[i]->used_at <= replayed) {
            dead_add(zombies[i]);
            zombies[i] = zombies[--nzombies];
        } else {
            i++;
        }
    }
}

static copy_prefix *copy_find(uint64_t handle) {   // copy_lock held
    return nvn_hm_get(&copy_live, &handle);
}

int nvn_handle_live(uint64_t handle) {
    plat_mutex_lock_shared(&copy_lock);
    int live = copy_find(handle) != NULL;
    plat_mutex_unlock_shared(&copy_lock);
    return live;
}

uint64_t nvn_handle_bytes(uint64_t handle) {
    plat_mutex_lock_shared(&copy_lock);
    const copy_prefix *pf = copy_find(handle);
    uint64_t n = pf ? pf->bytes : 0;
    plat_mutex_unlock_shared(&copy_lock);
    return n;
}

// Marks a copy used by submission now (copy_touch, and inline_recording, which finds the copy itself).
// TOTK_KWORK (rt_kwork): about half of the calls find used_at already at now (1.4.3 play, 210k calls a second from
// CallCommands/CopyCommands on several recording threads); the store then goes to a stack slot instead, picked
// without a branch, so the copy's prefix line is not dirtied and stays shared between the threads that read it.
static inline void copy_mark_used(copy_prefix *pf, uint64_t now) {
    static int mode = -1;
    if (__builtin_expect(mode < 0, 0)) mode = rt_kwork();
    uint64_t sink, *at = &pf->used_at;
    if (RT_KNOB_ON(mode)) at = __atomic_load_n(&pf->used_at, __ATOMIC_RELAXED) == now ? &sink : at;
    __atomic_store_n(at, now, __ATOMIC_RELAXED);
}

// Marks a live copy used by submission now; its size from OP_BEGIN to OP_END inclusive. The map lookup is what
// rejects a released handle, whose block may be freed.
static uint64_t copy_touch(uint64_t handle, uint64_t now, const char *what, uint64_t *hw) {
    plat_mutex_lock_shared(&copy_lock);
    copy_prefix *pf = copy_find(handle);
    uint64_t bytes = 0;
    if (pf) copy_mark_used(pf, now), bytes = pf->bytes;
    if (hw) *hw = pf ? pf->hw : 0;
    plat_mutex_unlock_shared(&copy_lock);
    if (!pf) rt_fatal("nvn: %s: command handle %#llx is not a live recording (released or never recorded)", what,
                      (unsigned long long)handle);
    return bytes;
}

// Makes block a copy: its records, OP_BEGIN to OP_END, are the n bytes after it (the recording buffer is one block:
// recording emits no OP_JUMP); block->cap says where the block goes back (copy_block_free). The records stay checked: a
// corrupt one stops here, not in the replay. The pins the records name are counted and listed (copy_prefix.pin_v) on the
// way, and so are the copies its OP_CALL records name (copy_prefix.call_v): the refs inline_recording took for them pass
// to the copy. Returns the handle.
static int subidx_mode = -1;   // 0 off, 1 on, 2 ab, 3 check; -1 not read
static uint64_t subidx_checks, subidx_mismatches;
static uint64_t subidx_built, subidx_zero, subidx_inline, subidx_hit, subidx_fallback;

static int subidx_get(void) {
    int m = __atomic_load_n(&subidx_mode, __ATOMIC_RELAXED);
    if (__builtin_expect(m < 0, 0)) {
        const char *e = cfg_get("TOTK_SUBMIT_INDEX");
        m = e && !strcmp(e, "check") ? 3 : rt_knob("SUBMIT_INDEX", "1");
        if (m) rt_log("nvn: submit index (TOTK_SUBMIT_INDEX): EndRecording indexes UBOs, calls and deferred binds %s",
                      m == 2 ? "in the B blocks (TOTK_AB)" : m == 3 ? "(checked against full walk)" : "on");
        __atomic_store_n(&subidx_mode, m, __ATOMIC_RELAXED);
    }
    return m;
}

static int subidx_active(void) {
    int m = subidx_get();
    return m == 3 || RT_KNOB_ON(m);
}

void nvn_subidx_force(int mode) { __atomic_store_n(&subidx_mode, mode, __ATOMIC_RELAXED); }

void nvn_subidx_stats(nvn_subidx_counts *out) {
    *out = (nvn_subidx_counts){
        .checks = __atomic_load_n(&subidx_checks, __ATOMIC_RELAXED),
        .mismatches = __atomic_load_n(&subidx_mismatches, __ATOMIC_RELAXED),
    };
}

static uint8_t *copy_finish(copy_prefix *block, size_t n) {
    uint8_t *r = (uint8_t *)(block + 1);
    static __thread struct { const tex_t **v; uint64_t cap; } named;   // the pins of this recording, reused
    static __thread struct { p_bind_buf *v; uint32_t n, cap; } ubo_tmp;
    static __thread struct { uint32_t *v; uint32_t n, cap; } sub_tmp;
    uint64_t pins_named = 0;
    int listed = 1;   // 0 after a failed growth: the copy goes without a list
    int build_sub = subidx_active(), sub_ok = build_sub;
    uint32_t ubo_run = 0;
    ubo_tmp.n = 0, sub_tmp.n = 0;
    // Looked for only once some recording held the op (fence_sync_recorded): the game's own recordings never do.
    int find_fsync = __atomic_load_n(&fence_sync_recorded, __ATOMIC_RELAXED), fsync = 0;
    static __thread struct { copy_prefix **v; uint64_t n, cap; } called;   // OP_CALL targets of this recording, reused
    called.n = 0;
    uint64_t depth = 0, has_def = 0;
    for (size_t at = 0;;) {
        op_hdr h;
        memcpy(&h, r + at, sizeof h);
        if (h.size < 8 || (h.size & 7) || h.op >= OP_COUNT_ || h.op == OP_JUMP || at + h.size > n ||
            (!at && h.op != OP_BEGIN) || (h.op == OP_CALL && h.size < 8 + sizeof(p_jump)))
            rt_fatal("nvn: corrupt recording at %p (op %u size %u)", (const void *)(r + at), h.op, h.size);
        if (h.op == OP_CALL) {   // only inline_recording's calls by reference write one
            p_jump j;
            memcpy(&j, r + at + 8, sizeof j);
            if (!j.target)   // drop_calls gave its ref back: another object recorded into this buffer meanwhile
                rt_fatal("nvn: recording at %p holds a call whose ref was given back when its command buffer was "
                         "initialized, finalized or begun again", (const void *)r);
            copy_prefix *callee = (copy_prefix *)(uintptr_t)j.target - 1;
            if (called.n == called.cap) {
                uint64_t cap = called.cap ? called.cap * 2 : 64;
                copy_prefix **v = realloc(called.v, sizeof *v * cap);
                if (!v) rt_fatal("nvn: out of memory (called recordings of a copy)");
                called.v = v, called.cap = cap;
            }
            called.v[called.n++] = callee;
            if (callee->depth + 1 > depth) depth = callee->depth + 1;
            if (sub_ok) {
                if (ubo_run) {
                    if (sub_tmp.n == sub_tmp.cap) {
                        uint32_t cap = sub_tmp.cap ? sub_tmp.cap * 2 : 64;
                        uint32_t *v = realloc(sub_tmp.v, sizeof *v * cap);
                        if (v) sub_tmp.v = v, sub_tmp.cap = cap;
                        else sub_ok = 0;
                    }
                    if (sub_ok) sub_tmp.v[sub_tmp.n++] = (SUB_UBO << SUB_TAG_SHIFT) | ubo_run;
                    ubo_run = 0;
                }
                uint32_t cidx = (uint32_t)(called.n - 1);
                if (cidx > SUB_VAL_MASK || !sub_ok) sub_ok = 0;
                else {
                    if (sub_tmp.n == sub_tmp.cap) {
                        uint32_t cap = sub_tmp.cap ? sub_tmp.cap * 2 : 64;
                        uint32_t *v = realloc(sub_tmp.v, sizeof *v * cap);
                        if (v) sub_tmp.v = v, sub_tmp.cap = cap;
                        else sub_ok = 0;
                    }
                    if (sub_ok) sub_tmp.v[sub_tmp.n++] = (SUB_CALL << SUB_TAG_SHIFT) | cidx;
                }
            }
        } else if (sub_ok && h.op == OP_BIND_UBO) {
            if (h.size < 8 + sizeof(p_bind_buf)) sub_ok = 0;
            else {
                if (ubo_tmp.n == ubo_tmp.cap) {
                    uint32_t cap = ubo_tmp.cap ? ubo_tmp.cap * 2 : 64;
                    p_bind_buf *v = realloc(ubo_tmp.v, sizeof *v * cap);
                    if (v) ubo_tmp.v = v, ubo_tmp.cap = cap;
                    else sub_ok = 0;
                }
                if (sub_ok) {
                    memcpy(&ubo_tmp.v[ubo_tmp.n++], r + at + 8, sizeof(p_bind_buf));
                    if (++ubo_run == SUB_VAL_MASK) {
                        if (sub_tmp.n == sub_tmp.cap) {
                            uint32_t cap = sub_tmp.cap ? sub_tmp.cap * 2 : 64;
                            uint32_t *v = realloc(sub_tmp.v, sizeof *v * cap);
                            if (v) sub_tmp.v = v, sub_tmp.cap = cap;
                            else sub_ok = 0;
                        }
                        if (sub_ok) sub_tmp.v[sub_tmp.n++] = (SUB_UBO << SUB_TAG_SHIFT) | ubo_run;
                        ubo_run = 0;
                    }
                }
            }
        }
        if (h.op == OP_BIND_TEX || h.op == OP_BIND_IMG || h.op == OP_BIND_SAMP) {
            const p_bind_handles *b = (const p_bind_handles *)(const void *)(r + at + 8);
            if (b->src) {
                has_def = 1;
                if (sub_ok && b->n > 0 && b->n <= 32) {
                    if (ubo_run) {
                        if (sub_tmp.n == sub_tmp.cap) {
                            uint32_t cap = sub_tmp.cap ? sub_tmp.cap * 2 : 64;
                            uint32_t *v = realloc(sub_tmp.v, sizeof *v * cap);
                            if (v) sub_tmp.v = v, sub_tmp.cap = cap;
                            else sub_ok = 0;
                        }
                        if (sub_ok) sub_tmp.v[sub_tmp.n++] = (SUB_UBO << SUB_TAG_SHIFT) | ubo_run;
                        ubo_run = 0;
                    }
                    if ((at >> 3) > SUB_VAL_MASK || !sub_ok) sub_ok = 0;
                    else {
                        if (sub_tmp.n == sub_tmp.cap) {
                            uint32_t cap = sub_tmp.cap ? sub_tmp.cap * 2 : 64;
                            uint32_t *v = realloc(sub_tmp.v, sizeof *v * cap);
                            if (v) sub_tmp.v = v, sub_tmp.cap = cap;
                            else sub_ok = 0;
                        }
                        if (sub_ok) sub_tmp.v[sub_tmp.n++] = (SUB_DEF << SUB_TAG_SHIFT) | (uint32_t)(at >> 3);
                    }
                }
            }
        }
        const tex_t *pinned[9];
        int k = op_pins(h.op, r + at + 8, pinned);
        for (int i = 0; i < k; i++) pin_ref(pinned[i], 1, 0);
        if (k && listed && pins_named + (uint64_t)k > named.cap) {
            uint64_t cap = named.cap ? named.cap * 2 : 64;
            while (cap < pins_named + (uint64_t)k) cap *= 2;
            const tex_t **v = realloc((void *)named.v, sizeof *v * cap);
            if (v) named.v = v, named.cap = cap;
            else listed = 0;
        }
        if (k && listed) memcpy((void *)(named.v + pins_named), pinned, sizeof *pinned * (size_t)k);
        pins_named += (uint64_t)k;
        fsync |= find_fsync && h.op == OP_FENCE_SYNC;
        at += h.size;
        if (h.op == OP_END) {
            if (at != n) rt_fatal("nvn: recording at %p ends at %zu of %zu bytes", (const void *)r, at, n);
            break;
        }
    }
    const tex_t **pin_v = NULL;
    if (pins_named && listed && (pin_v = malloc(sizeof *pin_v * pins_named)))
        memcpy((void *)pin_v, (const void *)named.v, sizeof *pin_v * pins_named);
    copy_prefix **call_v = NULL;
    if (called.n) {   // the refs are already taken: losing the list would leak the called copies
        if (!(call_v = malloc(sizeof *call_v * called.n))) rt_fatal("nvn: out of memory (called recordings of a copy)");
        memcpy(call_v, called.v, sizeof *call_v * called.n);
    }
    int need_sub = sub_ok && (called.n || has_def || sub_tmp.n);
    if (need_sub && ubo_run) {
        if (sub_tmp.n == sub_tmp.cap) {
            uint32_t cap = sub_tmp.cap ? sub_tmp.cap * 2 : 64;
            uint32_t *v = realloc(sub_tmp.v, sizeof *v * cap);
            if (v) sub_tmp.v = v, sub_tmp.cap = cap;
            else sub_ok = 0, need_sub = 0;
        }
        if (sub_ok) sub_tmp.v[sub_tmp.n++] = (SUB_UBO << SUB_TAG_SHIFT) | ubo_run;
    }
    p_bind_buf *ubo_v = NULL;
    uint32_t *sub_v = NULL, ubo_n = 0, sub_n = 0;
    int inline_ubos = 0;
    if (sub_ok) {
        ubo_n = ubo_tmp.n;
        sub_n = need_sub ? sub_tmp.n : 0;
        if (!sub_n && ubo_n > 0 && ubo_n <= SUBIDX_INLINE_UBOS) {
            inline_ubos = 1;
            __atomic_fetch_add(&subidx_inline, 1, __ATOMIC_RELAXED);
        } else {
            size_t ub = (size_t)ubo_n * sizeof(p_bind_buf), sb = (size_t)sub_n * sizeof(uint32_t);
            if (ub + sb) {
                uint8_t *buf = malloc(ub + sb);
                if (buf) {
                    if (ub) memcpy(buf, ubo_tmp.v, ub);
                    if (sb) memcpy(buf + ub, sub_tmp.v, sb);
                    ubo_v = (p_bind_buf *)buf;
                    sub_v = sb ? (uint32_t *)(buf + ub) : NULL;
                    __atomic_fetch_add(&subidx_built, 1, __ATOMIC_RELAXED);
                } else {
                    sub_ok = 0, ubo_n = 0, sub_n = 0;
                }
            } else {
                __atomic_fetch_add(&subidx_zero, 1, __ATOMIC_RELAXED);
            }
        }
    }
    *block = (copy_prefix){.magic = COPY_MAGIC, .bytes = n, .pins = pins_named, .cap = block->cap, .fsync = (uint64_t)fsync,
                           .refs = 1, .calls = called.n, .depth = depth, .has_def = has_def, .canary = COPY_CANARY,
                           .pin_v = pin_v, .call_v = call_v, .ubo_v = ubo_v, .sub_v = sub_v,
                           .ubo_n = ubo_n, .sub_n = sub_n, .sub_ok = (uint32_t)sub_ok};
    if (inline_ubos) {
        memcpy(block->ubo_in, ubo_tmp.v, (size_t)ubo_n * sizeof(p_bind_buf));
        block->ubo_v = block->ubo_in;
    }
    return r;
}

// The recording [p, p + n), OP_BEGIN to OP_END, copied into one host block (copy_block: its exact size, or a kept large
// block). One allocation and one copy: growing the copy record by record cost the game's main thread about 1 ms a frame
// in reallocations and small copies (1.4.3, field).
static uint8_t *flatten_recording(const uint8_t *p, size_t n) {
    copy_prefix *block = copy_block(n, 1, "command copy");
    memcpy(block + 1, p, n);
    return copy_finish(block, n);
}

static void copy_add(uintptr_t lo, uintptr_t hi, uint8_t *copy) {
    copy_prefix *pf = (copy_prefix *)copy - 1;
    uint64_t handle = (uintptr_t)copy;
    uintptr_t page = lo >> COPY_PAGE_SHIFT;
    plat_mutex_lock(&copy_lock);
    pf->made_at = nsubmits;
    copy_bucket *b = nvn_hm_get(&copy_pages, &page);
    copy_reserve_entry(&copy_live);
    if (!b) {
        copy_reserve_entry(&copy_pages);
        b = copy_resize(NULL, 1, sizeof *b);
        *b = (copy_bucket){0};
        nvn_hm_put(&copy_pages, &page, b);
    }
    if (b->n == b->cap) {
        uint32_t cap = b->cap ? b->cap * 2 : 8;
        b->v = copy_resize(b->v, cap, sizeof *b->v);
        b->cap = cap;
    }
    b->v[b->n++] = (cmd_copy){lo, hi, copy};
    nvn_hm_put(&copy_live, &handle, pf);
    ncopies++;
    copy_bytes += pf->bytes;
    if (++copies_made % 20000 == 0)
        NVN_LOG("recording copies: %llu made, %llu live, %.1f MiB, submit %llu", (unsigned long long)copies_made,
                (unsigned long long)ncopies, copy_bytes / 1048576.0, (unsigned long long)nsubmits);
    plat_mutex_unlock(&copy_lock);
}

static uint64_t replayed_submits(void);

// Adding control memory again retires every recording copy made in it (the driver's handle lived there).
static void release_copies(uintptr_t lo, uintptr_t hi) {
    if (hi <= lo) return;
    uint64_t replayed = replayed_submits();
    plat_mutex_lock(&copy_lock);
    if (nzombies) zombie_sweep(replayed);
    for (uintptr_t pg = lo >> COPY_PAGE_SHIFT; pg <= (hi - 1) >> COPY_PAGE_SHIFT; pg++) {
        copy_bucket *b = nvn_hm_get(&copy_pages, &pg);
        if (!b) continue;
        for (uint32_t i = 0; i < b->n;) {
            cmd_copy *k = &b->v[i];
            if (!(k->lo < hi && lo < k->hi)) { i++; continue; }
            uint64_t handle = (uintptr_t)k->copy;
            copy_prefix *pf = (copy_prefix *)k->copy - 1;
            nvn_hm_del(&copy_live, &handle);
            ncopies--;
            copy_bytes -= pf->bytes;
            pf->magic = 0;
            if (pf->used_at > replayed) zombie_add(pf);   // a queued submission still reads it
            else dead_add(pf);
            b->v[i] = b->v[--b->n];
        }
        if (!b->n) {
            nvn_hm_del(&copy_pages, &pg);
            free(b->v);
            free(b);
        }
    }
    plat_mutex_unlock(&copy_lock);
    dead_free();
}

// A recording dropped before its EndRecording (BeginRecording again, Finalize or Initialize while recording) gives back
// the refs its OP_CALL records took (TOTK_MAINCOPY, inline_recording); EndRecording passes them to the copy instead
// (copy_finish). Each record given back gets target 0: were the buffer still another object's (a game that
// copied the command buffer object, which NVN does not allow), that object's EndRecording ends the game with a clear
// report (copy_finish) instead of giving the same ref back a second time and freeing a copy still in use.
// Until the first call by reference no buffer holds an OP_CALL record, so the walk is skipped: Initialize over an
// unfinalized object may see a buffer another object already gave back to the pool, and with TOTK_MAINCOPY off it
// then reads nothing of it, as before calls by reference existed. With TOTK_ENDHAND a buffer whose tag names another
// object (seg_owned) is left alone: it may be a copy now.
static int calls_by_ref_seen;   // set once by inline_recording's first OP_CALL
static void drop_calls(cmd_t *o) {
    if (!__atomic_load_n(&calls_by_ref_seen, __ATOMIC_RELAXED) || !o->recording || !o->seg || !seg_owned(o)) return;
    for (uint8_t *p = o->seg + rec_off; p + 8 <= o->cur;) {
        op_hdr h;
        memcpy(&h, p, sizeof h);
        if (h.size < 8 || (h.size & 7)) break;
        if (h.op == OP_CALL) {
            p_jump j;
            memcpy(&j, p + 8, sizeof j);
            if (j.target) copy_unref((copy_prefix *)(uintptr_t)j.target - 1);
            j.target = 0;
            memcpy(p + 8, &j, sizeof j);
        }
        p += h.size;
    }
}

// ---------- recording buffer hand-over (TOTK_ENDHAND)
// EndRecording copies each finished recording out of the command buffer's recording buffer into a block of its own
// (flatten_recording): on 1.4.3 the game's main thread spent about 0.3 ms a frame in that memcpy (islands, before calls
// by reference). With TOTK_ENDHAND (default 1; ab: in the B blocks; check: on, and verified) a recording that fills its
// buffer goes over as it stands: the buffer becomes the copy, with the prefix in the rec_off bytes kept free in front of
// the records, and the command buffer takes another buffer for its next recording (pool_take_fit, else a new one of the
// same size). EndRecording then walks the records once (copy_finish: pins, calls, checks) and copies nothing.
//
// Why the handed-over bytes stay as they were at EndRecording:
// - the command buffer writes only through seg and cur, which name the new buffer from then on (BeginRecording, the
//   records, CallCommands/CopyCommands, drop_calls, Finalize's pool_put); Initialize forgets the buffer it names;
// - an object that kept the old seg (a copy of the command buffer object, which NVN does not allow) finds the copy's
//   prefix where its tag was and leaves the buffer alone (seg_owned: BeginRecording, EndRecording, Finalize, drop_calls);
// - the block goes back to the pool only through copy_block_free, after copy_unref dropped its last ref: its control
//   memory was added again, the replay is done with it (zombies with the asynchronous replay) and no OP_CALL names it;
// - as in any copy, resolve_deferred writes the handles of deferred binds into it at each submit, and nothing else does.
// Slack: a buffer goes over only when its records fill at least half of it and come to HAND_MIN bytes, and only up to
// POOL_MAX_BYTES (a larger buffer would not go back to the pool): its block is at most twice what a copy takes, the bound
// copy_block's large-block cache accepts too. Smaller or sparser recordings are copied as before and the buffer stays.
// The switch is independent of TOTK_MAINCOPY: without calls by reference a copy has its owner's ref only.
//
// TOTK_ENDHAND=check hashes each handed-over copy's records at EndRecording (hand_sum, leaving out the handle arrays of
// deferred binds) and compares at every call of it (inline_recording), every submit of it (nvn_submit_prepare*, and the
// copies a submission calls by reference, calls_visit), every replay of it (vk_exec.c vk_exec_record and walk, gfx_null.c
// null_replay) and when its block goes back (copy_block_free). Freed handed-over blocks wait in the quarantine first, so a
// late write is found when they leave it. Mismatches are counted and the first 8 logged. A check run, not a timing run.
//
// While the switch is set the log gets an endhand line every 60 frames: per frame, recordings handed over and copied
// (by reason) with their KiB, the slack of the handed-over blocks, where the replacement buffers came from; then the live
// handed-over copies and their slack, buffers left to another object, and the check's counts.
#define HAND_MIN ((size_t)32 << 10)
static int endhand_mode = -1, endhand_count;   // rt_knob("ENDHAND") once read; count: the endhand line runs
enum { EH_HAND, EH_OFF, EH_SMALL, EH_SPARSE, EH_BIG, EH_FOREIGN, EH_NOMEM, EH_N };
static const char *const eh_why[EH_N] = {"handed over", "off (A blocks)", "small", "sparse", "too large",
                                          "another object's", "no memory"};
static uint64_t eh_n[EH_N], eh_bytes[EH_N];          // recordings and their record bytes, by what EndRecording did
static uint64_t eh_slack, eh_fit, eh_new, eh_lost;  // slack handed over; replacements pooled and new; buffers lost
static uint64_t eh_checks, eh_mismatch;             // TOTK_ENDHAND=check

static void endhand_set(int mode, int check, int count) {
    endhand_count = count;
    nvn_endhand_checking = check;
    rec_off = mode ? sizeof(copy_prefix) : 0;
    __atomic_store_n(&endhand_mode, mode, __ATOMIC_RELEASE);
}

static void endhand_init(void) {
    if (__builtin_expect(__atomic_load_n(&endhand_mode, __ATOMIC_ACQUIRE) >= 0, 1)) return;
    const char *e = cfg_get("TOTK_ENDHAND");
    int check = e && !strcmp(e, "check");
    int m = check ? 1 : rt_knob("ENDHAND", "0");
    if (m) rt_log("nvn: end hand-over (TOTK_REC_COPY): EndRecording hands a recording buffer its records fill over as the copy%s",
                  m == 2 ? " in the B blocks (TOTK_AB)" : check ? ", every handed-over copy checked" : "");
    endhand_set(m, check, m && cfg_is_set("TOTK_ENDHAND"));   // on by default (cfg.c GROUPS): the line only when set
}

void nvn_endhand_force(int mode, int check) { endhand_set(mode, check, mode != 0); }

void nvn_endhand_stats(nvn_endhand_counts *out) {
    uint64_t copied = 0;
    for (int i = 1; i < EH_N; i++) copied += __atomic_load_n(&eh_n[i], __ATOMIC_RELAXED);
    *out = (nvn_endhand_counts){
        .handed = __atomic_load_n(&eh_n[EH_HAND], __ATOMIC_RELAXED),
        .copied = copied,
        .lost = __atomic_load_n(&eh_lost, __ATOMIC_RELAXED),
        .live = __atomic_load_n(&eh_live, __ATOMIC_RELAXED),
        .checks = __atomic_load_n(&eh_checks, __ATOMIC_RELAXED),
        .mismatches = __atomic_load_n(&eh_mismatch, __ATOMIC_RELAXED),
    };
}

// TOTK_ENDHAND=check: a hash of a copy's records, OP_BEGIN to OP_END, without the handle arrays resolve_deferred
// rewrites at each submit (p_bind_handles.h of a deferred bind); never 0 (copy_prefix.hsum's "not taken").
static uint64_t hand_sum(const copy_prefix *pf) {
    const uint8_t *p = (const uint8_t *)(pf + 1), *e = p + pf->bytes;
    uint64_t h = 0x9e3779b97f4a7c15ull ^ pf->bytes;
    while (p + 8 <= e) {
        op_hdr oh;
        memcpy(&oh, p, sizeof oh);
        size_t n = oh.size, upto = n;   // the record's bytes, and how many of them the hash takes
        if (n < 8 || (n & 7) || n > (size_t)(e - p))
            n = upto = (size_t)(e - p) & ~(size_t)7;   // a damaged header: the rest goes in word by word
        else if ((oh.op == OP_BIND_TEX || oh.op == OP_BIND_IMG || oh.op == OP_BIND_SAMP) &&
                 n >= 8 + offsetof(p_bind_handles, h) && ((const p_bind_handles *)(const void *)(p + 8))->src)
            upto = 8 + offsetof(p_bind_handles, h);
        for (size_t i = 0; i < upto; i += 8) {
            uint64_t w;
            memcpy(&w, p + i, 8);
            h = (h ^ w) * 0xff51afd7ed558ccdull;
            h ^= h >> 33;
        }
        p += n;
    }
    return h | 1;
}

// TOTK_ENDHAND=check: a handed-over copy still holds the records it had at EndRecording; other copies pass unread.
static void hand_verify(const copy_prefix *pf, const char *where) {
    if (!(pf->cap & HAND_BIT)) return;
    uint64_t want = pf->hsum;
    if (!want) return;   // handed over before the check ran
    __atomic_add_fetch(&eh_checks, 1, __ATOMIC_RELAXED);
    uint64_t got = hand_sum(pf);
    if (got == want || __atomic_fetch_add(&eh_mismatch, 1, __ATOMIC_RELAXED) >= 8) return;
    rt_log("nvn: endhand check: the handed-over copy %p (%llu bytes of records, a block of %llu) changed since its "
           "EndRecording, found at %s: hash %#llx, at EndRecording %#llx, canary %#llx, refs %llu", (const void *)(pf + 1),
           (unsigned long long)pf->bytes, (unsigned long long)(pf->cap & ~HAND_BIT), where, (unsigned long long)got,
           (unsigned long long)want, (unsigned long long)pf->canary, (unsigned long long)pf->refs);
}

void nvn_endhand_replay_check(uint64_t handle) { hand_verify((const copy_prefix *)(uintptr_t)handle - 1, "replay"); }

// The command buffer's recording buffer no longer is its own (seg_owned): it is left to its owner, and the next record
// takes a buffer from the pool.
static void seg_lost(cmd_t *o, const char *where) {
    if (__atomic_fetch_add(&eh_lost, 1, __ATOMIC_RELAXED) < 8)
        rt_log("nvn: %s on command buffer %p: its recording buffer %p is another object's or a recording copy now (the "
               "command buffer object was copied); left alone", where, (void *)o, (void *)o->seg);
    o->seg = o->cur = o->end = NULL;
}

// EndRecording with TOTK_ENDHAND set, after OP_END: the recording buffer as the copy, or NULL when the recording is to be
// copied (the switch off in an A block, a buffer of another object, a small or sparse recording, a buffer too large for
// the pool, no memory for the replacement). The command buffer then records into the replacement.
static uint8_t *hand_over(cmd_t *o) {
    int m = __atomic_load_n(&endhand_mode, __ATOMIC_RELAXED);
    if (m <= 0) return NULL;
    size_t cap = (size_t)(o->end - o->seg), used = (size_t)(o->cur - o->seg), n = used - rec_off;
    int why = !RT_KNOB_ON(m) ? EH_OFF : !seg_owned(o) ? EH_FOREIGN : cap > POOL_MAX_BYTES ? EH_BIG
            : n < HAND_MIN ? EH_SMALL : used * 2 < cap ? EH_SPARSE : EH_HAND;
    uint8_t *next = NULL;
    size_t next_size = cap;
    if (why == EH_HAND) {
        if ((next = pool_take_fit(cap, &next_size))) __atomic_add_fetch(&eh_fit, 1, __ATOMIC_RELAXED);
        else if ((next = malloc(cap))) __atomic_add_fetch(&eh_new, 1, __ATOMIC_RELAXED);
        else why = EH_NOMEM;   // copied instead, and the copy waits for memory (copy_block)
    }
    __atomic_add_fetch(&eh_n[why], 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&eh_bytes[why], n, __ATOMIC_RELAXED);
    if (why != EH_HAND) return NULL;
    copy_prefix *pf = (copy_prefix *)(void *)o->seg;   // over the tag, in the rec_off bytes before the records
    pf->cap = cap | HAND_BIT;
    uint8_t *copy = copy_finish(pf, n);
    if (nvn_endhand_checking) pf->hsum = hand_sum(pf);
    __atomic_add_fetch(&eh_slack, cap - used, __ATOMIC_RELAXED);
    __atomic_add_fetch(&eh_live, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&eh_live_slack, cap - used, __ATOMIC_RELAXED);
    o->seg = next;
    o->cur = next + rec_off;
    o->end = next + next_size;
    seg_stamp(o);
    return copy;
}

// One line every 60 frames while TOTK_ENDHAND is set, from the submit path: per frame since the last line, then counts
// since the start.
static void endhand_log(void) {
    if (!endhand_count) return;
    static uint64_t at;   // frame of the last line
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), a = __atomic_load_n(&at, __ATOMIC_RELAXED);
    if (f < a + 60 || !__atomic_compare_exchange_n(&at, &a, f, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return;
    enum { NV = 2 * EH_N + 3 };
    static uint64_t last[NV];   // eh_n, eh_bytes, eh_slack, eh_fit, eh_new at the last line
    uint64_t v[NV], d[NV];
    for (int i = 0; i < EH_N; i++)
        v[i] = __atomic_load_n(&eh_n[i], __ATOMIC_RELAXED), v[EH_N + i] = __atomic_load_n(&eh_bytes[i], __ATOMIC_RELAXED);
    v[2 * EH_N] = __atomic_load_n(&eh_slack, __ATOMIC_RELAXED);
    v[2 * EH_N + 1] = __atomic_load_n(&eh_fit, __ATOMIC_RELAXED);
    v[2 * EH_N + 2] = __atomic_load_n(&eh_new, __ATOMIC_RELAXED);
    for (int i = 0; i < NV; i++) d[i] = v[i] - last[i];
    memcpy(last, v, sizeof last);
    double fr = (double)(f - a);
    char why[384];
    int k = 0;
    for (int i = 1; i < EH_N && k < (int)sizeof why; i++)
        k += snprintf(why + k, sizeof why - (size_t)k, "%s%s %.1f (%.0f KiB)", i > 1 ? ", " : "", eh_why[i],
                      (double)d[i] / fr, (double)d[EH_N + i] / fr / 1024.0);
    char chk[96] = "";
    if (nvn_endhand_checking)
        snprintf(chk, sizeof chk, "; check: %llu verified, %llu mismatches",
                 (unsigned long long)__atomic_load_n(&eh_checks, __ATOMIC_RELAXED),
                 (unsigned long long)__atomic_load_n(&eh_mismatch, __ATOMIC_RELAXED));
    rt_log("nvn: endhand at frame %llu, per frame over %.0f frames: %.1f %s (%.0f KiB not copied, %.0f KiB slack); "
           "copied: %s; replacement buffers %.1f from the pool, %.1f new; live handed-over copies %llu (%.1f MiB slack); "
           "buffers left to another object %llu%s",
           (unsigned long long)f, fr, (double)d[EH_HAND] / fr, eh_why[EH_HAND], (double)d[EH_N + EH_HAND] / fr / 1024.0,
           (double)d[2 * EH_N] / fr / 1024.0, why, (double)d[2 * EH_N + 1] / fr, (double)d[2 * EH_N + 2] / fr,
           (unsigned long long)__atomic_load_n(&eh_live, __ATOMIC_RELAXED),
           (double)__atomic_load_n(&eh_live_slack, __ATOMIC_RELAXED) / 1048576.0,
           (unsigned long long)__atomic_load_n(&eh_lost, __ATOMIC_RELAXED), chk);
}

// ---------- CommandBuffer: object and memory
// NVNboolean nvnCommandBufferInitialize(NVNcommandBuffer *cmd, NVNdevice *device): the inline fast-path fields are kept
// at ~0 / 0 so NVN 55 inline code never finds room and calls the API (nvn_obj.h cmd_t)
NVN_API(nvnCommandBufferInitialize) {
    cmd_t *o = cmd_of(c);
    // Initialize over an object that was never finalized drops its recording buffer (seg lives in host memory): the old
    // bytes may be a copy whose buffer another object owns, so freeing it here is not safe. A recording in progress
    // gives back the refs of its calls by reference (drop_calls), or the copies they name would stay for the run.
    static uint32_t reinits;
    if (o->magic == CMD_MAGIC && o->seg) {
        if (__atomic_fetch_add(&reinits, 1, __ATOMIC_RELAXED) < 8)
            rt_log("nvn: Initialize over the command buffer %p, which was not finalized; its %zu-byte recording buffer %p "
                   "is dropped", (void *)o, (size_t)(o->end - o->seg), (void *)o->seg);
        drop_calls(o);
    }
    memset(o, 0, sizeof *o);
    o->magic = CMD_MAGIC;
    o->dev = arg_p(c, 1);
    o->inline_cur = ~0ull;
    o->inline_end = 0;
    cb_set_disabled(o, CB_NO_COMMAND | CB_NO_CONTROL, 0);
    ret_x(c, 1);
}
// void nvnCommandBufferFinalize(NVNcommandBuffer *cmd): handles outlive their recorder
NVN_API(nvnCommandBufferFinalize) {
    cmd_t *o = cmd_of(c);
    drop_calls(o);   // a recording still in progress: its calls by reference
    o->recording = 0;
    if (seg_owned(o)) pool_put(o->seg, (size_t)(o->end - o->seg));
    else seg_lost(o, "Finalize");
    o->seg = o->cur = o->end = NULL;
    o->magic = 0;
    cb_set_disabled(o, CB_NO_COMMAND | CB_NO_CONTROL, 0);
}
// void nvnCommandBufferSetMemoryCallback(NVNcommandBuffer *cmd, PFNNVNCOMMANDBUFFERMEMORYCALLBACKPROC callback)
NVN_API(nvnCommandBufferSetMemoryCallback) { cmd_of(c)->cb = arg_p(c, 1); }
// void nvnCommandBufferSetMemoryCallbackData(NVNcommandBuffer *cmd, void *data)
NVN_API(nvnCommandBufferSetMemoryCallbackData) { cmd_of(c)->cb_data = arg_p(c, 1); }
// PFNNVNCOMMANDBUFFERMEMORYCALLBACKPROC nvnCommandBufferGetMemoryCallback(const NVNcommandBuffer *cmd)
NVN_API(nvnCommandBufferGetMemoryCallback) { ret_x(c, (uintptr_t)cmd_of(c)->cb); }
// void *nvnCommandBufferGetMemoryCallbackData(const NVNcommandBuffer *cmd) (nvn.h declares it void)
NVN_API(nvnCommandBufferGetMemoryCallbackData) { ret_x(c, (uintptr_t)cmd_of(c)->cb_data); }
// void nvnCommandBufferSetCommandMemoryCallbackEnabled / SetControlMemoryCallbackEnabled(NVNcommandBuffer *cmd,
// NVNboolean enabled) (NVN 55, no prototype in nvn.h)
NVN_API(nvnCommandBufferSetCommandMemoryCallbackEnabled) { cb_set_disabled(cmd_of(c), CB_NO_COMMAND, !nvn_arg_bool(c, 1)); }
NVN_API(nvnCommandBufferSetControlMemoryCallbackEnabled) { cb_set_disabled(cmd_of(c), CB_NO_CONTROL, !nvn_arg_bool(c, 1)); }
// void nvnCommandBufferAddCommandMemory(NVNcommandBuffer *cmd, const NVNmemoryPool *pool, ptrdiff_t offset, size_t size):
// accounting only; command memory can be shared by independent recordings with distinct control memory
NVN_API(nvnCommandBufferAddCommandMemory) {
    cmd_t *o = cmd_of(c);
    const pool_t *p = arg_p(c, 1);
    o->cmd_base = (uintptr_t)(p ? p->mem : NULL) + (uintptr_t)arg_x(c, 2);
    o->game_size = arg_x(c, 3);
    // Memory added while recording (the out-of-memory callback): hw_start moves with hw_used, so hw_used - hw_start
    // stays the whole recording's size at EndRecording (unsigned wrap-around cancels out).
    if (o->recording) o->hw_start -= o->hw_used;
    o->cmd_used = 0;
    o->hw_used = 0;
}
// void nvnCommandBufferAddControlMemory(NVNcommandBuffer *cmd, void *memory, size_t size): the SDK encodes handles in
// control memory (sdk+0x444530), so reusing that storage retires the copies recorded there
NVN_API(nvnCommandBufferAddControlMemory) {
    cmd_t *o = cmd_of(c);
    void *m = arg_p(c, 1);
    size_t n = arg_x(c, 2);
    release_copies((uintptr_t)m, (uintptr_t)m + n);
    o->ctl = m;
    o->ctl_size = n;
    o->ctl_used = 0;
}
// size_t nvnCommandBufferGet{Control,Command}Memory{Size,Used,Free}(const NVNcommandBuffer *cmd): usage is bounded by
// the memory the game gave, so the game never sees more used than it provided
static size_t min_size(size_t a, size_t b) { return a < b ? a : b; }
NVN_API(nvnCommandBufferGetControlMemorySize) { ret_x(c, cmd_of(c)->ctl_size); }
NVN_API(nvnCommandBufferGetControlMemoryUsed) { const cmd_t *o = cmd_of(c); ret_x(c, min_size(o->ctl_used, o->ctl_size)); }
NVN_API(nvnCommandBufferGetControlMemoryFree) { const cmd_t *o = cmd_of(c); ret_x(c, o->ctl_size - min_size(o->ctl_used, o->ctl_size)); }
NVN_API(nvnCommandBufferGetCommandMemorySize) { ret_x(c, cmd_of(c)->game_size); }
NVN_API(nvnCommandBufferGetCommandMemoryUsed) { const cmd_t *o = cmd_of(c); ret_x(c, min_size(o->hw_used, o->game_size)); }
NVN_API(nvnCommandBufferGetCommandMemoryFree) { const cmd_t *o = cmd_of(c); ret_x(c, o->game_size - min_size(o->hw_used, o->game_size)); }

// ---------- CommandBuffer: recording
// void nvnCommandBufferBeginRecording(NVNcommandBuffer *cmd)
NVN_API(nvnCommandBufferBeginRecording) {
    cmd_t *o = cmd_of(c);
    endhand_init();
    if (o->recording) {
        rt_log("nvn: BeginRecording on command buffer %p while it records", (void *)o);
        drop_calls(o);   // the dropped recording's calls by reference
    }
    if (!seg_owned(o)) seg_lost(o, "BeginRecording");
    o->recording = 1;
    // The previous recording was copied at EndRecording, or its buffer handed over and replaced (hand_over); without a
    // buffer the first record takes one (cmd_reserve)
    o->cur = o->seg ? o->seg + rec_off : NULL;
    o->rec_start = o->cmd_used;
    put_hdr(cmd_alloc(o, 8), OP_BEGIN, 8);
    o->hw_used -= 8;   // BEGIN and END have no hardware equivalent
    o->hw_start = o->hw_used;
    if (!o->game_size) memory_event(c, o, NVN_COMMAND_BUFFER_MEMORY_EVENT_OUT_OF_COMMAND_MEMORY, MIN_COMMAND_SIZE);
}
// NVNcommandHandle nvnCommandBufferEndRecording(NVNcommandBuffer *cmd)
NVN_API(nvnCommandBufferEndRecording) {
    cmd_t *o = cmd_of(c);
    if (!o->recording || !o->seg) rt_fatal("nvn: EndRecording on command buffer %p, which does not record", (void *)o);
    if (!o->ctl_size) memory_event(c, o, NVN_COMMAND_BUFFER_MEMORY_EVENT_OUT_OF_CONTROL_MEMORY, MIN_CONTROL_SIZE);
    put_hdr(cmd_alloc(o, 8), OP_END, 8);
    o->hw_used -= 8;
    o->recording = 0;
    uint8_t *copy = hand_over(o);
    if (!copy) copy = flatten_recording(o->seg + rec_off, (size_t)(o->cur - o->seg) - rec_off);
    // Finalizing the recorder does not retire its handle; only reusing the control memory it was recorded in does.
    uintptr_t lo = (uintptr_t)o->ctl + (o->ctl_used < o->ctl_size ? o->ctl_used : 0);
    uintptr_t hi = o->ctl ? lo + 1 : 0;
    o->ctl_used += CTL_PER_RECORDING;
    ((copy_prefix *)copy - 1)->hw = o->hw_used - o->hw_start;   // BEGIN and END excluded; what a copy of it adds
    copy_add(lo, hi, copy);
    ret_x(c, (uintptr_t)copy);
}
// NVNboolean nvnCommandBufferIsRecording(const NVNcommandBuffer *cmd)
NVN_API(nvnCommandBufferIsRecording) { ret_x(c, cmd_of(c)->recording != 0); }

// The called recording is copied into the caller at the call position: the game recycles command memory in small steps,
// so a handle may be gone by the time the caller is submitted. Deferred binds stay deferred. A copy is OP_BEGIN, its
// records and OP_END (copy_finish checked them), so the records go over as one block; cmd_used grows by the same
// bytes as record by record.
// nvnCommandBufferGetCommandMemoryUsed grows as on the real driver: a call by nothing (the driver puts a call in
// control memory, nvnCommandBufferCallCommands) and a copy by the copied recording's hardware size (copy_prefix.hw), not by our record bytes. The
// game measures small command sets it records and sizes renderer memory pools from them: MacNativeGames commit 6909dbb7
// measured one recording with two uniform buffer binds and one CallCommands at 40 bytes on the original driver
// (Ryujinx, 1.0.0) and 88 in their port, whose larger sizes doubled a renderer's pool and ran its private heap dry
// (NULL write crash near Zora's Domain). 1.4.3 calls in recordings it queries every frame (copies were not seen).
//
// TOTK_MAINCOPY (default 1; ab: in the B blocks): a call goes by reference instead, as one OP_CALL record naming the
// called copy, which then lives until no copy or recording names it (copy_prefix.refs). That takes away the copy here
// and the second one of the same bytes when the caller's recording is flattened at EndRecording, both on the game's
// threads. Only copies that stay unchanged after their EndRecording go by reference: none with deferred binds
// (nvn_submit_prepare rewrites them in the copy at every submit, so two submissions sharing one could read each
// other's handles) and none with an OP_FENCE_SYNC (nvn_submit_fence_syncs reads top-level copies only); nesting stays
// within CALL_LIMIT, and copies of less than CALL_MIN_BYTES are still inlined. Copying a copy that holds OP_CALL
// records takes one ref per record. The replay follows OP_CALL already (vk_exec.c walk, scan, count_ops; vk_usnap.c
// collect; gfx_null.c null_replay); the chunked replay (TOTK_REPLAY_WORKERS) starts chunks only between top-level
// records, so a called recording records as one piece of its chunk, and the records it plans (vk_exec.c scan_job) are
// matched by op position, so a copy called twice in one chunk gets each at its own occurrence.
//
// TOTK_MAINCOPY=check goes by reference as 1 does and checks that the called copies stay what they were: each call by
// reference hashes the called records (copy_prefix.sum, the first call stores it, a later one compares), and every
// OP_CALL a submission reaches is verified at submit (maincopy_submit) and again where the replay follows it
// (nvn_maincopy_replay_check): the copy still holds refs, carries COPY_CANARY and hashes as at the call. Freed copies
// that were called wait in a bounded quarantine (quarantine) marked COPY_FREED. Mismatches are counted, the first 8
// logged with their details, and the maincopy line sums them. It costs a hash of every called copy at the call, at the
// submit and in the replay: a check run, not a timing run.
static int maincopy_mode = -1, maincopy_count;   // rt_knob("MAINCOPY"); count: the switch was set, the counters run
static uint64_t mc_ref_calls, mc_ref_bytes, mc_inl_calls, mc_inl_bytes, mc_why[4];   // why: maincopy_why's names
// Per submission (maincopy_submit): submissions, OP_CALL records reached, records naming a copy an earlier record of
// the same submission named (the same records replayed twice), submissions with such a record, the most in one
static uint64_t mc_subs, mc_occ, mc_rep, mc_rep_subs, mc_rep_max;
static uint64_t mc_checks, mc_mismatch;   // TOTK_MAINCOPY=check: verifications and mismatches
static uint64_t replay_hold;              // nvn_probe_hold_replay: gfx_replayed_submits() + 1 to report, 0 off

static const char *const maincopy_why[4] = {"deferred binds", "fence sync", "nesting", "small"};

static int maincopy_on(void) {
    int m = __atomic_load_n(&maincopy_mode, __ATOMIC_RELAXED);
    if (m < 0) {
        const char *e = cfg_get("TOTK_MAINCOPY");
        int check = e && !strcmp(e, "check");
        m = check ? 1 : rt_knob("MAINCOPY", "0");
        maincopy_count = cfg_is_set("TOTK_MAINCOPY");   // on by default (cfg.c GROUPS): the counters only when set
        nvn_maincopy_checking = check;
        if (m) rt_log("nvn: calls by reference (TOTK_REC_COPY): CallCommands of a recording without deferred binds or fence syncs goes by "
                      "reference%s", m == 2 ? " in the B blocks (TOTK_AB)" : check ? ", every called copy checked" : "");
        __atomic_store_n(&maincopy_mode, m, __ATOMIC_RELAXED);
    }
    return RT_KNOB_ON(m);
}

void nvn_maincopy_force(int mode, int check) {
    maincopy_count = 1;
    nvn_maincopy_checking = check;
    __atomic_store_n(&maincopy_mode, mode, __ATOMIC_RELAXED);
}

void nvn_maincopy_stats(nvn_maincopy_counts *out) {
    *out = (nvn_maincopy_counts){
        .ref_calls = __atomic_load_n(&mc_ref_calls, __ATOMIC_RELAXED),
        .freed = __atomic_load_n(&copies_freed, __ATOMIC_RELAXED),
        .repeats = __atomic_load_n(&mc_rep, __ATOMIC_RELAXED),
        .checks = __atomic_load_n(&mc_checks, __ATOMIC_RELAXED),
        .mismatches = __atomic_load_n(&mc_mismatch, __ATOMIC_RELAXED),
    };
}

void nvn_probe_hold_replay(int on) {
    __atomic_store_n(&replay_hold, on ? gfx_replayed_submits() + 1 : 0, __ATOMIC_RELAXED);
}

// The newest submission the replay is done with: what gfx_replayed_submits says, or the value nvn_probe_hold_replay
// froze.
static uint64_t replayed_submits(void) {
    uint64_t h = __atomic_load_n(&replay_hold, __ATOMIC_RELAXED);
    return h ? h - 1 : gfx_replayed_submits();
}

// TOTK_MAINCOPY=check: a hash of a copy's records, OP_BEGIN to OP_END; never 0 (copy_prefix.sum's "not taken").
static uint64_t body_sum(const copy_prefix *pf) {
    const uint8_t *p = (const uint8_t *)(pf + 1);
    uint64_t h = 0x9e3779b97f4a7c15ull ^ pf->bytes;
    for (uint64_t i = 0; i + 8 <= pf->bytes; i += 8) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        h = (h ^ w) * 0xff51afd7ed558ccdull;
        h ^= h >> 33;
    }
    return h | 1;
}

static void mc_report(const char *what, const char *where, const copy_prefix *pf, uint64_t canary, uint64_t refs,
                      uint64_t want, uint64_t got) {
    if (__atomic_fetch_add(&mc_mismatch, 1, __ATOMIC_RELAXED) >= 8) return;
    rt_log("nvn: maincopy check: %s at %s: called copy %p, %llu bytes, refs %llu, canary %#llx, hash %#llx, at the "
           "call %#llx", what, where, (const void *)(pf + 1), (unsigned long long)pf->bytes, (unsigned long long)refs,
           (unsigned long long)canary, (unsigned long long)got, (unsigned long long)want);
}

// TOTK_MAINCOPY=check: a copy an OP_CALL record names is alive and unchanged; 0 after a mismatch, which is reported.
static int call_verify(const copy_prefix *pf, const char *where) {
    __atomic_add_fetch(&mc_checks, 1, __ATOMIC_RELAXED);
    uint64_t canary = __atomic_load_n(&pf->canary, __ATOMIC_ACQUIRE), refs = __atomic_load_n(&pf->refs, __ATOMIC_RELAXED);
    uint64_t want = __atomic_load_n(&pf->sum, __ATOMIC_RELAXED), got = 0;
    const char *bad = canary == COPY_FREED ? "freed" : canary != COPY_CANARY ? "no canary" : !refs ? "no refs"
                    : !want ? "never hashed" : NULL;
    if (!bad && (got = body_sum(pf)) != want) bad = "records changed";
    if (!bad) return 1;
    mc_report(bad, where, pf, canary, refs, want, got);
    return 0;
}

void nvn_maincopy_replay_check(uint64_t target) {
    call_verify((const copy_prefix *)(uintptr_t)target - 1, "replay");
}

// The copies the OP_CALL records of pf name, in replay order and as deep as the replay goes (vk_exec.c CALL_DEPTH):
// counted, marked seen by submission now, and verified in the check mode.
static void calls_visit(const copy_prefix *pf, uint64_t now, int depth, uint64_t *occ, uint64_t *rep) {
    for (uint64_t k = 0; k < pf->calls; k++) {
        copy_prefix *c = pf->call_v[k];
        ++*occ;
        if (__atomic_exchange_n(&c->seen_at, now, __ATOMIC_RELAXED) == now) ++*rep;
        if (nvn_maincopy_checking && !call_verify(c, "submit")) continue;   // a freed copy's list is gone
        if (nvn_endhand_checking) hand_verify(c, "submit");
        if (depth < 8) calls_visit(c, now, depth + 1, occ, rep);
    }
}

// At each submit while TOTK_MAINCOPY is set: the calls by reference the submission's copies (or their clones) reach.
static void maincopy_submit(const uint64_t *handles, int n, uint64_t now) {
    uint64_t occ = 0, rep = 0;
    for (int i = 0; i < n; i++) calls_visit((const copy_prefix *)(uintptr_t)handles[i] - 1, now, 0, &occ, &rep);
    __atomic_add_fetch(&mc_subs, 1, __ATOMIC_RELAXED);
    if (!occ) return;
    __atomic_add_fetch(&mc_occ, occ, __ATOMIC_RELAXED);
    if (!rep) return;
    __atomic_add_fetch(&mc_rep, rep, __ATOMIC_RELAXED);
    __atomic_add_fetch(&mc_rep_subs, 1, __ATOMIC_RELAXED);
    uint64_t m = __atomic_load_n(&mc_rep_max, __ATOMIC_RELAXED);
    while (rep > m && !__atomic_compare_exchange_n(&mc_rep_max, &m, rep, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
}

// One line every 7200 submits while TOTK_MAINCOPY is set (0 included): calls and bytes per frame since the last line,
// then counts since the start: the copies called twice in one submission, the chunked replay's planned records
// (gfx_replay_job_stats) and the check mode's verifications.
static void maincopy_log(uint64_t now) {
    if (!maincopy_count || now % 7200) return;
    static uint64_t last[5];   // frames, ref calls, ref bytes, inlined calls, inlined bytes
    uint64_t v[5] = {__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED),
                     __atomic_load_n(&mc_ref_calls, __ATOMIC_RELAXED), __atomic_load_n(&mc_ref_bytes, __ATOMIC_RELAXED),
                     __atomic_load_n(&mc_inl_calls, __ATOMIC_RELAXED), __atomic_load_n(&mc_inl_bytes, __ATOMIC_RELAXED)};
    double f = v[0] > last[0] ? (double)(v[0] - last[0]) : 1.0;
    uint64_t jobs[3];
    gfx_replay_job_stats(jobs);
    char chk[128] = "";
    if (nvn_maincopy_checking)
        snprintf(chk, sizeof chk, "; check: %llu verified, %llu mismatches",
                 (unsigned long long)__atomic_load_n(&mc_checks, __ATOMIC_RELAXED),
                 (unsigned long long)__atomic_load_n(&mc_mismatch, __ATOMIC_RELAXED));
    rt_log("nvn: maincopy at submit %llu, per frame over %.0f frames: %.0f calls by reference (%.0f KiB not copied), "
           "%.0f inlined (%.0f KiB); inlined so far for %s %llu, %s %llu, %s %llu, %s %llu; copies freed %llu; "
           "called twice in one submission: %llu of %llu call records, in %llu of %llu submissions, at most %llu in one; "
           "planned replay records at a wrong op %llu, behind a repeated record %llu, unrun %llu%s",
           (unsigned long long)now, f, (double)(v[1] - last[1]) / f, (double)(v[2] - last[2]) / f / 1024.0,
           (double)(v[3] - last[3]) / f, (double)(v[4] - last[4]) / f / 1024.0, maincopy_why[0],
           (unsigned long long)mc_why[0], maincopy_why[1], (unsigned long long)mc_why[1], maincopy_why[2],
           (unsigned long long)mc_why[2], maincopy_why[3], (unsigned long long)mc_why[3],
           (unsigned long long)__atomic_load_n(&copies_freed, __ATOMIC_RELAXED),
           (unsigned long long)__atomic_load_n(&mc_rep, __ATOMIC_RELAXED),
           (unsigned long long)__atomic_load_n(&mc_occ, __ATOMIC_RELAXED),
           (unsigned long long)__atomic_load_n(&mc_rep_subs, __ATOMIC_RELAXED),
           (unsigned long long)__atomic_load_n(&mc_subs, __ATOMIC_RELAXED),
           (unsigned long long)__atomic_load_n(&mc_rep_max, __ATOMIC_RELAXED), (unsigned long long)jobs[0],
           (unsigned long long)jobs[1], (unsigned long long)jobs[2], chk);
    memcpy(last, v, sizeof last);
}

static void inline_recording(cmd_t *o, uint64_t handle, int call) {
    const char *what = call ? "CallCommands" : "CopyCommands";
    if (!handle) rt_fatal("nvn: %s with a null handle", what);
    int by_ref = call && maincopy_on();
    uint64_t now = __atomic_load_n(&nsubmits, __ATOMIC_RELAXED);
    plat_mutex_lock_shared(&copy_lock);   // release_copies takes it exclusive: the copy stays while the refs are taken
    copy_prefix *pf = copy_find(handle);
    if (!pf) {
        plat_mutex_unlock_shared(&copy_lock);
        rt_fatal("nvn: %s: command handle %#llx is not a live recording (released or never recorded)", what,
                 (unsigned long long)handle);
    }
    copy_mark_used(pf, now);
    if (nvn_endhand_checking) hand_verify(pf, what);
    uint64_t bytes = pf->bytes, hw = pf->hw;
    int why = !by_ref ? -1 : pf->has_def ? 0 : pf->fsync ? 1 : pf->depth >= CALL_LIMIT ? 2
            : bytes < 16 + CALL_MIN_BYTES ? 3 : 4;   // 4: by reference, else maincopy_why's index
    if (why == 4) __atomic_add_fetch(&pf->refs, 1, __ATOMIC_RELAXED);   // the OP_CALL record's
    else if (bytes > 16)   // the inlined body's OP_CALL records name these copies too
        for (uint64_t k = 0; k < pf->calls; k++) __atomic_add_fetch(&pf->call_v[k]->refs, 1, __ATOMIC_RELAXED);
    plat_mutex_unlock_shared(&copy_lock);
    size_t body = bytes > 16 ? (size_t)bytes - 16 : 0;
    if (maincopy_count) {
        __atomic_add_fetch(why == 4 ? &mc_ref_calls : &mc_inl_calls, 1, __ATOMIC_RELAXED);
        __atomic_add_fetch(why == 4 ? &mc_ref_bytes : &mc_inl_bytes, body, __ATOMIC_RELAXED);
        if (why >= 0 && why < 4) __atomic_add_fetch(&mc_why[why], 1, __ATOMIC_RELAXED);
    }
    if (why == 4) {
        if (nvn_maincopy_checking) {   // the ref just taken keeps pf
            uint64_t sum = body_sum(pf), prev = 0;
            __atomic_add_fetch(&mc_checks, 1, __ATOMIC_RELAXED);
            if (!__atomic_compare_exchange_n(&pf->sum, &prev, sum, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED) && prev != sum)
                mc_report("records changed between two calls", what, pf, pf->canary, pf->refs, prev, sum);
        }
        if (!__atomic_load_n(&calls_by_ref_seen, __ATOMIC_RELAXED))
            __atomic_store_n(&calls_by_ref_seen, 1, __ATOMIC_RELAXED);   // drop_calls walks buffers from now on
        REC(o, OP_CALL, p_jump)->target = handle;
        o->hw_used -= o->last_rec;   // a call takes control memory only (nvnCommandBufferCallCommands)
        o->last_rec = 0;
        return;
    }
    if (!body) return;
    cmd_reserve(o, body);
    memcpy(o->cur, (const uint8_t *)(uintptr_t)handle + 8, body);
    o->cur += body;
    o->cmd_used += body;
    if (!call) o->hw_used += hw;
    o->last_rec = 0;
}
// void nvnCommandBuffer{Call,Copy}Commands(NVNcommandBuffer *cmd, int n, const NVNcommandHandle *handles)
// A call takes control memory instead: the game's inline copy of the driver's call (1.4.3 main+0x2d33a4, in the
// function that measures a renderer's command set) writes one 24-byte control entry per segment of the called handle,
// after an 8-byte block header. The game reads a buffer whose command and control usage are both 0 as empty
// (main+0x83f8c clears bit 0 of its flags), so a buffer that only called recordings must show control usage.
NVN_API(nvnCommandBufferCallCommands) {
    cmd_t *o = cmd_of(c);
    int n = (int)arg_x(c, 1);
    const uint64_t *h = arg_p(c, 2);
    for (int i = 0; i < n; i++) inline_recording(o, h[i], 1);
    if (n > 0) o->ctl_used += CTL_PER_CALL * (size_t)n;
}
NVN_API(nvnCommandBufferCopyCommands) {
    cmd_t *o = cmd_of(c);
    int n = (int)arg_x(c, 1);
    const uint64_t *h = arg_p(c, 2);
    for (int i = 0; i < n; i++) inline_recording(o, h[i], 0);
}

// ---------- CommandBuffer: commands with CPU-visible results (performed by the back end in GPU order)
// void nvnCommandBufferSignalEvent(NVNcommandBuffer *cmd, const NVNevent *event, NVNeventSignalMode mode,
// NVNeventSignalLocation location, int flags, uint32_t value)
NVN_API(nvnCommandBufferSignalEvent) {
    const ev_t *e = arg_p(c, 1);
    *REC(cmd_of(c), OP_SIGNAL_EVENT, p_signal_event) = (p_signal_event){e->val, (uint32_t)arg_x(c, 2), (uint32_t)arg_x(c, 5)};
}
// void nvnCommandBufferResetCounter(NVNcommandBuffer *cmd, NVNcounterType type)
NVN_API(nvnCommandBufferResetCounter) { REC(cmd_of(c), OP_RESET_COUNTER, p_reset_counter)->type = (uint32_t)arg_x(c, 1); }
// void nvnCommandBufferReportCounter(NVNcommandBuffer *cmd, NVNcounterType type, NVNbufferAddress address)
NVN_API(nvnCommandBufferReportCounter) {
    *REC(cmd_of(c), OP_REPORT_COUNTER, p_report_counter) = (p_report_counter){(uint32_t)arg_x(c, 1), arg_x(c, 2)};
}
// void nvnCommandBufferCopyBufferToBuffer(NVNcommandBuffer *cmd, NVNbufferAddress src, NVNbufferAddress dst,
// size_t size, int flags)
NVN_API(nvnCommandBufferCopyBufferToBuffer) {
    *REC(cmd_of(c), OP_COPY_B2B, p_copy_b2b) = (p_copy_b2b){arg_x(c, 1), arg_x(c, 2), arg_x(c, 3)};
}
// void nvnCommandBufferUpdateUniformBuffer(NVNcommandBuffer *cmd, NVNbufferAddress buffer, size_t buffer_size,
// ptrdiff_t offset, size_t size, const void *data): the data is copied at record time (the caller may change it
// afterwards) and written into the buffer at replay
NVN_API(nvnCommandBufferUpdateUniformBuffer) {
    uint64_t dst = arg_x(c, 1) + arg_x(c, 3), n = arg_x(c, 4);
    const void *data = arg_p(c, 5);
    if (n > (16u << 20)) rt_fatal("nvn: UpdateUniformBuffer of %#llx bytes", (unsigned long long)n);
    p_update_ub *r = rec(cmd_of(c), OP_UPDATE_UB, offsetof(p_update_ub, data) + n);
    r->dst = dst;
    r->size = n;
    memcpy(r->data, data, n);
}

// ---------- CommandBuffer: render state, payloads of nvn_obj.h
// void nvnCommandBufferSetRenderTargets(NVNcommandBuffer *cmd, int n, const NVNtexture *const *colors,
// const NVNtextureView *const *color_views, const NVNtexture *depth, const NVNtextureView *depth_view)
NVN_API(nvnCommandBufferSetRenderTargets) {
    int n = (int)arg_x(c, 1);
    const NVNtexture *const *ct = arg_p(c, 2);
    const NVNtextureView *const *cv = arg_p(c, 3);
    const NVNtexture *dt = arg_p(c, 4);
    const NVNtextureView *dv = arg_p(c, 5);
    if (n < 0 || n > 8) {
        rt_log("nvn: SetRenderTargets with %d colour targets", n);
        n = n < 0 ? 0 : 8;
    }
    p_set_rt *r = REC(cmd_of(c), OP_SET_RT, p_set_rt);
    r->n = n;
    for (int i = 0; i < n; i++) {
        r->color[i] = ct ? tex_pin(ct[i]) : NULL;
        copy_view(&r->cview[i], &r->has_cview[i], cv ? cv[i] : NULL);
    }
    r->depth = tex_pin(dt);
    copy_view(&r->dview, &r->has_dview, dv);
}
// void nvnCommandBufferClearColor(NVNcommandBuffer *cmd, int index, const float *rgba, int mask)
NVN_API(nvnCommandBufferClearColor) {
    p_clear_color *r = REC(cmd_of(c), OP_CLEAR_COLOR, p_clear_color);
    r->index = (int)arg_x(c, 1);
    r->mask = (int)arg_x(c, 3);
    memcpy(r->rgba, arg_p(c, 2), 16);
}
// void nvnCommandBufferClearDepthStencil(NVNcommandBuffer *cmd, float depth, NVNboolean depth_mask, int stencil,
// int stencil_mask)
NVN_API(nvnCommandBufferClearDepthStencil) {
    *REC(cmd_of(c), OP_CLEAR_DS, p_clear_ds) = (p_clear_ds){arg_s(c, 0), nvn_arg_bool(c, 1), (int)arg_x(c, 2), (int)arg_x(c, 3)};
}
static void set_viewports(cmd_t *o, int first, int n, const float *v) {
    if (first < 0 || n < 0 || first + n > 16) {
        rt_log("nvn: SetViewports first %d n %d", first, n);
        return;
    }
    p_viewports *r = REC(o, OP_VIEWPORTS, p_viewports);
    r->first = first;
    r->n = n;
    for (int i = 0; i < n; i++) memcpy(r->v[i], v + 4 * i, 16);
}
// void nvnCommandBufferSetViewports(NVNcommandBuffer *cmd, int first, int n, const float *xywh)
NVN_API(nvnCommandBufferSetViewports) { set_viewports(cmd_of(c), (int)arg_x(c, 1), (int)arg_x(c, 2), arg_p(c, 3)); }
// void nvnCommandBufferSetViewport(NVNcommandBuffer *cmd, int x, int y, int w, int h)
NVN_API(nvnCommandBufferSetViewport) {
    float v[4] = {(float)(int)arg_x(c, 1), (float)(int)arg_x(c, 2), (float)(int)arg_x(c, 3), (float)(int)arg_x(c, 4)};
    set_viewports(cmd_of(c), 0, 1, v);
}
static void set_scissor(cmd_t *o, int x, int y, int w, int h) { *REC(o, OP_SCISSOR, p_scissor) = (p_scissor){x, y, w, h}; }
// void nvnCommandBufferSetScissor(NVNcommandBuffer *cmd, int x, int y, int w, int h)
NVN_API(nvnCommandBufferSetScissor) {
    set_scissor(cmd_of(c), (int)arg_x(c, 1), (int)arg_x(c, 2), (int)arg_x(c, 3), (int)arg_x(c, 4));
}
// void nvnCommandBufferSetScissors(NVNcommandBuffer *cmd, int first, int n, const int *xywh): the replay keeps one
// scissor (index 0); other indices matter only to shaders that select a viewport index, so differing ones are reported
NVN_API(nvnCommandBufferSetScissors) {
    int first = (int)arg_x(c, 1), n = (int)arg_x(c, 2);
    const int *r = arg_p(c, 3);
    if (first < 0 || n < 0 || first + n > 16) rt_fatal("nvn: SetScissors first %d n %d", first, n);
    for (int i = 1; i < n; i++)
        if (memcmp(r + 4 * i, r, 16)) {
            static int once;
            if (!once++) rt_log("nvn: SetScissors: differing scissor %d ignored (single-scissor replay)", first + i);
        }
    if (first == 0 && n > 0) set_scissor(cmd_of(c), r[0], r[1], r[2], r[3]);
}
static void set_depth_range(cmd_t *o, float n, float f) { *REC(o, OP_DEPTH_RANGE, p_depth_range) = (p_depth_range){n, f}; }
// void nvnCommandBufferSetDepthRange(NVNcommandBuffer *cmd, float near, float far)
NVN_API(nvnCommandBufferSetDepthRange) { set_depth_range(cmd_of(c), arg_s(c, 0), arg_s(c, 1)); }
// void nvnCommandBufferSetDepthRanges(NVNcommandBuffer *cmd, int first, int n, const float *ranges)
NVN_API(nvnCommandBufferSetDepthRanges) {
    int first = (int)arg_x(c, 1), n = (int)arg_x(c, 2);
    const float *r = arg_p(c, 3);
    if (first < 0 || n < 0 || first + n > 16) rt_fatal("nvn: SetDepthRanges first %d n %d", first, n);
    for (int i = 1; i < n; i++)
        if (memcmp(r + 2 * i, r, 8)) {
            static int once;
            if (!once++) rt_log("nvn: SetDepthRanges: differing range %d ignored (single-range replay)", first + i);
        }
    if (first == 0 && n > 0) set_depth_range(cmd_of(c), r[0], r[1]);
}
// void nvnCommandBufferSetDepthClamp / SetRenderEnable / SetRasterizerDiscard(NVNcommandBuffer *cmd, NVNboolean enable)
NVN_API(nvnCommandBufferSetDepthClamp) { REC(cmd_of(c), OP_DEPTH_CLAMP, p_flag)->value = nvn_arg_bool(c, 1) != 0; }
NVN_API(nvnCommandBufferSetRenderEnable) { REC(cmd_of(c), OP_RENDER_ENABLE, p_flag)->value = nvn_arg_bool(c, 1) != 0; }
// Rasterizer discard runs vertex work without rasterising; with no transform feedback that equals not drawing.
NVN_API(nvnCommandBufferSetRasterizerDiscard) { REC(cmd_of(c), OP_RASTER_DISCARD, p_flag)->value = nvn_arg_bool(c, 1) != 0; }
// void nvnCommandBufferSetPrimitiveRestart(NVNcommandBuffer *cmd, NVNboolean enable, int index): TOTK draws its
// terrain and cliff strips with 16-bit indices and restart at 0xffff; the replay applies it per indexed draw (op_draw_idx)
NVN_API(nvnCommandBufferSetPrimitiveRestart) {
    *REC(cmd_of(c), OP_PRIM_RESTART, p_prim_restart) = (p_prim_restart){nvn_arg_bool(c, 1) != 0, (uint32_t)arg_x(c, 2)};
}
// void nvnCommandBufferSetRenderEnableConditional(NVNcommandBuffer *cmd, NVNconditionalRenderMode mode,
// NVNbufferAddress counters): rendering is enabled when the two NVNcounterData.counter values at addr / addr+16
// compare equal (mode 0) or not equal (mode 1). TOTK gates most of its ClearColor commands with it; the replay
// evaluates it in GPU order.
NVN_API(nvnCommandBufferSetRenderEnableConditional) {
    int m = (int)arg_x(c, 1);
    if (m != 0 && m != 1) rt_fatal("nvn: SetRenderEnableConditional: unknown mode %d", m);
    p_render_cond *r = REC(cmd_of(c), OP_RENDER_COND, p_render_cond);
    r->mode = m;
    r->addr = arg_x(c, 2);
}
void nvn_bind_program(p_bind_program *b, const prog_t *p, int stages) {
    memset(b, 0, sizeof *b);
    b->prog = p, b->stages = stages;
    if (!p) return;
    b->serial = p->serial;
    for (uint32_t i = 0; i < p->nstage && i < 6; i++) {   // the first entry of each stage, as the replay took it
        const uint8_t *ctl = p->sd[i].control;
        if (!ctl || !p->sd[i].data) continue;
        uint32_t st;
        memcpy(&st, ctl + 0x714, 4);
        int k = st == 0 ? 0 : st == 1 ? 1 : st == 5 ? 2 : -1;
        if (k < 0 || b->st[k].ctl) continue;
        b->st[k].ctl = ctl, b->st[k].code = (const uint8_t *)(uintptr_t)p->sd[i].data;
        memcpy(&b->st[k].len, ctl + 0x704, 4);
        memcpy(&b->st[k].c1, ctl + 0x700, 4);
    }
}
// void nvnCommandBufferBindProgram(NVNcommandBuffer *cmd, const NVNprogram *program, int stages)
NVN_API(nvnCommandBufferBindProgram) {
    cmd_t *o = cmd_of(c);
    nvn_bind_program(REC(o, OP_BIND_PROGRAM, p_bind_program), arg_p(c, 1), (int)arg_x(c, 2));
    hw_fix(o, 24);   // the record's size before it carried the stages: what the game was measured with
}
// void nvnCommandBufferBind{Blend,Color,ChannelMask,Multisample,Polygon,DepthStencil}State(NVNcommandBuffer *cmd,
// const NVN*State *state): the state object's bytes are copied (p_bind_state.kind order)
static void bind_state(const Cpu *c, int kind, size_t n) {
    p_bind_state *r = REC(cmd_of(c), OP_BIND_STATE, p_bind_state);
    r->kind = kind;
    memcpy(r->bytes, arg_p(c, 1), n);
}
NVN_API(nvnCommandBufferBindBlendState) { bind_state(c, 0, sizeof(blend_st)); }
NVN_API(nvnCommandBufferBindColorState) { bind_state(c, 1, sizeof(color_st)); }
NVN_API(nvnCommandBufferBindChannelMaskState) { bind_state(c, 2, sizeof(chmask_st)); }
NVN_API(nvnCommandBufferBindMultisampleState) { bind_state(c, 3, sizeof(ms_st)); }
NVN_API(nvnCommandBufferBindPolygonState) { bind_state(c, 4, sizeof(poly_st)); }
NVN_API(nvnCommandBufferBindDepthStencilState) { bind_state(c, 5, sizeof(ds_st)); }
// void nvnCommandBufferSetPointSize(NVNcommandBuffer *cmd, float size): recorded as bind-state kind 6 with the float as payload
NVN_API(nvnCommandBufferSetPointSize) {
    p_bind_state *r = REC(cmd_of(c), OP_BIND_STATE, p_bind_state);
    float s = arg_s(c, 0);
    r->kind = 6;
    memcpy(r->bytes, &s, sizeof s);
}
// void nvnCommandBufferBindVertexAttribState(NVNcommandBuffer *cmd, int n, const NVNvertexAttribState *states)
NVN_API(nvnCommandBufferBindVertexAttribState) {
    cmd_t *o = cmd_of(c);
    int n = (int)arg_x(c, 1);
    if (n < 0 || n > 16) { rt_log("nvn: BindVertexAttribState n %d", n); return; }
    p_bind_vattr *r = RECN(o, OP_BIND_VATTR, p_bind_vattr, st, n);
    r->first = 0;
    r->n = n;
    memcpy(r->st, arg_p(c, 2), 4 * (size_t)n);
    hw_fix(o, 68);   // the driver always writes all 16 attribute formats: 17 words
}
// void nvnCommandBufferBindVertexStreamState(NVNcommandBuffer *cmd, int n, const NVNvertexStreamState *states)
NVN_API(nvnCommandBufferBindVertexStreamState) {
    cmd_t *o = cmd_of(c);
    int n = (int)arg_x(c, 1);
    if (n < 0 || n > 16) { rt_log("nvn: BindVertexStreamState n %d", n); return; }
    p_bind_vstream *r = RECN(o, OP_BIND_VSTREAM, p_bind_vstream, st, n);
    r->first = 0;
    r->n = n;
    memcpy(r->st, arg_p(c, 2), 8 * (size_t)n);
    hw_fix(o, 4 * (16 + (size_t)n));
}
static void bind_vertex_buffers(cmd_t *o, int first, int n, const NVNbufferRange *rg) {
    if (first < 0 || n < 0 || first + n > 16) { rt_log("nvn: BindVertexBuffers first %d n %d", first, n); return; }
    p_bind_vbuf *r = RECN(o, OP_BIND_VBUF, p_bind_vbuf, r, n);
    r->first = first;
    r->n = n;
    memcpy(r->r, rg, sizeof *rg * (size_t)n);
    hw_fix(o, 24 * (size_t)n);
}
// void nvnCommandBufferBindVertexBuffers(NVNcommandBuffer *cmd, int first, int n, const NVNbufferRange *ranges)
NVN_API(nvnCommandBufferBindVertexBuffers) { bind_vertex_buffers(cmd_of(c), (int)arg_x(c, 1), (int)arg_x(c, 2), arg_p(c, 3)); }
// void nvnCommandBufferBindVertexBuffer(NVNcommandBuffer *cmd, int index, NVNbufferAddress address, size_t size)
NVN_API(nvnCommandBufferBindVertexBuffer) {
    NVNbufferRange r = {arg_x(c, 2), arg_x(c, 3)};
    bind_vertex_buffers(cmd_of(c), (int)arg_x(c, 1), 1, &r);
}
// Uniform and storage buffers: one record per binding (CB_SIZE/ADDRESS 4 words + CB_BIND 1 on hardware).
static void bind_buffers(const Cpu *c, uint32_t op) {   // (cmd, stage, first, n, const NVNbufferRange *ranges)
    cmd_t *o = cmd_of(c);
    int st = (int)arg_x(c, 1), first = (int)arg_x(c, 2), n = (int)arg_x(c, 3);
    const NVNbufferRange *rg = arg_p(c, 4);
    for (int i = 0; i < n; i++) {
        *REC(o, op, p_bind_buf) = (p_bind_buf){st, first + i, rg[i].address, rg[i].size};
        hw_fix(o, 20);
    }
}
static void bind_buffer(const Cpu *c, uint32_t op) {    // (cmd, stage, index, NVNbufferAddress address, size_t size)
    cmd_t *o = cmd_of(c);
    *REC(o, op, p_bind_buf) = (p_bind_buf){(int)arg_x(c, 1), (int)arg_x(c, 2), arg_x(c, 3), arg_x(c, 4)};
    hw_fix(o, 20);
}
NVN_API(nvnCommandBufferBindUniformBuffer) { bind_buffer(c, OP_BIND_UBO); }
NVN_API(nvnCommandBufferBindUniformBuffers) { bind_buffers(c, OP_BIND_UBO); }
NVN_API(nvnCommandBufferBindStorageBuffer) { bind_buffer(c, OP_BIND_SSBO); }
NVN_API(nvnCommandBufferBindStorageBuffers) { bind_buffers(c, OP_BIND_SSBO); }
// Texture, image and separate handle binds. A deferred bind (NVN 55 *Deferred entry points, the fallback of the inline
// fast paths) keeps the pointer to the game's handle array: the original driver (sdk+0x46cc00 BindTexturesDeferred)
// reads the handles when the command buffer is submitted, and the game fills its material handle tables after
// recording and before the submit (nvn_submit_prepare). hw_bytes: the hardware size of the plain variant.
static void bind_handles(cmd_t *o, uint32_t op, int st, int first, int n, const uint64_t *h, int deferred, size_t hw_bytes) {
    if (n < 0 || n > 32) { rt_log("nvn: bind of %d handles", n); return; }
    p_bind_handles *r = RECN(o, op, p_bind_handles, h, n);
    r->stage = st;
    r->first = first;
    r->n = n;
    r->src = deferred ? (uint64_t)(uintptr_t)h : 0;
    memcpy(r->h, h, 8 * (size_t)n);
    hw_fix(o, hw_bytes ? hw_bytes : 16 + 4 * (size_t)n);   // macro 7 + method 0x1a2c + CB_POS + one word per binding
}
static void bind_handle_array(const Cpu *c, uint32_t op, int deferred, int wide) {   // (cmd, stage, first, n, handles)
    int n = (int)arg_x(c, 3);
    bind_handles(cmd_of(c), op, (int)arg_x(c, 1), (int)arg_x(c, 2), n, arg_p(c, 4), deferred,
                 wide && n >= 0 && n <= 32 ? 16 + 8 * (size_t)n : 0);
}
static void bind_one_handle(const Cpu *c, uint32_t op, size_t hw_bytes) {   // (cmd, stage, index, handle)
    uint64_t v = arg_x(c, 3);
    bind_handles(cmd_of(c), op, (int)arg_x(c, 1), (int)arg_x(c, 2), 1, &v, 0, hw_bytes);
}
// Combined texture handles share the texture slots with separate textures (sampler id in bits 20 and up). Images
// (writable textures): handle = texture pool index; the game does not call RegisterImage, images and textures share
// their registration.
NVN_API(nvnCommandBufferBindTexture) { bind_one_handle(c, OP_BIND_TEX, 0); }
NVN_API(nvnCommandBufferBindTextures) { bind_handle_array(c, OP_BIND_TEX, 0, 0); }
NVN_API(nvnCommandBufferBindImage) { bind_one_handle(c, OP_BIND_IMG, 24); }
NVN_API(nvnCommandBufferBindImages) { bind_handle_array(c, OP_BIND_IMG, 0, 1); }
NVN_API(nvnCommandBufferBindSeparateTexture) { bind_one_handle(c, OP_BIND_TEX, 24); }
NVN_API(nvnCommandBufferBindSeparateTextures) { bind_handle_array(c, OP_BIND_TEX, 0, 1); }
NVN_API(nvnCommandBufferBindSeparateSampler) { bind_one_handle(c, OP_BIND_SAMP, 24); }
NVN_API(nvnCommandBufferBindSeparateSamplers) { bind_handle_array(c, OP_BIND_SAMP, 0, 1); }
// void nvnCommandBufferBind{Textures,Images,SeparateTextures,SeparateSamplers}Deferred(NVNcommandBuffer *cmd,
// NVNshaderStage stage, int first, int n, const T *handles) (NVN 55, no prototype in nvn.h)
NVN_API(nvnCommandBufferBindTexturesDeferred) { bind_handle_array(c, OP_BIND_TEX, 1, 0); }
NVN_API(nvnCommandBufferBindImagesDeferred) { bind_handle_array(c, OP_BIND_IMG, 1, 1); }
NVN_API(nvnCommandBufferBindSeparateTexturesDeferred) { bind_handle_array(c, OP_BIND_TEX, 1, 1); }
NVN_API(nvnCommandBufferBindSeparateSamplersDeferred) { bind_handle_array(c, OP_BIND_SAMP, 1, 1); }
// void nvnCommandBufferBind{Uniform,Storage}BuffersDeferred(NVNcommandBuffer *cmd, NVNshaderStage stage, int first,
// int n, const NVNbufferRange *ranges): buffer ranges still bind at record time
NVN_API(nvnCommandBufferBindUniformBuffersDeferred) {
    static int once;
    if (!once++) NVN_LOG("BindUniformBuffersDeferred: buffer ranges bind at record time");
    bind_buffers(c, OP_BIND_UBO);
}
NVN_API(nvnCommandBufferBindStorageBuffersDeferred) {
    static int once;
    if (!once++) NVN_LOG("BindStorageBuffersDeferred: buffer ranges bind at record time");
    bind_buffers(c, OP_BIND_SSBO);
}
// void nvnCommandBufferSetStencil{ValueMask,Mask,Ref}(NVNcommandBuffer *cmd, NVNface face, int value)
NVN_API(nvnCommandBufferSetStencilValueMask) {
    *REC(cmd_of(c), OP_STENCIL, p_stencil) = (p_stencil){(int)arg_x(c, 1), (int)arg_x(c, 2), 0, 0, 0};
}
NVN_API(nvnCommandBufferSetStencilMask) {
    *REC(cmd_of(c), OP_STENCIL, p_stencil) = (p_stencil){(int)arg_x(c, 1), 0, (int)arg_x(c, 2), 0, 1};
}
NVN_API(nvnCommandBufferSetStencilRef) {
    *REC(cmd_of(c), OP_STENCIL, p_stencil) = (p_stencil){(int)arg_x(c, 1), 0, 0, (int)arg_x(c, 2), 2};
}
// void nvnCommandBufferSetPolygonOffsetClamp(NVNcommandBuffer *cmd, float factor, float units, float clamp)
NVN_API(nvnCommandBufferSetPolygonOffsetClamp) {
    *REC(cmd_of(c), OP_POLY_OFFSET, p_poly_offset) = (p_poly_offset){arg_s(c, 0), arg_s(c, 1), arg_s(c, 2)};
}
// void nvnCommandBufferDrawArrays(NVNcommandBuffer *cmd, NVNdrawPrimitive prim, int first, int count)
NVN_API(nvnCommandBufferDrawArrays) {
    *REC(cmd_of(c), OP_DRAW, p_draw) = (p_draw){(int)arg_x(c, 1), (int)arg_x(c, 2), (int)arg_x(c, 3), 0, 1};
}
// void nvnCommandBufferDrawArraysInstanced(NVNcommandBuffer *cmd, NVNdrawPrimitive prim, int first, int count,
// int base_instance, int instances): zero instances draw nothing
NVN_API(nvnCommandBufferDrawArraysInstanced) {
    int inst = (int)arg_x(c, 5);
    if (inst <= 0) return;
    *REC(cmd_of(c), OP_DRAW, p_draw) = (p_draw){(int)arg_x(c, 1), (int)arg_x(c, 2), (int)arg_x(c, 3), (int)arg_x(c, 4), inst};
}
// void nvnCommandBufferDrawElements(NVNcommandBuffer *cmd, NVNdrawPrimitive prim, NVNindexType type, int count,
// NVNbufferAddress indices)
NVN_API(nvnCommandBufferDrawElements) {
    cmd_t *o = cmd_of(c);
    int count = (int)arg_x(c, 3);
    uint64_t ibuf = arg_x(c, 4);
    uint32_t fade = grass_fade_word(c, &count, &ibuf);
    if (count || !arg_x(c, 3))
        *REC(o, OP_DRAW_IDX, p_draw_idx) = (p_draw_idx){(int16_t)arg_x(c, 1), fade != 0, (int)arg_x(c, 2), count, 0, (int)fade, 1, ibuf};
    hw_fix(o, 48);
}
// void nvnCommandBufferDrawElementsBaseVertex(..., NVNbufferAddress indices, int base_vertex)
NVN_API(nvnCommandBufferDrawElementsBaseVertex) {
    cmd_t *o = cmd_of(c);
    *REC(o, OP_DRAW_IDX, p_draw_idx) =
        (p_draw_idx){(int16_t)arg_x(c, 1), 0, (int)arg_x(c, 2), (int)arg_x(c, 3), (int)arg_x(c, 5), 0, 1, arg_x(c, 4)};
    hw_fix(o, 44);
}
// void nvnCommandBufferDrawElementsInstanced(..., NVNbufferAddress indices, int base_vertex, int base_instance,
// int instances): assumed to use the 6-parameter draw macro of the base-vertex form (unverified)
NVN_API(nvnCommandBufferDrawElementsInstanced) {
    cmd_t *o = cmd_of(c);
    *REC(o, OP_DRAW_IDX, p_draw_idx) = (p_draw_idx){(int16_t)arg_x(c, 1), 0, (int)arg_x(c, 2), (int)arg_x(c, 3),
                                                    (int)arg_x(c, 5), (int)arg_x(c, 6), (int)arg_x(c, 7), arg_x(c, 4)};
    hw_fix(o, 44);
}
// void nvnCommandBufferDrawElementsIndirect(NVNcommandBuffer *cmd, NVNdrawPrimitive prim, NVNindexType type,
// NVNbufferAddress indices, NVNbufferAddress indirect): the arguments at indirect are often GPU-written, so the replay
// draws with vkCmdDrawIndexedIndirect from the pool buffer (nxnative hle_nvn.c, SavageWindRecomp cmdbuf.c)
NVN_API(nvnCommandBufferDrawElementsIndirect) {
    *REC(cmd_of(c), OP_DRAW_IDX_IND, p_draw_idx_ind) = (p_draw_idx_ind){(int)arg_x(c, 1), (int)arg_x(c, 2), arg_x(c, 3), arg_x(c, 4)};
}
// void nvnCommandBufferDispatchCompute(NVNcommandBuffer *cmd, int x, int y, int z): caller = the game's return address
NVN_API(nvnCommandBufferDispatchCompute) {
    *REC(cmd_of(c), OP_DISPATCH, p_dispatch) = (p_dispatch){(int)arg_x(c, 1), (int)arg_x(c, 2), (int)arg_x(c, 3), c->x[30]};
}
// void nvnCommandBufferDispatchComputeIndirect(NVNcommandBuffer *cmd, NVNbufferAddress indirect): vkCmdDispatchIndirect
NVN_API(nvnCommandBufferDispatchComputeIndirect) {
    *REC(cmd_of(c), OP_DISPATCH_IND, p_dispatch_ind) = (p_dispatch_ind){arg_x(c, 1), c->x[30]};
}
// void nvnCommandBufferClearBuffer(NVNcommandBuffer *cmd, NVNbufferAddress addr, size_t size, uint32_t value)
NVN_API(nvnCommandBufferClearBuffer) {
    *REC(cmd_of(c), OP_CLEAR_BUF, p_clear_buf) = (p_clear_buf){arg_x(c, 1), arg_x(c, 2), (uint32_t)arg_x(c, 3), 0};
}
// void nvnCommandBufferReportValue(NVNcommandBuffer *cmd, uint32_t value, NVNbufferAddress addr): the value lands when
// the GPU reaches this point. Recorded as a 4-byte ClearBuffer, so it stays in GPU order with the ClearBuffer resets of
// the same counter (main+0x7b9274 modes 1-3) and works in CPU-invisible pools; the CPU sees it after the fence, as a
// counter report.
NVN_API(nvnCommandBufferReportValue) {
    *REC(cmd_of(c), OP_CLEAR_BUF, p_clear_buf) = (p_clear_buf){arg_x(c, 2), 4, (uint32_t)arg_x(c, 1), 0};
}
// Colour reduction is a Maxwell bandwidth hint for blending into compressed targets: no effect on the result.
// void nvnCommandBufferSetColorReductionEnable(cmd, NVNboolean enable), SetColorReductionThresholds(cmd, class, const int *)
NVN_API(nvnCommandBufferSetColorReductionEnable) { (void)c; }
NVN_API(nvnCommandBufferSetColorReductionThresholds) { (void)c; }
// void nvnCommandBufferBarrier(NVNcommandBuffer *cmd, int bits)
NVN_API(nvnCommandBufferBarrier) { REC(cmd_of(c), OP_BARRIER, p_barrier)->bits = (int)arg_x(c, 1); }
// void nvnCommandBufferSetTexturePool / SetSamplerPool(NVNcommandBuffer *cmd, const NVNtexturePool / NVNsamplerPool *)
NVN_API(nvnCommandBufferSetTexturePool) { REC(cmd_of(c), OP_SET_TEX_POOL, p_set_pool)->pool = arg_p(c, 1); }
NVN_API(nvnCommandBufferSetSamplerPool) { REC(cmd_of(c), OP_SET_SAMP_POOL, p_set_pool)->pool = arg_p(c, 1); }
// void nvnCommandBufferCopyBufferToTexture(NVNcommandBuffer *cmd, NVNbufferAddress src, const NVNtexture *dst,
// const NVNtextureView *view, const NVNcopyRegion *region, int flags)
NVN_API(nvnCommandBufferCopyBufferToTexture) {
    p_copy_b2t *o = REC(cmd_of(c), OP_COPY_B2T, p_copy_b2t);
    o->src = arg_x(c, 1);
    o->tex = tex_pin(arg_p(c, 2));
    copy_view(&o->view, &o->has_view, arg_p(c, 3));
    o->r = *(const NVNcopyRegion *)arg_p(c, 4);
    o->flags = (int)arg_x(c, 5);
}
// void nvnCommandBufferCopyTextureToBuffer(NVNcommandBuffer *cmd, const NVNtexture *src, const NVNtextureView *view,
// const NVNcopyRegion *region, NVNbufferAddress dst, int flags): p_copy_b2t with src = the destination address
NVN_API(nvnCommandBufferCopyTextureToBuffer) {
    p_copy_b2t *o = REC(cmd_of(c), OP_COPY_T2B, p_copy_b2t);
    o->src = arg_x(c, 4);
    o->tex = tex_pin(arg_p(c, 1));
    copy_view(&o->view, &o->has_view, arg_p(c, 2));
    o->r = *(const NVNcopyRegion *)arg_p(c, 3);
    o->flags = (int)arg_x(c, 5);
}
// void nvnCommandBufferClearTexture{,ui}(NVNcommandBuffer *cmd, const NVNtexture *tex, const NVNtextureView *view,
// const NVNcopyRegion *region, const float / uint32_t *rgba, int mask)
static void clear_texture(const Cpu *c, int is_uint) {
    p_clear_tex *o = REC(cmd_of(c), OP_CLEAR_TEX, p_clear_tex);
    o->tex = tex_pin(arg_p(c, 1));
    copy_view(&o->view, &o->has_view, arg_p(c, 2));
    o->r = *(const NVNcopyRegion *)arg_p(c, 3);
    o->mask = (int)arg_x(c, 5);
    o->is_uint = (uint8_t)is_uint;
    memcpy(o->c.u, arg_p(c, 4), 16);
}
NVN_API(nvnCommandBufferClearTexture) { clear_texture(c, 0); }
NVN_API(nvnCommandBufferClearTextureui) { clear_texture(c, 1); }
// void nvnCommandBufferCopyTextureToTexture(NVNcommandBuffer *cmd, const NVNtexture *src, const NVNtextureView *src_view,
// const NVNcopyRegion *src_region, const NVNtexture *dst, const NVNtextureView *dst_view,
// const NVNcopyRegion *dst_region, int flags)
NVN_API(nvnCommandBufferCopyTextureToTexture) {
    p_copy_t2t *o = REC(cmd_of(c), OP_COPY_T2T, p_copy_t2t);
    o->src = tex_pin(arg_p(c, 1));
    o->dst = tex_pin(arg_p(c, 4));
    copy_view(&o->sv, &o->has_sv, arg_p(c, 2));
    copy_view(&o->dv, &o->has_dv, arg_p(c, 5));
    o->sr = *(const NVNcopyRegion *)arg_p(c, 3);
    o->dr = *(const NVNcopyRegion *)arg_p(c, 6);
    o->flags = (int)arg_x(c, 7);
}
// void nvnCommandBufferDownsample(NVNcommandBuffer *cmd, const NVNtexture *src, const NVNtexture *dst): level 0 of src
// into level 0 of dst, whole extents, filtered. Recorded as a linear-filter texture copy: copy_t2t resolves a
// multisample source into an equal-size target and blits (2x2 average at half size) between sizes. As nxnative
// hle_nvn.c and SavageWindRecomp cmdbuf.c record it; docs/maxwell.md 1.19.
NVN_API(nvnCommandBufferDownsample) {
    p_copy_t2t *o = REC(cmd_of(c), OP_COPY_T2T, p_copy_t2t);
    o->src = tex_pin(arg_p(c, 1));
    o->dst = tex_pin(arg_p(c, 2));
    if (o->src) o->sr = (NVNcopyRegion){0, 0, 0, (int)o->src->d.width, (int)o->src->d.height, 1};
    if (o->dst) o->dr = (NVNcopyRegion){0, 0, 0, (int)o->dst->d.width, (int)o->dst->d.height, 1};
    o->flags = NVN_COPY_FLAGS_LINEAR_FILTER_BIT;
}
// void nvnCommandBufferSetCopyRowStride(NVNcommandBuffer *cmd, ptrdiff_t stride)
NVN_API(nvnCommandBufferSetCopyRowStride) { REC(cmd_of(c), OP_COPY_STRIDE, p_copy_stride)->stride = (int64_t)arg_x(c, 1); }
// void nvnCommandBufferSetBlendColor(NVNcommandBuffer *cmd, const float *rgba)
NVN_API(nvnCommandBufferSetBlendColor) { memcpy(REC(cmd_of(c), OP_BLEND_COLOR, p_blend_color)->rgba, arg_p(c, 1), 16); }

// Commands without an effect on this replay (hle_nvn.c g_nops): WaitSync and WaitEvent order work against other queues
// or the CPU, and every submit replays in order on one queue; shader scratch memory and the tessellation patch size
// have no host counterpart the replay needs.
// void nvnCommandBufferWaitSync(NVNcommandBuffer *cmd, const NVNsync *sync), WaitEvent(cmd, const NVNevent *event,
// NVNeventWaitMode mode, uint32_t value), SetShaderScratchMemory(cmd, const NVNmemoryPool *pool, ptrdiff_t offset,
// size_t size), SetPatchSize(cmd, int size)
NVN_API(nvnCommandBufferWaitSync) { (void)c; }
NVN_API(nvnCommandBufferWaitEvent) { (void)c; }
NVN_API(nvnCommandBufferSetShaderScratchMemory) { (void)c; }
NVN_API(nvnCommandBufferSetPatchSize) { (void)c; }

// void nvnCommandBufferFenceSync(NVNcommandBuffer *cmd, NVNsync *sync, NVNsyncCondition condition, int flags): the sync
// is signaled once the GPU ran every command before it. Here it is fenced at the value of the whole submit that carries
// the record (nvn_submit_fence_syncs), which completes no earlier than the console's point. The game never calls it;
// mod plugins do (Zonai Fieldworks' native-font renderer).
NVN_API(nvnCommandBufferFenceSync) {
    __atomic_store_n(&fence_sync_recorded, 1, __ATOMIC_RELAXED);
    REC(cmd_of(c), OP_FENCE_SYNC, p_fence_sync)->sync = arg_p(c, 1);
}

// ---------- submit
// What the console reads at the submit call is read here, on the game thread: every handle must be a live recording,
// and deferred binds take the handles the game's arrays hold now (the game fills its tables for the next frame as soon
// as the submit returns). The result is written into the recording copy.
static uint64_t def_reads, def_changed, n_clones;

// The uniform buffer binds of the last submission this thread prepared without the asynchronous replay, in op order,
// gathered by resolve_deferred's walk for the uniform snapshot (nvn_submit_ubo_binds): with the replay on the
// submitting thread, the snapshot would otherwise walk every op of the same command stream again right after.
static int ubo_log_on;   // nvn_submit_ubo_log: the snapshot reads the list
static _Thread_local struct {
    p_bind_buf *v;
    uint64_t *h;          // the handles the list was gathered from
    uint32_t n, cap, nh, ch;
    int valid;            // gathered by the last nvn_submit_prepare on this thread and not taken yet
} ubo_log;

static int ubo_log_push(const p_bind_buf *b) {
    if (ubo_log.n == ubo_log.cap) {
        uint32_t cap = ubo_log.cap ? ubo_log.cap * 2 : 4096;
        p_bind_buf *v = realloc(ubo_log.v, sizeof *v * cap);
        if (!v) return 0;
        ubo_log.v = v, ubo_log.cap = cap;
    }
    ubo_log.v[ubo_log.n++] = *b;
    return 1;
}

static int ubo_log_push_n(const p_bind_buf *src, uint32_t count) {
    if (!count) return 1;
    if (ubo_log.n + count > ubo_log.cap) {
        uint32_t cap = ubo_log.cap ? ubo_log.cap : 4096;
        while (cap < ubo_log.n + count) {
            if (cap > UINT32_MAX / 2) return 0;
            cap *= 2;
        }
        p_bind_buf *v = realloc(ubo_log.v, sizeof *v * cap);
        if (!v) return 0;
        ubo_log.v = v, ubo_log.cap = cap;
    }
    memcpy(ubo_log.v + ubo_log.n, src, sizeof *src * (size_t)count);
    ubo_log.n += count;
    return 1;
}

static inline void resolve_one_def(p_bind_handles *b) {
    uint64_t cur[32];
    memcpy(cur, (const void *)(uintptr_t)b->src, 8 * (size_t)b->n);
    __atomic_fetch_add(&def_reads, 1, __ATOMIC_RELAXED);
    if (memcmp(cur, b->h, 8 * (size_t)b->n)) {
        if (__atomic_fetch_add(&def_changed, 1, __ATOMIC_RELAXED) < 6)
            NVN_LOG("deferred bind read new handles at submit: stage %d slot %d, %#llx at record -> %#llx",
                    b->stage, b->first, (unsigned long long)b->h[0], (unsigned long long)cur[0]);
        memcpy(b->h, cur, 8 * (size_t)b->n);
    }
}

static int resolve_deferred(const uint8_t *p, int depth, int *log) {   // returns the number of deferred binds
    int nd = 0;
    for (;;) {
        op_hdr h;
        memcpy(&h, p, sizeof h);
        if (h.size < 8 || (h.size & 7) || h.op >= OP_COUNT_)
            rt_fatal("nvn: corrupt recording at %p while resolving deferred binds (op %u size %u)", (const void *)p,
                     h.op, h.size);
        if (h.op == OP_END) return nd;
        if (h.op == OP_JUMP) {
            memcpy(&p, p + 8, 8);
            continue;
        }
        if (h.op == OP_CALL) {
            uint64_t t;
            memcpy(&t, p + 8, 8);
            if (depth >= 16) rt_fatal("nvn: deferred bind resolution: call depth over 16");
            nd += resolve_deferred((const uint8_t *)(uintptr_t)t, depth + 1, log);
        } else if (h.op == OP_BIND_UBO) {
            if (log && *log && !ubo_log_push((const p_bind_buf *)(uintptr_t)(p + 8))) *log = 0;
        } else if (h.op == OP_BIND_TEX || h.op == OP_BIND_IMG || h.op == OP_BIND_SAMP) {
            p_bind_handles *b = (p_bind_handles *)(uintptr_t)(p + 8);
            if (b->src && b->n > 0 && b->n <= 32) {
                nd++;
                resolve_one_def(b);
            }
        }
        p += h.size;
    }
}

typedef struct {
    const p_bind_handles **defs;
    uint32_t ndefs, cdefs;
    p_bind_buf *ubos;
    uint32_t nubos, cubos;
    int bad;
} SubChk;

static void subchk_def(SubChk *ck, const p_bind_handles *b) {
    if (!ck) return;
    if (ck->ndefs == ck->cdefs) {
        uint32_t c = ck->cdefs ? ck->cdefs * 2 : 256;
        const p_bind_handles **v = realloc(ck->defs, sizeof *v * c);
        if (!v) { ck->bad = 1; return; }
        ck->defs = v, ck->cdefs = c;
    }
    ck->defs[ck->ndefs++] = b;
}

static void subchk_ubo(SubChk *ck, const p_bind_buf *src, uint32_t n) {
    if (!ck || !n) return;
    if (ck->nubos + n > ck->cubos) {
        uint32_t c = ck->cubos ? ck->cubos : 4096;
        while (c < ck->nubos + n) c *= 2;
        p_bind_buf *v = realloc(ck->ubos, sizeof *v * c);
        if (!v) { ck->bad = 1; return; }
        ck->ubos = v, ck->cubos = c;
    }
    memcpy(ck->ubos + ck->nubos, src, sizeof *src * (size_t)n);
    ck->nubos += n;
}

static int verify_walk(const uint8_t *p, int depth, SubChk *ck) {
    int nd = 0;
    for (;;) {
        op_hdr h;
        memcpy(&h, p, sizeof h);
        if (h.op == OP_END) return nd;
        if (h.op == OP_JUMP) { memcpy(&p, p + 8, 8); continue; }
        if (h.op == OP_CALL) {
            uint64_t t;
            memcpy(&t, p + 8, 8);
            nd += verify_walk((const uint8_t *)(uintptr_t)t, depth + 1, ck);
        } else if (h.op == OP_BIND_UBO) {
            subchk_ubo(ck, (const p_bind_buf *)(uintptr_t)(p + 8), 1);
        } else if (h.op == OP_BIND_TEX || h.op == OP_BIND_IMG || h.op == OP_BIND_SAMP) {
            const p_bind_handles *b = (const p_bind_handles *)(uintptr_t)(p + 8);
            if (b->src && b->n > 0 && b->n <= 32) { nd++; subchk_def(ck, b); }
        }
        p += h.size;
    }
}

static int resolve_indexed(const copy_prefix *pf, int depth, int *log, SubChk *ck) {
    if (!pf->sub_ok) {
        __atomic_fetch_add(&subidx_fallback, 1, __ATOMIC_RELAXED);
        if (!ck) return resolve_deferred((const uint8_t *)(pf + 1), depth, log);
        const uint8_t *p = (const uint8_t *)(pf + 1);
        int nd = 0;
        for (;;) {
            op_hdr h;
            memcpy(&h, p, sizeof h);
            if (h.op == OP_END) return nd;
            if (h.op == OP_JUMP) { memcpy(&p, p + 8, 8); continue; }
            if (h.op == OP_CALL) {
                uint64_t t;
                memcpy(&t, p + 8, 8);
                if (depth >= 16) rt_fatal("nvn: deferred bind resolution: call depth over 16");
                nd += resolve_indexed((const copy_prefix *)(uintptr_t)t - 1, depth + 1, log, ck);
            } else if (h.op == OP_BIND_UBO) {
                const p_bind_buf *ub = (const p_bind_buf *)(uintptr_t)(p + 8);
                if (log && *log && !ubo_log_push(ub)) *log = 0;
                subchk_ubo(ck, ub, 1);
            } else if (h.op == OP_BIND_TEX || h.op == OP_BIND_IMG || h.op == OP_BIND_SAMP) {
                p_bind_handles *b = (p_bind_handles *)(uintptr_t)(p + 8);
                if (b->src && b->n > 0 && b->n <= 32) { nd++; resolve_one_def(b); subchk_def(ck, b); }
            }
            p += h.size;
        }
    }
    if (!pf->sub_n) {
        __atomic_fetch_add(&subidx_hit, 1, __ATOMIC_RELAXED);
        if (pf->ubo_n) {
            if (log && *log && !ubo_log_push_n(pf->ubo_v, pf->ubo_n)) *log = 0;
            if (ck) subchk_ubo(ck, pf->ubo_v, pf->ubo_n);
        }
        return 0;
    }
    __atomic_fetch_add(&subidx_hit, 1, __ATOMIC_RELAXED);
    const uint8_t *r = (const uint8_t *)(pf + 1);
    uint32_t ui = 0;
    int nd = 0;
    for (uint32_t i = 0; i < pf->sub_n; i++) {
        uint32_t e = pf->sub_v[i], tag = e >> SUB_TAG_SHIFT, val = e & SUB_VAL_MASK;
        if (tag == SUB_UBO) {
            if (log && *log && !ubo_log_push_n(pf->ubo_v + ui, val)) *log = 0;
            if (ck) subchk_ubo(ck, pf->ubo_v + ui, val);
            ui += val;
        } else if (tag == SUB_CALL) {
            if (depth >= 16) rt_fatal("nvn: deferred bind resolution: call depth over 16");
            nd += resolve_indexed(pf->call_v[val], depth + 1, log, ck);
        } else {
            p_bind_handles *b = (p_bind_handles *)(uintptr_t)(r + ((size_t)val << 3) + 8);
            resolve_one_def(b);
            if (ck) subchk_def(ck, b);
            nd++;
        }
    }
    return nd;
}

static int resolve_checked(const copy_prefix *pf, int *log, uint64_t submit_now) {
    static __thread SubChk got, want;
    got.ndefs = got.nubos = got.bad = 0;
    want.ndefs = want.nubos = want.bad = 0;
    int nd_got = resolve_indexed(pf, 0, log, &got);
    int nd_want = verify_walk((const uint8_t *)(pf + 1), 0, &want);
    uint64_t nchk = __atomic_add_fetch(&subidx_checks, 1, __ATOMIC_RELAXED);
    int ok = nd_got == nd_want && !got.bad && !want.bad &&
             got.ndefs == want.ndefs && got.nubos == want.nubos &&
             (!got.ndefs || !memcmp(got.defs, want.defs, sizeof *got.defs * got.ndefs)) &&
             (!got.nubos || !memcmp(got.ubos, want.ubos, sizeof *got.ubos * got.nubos));
    if (!ok && __atomic_fetch_add(&subidx_mismatches, 1, __ATOMIC_RELAXED) < 8)
        rt_log("nvn: subidx check mismatch at submit %llu: nd %d/%d, defs %u/%u, ubos %u/%u, sub_ok %u",
               (unsigned long long)submit_now, nd_got, nd_want, got.ndefs, want.ndefs, got.nubos, want.nubos,
               pf->sub_ok);
    if (nchk % 600 == 0)
        rt_log("nvn: subidx check: %llu checks, %llu mismatches", (unsigned long long)nchk,
               (unsigned long long)__atomic_load_n(&subidx_mismatches, __ATOMIC_RELAXED));
    return nd_got;
}

static uint64_t prep_ns, prep_n;   // TOTK_TRACE=perf: nvn_submit_prepare's time (nvn_submit_prepare_ns)

void nvn_submit_prepare_ns(uint64_t *ns, uint64_t *calls) { *ns = prep_ns, *calls = prep_n; }

void nvn_submit_prepare(const uint64_t *handles, int n) {
    uint64_t t0 = rt_trace & RT_TRACE_PERF ? kern_now_ns() : 0;
    uint64_t now = __atomic_add_fetch(&nsubmits, 1, __ATOMIC_RELAXED);
    for (int i = 0; i < n; i++) copy_touch(handles[i], now, "QueueSubmitCommands", NULL);
    if (nvn_endhand_checking)   // the game holds the handles while it submits them
        for (int i = 0; i < n; i++) hand_verify((const copy_prefix *)(uintptr_t)handles[i] - 1, "submit");
    int log = __atomic_load_n(&ubo_log_on, __ATOMIC_RELAXED) && n > 0;
    ubo_log.valid = 0, ubo_log.n = 0;
    if (log && ubo_log.ch < (uint32_t)n) {
        uint64_t *h = realloc(ubo_log.h, sizeof *h * (size_t)n);
        if (h) ubo_log.h = h, ubo_log.ch = (uint32_t)n;
        else log = 0;
    }
    int sm = subidx_get();
    for (int i = 0; i < n; i++) {
        const copy_prefix *pf = (const copy_prefix *)(uintptr_t)handles[i] - 1;
        if (sm == 3) resolve_checked(pf, log ? &log : NULL, now);
        else if (RT_KNOB_ON(sm)) resolve_indexed(pf, 0, log ? &log : NULL, NULL);
        else resolve_deferred((const uint8_t *)(uintptr_t)handles[i], 0, log ? &log : NULL);
    }
    if (log) memcpy(ubo_log.h, handles, sizeof *handles * (size_t)n), ubo_log.nh = (uint32_t)n, ubo_log.valid = 1;
    if (maincopy_count) maincopy_submit(handles, n, now);
    maincopy_log(now);
    endhand_log();
    if (sm && (rt_trace & RT_TRACE_PERF) && now % 3600 == 0)
        rt_log("nvn: subidx stats at submit %llu: built %llu, zero %llu, inline %llu; walks: hit %llu, fallback %llu",
               (unsigned long long)now,
               (unsigned long long)__atomic_load_n(&subidx_built, __ATOMIC_RELAXED),
               (unsigned long long)__atomic_load_n(&subidx_zero, __ATOMIC_RELAXED),
               (unsigned long long)__atomic_load_n(&subidx_inline, __ATOMIC_RELAXED),
               (unsigned long long)__atomic_load_n(&subidx_hit, __ATOMIC_RELAXED),
               (unsigned long long)__atomic_load_n(&subidx_fallback, __ATOMIC_RELAXED));
    if (t0) __atomic_add_fetch(&prep_ns, kern_now_ns() - t0, __ATOMIC_RELAXED), __atomic_add_fetch(&prep_n, 1, __ATOMIC_RELAXED);
}

void nvn_submit_ubo_log(int on) { __atomic_store_n(&ubo_log_on, on, __ATOMIC_RELAXED); }

int nvn_submit_ubo_binds(const uint64_t *handles, int n, const p_bind_buf **binds, uint32_t *count) {
    if (!ubo_log.valid || n <= 0 || ubo_log.nh != (uint32_t)n || memcmp(ubo_log.h, handles, sizeof *handles * (size_t)n))
        return 0;
    ubo_log.valid = 0;
    *binds = ubo_log.v, *count = ubo_log.n;
    return 1;
}

// Asynchronous replay. A copy a queued submission still reads keeps that submission's deferred binds: when it holds
// deferred binds (or is not known to hold none), this submission gets a clone, resolved here and freed after its replay.
void nvn_submit_prepare_async(const uint64_t *handles, uint64_t *out, int n) {
    uint64_t now = __atomic_add_fetch(&nsubmits, 1, __ATOMIC_RELAXED);
    uint64_t replayed = replayed_submits();
    plat_mutex_lock(&copy_lock);
    if (nzombies) zombie_sweep(replayed);
    for (int i = 0; i < n; i++) {
        copy_prefix *pf = copy_find(handles[i]);
        if (!pf) {
            plat_mutex_unlock(&copy_lock);
            rt_fatal("nvn: QueueSubmitCommands: command handle %#llx is not a live recording (released or never recorded)",
                     (unsigned long long)handles[i]);
        }
        out[i] = handles[i];
        if (nvn_endhand_checking) hand_verify(pf, "submit");   // before a clone takes its records
        if (pf->used_at > replayed && pf->used_at != now && pf->deferred != 1) {
            copy_prefix *cl = copy_block(pf->bytes, 0, "recording clone");   // copy_lock held
            size_t cap = cl->cap;
            memcpy(cl, pf, sizeof *pf + pf->bytes);
            cl->cap = cap;
            cl->ubo_v = NULL;
            cl->sub_v = NULL;
            cl->ubo_n = cl->sub_n = cl->sub_ok = 0;
            cl->pin_v = NULL;
            if (pf->pin_v && (cl->pin_v = malloc(sizeof *cl->pin_v * pf->pins)))
                memcpy((void *)cl->pin_v, (const void *)pf->pin_v, sizeof *cl->pin_v * pf->pins);
            copy_pins_ref(cl, 1);
            cl->refs = 1;   // the zombie list's
            cl->call_v = NULL;
            if (pf->calls) {   // the clone's OP_CALL records name the same copies: one more ref each
                if (!(cl->call_v = malloc(sizeof *cl->call_v * pf->calls)))
                    rt_fatal("nvn: out of memory (called recordings of a clone)");
                memcpy(cl->call_v, pf->call_v, sizeof *cl->call_v * pf->calls);
                for (uint64_t k = 0; k < pf->calls; k++) __atomic_add_fetch(&cl->call_v[k]->refs, 1, __ATOMIC_RELAXED);
            }
            cl->magic = 0;   // not a live handle: the game never sees it
            cl->used_at = now;
            zombie_add(cl);
            out[i] = (uintptr_t)(cl + 1);
            __atomic_fetch_add(&n_clones, 1, __ATOMIC_RELAXED);
        } else {
            pf->used_at = now;
        }
    }
    plat_mutex_unlock(&copy_lock);
    dead_free();
    int sm = subidx_get();
    for (int i = 0; i < n; i++) {
        const copy_prefix *pf = (const copy_prefix *)(uintptr_t)out[i] - 1;
        int nd = sm == 3 ? resolve_checked(pf, NULL, now)
               : RT_KNOB_ON(sm) ? resolve_indexed(pf, 0, NULL, NULL)
               : resolve_deferred((const uint8_t *)(uintptr_t)out[i], 0, NULL);
        if (out[i] == handles[i]) ((copy_prefix *)(uintptr_t)out[i] - 1)->deferred = nd ? 2 : 1;
    }
    if (maincopy_count) maincopy_submit(out, n, now);
    maincopy_log(now);
    endhand_log();
    if (now % 7200 == 0)
        rt_log("nvn: asynchronous replay at submit %llu: %llu recording clones so far, %u copies waiting for the replay",
               (unsigned long long)now, (unsigned long long)__atomic_load_n(&n_clones, __ATOMIC_RELAXED), nzombies);
}

// The game's handles, not the per-submission clones of nvn_submit_prepare_async: a clone may be freed as soon as the
// replay is done with it, and the handles stay live while the game is in QueueSubmitCommands. Each copy is read as one
// run of records to OP_END: copies hold no OP_JUMP, and an OP_CALL (TOTK_MAINCOPY) never names a copy with an
// OP_FENCE_SYNC (inline_recording).
void nvn_submit_fence_syncs(const uint64_t *handles, int n, uint64_t fence) {
    if (!__atomic_load_n(&fence_sync_recorded, __ATOMIC_RELAXED)) return;
    for (int i = 0; i < n; i++) {
        if (!((const copy_prefix *)(uintptr_t)handles[i] - 1)->fsync) continue;
        for (const op_hdr *h = nvn_op_first(handles[i]); h->op != OP_END; h = nvn_op_next(h))
            if (h->op == OP_FENCE_SYNC) nvn_sync_fence(((const p_fence_sync *)nvn_op_payload(h))->sync, fence);
    }
}

uint64_t nvn_submit_count(void) { return __atomic_load_n(&nsubmits, __ATOMIC_RELAXED); }

const char *nvn_op_name(uint32_t op) {
    static const char *const names[] = {
        "END", "JUMP", "BEGIN", "CALL", "SIGNAL_EVENT", "REPORT_COUNTER", "COPY_B2B", "UPDATE_UB", "SET_RT",
        "CLEAR_COLOR", "CLEAR_DS", "VIEWPORTS", "SCISSOR", "DEPTH_RANGE", "BIND_PROGRAM", "BIND_STATE", "BIND_VATTR",
        "BIND_VSTREAM", "BIND_VBUF", "BIND_UBO", "BIND_SSBO", "BIND_TEX", "BIND_SAMP", "STENCIL", "POLY_OFFSET", "DRAW",
        "DRAW_IDX", "DISPATCH", "BARRIER", "SET_TEX_POOL", "SET_SAMP_POOL", "COPY_B2T", "COPY_STRIDE", "BLEND_COLOR",
        "COPY_T2B", "BIND_IMG", "COPY_T2T", "RESET_COUNTER", "CLEAR_TEX", "DEPTH_CLAMP", "RENDER_ENABLE",
        "RASTER_DISCARD", "RENDER_COND", "PRIM_RESTART", "DRAW_IDX_IND", "DISPATCH_IND", "CLEAR_BUF", "FENCE_SYNC",
    };
    _Static_assert(sizeof names / sizeof *names == OP_COUNT_, "one name per op");
    return op < OP_COUNT_ ? names[op] : "?";
}
