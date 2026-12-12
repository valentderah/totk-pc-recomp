// GPU time per render pass and dispatch (vk.h "GPU time per pass", TOTK_PASS_TIMES=w<lo>-<hi>). The replay already
// marks where every render pass and dispatch starts and ends (vk_crumbs.c pass marks) and puts a full barrier before
// each of them (vk_exec.c vk_exec_pass_begin, vk_exec_draw.c op_dispatch), so the GPU runs them one at a time. With the
// setting on, each mark also writes a timestamp at its start (TOP_OF_PIPE, after a reset of its two queries) and at its
// end (BOTTOM_OF_PIPE): the difference is the GPU time of that pass alone. The perf line's "gpu avg" times whole
// submission parts (vk_sync.c "GPU time"); this splits it.
//
// The replay thread copies what a mark was into a ring of snapshots when the mark ends, and asks the completion
// thread for one callback per submission. That callback reads the timestamps of every snapshot whose submission the
// GPU has finished, and while the world clock is in [lo, hi) adds each to a table keyed by what the pass is: its size,
// layers, attachment formats and the shaders of its first draw (a dispatch: its group counts and compute shader). When
// the clock passes hi the marks stop and a thread of its own logs the table once, the costliest kinds first, so the
// completion thread that fence waiters depend on does not sort or log; a session that ends inside the window logs
// what it has at exit (vk_pass_times_exit_log). Diagnostic only: off by default, and every cost here (a query reset
// and two timestamps per mark, a snapshot copy, the table) exists only while it is on.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "vk.h"
#include "platform/platform.h"

#define SNAPS VK_PASS_MARKS   // one snapshot per mark slot: a mark's queries are 2 * (id & (SNAPS - 1)) and +1
#define KINDS 1024            // distinct pass kinds (a power of two: the hash is masked by KINDS - 1)
#define PROBES 64             // slots a kind may take after its hash slot; a kind with none free goes to an other row
#define OTHER_PASS KINDS      // rows[OTHER_PASS]: passes of kinds the table had no slot for
#define OTHER_DISPATCH (KINDS + 1)   // rows[OTHER_DISPATCH]: the same for dispatches
#define NROWS (KINDS + 2)
#define TOP_ROWS 40           // rows of the report
#define MAX_WORLD_S 1e9       // the largest window end accepted: its microseconds still fit an int64_t

int vk_pass_times_on;   // marks are made and timed (vk_crumbs.c vk_pass_mark_begin reads it)

static VkQueryPool pool;
static PFN_vkCmdResetQueryPool reset_fn;   // the driver's own entry points: the recorder thread calls them for its
static PFN_vkCmdWriteTimestamp stamp_fn;   // parts (vk_rec.c R_PassMark), where vk.h's rc_* wrappers would requeue
static double tick_ns;
static uint64_t tick_mask;
static int64_t win_lo_us, win_hi_us;

typedef struct {
    uint8_t kind, ncolor;
    uint32_t w, h, d;                   // render area and layers; a dispatch: group counts (0 0 0: indirect)
    VkFormat color[8], depth;
    uint64_t sh[2];                     // vk_shader_id8 of the first draw's vertex and fragment shaders; a dispatch:
                                        // its compute shader, 0
} Key;

typedef struct {
    uint32_t id;                        // seqlock: 0 while the replay thread writes the snapshot
    uint32_t draws;
    uint64_t fence;
    Key k;
} Snap;

typedef struct {
    Key k;
    int used;
    uint64_t n, ns, max_ns, draws;
} Row;

static Snap *snaps;
static uint32_t *read_id;               // completion thread: the id each slot was last read for
static Row *rows;                       // KINDS rows, then OTHER_PASS and OTHER_DISPATCH
static Row *sorted[NROWS];              // report: the rows with marks, costliest first
static uint32_t last_end;               // highest mark id whose snapshot was written (atomic)
static uint64_t queued_fence;           // highest submission a read callback was queued for (atomic)
static uint32_t rd = 1;                 // completion thread: lowest id not read yet
static uint64_t lost, frames0, frames1, gap_ns;
static int64_t win_last_us;             // completion thread: world clock of the last read inside the window
static int win_open;
// Set once, under lk, by whichever reports first: read_done at hi or the exit report. read_done reads it before it
// takes lk and touches nothing once it is set, so the report thread reads the table without the lock.
static int reported;
// Held by read_done and by the exit report: the game exits (vk_backend.c gfx_exit_log) while the completion thread
// still runs. Taken once per submission, only while on, and never while logging.
static PlatMutex lk = PLAT_MUTEX_INIT;
static PlatThread *report_thread;       // under lk: the thread that logs the report at hi, joined at exit

// TOTK_PASS_TIMES: w<lo>-<hi> in world seconds, both finite, 0 <= lo < hi <= MAX_WORLD_S, nothing after hi.
// 1 when e is one.
static int parse_window(const char *e, double *lo, double *hi) {
    if (!e || e[0] != 'w') return 0;
    char *end;
    *lo = strtod(e + 1, &end);
    if (end == e + 1 || *end != '-') return 0;
    const char *h = end + 1;
    *hi = strtod(h, &end);
    if (end == h || *end) return 0;
    return isfinite(*lo) && isfinite(*hi) && *lo >= 0 && *lo < *hi && *hi <= MAX_WORLD_S;
}

void vk_pass_times_init(VkCtx *c) {
    const char *e = cfg_get("TOTK_PASS_TIMES");
    if (!e || !*e) return;
    double lo, hi;
    if (!parse_window(e, &lo, &hi)) {
        rt_log("vk: TOTK_PASS_TIMES=%s is not w<first>-<last> in world seconds (0 <= first < last <= %g); pass "
               "times off", e, MAX_WORLD_S);
        return;
    }
    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(c->phys, &nq, NULL);
    VkQueueFamilyProperties *qp = calloc(nq ? nq : 1, sizeof *qp);
    if (!qp) return;
    vkGetPhysicalDeviceQueueFamilyProperties(c->phys, &nq, qp);
    uint32_t bits = c->gfx_family < nq ? qp[c->gfx_family].timestampValidBits : 0;
    free(qp);
    if (!bits || c->props.limits.timestampPeriod <= 0) {
        rt_log("vk: pass times off: no GPU timestamps on the graphics queue");
        return;
    }
    reset_fn = (PFN_vkCmdResetQueryPool)vkGetDeviceProcAddr(c->device, "vkCmdResetQueryPool");
    stamp_fn = (PFN_vkCmdWriteTimestamp)vkGetDeviceProcAddr(c->device, "vkCmdWriteTimestamp");
    VkQueryPoolCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP,
                                .queryCount = 2 * SNAPS};
    snaps = calloc(SNAPS, sizeof *snaps);
    read_id = calloc(SNAPS, sizeof *read_id);
    rows = calloc(NROWS, sizeof *rows);
    if (!reset_fn || !stamp_fn || !snaps || !read_id || !rows ||
        vkCreateQueryPool(c->device, &qi, NULL, &pool) != VK_SUCCESS) {
        rt_log("vk: pass times off: no query pool");
        free(snaps), free(read_id), free(rows);
        snaps = NULL, read_id = NULL, rows = NULL;
        return;
    }
    tick_ns = c->props.limits.timestampPeriod;
    tick_mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
    win_lo_us = (int64_t)(lo * 1e6), win_hi_us = (int64_t)(hi * 1e6);
    __atomic_store_n(&vk_pass_times_on, 1, __ATOMIC_RELEASE);
    rt_log("vk: pass times on for world seconds %g-%g (TOTK_PASS_TIMES)", lo, hi);
}

// The thread that makes cb's commands (the recorder for its parts, else the replay thread).
void vk_pass_times_cmd(VkCommandBuffer cb, uint32_t id, int end) {
    if (!pool || !__atomic_load_n(&vk_pass_times_on, __ATOMIC_RELAXED)) return;
    uint32_t q = 2 * (id & (SNAPS - 1));
    if (!end) {
        reset_fn(cb, pool, q, 2);
        stamp_fn(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, pool, q);
    } else {
        stamp_fn(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, q + 1);
    }
}

static int key_eq(const Key *a, const Key *b) { return !memcmp(a, b, sizeof *a); }

// The row of kind k: open addressing over at most PROBES slots, so a full table costs a bounded scan per mark. A kind
// with no slot among them goes to the other row of its sort.
static Row *row_of(const Key *k) {
    uint64_t h = 1469598103934665603ull;
    const uint8_t *p = (const uint8_t *)k;
    for (size_t i = 0; i < sizeof *k; i++) h = (h ^ p[i]) * 1099511628211ull;
    for (uint32_t i = 0; i < PROBES; i++) {
        Row *r = &rows[(h + i) & (KINDS - 1)];
        if (!r->used) {
            r->used = 1, r->k = *k;
            return r;
        }
        if (key_eq(&r->k, k)) return r;
    }
    return &rows[k->kind == VK_MARK_DISPATCH ? OTHER_DISPATCH : OTHER_PASS];
}

static void describe(const Row *r, char *o, size_t size) {
    const Key *k = &r->k;
    if (r == &rows[OTHER_PASS] || r == &rows[OTHER_DISPATCH]) {
        snprintf(o, size, "other %s (no free row among %d of the table's %d)",
                 r == &rows[OTHER_PASS] ? "passes" : "dispatches", PROBES, KINDS);
        return;
    }
    if (k->kind == VK_MARK_DISPATCH) {
        snprintf(o, size, "dispatch %ux%ux%u%s, cs %016llx", k->w, k->h, k->d, k->w ? "" : " (indirect)",
                 (unsigned long long)k->sh[0]);
        return;
    }
    size_t n = (size_t)snprintf(o, size, "pass %ux%u, %u layer%s, colour", k->w, k->h, k->d, k->d == 1 ? "" : "s");
    for (int i = 0; i < k->ncolor && i < 8 && n < size; i++)
        n += (size_t)snprintf(o + n, size - n, "%s%d", i ? "," : " ", (int)k->color[i]);
    if (!k->ncolor && n < size) n += (size_t)snprintf(o + n, size - n, " none");
    if (n < size)
        snprintf(o + n, size - n, ", depth %d; first vs %016llx fs %016llx", (int)k->depth,
                 (unsigned long long)k->sh[0], (unsigned long long)k->sh[1]);
}

static int by_ns(const void *a, const void *b) {
    const Row *x = *(const Row *const *)a, *y = *(const Row *const *)b;
    return x->ns < y->ns ? 1 : x->ns > y->ns ? -1 : 0;
}

static int is_dispatch_row(int i) {
    return i == OTHER_DISPATCH || (i < KINDS && rows[i].k.kind == VK_MARK_DISPATCH);
}

// Fills sorted with the rows that have marks, costliest first, and the totals; returns how many rows.
static int collect(uint64_t *pass_ns, uint64_t *disp_ns, uint64_t *marks) {
    int n = 0;
    *pass_ns = *disp_ns = *marks = 0;
    for (int i = 0; i < NROWS; i++) {
        if (!rows[i].n) continue;
        sorted[n++] = &rows[i];
        *marks += rows[i].n;
        if (is_dispatch_row(i)) *disp_ns += rows[i].ns;
        else *pass_ns += rows[i].ns;
    }
    qsort(sorted, (size_t)n, sizeof *sorted, by_ns);
    return n;
}

// partial: the session ended inside the window; the line then names the world second it reached.
static void report(int partial) {
    uint64_t pass_ns, disp_ns, marks;
    int n = collect(&pass_ns, &disp_ns, &marks);
    double f = frames1 > frames0 ? (double)(frames1 - frames0) : 1;
    uint64_t total = pass_ns + disp_ns;
    rt_log("vk: pass times, world seconds %g-%g%s: %.0f frames, %llu marks; GPU time a frame inside marks %.3f ms "
           "(passes %.3f, dispatches %.3f), between marks of one submission %.3f ms; %d kinds, %llu lost, %llu in "
           "the other rows",
           win_lo_us / 1e6, (partial ? win_last_us : win_hi_us) / 1e6,
           partial ? " (the session ended inside the window)" : "", f, (unsigned long long)marks, total / 1e6 / f,
           pass_ns / 1e6 / f, disp_ns / 1e6 / f, gap_ns / 1e6 / f, n, (unsigned long long)lost,
           (unsigned long long)(rows[OTHER_PASS].n + rows[OTHER_DISPATCH].n));
    for (int i = 0; i < n && i < TOP_ROWS; i++) {
        const Row *r = sorted[i];
        char d[256];
        describe(r, d, sizeof d);
        rt_log("vk: pass times %2d: %5.1f%% %.3f ms a frame, %.1f a frame, avg %.1f us, max %.1f us, %.1f draws a "
               "frame: %s",
               i + 1, total ? 100.0 * (double)r->ns / (double)total : 0, r->ns / 1e6 / f, r->n / f,
               r->ns / 1e3 / (double)r->n, r->max_ns / 1e3, r->draws / f, d);
    }
}

static void report_main(void *arg) {
    (void)arg;
    report(0);
}

// Completion thread: when the replay ran a whole ring of marks ahead of the reads, the ids from rd up to
// top - SNAPS have no snapshot left. Counts in lost the ones that were never read and moves rd past them; 1 if it did.
// Every id at or above rd lies within SNAPS of the previous top, so a slot of the skipped range holds its own id when
// that id was read, and an older one when it was not.
static int skip_overrun(uint32_t top) {
    if (top < rd || top - rd < SNAPS) return 0;
    uint32_t to = top - SNAPS + 1;
    for (uint32_t id = rd; id < to; id++)
        if (read_id[id & (SNAPS - 1)] != id) lost++;
    rd = to;
    return 1;
}

// Completion thread, once submission fence is done: reads every snapshot of a submission up to fence.
static void read_done(void *arg) {
    uint64_t fence = (uint64_t)(uintptr_t)arg;
    if (__atomic_load_n(&reported, __ATOMIC_ACQUIRE)) return;
    VkCtx *c = vk_ctx();
    int64_t w = frame_step_world_us();
    plat_mutex_lock(&lk);
    if (reported) {
        plat_mutex_unlock(&lk);
        return;
    }
    int in = w >= win_lo_us && w < win_hi_us;
    uint64_t frames = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (in && !win_open) win_open = 1, frames0 = frames;
    if (in) frames1 = frames, win_last_us = w;
    uint32_t top = __atomic_load_n(&last_end, __ATOMIC_ACQUIRE);
    // This submission's marks: first start, last end, their sum. partial: one of them may be missing (skipped, lost,
    // or not readable yet and read by a later callback), so its span would count its time as uncovered.
    uint64_t f_lo = UINT64_MAX, f_hi = 0, f_sum = 0;
    int partial = skip_overrun(top);
    for (uint32_t id = rd; id && id <= top; id++) {
        uint32_t slot = id & (SNAPS - 1);
        if (read_id[slot] == id) continue;
        Snap *s = &snaps[slot];
        uint32_t id1 = __atomic_load_n(&s->id, __ATOMIC_ACQUIRE);
        if (id1 != id) {
            if (id1 > id) read_id[slot] = id, lost++, partial = 1;   // a later mark took the slot first
            continue;                                                 // not ended yet
        }
        Snap copy = *s;
        if (copy.fence > fence) continue;
        uint64_t t[2];
        if (vkGetQueryPoolResults(c->device, pool, 2 * slot, 2, sizeof t, t, sizeof t[0], VK_QUERY_RESULT_64_BIT) !=
            VK_SUCCESS) {
            if (copy.fence == fence) partial = 1;
            continue;
        }
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&s->id, __ATOMIC_RELAXED) != id) {
            read_id[slot] = id, lost++, partial = 1;
            continue;
        }
        read_id[slot] = id;
        uint64_t ns = (uint64_t)((double)((t[1] - t[0]) & tick_mask) * tick_ns);
        if (copy.fence == fence) {
            uint64_t b = (uint64_t)((double)(t[0] & tick_mask) * tick_ns), e = b + ns;
            if (b < f_lo) f_lo = b;
            if (e > f_hi) f_hi = e;
            f_sum += ns;
        }
        if (!in) continue;
        Row *r = row_of(&copy.k);
        r->n++, r->ns += ns, r->draws += copy.draws;
        if (ns > r->max_ns) r->max_ns = ns;
    }
    while (rd && rd <= top && read_id[rd & (SNAPS - 1)] == rd) rd++;
    if (in && !partial && f_hi > f_lo && f_hi - f_lo > f_sum) gap_ns += f_hi - f_lo - f_sum;
    if (win_open && w >= win_hi_us) {
        __atomic_store_n(&reported, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&vk_pass_times_on, 0, __ATOMIC_RELEASE);
        report_thread = plat_thread_new(report_main, NULL, "pass times");
        if (!report_thread) report(0);   // no thread: log here, once
    }
    plat_mutex_unlock(&lk);
}

void vk_pass_times_exit_log(void) {
    if (!rows) return;
    plat_mutex_lock(&lk);
    if (win_open && !reported) {
        __atomic_store_n(&reported, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&vk_pass_times_on, 0, __ATOMIC_RELEASE);
        report(1);
    }
    PlatThread *t = report_thread;
    report_thread = NULL;
    plat_mutex_unlock(&lk);
    if (t) plat_thread_join(t);   // the report of hi, whole in the log before the exit
}

// vk_crumbs_release, from vk_device.c destroy_all. A path that replays passes and then destroys the device stops the
// completion thread first (vk_backend.c vk_backend_shutdown: vk_sync_shutdown runs the callbacks of every submitted
// value, then joins it), so no read_done runs during or after this.
void vk_pass_times_release(void) {
    VkCtx *c = vk_ctx();
    __atomic_store_n(&vk_pass_times_on, 0, __ATOMIC_RELEASE);
    if (report_thread) plat_thread_join(report_thread);   // it reads rows
    report_thread = NULL;
    if (pool && c) vkDestroyQueryPool(c->device, pool, NULL);
    pool = VK_NULL_HANDLE;
    free(snaps), free(read_id), free(rows);
    snaps = NULL, read_id = NULL, rows = NULL;
}

// Replay thread (or a chunk's recording thread), after the end of mark m was recorded.
void vk_pass_times_end(const VkPassMark *m) {
    if (!snaps || !m || !__atomic_load_n(&vk_pass_times_on, __ATOMIC_RELAXED)) return;
    Snap *s = &snaps[m->id & (SNAPS - 1)];
    __atomic_store_n(&s->id, 0, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    memset(&s->k, 0, sizeof s->k);   // the key is compared as bytes: padding and unused formats stay 0
    s->k.kind = m->kind;
    s->k.w = m->w, s->k.h = m->h, s->k.d = m->d;
    s->draws = m->kind == VK_MARK_PASS && m->draws != UINT32_MAX ? m->draws : 0;
    s->fence = m->fence;
    if (m->kind == VK_MARK_PASS) {
        s->k.ncolor = m->ncolor;
        for (int i = 0; i < m->ncolor && i < 8; i++) s->k.color[i] = m->color[i];
        s->k.depth = m->depth;
    }
    s->k.sh[0] = vk_shader_id8(m->first[0]);
    s->k.sh[1] = m->kind == VK_MARK_PASS ? vk_shader_id8(m->first[1]) : 0;
    __atomic_store_n(&s->id, m->id, __ATOMIC_RELEASE);
    uint32_t prev = __atomic_load_n(&last_end, __ATOMIC_RELAXED);
    while (m->id > prev && !__atomic_compare_exchange_n(&last_end, &prev, m->id, 1, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
    }
    uint64_t q = __atomic_load_n(&queued_fence, __ATOMIC_RELAXED);
    while (m->fence > q) {
        if (__atomic_compare_exchange_n(&queued_fence, &q, m->fence, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
            vk_completion_add(m->fence, read_done, (void *)(uintptr_t)m->fence);
            break;
        }
    }
}

// --probe-vkexec, before the device exists: the window parse, the kind table (bounded probes, other rows by kind,
// the pass and dispatch totals) and the overrun count, on tables of its own. 1 when every check holds.
int vk_pass_times_check(void) {
    if (rows) return 1;   // pass times already on: the check would need their tables; the parts that run cover them
    int ok = 1;
    double lo, hi;
    ok &= parse_window("w20-40", &lo, &hi) && lo == 20 && hi == 40;
    ok &= parse_window("w0-0.5", &lo, &hi);
    ok &= !parse_window("w20-40x", &lo, &hi) && !parse_window("w20-inf", &lo, &hi) &&
          !parse_window("wnan-40", &lo, &hi) && !parse_window("w40-20", &lo, &hi) &&
          !parse_window("w20-1e30", &lo, &hi) && !parse_window("20-40", &lo, &hi) &&
          !parse_window("w-1-40", &lo, &hi) && !parse_window("w20-", &lo, &hi);

    Row *test_rows = calloc(NROWS, sizeof *test_rows);
    uint32_t *test_ids = calloc(SNAPS, sizeof *test_ids);
    if (!test_rows || !test_ids) {
        free(test_rows), free(test_ids);
        return 0;
    }
    rows = test_rows, read_id = test_ids;
    // More kinds of each sort than the table holds: every kind lands in a table row or in the other row of its sort.
    for (uint32_t i = 0; i < 2 * KINDS; i++) {
        Key k;
        memset(&k, 0, sizeof k);
        k.kind = i & 1 ? VK_MARK_DISPATCH : VK_MARK_PASS;
        k.w = i + 1, k.h = 1, k.d = 1;
        Row *r = row_of(&k);
        r->n++, r->ns += k.kind == VK_MARK_DISPATCH ? 1 : 1000;
        ok &= row_of(&k) == r;   // the same kind finds the same row
    }
    uint64_t pass_ns, disp_ns, marks;
    int n = collect(&pass_ns, &disp_ns, &marks);
    ok &= marks == 2 * KINDS && pass_ns == 1000ull * KINDS && disp_ns == KINDS;
    ok &= n <= NROWS && sorted[0]->ns >= sorted[n - 1]->ns;
    ok &= rows[OTHER_PASS].n > 0 && rows[OTHER_DISPATCH].n > 0;
    char d[256];
    describe(&rows[OTHER_DISPATCH], d, sizeof d);
    ok &= !strncmp(d, "other dispatches", 16);

    // Overrun: ids 1..SNAPS + 10 ended, only id 5 was read. Ids 1..10 leave the ring; 9 of them were never read.
    uint32_t rd0 = rd;
    uint64_t lost0 = lost;
    rd = 1, lost = 0;
    read_id[5] = 5;
    ok &= !skip_overrun(SNAPS - 1) && skip_overrun(SNAPS + 10) && rd == 11 && lost == 9;

    rows = NULL, read_id = NULL, rd = rd0, lost = lost0;
    free(test_rows), free(test_ids);
    return ok;
}
