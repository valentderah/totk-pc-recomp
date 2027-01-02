// Submission, fences and the completion thread of the Vulkan back end.
// One timeline semaphore (VkCtx.timeline) orders everything: each submission records its command handles into a
// primary command buffer (vk_exec_record) and signals the next timeline value, which is the NVN fence value
// the front end hands to syncs. The completion thread waits on the timeline and, in submit order, runs the CPU side
// effects queued for each value (event writes, counter reports, sync state), then frees the memory and texture objects whose users
// completed. A value counts as done only after its side effects ran, so a guest woken by fence_wait sees them.
//
// The submission shape (one timeline value per submission, signalled at ALL_COMMANDS, vkWaitSemaphores for waits, a
// failed wait treated as a lost device) follows LAS Recomp runtime/nvn/vulkan/exec.c:39-110, 355-397
// (https://github.com/peiikai/LASRecomp @ da35b83a9611d046a9a681aae668d7085954d37f, MIT, Copyright (c) 2026 Peiikai).
// Side effects written after GPU completion, as MacNativeGames does: games/totk/third_party/d2r_gfx/gfx/nvn/hle_nvn.c:7-9
// (https://github.com/ly05010419/MacNativeGames @ b75be8cfa704df3701e86130c8ced268e79d6b11, MIT, Copyright (c) 2026
// jhaizhou; origin d2r-mobile).
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "vk.h"
#include "vk_feedback_bounds.h"
#include "platform/platform.h"

#define WEAK __attribute__((weak))

typedef struct { uint64_t fence; void (*fn)(void *); void *arg; int late; } Pending;   // late: vk_completion_add_free
typedef struct { VkCommandBuffer cb; uint64_t fence; } CmdSlot;   // reusable once the timeline reached fence

static PlatMutex start_lock = PLAT_MUTEX_INIT;
static int started;
static PlatThread *completion_thread;

// Submissions: one at a time, so timeline values are signalled in the order they are handed out.
static PlatMutex sub_lock = PLAT_MUTEX_INIT;
static VkCommandPool cmd_pool;
static CmdSlot *slots;
static int nslots;
static int cur_slot;          // the slot vk_sync_submit records into now (an index: take_slot may move slots)
static uint64_t cur_fence;    // the value of the submission being recorded
// Part signals (TOTK_SYNC_AHEAD in place, vk_memory.c vk_mem_mirror_part_end): every part of a submission, each
// vk_sync_split and the last part in vk_sync_submit, also signals part_sem with the next part number, so a CPU reader
// of a GPU write waits for the part that wrote it (vk_sync_part_wait) instead of the whole value. A chunked replay
// (vk_sync_parts_untracked) records its chunks on other threads, where a write's part is not known: its parts count as
// none. part_last: the number of each recent value's last part, to tell a wait for an earlier part from one for the
// value's end (the wait counters of vk_memory.c).
#define PART_RING 256
static VkSemaphore part_sem;
static uint64_t part_seq;     // sub_lock (atomic for readers): the number the latest part submitted signals
static int part_untracked;    // sub_lock: the submission being recorded has chunks
static struct { uint64_t fence, seq; } part_last[PART_RING];
static struct { uint64_t fence, seq; } part_rb[PART_RING];   // Part-1 readback split of recent values (TOTK_SPLIT_READBACK)
// The queue marker (vk_queue_marker_wait): a timeline semaphore of its own, made and destroyed with part_sem, whose
// values only empty submissions signal. drain_val: under the queue lock.
static VkSemaphore drain_sem;
static uint64_t drain_val;

// Shared with the completion thread (st_lock).
static PlatMutex st_lock = PLAT_MUTEX_INIT;
static PlatCond cv_work = PLAT_COND_INIT;   // a submission, a callback or stop
static PlatCond cv_done = PLAT_COND_INIT;   // done advanced
static uint64_t issued, done;     // newest submitted value; newest value whose side effects ran
static uint64_t reserved;         // asynchronous replay: newest value handed out before its submission (>= issued)
static int stop;
static Pending *queue;            // side effects in the order they were added
static int qhead, qn, qcap;

// ---- GPU time (TOTK_TRACE=perf): each submission part (vk_sync_split) writes a timestamp when it starts and when it
// ends, into a ring of query pairs. The completion thread reads a pair once the part's value is reached and adds the
// part's interval to the busy time, counting overlap with the previous part once. Off (one log line) when the queue
// family has no timestamp bits or the period is 0. Upload batches (vk_memory.c) are not timed.
#define TS_PAIRS 1024
_Static_assert(TS_PAIRS <= UINT16_MAX, "query indices must fit in RecSubmitTimes");
static VkQueryPool ts_pool;
static int ts_state;                       // 0 not set up, 1 on, -1 off
static double ts_period;                   // ns per tick
static uint64_t ts_mask;                   // valid bits of a timestamp
static uint32_t ts_next;                   // next pair (atomic: parts recorded on other threads take pairs too)
static volatile uint8_t ts_busy[TS_PAIRS]; // written until the completion thread read the pair
static int ts_cur = -1;                    // the pair of the part being recorded, -1 untimed
static uint64_t ts_last_end;               // completion thread: end of the latest part read (ticks)
static volatile int64_t ts_busy_ns, ts_parts, ts_missed;
// GPU idle (with calibrated timestamps): the gap before each timed part, split by whether the part was submitted after
// the previous one had ended (the GPU waited for the CPU: starved) or before (it waited for untimed work or a wait).
static uint64_t ts_sub_ns[TS_PAIRS];       // CPU time the part was handed to vkQueueSubmit2
static uint64_t ts_last_end_ns;            // completion thread: ts_last_end on the CPU clock
static volatile int64_t ts_idle_ns, ts_starved_ns, ts_gaps, ts_max_gap_ns, ts_queued_ns;
static int64_t cal_tick, cal_ns, cal_at;   // completion thread: a calibrated (GPU tick, CPU ns) pair and when it was taken
static PFN_vkGetCalibratedTimestampsKHR cal_fn;

// Latched under sub_lock for the entire submission, including any worker doing
// the uniform copy. The completion thread publishes timing through perf_gpu_busy.
// Missing or late timestamps never add a wait.
static FbBudget bounds;
static int time_bounds, active_bounds, bounds_on;

int vk_sync_feedback_bounds(void) { return active_bounds; }

void vk_sync_feedback_draws(uint64_t n) {
    if (time_bounds) bounds.draws += n;
}

static void bounds_begin(const VkCtx *c) {
    active_bounds = !bounds_on ? 0 : c->feedback_bounds == VK_BOUNDS_FORCE ? 1 : RT_KNOB_ON(c->feedback_bounds);
    if (!time_bounds) return;
    uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    int was = bounds.active;
    if (!fb_budget(&bounds, frame, perf_gpu_busy_total())) active_bounds = 0;
    if (was != bounds.active && (rt_trace & RT_TRACE_PERF))
        rt_log("perf: frame %llu: feedback bounds budget %s", (unsigned long long)frame,
               bounds.active ? "available" : "inactive");
}

static int need_timestamps(void) { return time_bounds || perf_gpu_timing(); }

// The first submission that needs GPU timing creates the pool for subsequent submissions.
static void ts_setup(VkCtx *c) {
    __atomic_store_n(&ts_state, -1, __ATOMIC_RELEASE);
    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(c->phys, &nq, NULL);
    VkQueueFamilyProperties *qp = calloc(nq ? nq : 1, sizeof *qp);
    if (!qp) return;
    vkGetPhysicalDeviceQueueFamilyProperties(c->phys, &nq, qp);
    uint32_t bits = c->gfx_family < nq ? qp[c->gfx_family].timestampValidBits : 0;
    free(qp);
    float period = c->props.limits.timestampPeriod;
    if (!bits || period <= 0) {
        rt_log("vk: no GPU timestamps on this queue (valid bits %u, period %.3f ns): the perf line shows no GPU time", bits, period);
        return;
    }
    VkQueryPoolCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP,
                                .queryCount = 2 * TS_PAIRS};
    VkResult r = vkCreateQueryPool(c->device, &qi, NULL, &ts_pool);
    if (r != VK_SUCCESS) {
        rt_log("vk: timestamp query pool failed (%d): the perf line shows no GPU time", (int)r);
        return;
    }
    ts_period = period;
    ts_mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
    __atomic_store_n(&ts_state, 1, __ATOMIC_RELEASE);
}

// ts_read_cb passes the pair index directly in arg to avoid a heap allocation per timestamp submission.

// Completion thread: refresh the GPU tick / CPU clock pair every 250 ms; 0 when there is no calibration. The host
// domain is the clock plat_now_ns reads (QPC on Windows, CLOCK_MONOTONIC elsewhere), plat_counter_hz ticks a second.
static int cal_refresh(VkCtx *c) {
    if (!c->has_calibrated) return 0;
    if (!cal_fn) {
        cal_fn = (PFN_vkGetCalibratedTimestampsKHR)vkGetDeviceProcAddr(c->device, c->has_calibrated == 2 ? "vkGetCalibratedTimestampsKHR"
                                                                                                        : "vkGetCalibratedTimestampsEXT");
        if (!cal_fn) { c->has_calibrated = 0; return 0; }
    }
    int64_t now = (int64_t)plat_now_ns();
    if (cal_at && now - cal_at < 250000000) return 1;
    VkCalibratedTimestampInfoKHR ci[2] = {{.sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR, .timeDomain = VK_TIME_DOMAIN_DEVICE_KHR},
#ifdef _WIN32
                                          {.sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR, .timeDomain = VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR}};
#else
                                          {.sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR, .timeDomain = VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR}};
#endif
    uint64_t v[2], dev;
    if (cal_fn(c->device, 2, ci, v, &dev) != VK_SUCCESS) {
        if (!cal_at) {   // the domain pair is not supported: no split
            rt_log("vk: calibrated timestamps failed: the perf line shows no GPU idle split");
            c->has_calibrated = 0;
        }
        return cal_at != 0;
    }
    cal_tick = (int64_t)(v[0] & ts_mask), cal_ns = (int64_t)((double)v[1] * 1e9 / (double)plat_counter_hz()), cal_at = now;
    return 1;
}

static int64_t tick_ns(uint64_t t) { return cal_ns + (int64_t)((double)((int64_t)t - cal_tick) * ts_period); }

static void max64(volatile int64_t *m, int64_t v) {
    int64_t o = __atomic_load_n(m, __ATOMIC_RELAXED);
    while (v > o && !__atomic_compare_exchange_n(m, &o, v, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
}

// Queue lock held, immediately before vkQueueSubmit2. A packet waiting on the recorder is still CPU work.
// Each index stays reserved until ts_read_cb reads the completed pair and releases ts_busy.
void vk_sync_stamp_submit(const RecSubmitTimes *times) {
    if (!times->n) return;
    uint64_t now = plat_now_ns();
    for (int i = 0; i < times->n; i++) __atomic_store_n(&ts_sub_ns[times->pair[i]], now, __ATOMIC_RELEASE);
}

uint64_t vk_gpu_last_end_ns(void) { return __atomic_load_n(&ts_last_end_ns, __ATOMIC_RELAXED); }

static void ts_read_cb(void *arg) {   // completion thread, in submission order
    uint32_t pair = (uint32_t)(uintptr_t)arg;
    VkCtx *c = vk_ctx();
    uint64_t v[2];
    if (vkGetQueryPoolResults(c->device, ts_pool, 2 * pair, 2, sizeof v, v, sizeof v[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        uint64_t s = v[0] & ts_mask, e = v[1] & ts_mask;
        if (e >= s) {
            if (cal_refresh(c)) {
                int64_t sn = tick_ns(s), en = tick_ns(e);
                int64_t sub = (int64_t)__atomic_load_n(&ts_sub_ns[pair], __ATOMIC_ACQUIRE);
                int64_t last = (int64_t)vk_gpu_last_end_ns();
                if (last && sn > last) {
                    int64_t gap = sn - last, late = sub - last;
                    plat_add64(&ts_idle_ns, gap);
                    if (late > 0) plat_add64(&ts_starved_ns, late < gap ? late : gap);
                    if (gap > 500000) plat_inc64(&ts_gaps);
                    max64(&ts_max_gap_ns, gap);
                }
                if (sub && sn > sub) plat_add64(&ts_queued_ns, sn - sub);
                if (en > last) __atomic_store_n(&ts_last_end_ns, en, __ATOMIC_RELAXED);
            }
            uint64_t from = s > ts_last_end ? s : ts_last_end;
            if (e > from) {
                int64_t ns = (int64_t)((double)(e - from) * ts_period);
                plat_add64(&ts_busy_ns, ns);
                perf_gpu_busy((uint64_t)ns);
            }
            if (e > ts_last_end) ts_last_end = e;
            plat_inc64(&ts_parts);
        } else plat_inc64(&ts_missed);   // the counter wrapped
    } else plat_inc64(&ts_missed);
    __atomic_store_n(&ts_busy[pair], 0, __ATOMIC_RELEASE);
}

static int ts_take(void) {
    uint32_t p = __atomic_fetch_add(&ts_next, 1, __ATOMIC_RELAXED) % TS_PAIRS;
    if (__atomic_exchange_n(&ts_busy[p], 1, __ATOMIC_ACQUIRE)) { plat_inc64(&ts_missed); return -1; }
    return (int)p;
}

// At the start of a command buffer (sub_lock held): the pair it times, -1 untimed.
static int ts_open(VkCommandBuffer cb) {
    if (!need_timestamps()) return -1;
    if (!__atomic_load_n(&ts_state, __ATOMIC_ACQUIRE))
        ts_setup(vk_ctx());   // the overlay turned full: timestamps from now on
    if (__atomic_load_n(&ts_state, __ATOMIC_ACQUIRE) != 1) return -1;
    int t = ts_take();
    if (t < 0) return -1;
    uint32_t p = (uint32_t)t;
    vkCmdResetQueryPool(cb, ts_pool, 2 * p, 2);
    vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, ts_pool, 2 * p);
    return (int)p;
}

// Timestamp recording order can differ from submission order. The prologue that uploads
// guest data for a part is recorded last and runs first. Register its read first too,
// or ts_read_cb counts that work as a gap and discards its interval as an overlap.
static void ts_register(RecSubmitTimes *times, int pair) {
    if (pair < 0) return;
    __atomic_store_n(&ts_sub_ns[pair], 0, __ATOMIC_RELAXED);
    vk_completion_add(cur_fence, ts_read_cb, (void *)(uintptr_t)(uint32_t)pair);
    times->pair[times->n++] = (uint16_t)pair;
}

// The submitter holds sub_lock. Pass both indices to the recorder so it stamps
// the actual queue call even if the producer has already started the next part.
static RecSubmitTimes ts_submit_times(int pre, int part) {
    RecSubmitTimes times = {0};
    ts_register(&times, pre);
    ts_register(&times, part);
    return times;
}

int vk_sync_ts_open(VkCommandBuffer cb) {
    if (__atomic_load_n(&ts_state, __ATOMIC_ACQUIRE) != 1 || !need_timestamps()) return -1;
    int p = ts_take();
    if (p < 0) return -1;
    vkCmdResetQueryPool(cb, ts_pool, 2 * (uint32_t)p, 2);
    vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, ts_pool, 2 * (uint32_t)p);
    return p;
}

void vk_sync_ts_close(VkCommandBuffer cb, int pair) {
    if (pair >= 0) vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, ts_pool, 2 * (uint32_t)pair + 1);
}

// The pair of the part being recorded.
static void ts_begin(VkCommandBuffer cb) { ts_cur = ts_open(cb); }

static int ts_end(VkCommandBuffer cb) {
    int pair = ts_cur;
    vk_sync_ts_close(cb, pair);
    ts_cur = -1;
    return pair;
}

// An empty submission records no command buffer: its pair is never written.
static void ts_drop(void) {
    if (ts_cur < 0) return;
    __atomic_store_n(&ts_busy[ts_cur], 0, __ATOMIC_RELEASE);
    ts_cur = -1;
}

static void gpu_stats(PerfGpu *g) {
    g->have_gpu = __atomic_load_n(&ts_state, __ATOMIC_ACQUIRE) == 1;
    g->gpu_ns = (uint64_t)plat_xchg64(&ts_busy_ns, 0);
    g->gpu_parts = (uint64_t)plat_xchg64(&ts_parts, 0);
    g->gpu_missed = (uint64_t)plat_xchg64(&ts_missed, 0);
    g->have_vram = vk_mem_vram(&g->vram_used, &g->vram_budget, &g->vram_exact);
    g->have_idle = vk_ctx()->has_calibrated != 0 && cal_at != 0;
    g->idle_ns = (uint64_t)plat_xchg64(&ts_idle_ns, 0);
    g->starved_ns = (uint64_t)plat_xchg64(&ts_starved_ns, 0);
    g->queued_ns = (uint64_t)plat_xchg64(&ts_queued_ns, 0);
    g->idle_gaps = (uint64_t)plat_xchg64(&ts_gaps, 0);
    g->max_gap_ns = (uint64_t)plat_xchg64(&ts_max_gap_ns, 0);
}

// Weak stand-in for vk_exec.c's replay: only empty recordings ({OP_BEGIN, OP_END}) can be submitted.
WEAK int vk_exec_record(VkCommandBuffer cb, const uint64_t *handles, int n, uint64_t fence) {
    (void)cb, (void)fence;
    for (int i = 0; i < n; i++) {
        const op_hdr *h = handles[i] ? nvn_op_first(handles[i]) : NULL;
        if (!h || h->op != OP_BEGIN || h->size < sizeof *h || nvn_op_next(h)->op != OP_END)
            rt_fatal("vk: op replay is not linked");
    }
    return 0;
}

// ---- wait counters (vk.h VKW_*): the window since the last `waits:` line and the run.
typedef struct { volatile int64_t n, ns, max; } WaitCtr;
static WaitCtr waits_win[VKW_N], waits_run[VKW_N];

void vk_wait_note(int which, uint64_t ns) {
    WaitCtr *w[2] = {&waits_win[which], &waits_run[which]};
    for (int i = 0; i < 2; i++) {
        plat_inc64(&w[i]->n);
        plat_add64(&w[i]->ns, (int64_t)ns);
        max64(&w[i]->max, (int64_t)ns);
    }
}

// Completion callbacks by function, for the `waits:` window: the completion thread writes, the log line reads and
// clears (a callback timed during the clear may be lost). Named in the log by their offset in the executable.
#define CBF_N 32
static struct { volatile uintptr_t fn; volatile int64_t n, ns, max; } cbf[CBF_N];

static void cbf_note(void (*fn)(void *), uint64_t ns) {
    uintptr_t f = (uintptr_t)fn;
    for (int i = 0; i < CBF_N; i++) {
        uintptr_t c = __atomic_load_n(&cbf[i].fn, __ATOMIC_RELAXED);
        if (c && c != f) continue;
        if (!c) __atomic_store_n(&cbf[i].fn, f, __ATOMIC_RELAXED);
        plat_inc64(&cbf[i].n);
        plat_add64(&cbf[i].ns, (int64_t)ns);
        max64(&cbf[i].max, (int64_t)ns);
        return;
    }
}

static void cbf_log(void) {
    char buf[1024];
    int k = 0;
    for (int round = 0; round < 6; round++) {   // the six with the most time
        int best = -1;
        for (int i = 0; i < CBF_N; i++)
            if (cbf[i].fn && cbf[i].ns >= 0 && (best < 0 || cbf[i].ns > cbf[best].ns)) best = i;
        if (best < 0 || cbf[best].ns <= 0) break;
        if (k < (int)sizeof buf)
            k += snprintf(buf + k, sizeof buf - (size_t)k, "%s+%#llx %lld / %.1f ms / max %.2f ms", round ? "; " : "",
                          (unsigned long long)(cbf[best].fn - plat_exe_base()), (long long)cbf[best].n,
                          cbf[best].ns / 1e6, cbf[best].max / 1e6);
        cbf[best].ns = -1;
    }
    for (int i = 0; i < CBF_N; i++) cbf[i].n = 0, cbf[i].ns = 0, cbf[i].max = 0;
    if (k) rt_log("waits: completion callbacks by function (exe offset: n / sum / max): %s", buf);
}

void vk_waits_log(uint64_t frame, int final) {
    static int32_t final_done;
    if (final && plat_xchg32(&final_done, 1)) return;
    static const char *const names[VKW_N] = {
        "done publish", "fence waits past the GPU", "pool teardown drain", "queue lock", "queue lock during a teardown",
        "texture lock (register/release)", "pipeline cache copy", "builds waiting for the copy",
        "completion callbacks", "completion frees", "upload lock", "guest-written gen lock", "occlusion query read",
        "occlusion counter write"};
    char buf[1536];
    int k = 0;
    for (int i = 0; i < VKW_N && k < (int)sizeof buf; i++) {
        WaitCtr *w = final ? &waits_run[i] : &waits_win[i];
        int64_t n = final ? w->n : plat_xchg64(&w->n, 0), ns = final ? w->ns : plat_xchg64(&w->ns, 0),
                mx = final ? w->max : plat_xchg64(&w->max, 0);
        k += snprintf(buf + k, sizeof buf - (size_t)k, "%s%s %lld / %.1f ms / max %.2f ms", i ? "; " : "", names[i],
                      (long long)n, ns / 1e6, mx / 1e6);
    }
    rt_log("waits: %s frame %llu (n / sum / max): %s", final ? "over the run to" : "at", (unsigned long long)frame, buf);
    if (!final) cbf_log();
}

// The completion thread's wait returns (value reached, time), for the late part of fence waits: a waiter takes the
// first return that covered its value. A waiter whose return was overwritten (16 slots) counts with no late part.
#define SEEN_RING 16
static struct { volatile uint64_t val, ns; } seen[SEEN_RING];
static uint32_t seen_i;   // completion thread

static void seen_put(uint64_t val, uint64_t ns) {
    uint32_t i = seen_i++ % SEEN_RING;
    __atomic_store_n(&seen[i].val, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&seen[i].ns, ns, __ATOMIC_RELEASE);
    __atomic_store_n(&seen[i].val, val, __ATOMIC_RELEASE);
}

// The earliest time a completion wait return at or after t0 covered value; 0 when none is left in the ring.
static uint64_t seen_at(uint64_t value, uint64_t t0) {
    uint64_t best = 0;
    for (int i = 0; i < SEEN_RING; i++) {
        uint64_t v = __atomic_load_n(&seen[i].val, __ATOMIC_ACQUIRE), ns = __atomic_load_n(&seen[i].ns, __ATOMIC_ACQUIRE);
        if (__atomic_load_n(&seen[i].val, __ATOMIC_ACQUIRE) != v || v < value || ns < t0) continue;
        if (!best || ns < best) best = ns;
    }
    return best;
}

// Stall watchdog for the device loss report (vk_sync_stall_log), kept by the completion thread: when the timeline last
// advanced, and since when it has waited for the value it waits for now (set once per value, not per 100 ms slice).
static uint64_t wd_progress_ns, wd_progress_value, wd_wait_ns, wd_wait_value;

void vk_sync_stall_log(void) {
    uint64_t now = plat_now_ns(), p = __atomic_load_n(&wd_progress_ns, __ATOMIC_ACQUIRE);
    uint64_t w = __atomic_load_n(&wd_wait_ns, __ATOMIC_ACQUIRE), wv = __atomic_load_n(&wd_wait_value, __ATOMIC_RELAXED);
    uint64_t d = __atomic_load_n(&done, __ATOMIC_ACQUIRE), i = __atomic_load_n(&issued, __ATOMIC_ACQUIRE);
    // About 2 s with work pending: the Windows GPU timeout (TDR); near 0: a fault the GPU raised at once
    if (i > d && wv == d + 1 && w)
        rt_log("vk: stall at the fault: GPU made no progress on value %llu for %.0f ms (submitted %llu); the timeline "
               "last advanced to %llu %.0f ms ago", (unsigned long long)wv, (double)(now - w) / 1e6,
               (unsigned long long)i, (unsigned long long)__atomic_load_n(&wd_progress_value, __ATOMIC_RELAXED),
               p ? (double)(now - p) / 1e6 : -1.0);
    else
        rt_log("vk: stall at the fault: timeline idle at %llu (submitted %llu); last advanced %.0f ms ago",
               (unsigned long long)d, (unsigned long long)i, p ? (double)(now - p) / 1e6 : -1.0);
}

// TOTK_DONE_FIRST (default 1): the completion thread publishes `done` once the callbacks with side effects ran, then
// runs the callbacks that only free (vk_completion_add_free) and destroys the finished deferred objects outside cmd_lock,
// at most REAP_MAX a pass (vk_memory.c vk_mem_reap); the replay's upload flush leaves those objects to it. 0: the order
// before, every callback and the whole collect under cmd_lock ahead of `done`, so every fence waiter waited for the
// frees and every vk_upload_begin (create_tex under the texture lock) for the collect (#1715: done publish max 45-48 ms;
// #1768: texture lock max 166 ms). Nothing is freed earlier: a callback still needs its value reached on the GPU, a
// deferred object its stamp (vk_memory.c defer), both read from the GPU's timeline, not from `done`.
#define REAP_MAX 16
static int done_first = -1;

static void completion_main(void *arg) {
    VkCtx *c = arg;
    int reap_more = 0;
    Pending *late = NULL;
    int nlate = 0, clate = 0;
    plat_mutex_lock(&st_lock);
    for (;;) {
        while (!stop && done == issued && !(qn && queue[qhead].fence <= done) && !reap_more)
            plat_cond_wait(&cv_work, &st_lock);
        if (stop) break;
        uint64_t reached = done, t_ret = 0;
        if (issued > done) {
            uint64_t want = done + 1;
            if (want != wd_wait_value) {
                __atomic_store_n(&wd_wait_ns, plat_now_ns(), __ATOMIC_RELAXED);
                __atomic_store_n(&wd_wait_value, want, __ATOMIC_RELEASE);
            }
            plat_mutex_unlock(&st_lock);
            VkSemaphoreWaitInfo wi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1,
                                      .pSemaphores = &c->timeline, .pValues = &want};
            // 100 ms: stop is checked between waits; a poll while finished objects wait for the next reap pass
            VkResult r = vkWaitSemaphores(c->device, &wi, reap_more ? 0 : 100000000ull);
            if (r != VK_SUCCESS && r != VK_TIMEOUT) {
                vk_device_fault_report(r);
                rt_fatal("vk: vkWaitSemaphores failed (%d; device lost?)", (int)r);
            }
            vkGetSemaphoreCounterValue(c->device, c->timeline, &reached);
            t_ret = plat_now_ns();
            plat_mutex_lock(&st_lock);
            if (reached > issued) reached = issued;
            if (reached > done) {
                seen_put(reached, t_ret);
                __atomic_store_n(&wd_progress_value, reached, __ATOMIC_RELAXED);
                __atomic_store_n(&wd_progress_ns, t_ret, __ATOMIC_RELEASE);
            } else t_ret = 0;
        }
        uint64_t t_cb = 0;
        while (qn && queue[qhead].fence <= reached) {
            Pending p = queue[qhead++];
            qn--;
            if (p.late && done_first) {   // after the publish below
                if (nlate == clate) {
                    clate = clate ? clate * 2 : 64;
                    late = realloc(late, sizeof *late * (size_t)clate);
                    if (!late) rt_fatal("vk: out of memory (completion queue)");
                }
                late[nlate++] = p;
                continue;
            }
            plat_mutex_unlock(&st_lock);
            uint64_t t1 = plat_now_ns();
            if (!t_cb) t_cb = t1;
            p.fn(p.arg);
            cbf_note(p.fn, plat_now_ns() - t1);
            plat_mutex_lock(&st_lock);
        }
        if (t_cb) vk_wait_note(VKW_CB, plat_now_ns() - t_cb);
        if (done_first) {
            int advanced = reached > done;
            if (advanced) {
                __atomic_store_n(&done, reached, __ATOMIC_RELEASE);
                plat_cond_broadcast(&cv_done);
                if (t_ret) vk_wait_note(VKW_PUBLISH, plat_now_ns() - t_ret);
            }
            if (advanced || reap_more || nlate) {
                plat_mutex_unlock(&st_lock);
                uint64_t t_col = plat_now_ns();
                for (int i = 0; i < nlate; i++) {
                    uint64_t t1 = plat_now_ns();
                    late[i].fn(late[i].arg);
                    cbf_note(late[i].fn, plat_now_ns() - t1);
                }
                nlate = 0;
                reap_more = vk_mem_reap(REAP_MAX);
                vk_wait_note(VKW_COLLECT, plat_now_ns() - t_col);
                plat_mutex_lock(&st_lock);
            }
        } else if (reached > done) {
            plat_mutex_unlock(&st_lock);
            uint64_t t_col = plat_now_ns();
            vk_mem_collect();
            vk_wait_note(VKW_COLLECT, plat_now_ns() - t_col);
            plat_mutex_lock(&st_lock);
            __atomic_store_n(&done, reached, __ATOMIC_RELEASE);
            plat_cond_broadcast(&cv_done);
            if (t_ret) vk_wait_note(VKW_PUBLISH, plat_now_ns() - t_ret);
        }
    }
    free(late);   // empty: each pass ran its late callbacks before the loop went on
    plat_mutex_unlock(&st_lock);
    return;
}

void vk_sync_start(void) {
    if (__atomic_load_n(&started, __ATOMIC_ACQUIRE)) return;
    plat_mutex_lock(&start_lock);
    if (!started) {
        if (!vk_init()) rt_fatal("vk: no usable Vulkan device (see the vk: lines above; TOTK_GPU=null runs without a GPU)");
        VkCtx *c = vk_ctx();
        VkCommandPoolCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                      .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                      .queueFamilyIndex = c->gfx_family};
        if (vkCreateCommandPool(c->device, &pi, NULL, &cmd_pool) != VK_SUCCESS) rt_fatal("vk: submission command pool");
        // Chunked replay (replay_workers) never bounds a draw: no uniform copies and no timestamps for it.
        int chunked = cfg_int("TOTK_REPLAY_WORKERS") > 0;
        time_bounds = !chunked && (c->feedback_bounds == 1 || c->feedback_bounds == 2);
        bounds_on = !chunked && c->feedback_bounds;
        bounds = (FbBudget){0};
        if (!__atomic_load_n(&ts_state, __ATOMIC_ACQUIRE) && need_timestamps()) ts_setup(c);
        perf_gpu_stats = gpu_stats;
        uint64_t now = 0;
        vkGetSemaphoreCounterValue(c->device, c->timeline, &now);
        if (issued > now) {   // a new device after vk_shutdown: values keep increasing for the front end
            VkSemaphoreSignalInfo si = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, .semaphore = c->timeline,
                                        .value = issued};
            if (vkSignalSemaphore(c->device, &si) != VK_SUCCESS) rt_fatal("vk: timeline restart at %llu", (unsigned long long)issued);
            now = issued;
        }
        if (!part_sem) {   // a new device continues the part numbers too
            VkSemaphoreTypeCreateInfo ti = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                            .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE, .initialValue = part_seq};
            VkSemaphoreCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &ti};
            if (vkCreateSemaphore(c->device, &si, NULL, &part_sem) != VK_SUCCESS) {
                part_sem = VK_NULL_HANDLE;
                rt_log("vk: no part semaphore: CPU readers of GPU writes wait for the whole submission");
            }
        }
        if (!drain_sem) {   // and the marker values
            VkSemaphoreTypeCreateInfo ti = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                            .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE, .initialValue = drain_val};
            VkSemaphoreCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &ti};
            if (vkCreateSemaphore(c->device, &si, NULL, &drain_sem) != VK_SUCCESS) {
                drain_sem = VK_NULL_HANDLE;
                rt_log("vk: no queue marker semaphore: pool teardowns wait for the idle queue under the queue lock");
            }
        }
        if (done_first < 0) {
            done_first = rt_knob("DONE_FIRST", "1") != 0;
            vk_mem_reaper(done_first);
            rt_log("vk: the completion thread publishes done %s (TOTK_DONE_FIRST=%d)",
                   done_first ? "before the frees, which run after it and outside cmd_lock" : "after the frees", done_first);
        }
        plat_mutex_lock(&st_lock);
        issued = done = now;
        if (reserved < now) reserved = now;
        stop = 0;
        plat_mutex_unlock(&st_lock);
        vk_mem_note_fence(now);
        completion_thread = plat_thread_new(completion_main, c, "vk completion");
        if (!completion_thread) rt_fatal("vk: cannot start the completion thread");
        __atomic_store_n(&started, 1, __ATOMIC_RELEASE);
        vk_astc_mode();   // decides TOTK_ASTC and builds the ASTC decoder now, not at the first ASTC upload
    }
    plat_mutex_unlock(&start_lock);
}

// The index of a command buffer the GPU no longer uses, claimed for value `fence`. Called with sub_lock held; may move
// slots[].
static int claim_slot(VkCtx *c, uint64_t fence) {
    uint64_t gpu = 0;
    vkGetSemaphoreCounterValue(c->device, c->timeline, &gpu);
    for (int i = 0; i < nslots; i++)
        if (slots[i].fence <= gpu) {
            slots[i].fence = fence;
            return i;
        }
    rec_drain();   // the part pool is the recorder's while it has packets (vk_rec.h): it is idle for the allocation
    CmdSlot *n = realloc(slots, sizeof *n * (size_t)(nslots + 1));
    if (!n) rt_fatal("vk: out of memory (command buffers)");
    slots = n;
    CmdSlot *s = &slots[nslots];
    VkCommandBufferAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cmd_pool,
                                      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    if (vkAllocateCommandBuffers(c->device, &ai, &s->cb) != VK_SUCCESS) rt_fatal("vk: command buffer allocation");
    s->fence = fence;
    return nslots++;
}

static CmdSlot *take_slot(VkCtx *c, uint64_t fence) {
    cur_slot = claim_slot(c, fence);
    return &slots[cur_slot];
}

// The copies the replay's first accesses to VRAM mirrors queued (vk_memory.c), in a command buffer of their own that is
// submitted right before the part that needs them and timed like a part; VK_NULL_HANDLE when there are none. After the
// part was recorded, sub_lock held; may move slots[].
// First brings the shadow storage up to date with the CPU's writes, which needs no command buffer.
// direct: the calling thread records, ends and submits it itself while the part being replayed stays the recorder's
// (vk_sync_part, which the caller made the recorder idle for).
static VkCommandBuffer prologue(VkCtx *c, uint64_t fence, int direct, int chunk, int *pair) {
    *pair = -1;
    // Shadow storage: the CPU's writes go in before the part is submitted (TOTK_SYNC_AHEAD: queued for the GPU or
    // made after the GPU finished the readers the game may think done, vk_memory.c). The mirror copies queued before it
    // are the ones this prologue makes, as they read the shadow (vk_mem_mirror_seal).
    vk_mem_mirror_seal(chunk);
    vk_mem_shadow_sync(fence);
    if (!vk_mem_mirror_pending(chunk) && !vk_mem_shadow_deferred()) return VK_NULL_HANDLE;
    int i = claim_slot(c, fence);   // before reading slots: the claim may move it
    VkCommandBuffer cb = slots[i].cb;
    if (direct) {
        VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                       .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        vkBeginCommandBuffer(cb, &bi);
    } else {
        rec_begin(cb, fence, 0, 0);   // a command buffer of the part pool: the recorder's like the parts
    }
    *pair = ts_open(cb);
    vk_mem_shadow_prologue(cb, fence);   // before the mirror copies, which read the shadow these bring up to date
    vk_mem_mirror_prologue(cb, fence, chunk);
    vk_sync_ts_close(cb, *pair);
    if (direct || !rec_end_cb(cb, 0, 0)) vkEndCommandBuffer(cb);
    return cb;
}

// A chunk of a chunked replay (vk_exec.c chunks_submit), while the submission's own part is open on the recorder. The
// recorder begins, records, ends and submits the parts it owns (vk_rec.c rec_end_cb), so the prologue stays off it:
// the recorder is made idle first, as the part pool allows one thread at a time, and the prologue is recorded, ended
// and submitted here without taking the recorder's part away.
#define SUBMIT_RETRY_MS 5000
#define SUBMIT_RELEASE_MS 500

int vk_submit_should_retry(VkResult r, int *waited_ms) {
    static volatile int32_t said;
    if (r != VK_ERROR_OUT_OF_DEVICE_MEMORY && r != VK_ERROR_OUT_OF_HOST_MEMORY) {
        if (*waited_ms && r == VK_SUCCESS && plat_inc32(&said) <= 16)
            rt_log("vk: the driver had no memory for a submission for %d ms, then took it", *waited_ms);
        return 0;
    }
    if (*waited_ms >= SUBMIT_RETRY_MS) return 0;
    // Each submit owns its elapsed wait. Request once after 500 ms, even if other submits retry
    // concurrently. The next texture submit can reclaim memory when it runs outside this queue lock.
    if (*waited_ms == SUBMIT_RELEASE_MS) {
        rt_log("vk: the driver had no memory for a submission; asking for GPU memory back and retrying");
        rt_oom_request();
    }
    *waited_ms += 20;
    return 1;
}

void vk_sync_part(VkCommandBuffer cb, int pair, int chunk) {
    VkCtx *c = vk_ctx();
    vk_upload_flush(0);
    rec_drain();
    VkSemaphore sp_sem = VK_NULL_HANDLE;
    uint64_t sp_val = 0;
    int has_sp = vk_mem_sparse_pending() ? vk_mem_sparse_flush(&sp_sem, &sp_val) : 0;
    int pre;
    VkCommandBuffer pro = prologue(c, cur_fence, 1, chunk, &pre);
    uint64_t seq = chunk >= 0 && part_sem && !part_untracked ? part_seq + 1 : 0;
    VkCommandBuffer epi = VK_NULL_HANDLE;
    if (seq && chunk >= 0 && vk_mem_mirror_chunk_has_wb(chunk)) {
        int ei = claim_slot(c, cur_fence);
        epi = slots[ei].cb;
        VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                       .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        vkBeginCommandBuffer(epi, &bi);
        int wrote = vk_mem_mirror_chunk_end(epi, cur_fence, seq, chunk);
        vkEndCommandBuffer(epi);
        if (!wrote) epi = VK_NULL_HANDLE;
    }
    RecSubmitTimes times = ts_submit_times(pre, pair);
    VkCommandBufferSubmitInfo cbi[3];
    uint32_t ncbi = 0;
    if (pro) cbi[ncbi++] = (VkCommandBufferSubmitInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = pro};
    cbi[ncbi++] = (VkCommandBufferSubmitInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cb};
    if (epi) cbi[ncbi++] = (VkCommandBufferSubmitInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = epi};
    VkSemaphoreSubmitInfo wait_sp = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = sp_sem,
                                     .value = sp_val, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkSemaphoreSubmitInfo psig = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = part_sem,
                                  .value = seq, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkLatencySubmissionPresentIdNV lsid = {.sType = VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV,
                                           .presentID = vk_reflex_submit_id()};   // every part carries its frame (vk_sync_split)
    VkSubmitInfo2 si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .pNext = c->has_nv_reflex ? &lsid : NULL,
                        .waitSemaphoreInfoCount = has_sp ? 1u : 0u, .pWaitSemaphoreInfos = has_sp ? &wait_sp : NULL,
                        .commandBufferInfoCount = ncbi, .pCommandBufferInfos = cbi,
                        .signalSemaphoreInfoCount = seq ? 1u : 0u, .pSignalSemaphoreInfos = seq ? &psig : NULL};
    VkResult r;
    int ms = 0;
    vk_queue_lock();
    vk_sync_stamp_submit(&times);
    for (;;) {
        r = vkQueueSubmit2(c->gfx_queue, 1, &si, VK_NULL_HANDLE);
        if (!vk_submit_should_retry(r, &ms)) break;
        vk_queue_unlock();
        plat_sleep_ms(20);
        vk_queue_lock();
    }
    vk_queue_unlock();
    if (seq) __atomic_store_n(&part_seq, seq, __ATOMIC_RELEASE);
    if (r != VK_SUCCESS) {
        vk_device_fault_report(r);
        rt_fatal("vk: vkQueueSubmit2 of a part of value %llu failed (%d)", (unsigned long long)cur_fence, (int)r);
    }
}

VkCommandBuffer vk_sync_split(void) {
    VkCtx *c = vk_ctx();
    VkCommandBuffer cb = slots[cur_slot].cb;
    int pre, pair = ts_end(cb);
    if (!rec_end_cb(cb, 0, 0)) vkEndCommandBuffer(cb);   // every command of the part is in cb, ended by its recorder
    vk_upload_flush(0);   // the uploads this part asked for precede it in queue order
    VkSemaphore sp_sem = VK_NULL_HANDLE;
    uint64_t sp_val = 0;
    int has_sp = 0;
    if (vk_mem_sparse_pending()) { rec_drain(); has_sp = vk_mem_sparse_flush(&sp_sem, &sp_val); }
    VkCommandBuffer pro = prologue(c, cur_fence, 0, -1, &pre);
    VkCommandBufferSubmitInfo cbi[2] = {{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = pro},
                                        {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cb}};
    VkSemaphoreSubmitInfo wait_sp = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = sp_sem,
                                     .value = sp_val, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkSemaphoreSubmitInfo psig = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = part_sem,
                                  .value = part_seq + 1, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    // Every part carries its frame's present ID, as the submission's last part does (vk_sync_submit). With only the last
    // part tagged, the driver saw 2 of a frame's submissions, misjudged the frame's GPU work as a deep queue, and with
    // Reflex on slept the game thread ~3 ms a frame with the GPU idle.
    VkLatencySubmissionPresentIdNV lsid = {.sType = VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV,
                                           .presentID = vk_reflex_submit_id()};
    VkSubmitInfo2 si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .pNext = c->has_nv_reflex ? &lsid : NULL,
                        .waitSemaphoreInfoCount = has_sp ? 1u : 0u, .pWaitSemaphoreInfos = has_sp ? &wait_sp : NULL,
                        .commandBufferInfoCount = pro ? 2 : 1,
                        .pCommandBufferInfos = pro ? cbi : cbi + 1, .signalSemaphoreInfoCount = part_sem ? 1 : 0,
                        .pSignalSemaphoreInfos = &psig};
    VkResult r = rec_submit(&si, ts_submit_times(pre, pair));   // by the recorder when it recorded the part
    if (part_sem) __atomic_store_n(&part_seq, part_seq + 1, __ATOMIC_RELEASE);
    if (r != VK_SUCCESS) {
        vk_device_fault_report(r);
        rt_fatal("vk: vkQueueSubmit2 of a part of value %llu failed (%d)", (unsigned long long)cur_fence, (int)r);
    }
    CmdSlot *s = take_slot(c, cur_fence);   // the submitted part keeps its slot until the value is reached
    rec_begin(s->cb, cur_fence, VK_CRUMB_SUBMIT, cur_fence);
    ts_begin(s->cb);
    return s->cb;
}

uint64_t vk_sync_part_seq(void) {
    return part_sem && !part_untracked ? __atomic_load_n(&part_seq, __ATOMIC_ACQUIRE) + 1 : 0;
}

uint64_t vk_sync_part_base(void) {
    return part_sem ? __atomic_load_n(&part_seq, __ATOMIC_ACQUIRE) + 1 : 0;
}

void vk_sync_parts_untracked(void) { part_untracked = 1; }

uint64_t vk_sync_last_part(uint64_t fence) {
    uint64_t s = part_last[fence % PART_RING].seq;
    return __atomic_load_n(&part_last[fence % PART_RING].fence, __ATOMIC_ACQUIRE) == fence ? s : 0;
}

void vk_sync_note_readback_part(uint64_t fence, uint64_t seq) {
    if (!fence || !seq) return;
    __atomic_store_n(&part_rb[fence % PART_RING].seq, seq, __ATOMIC_RELAXED);
    __atomic_store_n(&part_rb[fence % PART_RING].fence, fence, __ATOMIC_RELEASE);
}

uint64_t vk_sync_readback_part(uint64_t fence) {
    if (!fence) return 0;
    if (__atomic_load_n(&part_rb[fence % PART_RING].fence, __ATOMIC_ACQUIRE) != fence) return 0;
    return __atomic_load_n(&part_rb[fence % PART_RING].seq, __ATOMIC_RELAXED);
}

static uint64_t part_done_hi;

static void part_done_bump(uint64_t v) {
    uint64_t cur = __atomic_load_n(&part_done_hi, __ATOMIC_RELAXED);
    while (v > cur && !__atomic_compare_exchange_n(&part_done_hi, &cur, v, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {}
}

uint64_t vk_sync_part_done(void) {
    uint64_t v = 0;
    if (part_sem && vkGetSemaphoreCounterValue(vk_ctx()->device, part_sem, &v) != VK_SUCCESS) v = 0;
    if (v) part_done_bump(v);
    return v;
}

// Fast non-blocking check before releasing the guest virtual core (NVN_BLOCKING) in ahead_read: once the first read in
// a batch waits for a part, the remaining reads of that same part return without a vcore handoff or Vulkan call.
int vk_sync_part_reached(uint64_t seq, uint64_t fence) {
    if (fence && vk_sync_fence_done() >= fence) return 1;
    if (!seq || !part_sem) return 0;
    if (__atomic_load_n(&part_done_hi, __ATOMIC_ACQUIRE) >= seq) return 1;
    return vk_sync_part_done() >= seq;
}

int vk_sync_part_wait(uint64_t seq, uint64_t fence) {
    if (!seq || !part_sem || (fence && fence > vk_sync_issued())) return fence ? vk_sync_fence_wait(fence, UINT64_MAX) : 1;
    if (vk_sync_part_reached(seq, fence)) return 1;
    VkCtx *c = vk_ctx();
    VkSemaphore sem[2] = {part_sem, c->timeline};
    uint64_t val[2] = {seq, fence};
    VkSemaphoreWaitInfo wi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .flags = VK_SEMAPHORE_WAIT_ANY_BIT,
                              .semaphoreCount = fence ? 2 : 1, .pSemaphores = sem, .pValues = val};
    uint64_t p0 = perf_begin();
    VkResult r = vkWaitSemaphores(c->device, &wi, UINT64_MAX);
    perf_end(PERF_FENCE, p0);
    perf_gpu_wait(p0);
    if (r != VK_SUCCESS) return fence ? vk_sync_fence_wait(fence, UINT64_MAX) : 0;   // a lost device: as the value does
    vk_sync_part_done();   // refresh cached part_done_hi so follow-up reads of this part skip NVN_BLOCKING
    return 1;
}

// Asynchronous replay (vk_backend.c): the value the next queued submission or present will signal. Values are handed
// out in queue order and the replay thread submits them in that order, so each vk_sync_submit gets exactly its value.
uint64_t vk_sync_reserve(void) {
    vk_sync_start();
    plat_mutex_lock(&st_lock);
    if (reserved < issued) reserved = issued;
    uint64_t v = ++reserved;
    plat_mutex_unlock(&st_lock);
    return v;
}

uint64_t vk_sync_submit(const uint64_t *handles, int n) {
    vk_sync_start();
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&sub_lock);
    vk_mem_dirty_submit();   // TOTK_TRACE=perf: what a mirror would upload before this submit
    uint64_t fence = __atomic_load_n(&issued, __ATOMIC_ACQUIRE) + 1;
    cur_fence = fence;
    part_untracked = 0;
    // Before the first object is resolved: what any thread destroys from here on waits for this value (vk_memory.c
    // defer), since the recording may already name it.
    vk_mem_note_fence(fence);
    CmdSlot *s = take_slot(c, fence);
    bounds_begin(c);
    uint64_t t0 = perf_begin();
    rec_begin(s->cb, fence, VK_CRUMB_SUBMIT, fence);   // begun by the recorder when it records the part
    ts_begin(s->cb);
    int recorded = vk_exec_record(s->cb, handles, n, fence);
    s = &slots[cur_slot];   // the last part (vk_sync_split)
    // No render pass is open here (vk_exec_record ended it), and s->cb is the recorder's like the commands before it.
    vk_texture_eager_record(recorded ? s->cb : VK_NULL_HANDLE, fence);
    int pre, pair = -1;
    if (recorded) pair = ts_end(s->cb);
    else ts_drop();
    // The recorder is done with the part: the end-of-submission crumb, then the end, by the recorder when it records.
    if (!rec_end_cb(s->cb, VK_CRUMB_SUBMIT_END, fence)) vkEndCommandBuffer(s->cb);
    uint64_t replay_ns = perf_replay(t0);
    if (time_bounds) bounds.replay += replay_ns;
    // After the recording: the uploads it asked for (and every earlier one) precede it in queue order.
    vk_upload_flush(0);
    VkSemaphore sp_sem = VK_NULL_HANDLE;
    uint64_t sp_val = 0;
    int has_sp = 0;
    if (vk_mem_sparse_pending()) { rec_drain(); has_sp = vk_mem_sparse_flush(&sp_sem, &sp_val); }
    VkCommandBuffer pro = prologue(c, fence, 0, -1, &pre);
    s = &slots[cur_slot];
    VkCommandBufferSubmitInfo cbi[2] = {{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = pro},
                                        {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = s->cb}};
    VkSemaphoreSubmitInfo wait_sp = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = sp_sem,
                                     .value = sp_val, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkSemaphoreSubmitInfo sig[2] = {{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = c->timeline,
                                     .value = fence, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT},
                                    {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = part_sem,
                                     .value = part_seq + 1, .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT}};
    VkLatencySubmissionPresentIdNV lsid = {
        .sType = VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV,
        .pNext = NULL,
        .presentID = vk_reflex_submit_id()
    };
    VkSubmitInfo2 si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                        .pNext = (c->has_nv_reflex) ? &lsid : NULL,
                        .waitSemaphoreInfoCount = has_sp ? 1u : 0u, .pWaitSemaphoreInfos = has_sp ? &wait_sp : NULL,
                        .commandBufferInfoCount = (pro ? 1u : 0u) + (recorded ? 1u : 0u),
                        .pCommandBufferInfos = pro ? cbi : cbi + 1, .signalSemaphoreInfoCount = part_sem ? 2 : 1,
                        .pSignalSemaphoreInfos = sig};
    RecSubmitTimes times = ts_submit_times(pre, pair);
    if (recorded && c->has_nv_reflex) vk_reflex_marker(2, lsid.presentID);   // VK_LATENCY_MARKER_RENDERSUBMIT_START_NV
    VkResult r = rec_submit(&si, times);   // by the recorder when it recorded the part
    if (recorded && c->has_nv_reflex) vk_reflex_marker(3, lsid.presentID);   // VK_LATENCY_MARKER_RENDERSUBMIT_END_NV
    if (r != VK_SUCCESS) {
        vk_device_fault_report(r);
        rt_fatal("vk: vkQueueSubmit2 of value %llu failed (%d)", (unsigned long long)fence, (int)r);
    }
    s->fence = recorded ? fence : 0;
    if (part_sem) {
        __atomic_store_n(&part_seq, part_seq + 1, __ATOMIC_RELEASE);
        part_last[fence % PART_RING].seq = part_seq;
        __atomic_store_n(&part_last[fence % PART_RING].fence, fence, __ATOMIC_RELEASE);
    }
    plat_mutex_lock(&st_lock);
    __atomic_store_n(&issued, fence, __ATOMIC_RELEASE);
    plat_cond_broadcast(&cv_work);
    plat_mutex_unlock(&st_lock);
    static unsigned subs;
    if (++subs % 4096 == 0) rec_stats_log();
    plat_mutex_unlock(&sub_lock);
    return fence;
}

static _Thread_local VkDeferred *deferred;

void vk_completion_defer(VkDeferred *d) { deferred = d; }

static void queue_put(uint64_t fence, void (*fn)(void *), void *arg, int late) {   // st_lock held
    if (qhead + qn == qcap) {
        if (qhead) {
            memmove(queue, queue + qhead, sizeof *queue * (size_t)qn);
            qhead = 0;
        } else {
            int cap = qcap ? qcap * 2 : 256;
            Pending *q = realloc(queue, sizeof *q * (size_t)cap);
            if (!q) rt_fatal("vk: out of memory (completion queue)");
            queue = q, qcap = cap;
        }
    }
    queue[qhead + qn++] = (Pending){fence, fn, arg, late};
    // The completion thread sleeps only while nothing is issued beyond done: a callback for a later value (the replay's,
    // for the submission it records: counter reports, freed resources) becomes due through the submit, which wakes it.
    if (fence <= done) plat_cond_broadcast(&cv_work);
}

static void completion_add(uint64_t fence, void (*fn)(void *), void *arg, int late) {
    VkDeferred *d = deferred;
    if (d) {
        if (d->n == d->cap) {
            d->cap = d->cap ? d->cap * 2 : 64;
            d->items = realloc(d->items, sizeof(Pending) * (size_t)d->cap);
            if (!d->items) rt_fatal("vk: out of memory (completion queue)");
        }
        ((Pending *)d->items)[d->n++] = (Pending){fence, fn, arg, late};
        return;
    }
    plat_mutex_lock(&st_lock);
    queue_put(fence, fn, arg, late);
    plat_mutex_unlock(&st_lock);
}

void vk_completion_add(uint64_t fence, void (*fn)(void *), void *arg) { completion_add(fence, fn, arg, 0); }

void vk_completion_add_free(uint64_t fence, void (*fn)(void *), void *arg) { completion_add(fence, fn, arg, 1); }

void vk_completion_flush(VkDeferred *d) {
    plat_mutex_lock(&st_lock);
    for (int i = 0; i < d->n; i++) {
        const Pending *p = &((Pending *)d->items)[i];
        queue_put(p->fence, p->fn, p->arg, p->late);
    }
    plat_mutex_unlock(&st_lock);
    d->n = 0;
}

static int fence_wait_impl(uint64_t value, uint64_t timeout_ns);

int vk_sync_fence_wait(uint64_t value, uint64_t timeout_ns) {
    uint64_t p0 = perf_begin();
    int ok = fence_wait_impl(value, timeout_ns);
    perf_end(PERF_FENCE, p0);
    perf_gpu_wait(p0);
    return ok;
}

// A wait that sleeps is counted (VKW_LATE) with its part after the GPU reached the value: from the wait's start when
// the timeline was already there, else from the completion thread's first wait return that covered it. The second
// misses the time the GPU was past the value while the completion thread was busy before its wait: a floor.
static int fence_wait_impl(uint64_t value, uint64_t timeout_ns) {
    vk_sync_start();
    uint64_t w0 = 0, gpu_at = 0;
    if (__atomic_load_n(&done, __ATOMIC_ACQUIRE) < value) {
        uint64_t gpu = 0;
        w0 = plat_now_ns();
        if (vkGetSemaphoreCounterValue(vk_ctx()->device, vk_ctx()->timeline, &gpu) == VK_SUCCESS && gpu >= value)
            gpu_at = w0;
    }
    plat_mutex_lock(&st_lock);
    int ok;
    if (value > issued && value > reserved) {
        ok = 0;   // never submitted nor queued: never reached (as in the null back end)
    } else {
        uint64_t t0 = kern_now_ns();
        while (done < value) {
            if (timeout_ns < (1ull << 62)) {
                uint64_t el = kern_now_ns() - t0;
                if (el >= timeout_ns) break;
                plat_cond_wait_ns(&cv_done, &st_lock, timeout_ns - el);
            } else {
                plat_cond_wait(&cv_done, &st_lock);
            }
        }
        ok = done >= value;
    }
    plat_mutex_unlock(&st_lock);
    if (w0 && ok) {
        uint64_t end = plat_now_ns();
        if (!gpu_at) gpu_at = seen_at(value, w0);
        vk_wait_note(VKW_LATE, gpu_at && end > gpu_at ? end - gpu_at : 0);
    }
    return ok;
}

void vk_queue_marker_wait(void) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    vk_sync_start();
    vk_queue_lock();
    vk_queue_fini_hold(1);
    if (!drain_sem) {   // no semaphore: the queue idles under the lock, as before
        vkQueueWaitIdle(c->gfx_queue);
        vk_queue_fini_hold(0);
        vk_queue_unlock();
        return;
    }
    uint64_t v = ++drain_val;
    VkSemaphoreSubmitInfo sig = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = drain_sem, .value = v,
                                 .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkSubmitInfo2 si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .signalSemaphoreInfoCount = 1,
                        .pSignalSemaphoreInfos = &sig};
    VkResult r;
    int ms = 0;
    for (;;) {
        r = vkQueueSubmit2(c->gfx_queue, 1, &si, VK_NULL_HANDLE);
        if (!vk_submit_should_retry(r, &ms)) break;
        vk_queue_fini_hold(0);
        vk_queue_unlock();
        plat_sleep_ms(20);
        vk_queue_lock();
        vk_queue_fini_hold(1);
    }
    vk_queue_fini_hold(0);
    vk_queue_unlock();
    if (r != VK_SUCCESS) {
        vk_device_fault_report(r);
        rt_fatal("vk: vkQueueSubmit2 of queue marker %llu failed (%d)", (unsigned long long)v, (int)r);
    }
    VkSemaphoreWaitInfo wi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1,
                              .pSemaphores = &drain_sem, .pValues = &v};
    r = vkWaitSemaphores(c->device, &wi, UINT64_MAX);
    if (r != VK_SUCCESS) {
        vk_device_fault_report(r);
        rt_fatal("vk: wait for queue marker %llu failed (%d; device lost?)", (unsigned long long)v, (int)r);
    }
}

uint64_t vk_sync_fence_done(void) { return __atomic_load_n(&done, __ATOMIC_ACQUIRE); }

uint64_t vk_sync_issued(void) { return __atomic_load_n(&issued, __ATOMIC_ACQUIRE); }

void vk_sync_finish(void) {
    vk_sync_start();
    vk_sync_fence_wait(__atomic_load_n(&issued, __ATOMIC_ACQUIRE), UINT64_MAX);
    vk_upload_flush(1);
}

void vk_sync_shutdown(void) {
    plat_mutex_lock(&start_lock);
    if (started) {
        vk_sync_finish();
        plat_mutex_lock(&st_lock);
        stop = 1;
        plat_cond_broadcast(&cv_work);
        plat_mutex_unlock(&st_lock);
        plat_thread_join(completion_thread);
        completion_thread = NULL;
        plat_mutex_lock(&st_lock);
        qhead = qn = 0;   // callbacks of values never submitted
        plat_mutex_unlock(&st_lock);
        plat_mutex_lock(&sub_lock);
        VkCtx *c = vk_ctx();
        if (c && cmd_pool) vkDestroyCommandPool(c->device, cmd_pool, NULL);
        perf_gpu_stats = NULL;
        if (c && ts_pool) vkDestroyQueryPool(c->device, ts_pool, NULL);
        ts_pool = VK_NULL_HANDLE;
        if (c && part_sem) vkDestroySemaphore(c->device, part_sem, NULL);
        part_sem = VK_NULL_HANDLE;
        __atomic_store_n(&part_done_hi, 0, __ATOMIC_RELEASE);
        if (c && drain_sem) vkDestroySemaphore(c->device, drain_sem, NULL);
        drain_sem = VK_NULL_HANDLE;
        __atomic_store_n(&ts_state, 0, __ATOMIC_RELEASE);
        ts_last_end = 0;
        memset((void *)ts_busy, 0, sizeof ts_busy);
        cmd_pool = VK_NULL_HANDLE;
        free(slots);
        slots = NULL;
        nslots = 0;
        plat_mutex_unlock(&sub_lock);
        __atomic_store_n(&started, 0, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&start_lock);
}
