// Transfers of the Vulkan op-stream replay: buffer and texture copies, texture
// clears, event signals, counter reports and conditional rendering. vk_exec.c calls vk_exec_op_xfer for these ops.
//
// Buffers are guest memory: vk_mem_resolve maps an address to the VkBuffer behind its pool, textures are the vk_texture.c images
// (linear texel layout, GENERAL layout; block-linear storage is only converted when a mirrored texture is uploaded). So a
// copy is one Vulkan transfer command and the pitch of a buffer side comes from the payload (OP_COPY_STRIDE or the
// tight row). Every copy ends the open pass and starts with a full barrier. Destinations: an image is marked
// GPU-written at record time; a CPU-visible buffer range is reported to vk_gpu_written once the GPU is done (write
// watch does not see GPU writes, textures stored there re-upload).
//
// Events and counters are CPU-visible side effects. Their values go into guest memory on the completion thread through
// vk_completion_add, in submit order, as gfx_null.c does: event WRITE / ADD, counter {0, timestamp} for every type but
// samples passed. A timestamp report puts 0 in the counter word: TOTK gates its clears on two such words being unequal.
//
// Samples passed (NVN_COUNTER_TYPE_SAMPLES_PASSED) is a running count on the queue: RESET_COUNTER zeroes it, every
// draw after it adds the samples that passed the depth and stencil tests, REPORT_COUNTER writes the running value.
// TOTK resets and reports it 3 to 8 times a frame in the field and its CPU reads the results back (f_70010c3298); a 0
// there culls what the query tested. The replay counts with Vulkan occlusion queries ("occlusion counts" below).
//
// Conditional rendering is a CPU-side skip, not VK_EXT_conditional_rendering: the extension compares one 32-bit word
// with zero, NVN compares the counter words at addr and addr + 16. The condition is evaluated when the op is recorded
// from guest memory; a counter reported by an earlier submission that is not done yet counts as 0 if it is a timestamp,
// as unknown if it is samples passed. An unknown count renders: the report usually sits in the command buffer being
// recorded, so its value cannot be waited for, and the word in memory still holds an older query's count. Rendering
// costs at most the work the condition would have saved (MacNativeGames nvn_mtl.m decides the same); in the field
// TOTK conditions only on timestamp reports. The condition sets VkExec.render_disabled, which vk_exec.c honours for
// clears and vk_exec_draw.c for draws and dispatches. A condition that cannot be read (address outside every pool)
// renders.
// Copies and CLEAR_TEX are not conditional (as in MacNativeGames, nvn_mtl.m).
//
// The copy semantics (region and layer arithmetic, row and image strides, whole-level clears, copy / blit / resolve
// choice) follow MacNativeGames games/totk/third_party/d2r_gfx/gfx/nvn/nvn_mtl.m:10080-10368, 10618-10642, 1700-1725
// (https://github.com/ly05010419/MacNativeGames @ b75be8cfa704df3701e86130c8ced268e79d6b11, MIT, Copyright (c) 2026
// jhaizhou) and LAS Recomp runtime/nvn/vulkan/exec.c:3045-3235 (https://github.com/peiikai/LASRecomp @
// da35b83a9611d046a9a681aae668d7085954d37f, MIT, Copyright (c) 2026 Peiikai).
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "nvn_tex.h"
#include "platform/platform.h"
#include "tex.h"
#include "vk.h"
#include "vk_exec.h"

enum { W_FORMAT, W_REGION, W_BUFFER, W_OVERLAP, W_COPY, W_CLEAR, W_QUERY, W_COUNT };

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

static uint32_t max1(uint32_t v) { return v ? v : 1; }

// ---- completion callbacks (completion thread)

typedef struct { uint64_t addr, size; } Range;

static void guest_written_cb(void *arg) {
    Range *r = arg;
    vk_gpu_written(r->addr, r->size);
    free(r);
}

// The GPU wrote [addr, addr+size) of CPU-visible memory: tell the texture cache once the fence is reached.
static void note_gpu_write(VkExec *ex, uint64_t addr, uint64_t size) {
    if (!ex->chunked) vk_usnap_drop(addr, size);   // a chunk: the scan dropped it in its place
    vk_exec_ub_foreign(ex, addr, size);
    if (nvn_gpu_only(addr)) return;
    Range *r = malloc(sizeof *r);
    if (!r) rt_fatal("vk: out of memory");
    *r = (Range){addr, size};
    if (vk_mem_gpu_pending(addr, size)) ex->rb_pending = 1, ex->rb_at = ex->split_draws;
    vk_completion_add(ex->fence, guest_written_cb, r);
}

typedef struct { volatile uint32_t *val; uint32_t mode, value; } EventWrite;

static void event_cb(void *arg) {
    EventWrite *e = arg;
    if (e->mode == NVN_EVENT_SIGNAL_MODE_ADD) __atomic_fetch_add(e->val, e->value, __ATOMIC_RELEASE);
    else __atomic_store_n(e->val, e->value, __ATOMIC_RELEASE);
    free(e);
}

// NVNcounterData = {counter, timestamp}; timestamps are Tegra 19.2 MHz ticks (the base of GetSystemTick).
static PlatScale ns_to_ticks;
__attribute__((constructor)) static void ns_to_ticks_init(void) { ns_to_ticks = plat_scale(12, 625); }
static uint64_t cpu_now_ticks(void) { return plat_scaled(ns_to_ticks, kern_now_ns()); }

static uint64_t counter_last;   // the newest timestamp written (completion thread), for the bound below
static uint64_t gt_last_ticks;  // completion thread: monotonicity floor for GPU timestamps (isolated from oq_batch_cb)
static uint64_t oq_last_ticks;  // completion thread: monotonicity floor for samples-passed reports when gt_state > 0
static int gt_state;            // 0 not set up, 1 available, -1 unavailable
static void write_counter_ticks(uint64_t addr, uint64_t counter, uint64_t ticks) {
    // Keep written timestamps non-decreasing across GPU/CPU fallback sources and TOP/BOTTOM_OF_PIPE reordering.
    uint64_t last = counter_last;
    if (ticks < last) ticks = last;
    if (!ticks) ticks = 1;
    uint64_t rec[2] = {counter, ticks};
    memcpy((void *)(uintptr_t)addr, rec, sizeof rec);
    __atomic_store_n(&counter_last, ticks, __ATOMIC_RELEASE);
}

static void write_counter(uint64_t addr, uint64_t counter) {
    write_counter_ticks(addr, counter, cpu_now_ticks());
}

static void write_counter_oq(uint64_t addr, uint64_t counter) {
    // When GPU timestamps are active, keep samples-passed host completion timestamps off counter_last so queue
    // latency cannot clamp subsequent GPU execution timestamps to 0 ms deltas.
    if (__atomic_load_n(&gt_state, __ATOMIC_ACQUIRE) <= 0) {
        write_counter(addr, counter);
        return;
    }
    uint64_t ticks = cpu_now_ticks();
    if (ticks < oq_last_ticks) ticks = oq_last_ticks;
    if (!ticks) ticks = 1;
    oq_last_ticks = ticks;
    uint64_t rec[2] = {counter, ticks};
    memcpy((void *)(uintptr_t)addr, rec, sizeof rec);
}

// Pass the guest address directly in arg to avoid a heap allocation per timestamp report.
static void counter_cb(void *arg) {
    write_counter((uint64_t)(uintptr_t)arg, 0);
}

#define LOG_ONCE(...) do { static volatile char once_; if (!__atomic_exchange_n(&once_, 1, __ATOMIC_RELAXED)) rt_log(__VA_ARGS__); } while (0)

// ---- GPU timestamp counter reports (TOTK_GPU_TIMESTAMPS)
//
// When enabled, OP_REPORT_COUNTER for TIMESTAMP / TIMESTAMP_TOP records vkCmdWriteTimestamp2 into a bounded ring of
// host-reset timestamp queries (hostQueryReset, matching oq_pool so open render passes are never split and no
// vkCmdResetQueryPool is needed). The completion thread resolves each slot without waiting on unavailable queries,
// unwraps/scales deltas into Tegra 19.2 MHz ticks anchored to the host monotonic clock, and falls back to CPU time if
// the device lacks valid timestamps or hostQueryReset, the ring is full, or a query is unavailable after its fence.
#define GT_N 4096
#define GT_SHIFT 12
_Static_assert(GT_N == (1u << GT_SHIFT) && sizeof(uintptr_t) == 8, "gt_cb packs addr and query slot into arg");
static VkQueryPool gt_pool;
static PlatMutex gt_init_lock = PLAT_MUTEX_INIT;
static uint32_t gt_bits;
static uint64_t gt_mask;
static double gt_period_ns;              // timestampPeriod (ns per GPU tick)
static double gt_tick_scale;             // timestampPeriod * (12 / 625): GPU ticks -> Tegra 19.2 MHz ticks
static PlatScale gt_host_to_ns;          // calibrated host counter -> plat_now_ns()
static PFN_vkGetCalibratedTimestampsKHR gt_cal_fn;
static uint64_t gt_cal_gpu, gt_cal_at;   // completion thread: last calibrated GPU tick and host timestamp (ns)
static int64_t gt_cal_ns;                // completion thread: calibrated host time in plat_now_ns() domain
static uint64_t gt_wrap_quarter_ns;      // uncalibrated fallback: 2^(bits-2) * period_ns (0 for >= 63 bits)
static uint64_t gt_prev_host_ns;         // uncalibrated fallback: host time of previous report
static uint64_t gt_n_written, gt_n_clamped, gt_n_unavail, gt_n_pos_delta, gt_delta_sum_ticks, gt_delta_max_ticks;
static uint64_t gt_cal_refreshes;        // completion thread counters logged at exit / shutdown
static int gt_summary_logged;
static volatile uint8_t gt_busy[GT_N];   // from vkCmdWriteTimestamp2 until the completion thread reads and resets it
static uint32_t gt_next;                 // replay: next ring slot (atomic for chunk workers)
static int gt_anchored;                  // completion thread state below
static uint64_t gt_base_ticks, gt_prev_raw;
static int64_t gt_acc_raw;
static int gt_mode = -1;                 // TOTK_GPU_TIMESTAMPS via rt_knob (read once)

int vk_exec_gpu_ts_sub(void) {
    if (gt_mode < 0) gt_mode = rt_knob("GPU_TIMESTAMPS", "0");
    return RT_KNOB_ON(gt_mode);
}

int vk_exec_gpu_ts_active(void) {
    return __atomic_load_n(&gt_state, __ATOMIC_ACQUIRE) > 0 && vk_exec_gpu_ts_sub();
}

static int gt_ready(void) {
    int st = __atomic_load_n(&gt_state, __ATOMIC_ACQUIRE);
    if (st) return st > 0;
    plat_mutex_lock(&gt_init_lock);
    if (!gt_state) {
        VkCtx *v = vk_ctx();
        VkPhysicalDeviceVulkan12Features f12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 f2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f12};
        vkGetPhysicalDeviceFeatures2(v->phys, &f2);
        uint32_t bits = v->gfx_timestamp_bits;
        float period = v->props.limits.timestampPeriod;
        int ok = 0;
        if (!bits || period <= 0.0f) {
            rt_log("vk: no GPU timestamps on graphics queue (valid bits %u, period %.3f ns): "
                   "counter reports use CPU timestamps", bits, period);
        } else if (!f12.hostQueryReset) {
            rt_log("vk: no hostQueryReset: GPU counter report timestamps use CPU timestamps");
        } else {
            VkQueryPoolCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                        .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = GT_N};
            VkResult r = vkCreateQueryPool(v->device, &qi, NULL, &gt_pool);
            if (r != VK_SUCCESS) {
                rt_log("vk: GPU counter timestamp pool creation failed (%d): counter reports use CPU timestamps", (int)r);
            } else {
                vkResetQueryPool(v->device, gt_pool, 0, GT_N);
                gt_bits = bits;
                gt_mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
                gt_period_ns = (double)period;
                gt_tick_scale = (double)period * (12.0 / 625.0);
                gt_host_to_ns = plat_scale(1000000000ull, plat_counter_hz());
                double qns = (bits >= 2 && bits < 63) ? (double)(1ull << (bits - 2)) * gt_period_ns : 0.0;
                gt_wrap_quarter_ns = qns >= 2000000000.0 ? 2000000000ull : (uint64_t)qns;
                gt_cal_fn = NULL;
                if (v->has_calibrated) {
                    gt_cal_fn = (PFN_vkGetCalibratedTimestampsKHR)vkGetDeviceProcAddr(
                        v->device, v->has_calibrated == 2 ? "vkGetCalibratedTimestampsKHR" : "vkGetCalibratedTimestampsEXT");
                }
                gt_cal_gpu = 0, gt_cal_ns = 0, gt_cal_at = 0;
                gt_prev_host_ns = 0;
                gt_last_ticks = 0, oq_last_ticks = 0;
                gt_n_written = gt_n_clamped = gt_n_unavail = gt_n_pos_delta = gt_delta_sum_ticks = gt_delta_max_ticks = 0;
                gt_cal_refreshes = 0;
                gt_summary_logged = 0;
                gt_anchored = 0, gt_prev_raw = 0, gt_acc_raw = 0, gt_base_ticks = 0;
                rt_log("vk: GPU counter report timestamps enabled (%u valid bits, %.3f ns/tick, %u slots, calibrated %s)",
                       bits, period, GT_N, gt_cal_fn ? "on" : "off");
                ok = 1;
            }
        }
        __atomic_store_n(&gt_state, ok ? 1 : -1, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&gt_init_lock);
    return __atomic_load_n(&gt_state, __ATOMIC_ACQUIRE) > 0;
}

static uint32_t gt_take(void) {
    uint32_t q = __atomic_fetch_add(&gt_next, 1, __ATOMIC_RELAXED) % GT_N;
    if (__atomic_exchange_n(&gt_busy[q], 1, __ATOMIC_ACQUIRE)) {
        LOG_ONCE("vk: GPU counter timestamp ring full: falling back to CPU timestamps");
        return UINT32_MAX;
    }
    return q;
}

static int64_t gt_sdiff(uint64_t raw, uint64_t ref) {
    // Signed masked delta handles both hardware counter wraparound and TOP_OF_PIPE racing ahead of BOTTOM_OF_PIPE.
    if (gt_bits >= 64) return (int64_t)(raw - ref);
    uint64_t sign = 1ull << (gt_bits - 1);
    uint64_t diff = (raw - ref) & gt_mask;
    return (int64_t)((diff ^ sign) - sign);
}

static int gt_cal_refresh(VkCtx *v) {
    if (!gt_cal_fn) return 0;
    uint64_t now = plat_now_ns();
    if (gt_cal_at && now - gt_cal_at < 250000000ull) return 1;
    VkCalibratedTimestampInfoKHR ci[2] = {
        {.sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR, .timeDomain = VK_TIME_DOMAIN_DEVICE_KHR},
#ifdef _WIN32
        {.sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR, .timeDomain = VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR}
#else
        {.sType = VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR, .timeDomain = VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR}
#endif
    };
    uint64_t vals[2], max_dev = 0;
    if (gt_cal_fn(v->device, 2, ci, vals, &max_dev) != VK_SUCCESS) {
        if (!gt_cal_at) {
            rt_log("vk: calibrated timestamps failed for GPU counter reports: falling back to anchored deltas");
            gt_cal_fn = NULL;
        }
        return gt_cal_at != 0;
    }
    gt_cal_gpu = vals[0] & gt_mask;
    gt_cal_ns = (int64_t)plat_scaled(gt_host_to_ns, vals[1]);
    gt_cal_at = now;
    gt_cal_refreshes++;
    return 1;
}

static uint64_t gt_to_tegra_ticks(VkCtx *v, uint64_t raw) {
    if (gt_cal_refresh(v)) {
        int64_t sdiff = gt_sdiff(raw, gt_cal_gpu);
        int64_t delta_ns = (int64_t)((double)sdiff * gt_period_ns);
        int64_t gpu_ns = gt_cal_ns + delta_ns;
        if (gpu_ns < 1) gpu_ns = 1;
        uint64_t out = plat_scaled(ns_to_ticks, (uint64_t)gpu_ns);
        return out ? out : 1;
    }
    uint64_t now_ns = plat_now_ns();
    int pause = gt_prev_host_ns && ((gt_wrap_quarter_ns && now_ns - gt_prev_host_ns >= gt_wrap_quarter_ns) ||
                                    now_ns - gt_prev_host_ns >= 2000000000ull);
    if (!gt_anchored || pause) {
        gt_base_ticks = cpu_now_ticks();
        if (gt_base_ticks < gt_last_ticks) gt_base_ticks = gt_last_ticks;
        gt_prev_raw = raw;
        gt_acc_raw = 0;
        gt_anchored = 1;
        gt_prev_host_ns = now_ns;
        return gt_base_ticks ? gt_base_ticks : 1;
    }
    gt_prev_host_ns = now_ns;
    int64_t sdiff = gt_sdiff(raw, gt_prev_raw);
    gt_prev_raw = raw;
    gt_acc_raw += sdiff;
    int64_t delta_ticks = (int64_t)((double)gt_acc_raw * gt_tick_scale);
    uint64_t out;
    if (delta_ticks >= 0) out = gt_base_ticks + (uint64_t)delta_ticks;
    else {
        uint64_t neg = (uint64_t)(-delta_ticks);
        out = gt_base_ticks > neg ? gt_base_ticks - neg : 1;
    }
    // Re-anchor periodically so gt_acc_raw stays well within double's 53-bit significand over long sessions.
    if (gt_acc_raw > (1ll << 44) || gt_acc_raw < -(1ll << 44)) {
        gt_base_ticks = out;
        gt_acc_raw = 0;
    }
    return out ? out : 1;
}

static void gt_cb(void *arg) {
    uint64_t packed = (uint64_t)(uintptr_t)arg;
    uint32_t q = (uint32_t)(packed & (GT_N - 1));
    uint64_t addr = packed >> GT_SHIFT;
    VkCtx *v = vk_ctx();
    VkDevice dev = v->device;
    uint64_t val[2] = {0, 0};
    // The fence has passed, so an unavailable query will not become available: never block the completion thread.
    VkResult r = vkGetQueryPoolResults(dev, gt_pool, q, 1, sizeof val, val, sizeof val,
                                       VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (r != VK_SUCCESS && r != VK_NOT_READY) {
        vk_device_fault_report(r);
        rt_fatal("vk: GPU counter timestamp query results failed (%d)", (int)r);
    }
    vkResetQueryPool(dev, gt_pool, q, 1);
    __atomic_store_n(&gt_busy[q], 0, __ATOMIC_RELEASE);
    uint64_t ticks;
    if (r == VK_SUCCESS && val[1]) {
        ticks = gt_to_tegra_ticks(v, val[0] & gt_mask);
        if (ticks < gt_last_ticks) {
            ticks = gt_last_ticks;
            gt_n_clamped++;
        }
    } else {
        gt_n_unavail++;
        LOG_ONCE("vk: GPU counter timestamp slot %u not available after its fence, keeping last GPU timestamp", q);
        ticks = gt_last_ticks ? gt_last_ticks : cpu_now_ticks();
    }
    if (!ticks) ticks = 1;
    if (gt_last_ticks && ticks > gt_last_ticks) {
        uint64_t d = ticks - gt_last_ticks;
        if (d <= 19200000ull) {   // ignore idle gaps >= 1 s when summarizing active deltas
            gt_n_pos_delta++;
            gt_delta_sum_ticks += d;
            if (d > gt_delta_max_ticks) gt_delta_max_ticks = d;
        }
    }
    gt_last_ticks = ticks;
    gt_n_written++;
    uint64_t rec[2] = {0, ticks};
    memcpy((void *)(uintptr_t)addr, rec, sizeof rec);
    __atomic_store_n(&counter_last, ticks, __ATOMIC_RELEASE);
}

// Reports queued by the replay that the GPU has not finished. The condition of RENDER_COND reads a timestamp one as 0
// and a samples-passed one as unknown. The replay thread writes the ring; game threads read it too
// (vk_counter_timestamp): an entry's fence is stored before its address, so a reader that finds the address sees its
// fence or a newer one, and an entry caught in between is judged by the newer fence (pending, the safe side).
#define PENDING 256
static struct { uint64_t addr, fence; int unknown; } pending[PENDING];
static unsigned pending_head;

static void pending_add(uint64_t addr, uint64_t fence, int unknown) {
    unsigned i = pending_head % PENDING;
    __atomic_store_n(&pending[i].fence, fence, __ATOMIC_RELAXED);
    pending[i].unknown = unknown;
    __atomic_store_n(&pending[i].addr, addr, __ATOMIC_RELEASE);
    __atomic_store_n(&pending_head, pending_head + 1, __ATOMIC_RELEASE);
}

// ---- occlusion counts (samples passed)
//
// After a SAMPLES_PASSED reset, the first draw of a pass begins an occlusion query (precise when the device has
// occlusionQueryPrecise); the query ends with the pass, or at the next report or reset of the counter, and the next
// draw begins another. A Vulkan query begun inside a render pass must end inside it. TOTK always resets, draws the
// tested proxies, reports, so counting stops at a report and restarts at the next reset: queries cover only the draws
// between the two, not every pass of the frame. Once the game reports twice without a reset in between, counting stays
// on for good (cumulative NVN semantics; that one report misses the draws since the previous one). The queries closed since the last
// report or reset form a segment, handed to the completion thread with that report or reset: in submit order it sums
// the segment's results into the running count (a reset drops the sum and zeroes the count) and writes the count of a
// report into guest memory. Slots come from one ring; the completion thread reads and host-resets them
// (hostQueryReset, Vulkan 1.2), so the replay records no reset commands. A full ring (no slot read back yet) leaves the
// draw uncounted and the segment's count at least 1, as does a query still unavailable after its fence. Without hostQueryReset the counts stay 0.
#define OQ_N 4096
static VkQueryPool oq_pool;
static int oq_state;                     // 0 not set up, 1 counting available, -1 unavailable
static VkQueryControlFlags oq_flags;
static volatile uint8_t oq_busy[OQ_N];   // from begin until the completion thread read and reset the slot
static uint32_t oq_next;                 // replay: next ring slot
static uint64_t oq_count;                // completion thread: samples since the last reset

// Batch occlusion query resets/reports of a submission or chunk into one completion callback (TOTK_OQ_BATCH=0 disables)
// so vkGetQueryPoolResults and vkResetQueryPool run over contiguous query runs instead of once per query.
typedef struct { uint64_t addr; uint32_t q_first, q_count; uint8_t reset, lost; } OqOp;
typedef struct { uint32_t nops, nq; } OqBatch;
static int oq_batch_on = -1;

static int oq_ready(void) {
    if (oq_state) return oq_state > 0;
    VkCtx *v = vk_ctx();
    // vk_device.c enables every feature the device reports, so supported means enabled.
    VkPhysicalDeviceVulkan12Features f12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 f2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f12};
    vkGetPhysicalDeviceFeatures2(v->phys, &f2);
    oq_state = -1;
    if (!f12.hostQueryReset) {
        rt_log("vk: no hostQueryReset: samples-passed counters report 0");
        return 0;
    }
    VkQueryPoolCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_OCCLUSION,
                                .queryCount = OQ_N};
    VkResult r = vkCreateQueryPool(v->device, &qi, NULL, &oq_pool);
    if (r != VK_SUCCESS) {
        rt_log("vk: occlusion query pool creation failed (%d): samples-passed counters report 0", (int)r);
        return 0;
    }
    vkResetQueryPool(v->device, oq_pool, 0, OQ_N);
    oq_flags = f2.features.occlusionQueryPrecise ? VK_QUERY_CONTROL_PRECISE_BIT : 0;
    oq_state = 1;
    return 1;
}

static void oq_close(VkExec *ex) {
    if (ex->oq_open < 0) return;
    vkCmdEndQuery(ex->cb, oq_pool, (uint32_t)ex->oq_open);
    ex->recorded++;
    if (ex->oq_nseg == ex->oq_capseg) {
        ex->oq_capseg = ex->oq_capseg ? ex->oq_capseg * 2 : 64;
        ex->oq_seg = realloc(ex->oq_seg, sizeof *ex->oq_seg * ex->oq_capseg);
        if (!ex->oq_seg) rt_fatal("vk: out of memory");
    }
    ex->oq_seg[ex->oq_nseg++] = (uint32_t)ex->oq_open;
    ex->oq_open = -1;
}

void vk_exec_oq_draw(VkExec *ex) {
    if (!ex->oq_counting || ex->oq_open >= 0) return;
    uint32_t q = __atomic_fetch_add(&oq_next, 1, __ATOMIC_RELAXED) % OQ_N;   // threads recording chunks take slots too
    if (__atomic_exchange_n(&oq_busy[q], 1, __ATOMIC_ACQUIRE)) {
        warn_once(W_QUERY, "occlusion query ring full: draws left uncounted");
        ex->oq_lost = 1;
        return;
    }
    vkCmdBeginQuery(ex->cb, oq_pool, q, oq_flags);
    ex->recorded++;
    ex->oq_open = (int)q;
}

void vk_exec_oq_pass_end(VkExec *ex) { oq_close(ex); }

static void oq_segment(VkExec *ex, uint64_t addr, int reset);
static void oq_batch_cb(void *arg);

// Submit already-queued OqOp entries (and their queries in oq_seg[0..oq_seg_base)) as one completion callback without
// disturbing an open query or trailing unreported queries. Called before event/counter callbacks to keep submit order.
static void oq_flush_ops(VkExec *ex) {
    if (!ex->oq_nops) return;
    uint32_t used_q = ex->oq_seg_base;
    size_t ops_sz = sizeof(OqOp) * ex->oq_nops;
    size_t q_sz = sizeof(uint32_t) * used_q;
    OqBatch *b = malloc(sizeof *b + ops_sz + q_sz);
    if (!b) rt_fatal("vk: out of memory");
    b->nops = ex->oq_nops;
    b->nq = used_q;
    OqOp *ops = (OqOp *)(b + 1);
    uint32_t *q = (uint32_t *)(ops + b->nops);
    memcpy(ops, ex->oq_ops, ops_sz);
    if (q_sz) memcpy(q, ex->oq_seg, q_sz);
    uint32_t rem = ex->oq_nseg - used_q;
    if (rem) memmove(ex->oq_seg, ex->oq_seg + used_q, sizeof(uint32_t) * rem);
    ex->oq_nops = 0, ex->oq_nseg = rem, ex->oq_seg_base = 0;
    vk_completion_add(ex->fence, oq_batch_cb, b);
}

// Submit all batched occlusion query ops (and any trailing closed queries) of this submission or chunk in one callback.
void vk_exec_oq_flush(VkExec *ex) {
    oq_close(ex);
    if (ex->oq_nseg > ex->oq_seg_base || ex->oq_lost) oq_segment(ex, 0, 0);
    oq_flush_ops(ex);
}

void vk_exec_oq_forget(VkExec *ex) {
    ex->oq_counting = ex->oq_reported = ex->oq_keep = 0, ex->oq_open = -1;
    ex->oq_nseg = 0, ex->oq_seg_base = 0, ex->oq_nops = 0, ex->oq_lost = 0;
}

static void gt_log_summary(void) {
    if (__atomic_load_n(&gt_state, __ATOMIC_ACQUIRE) <= 0) return;
    uint64_t nw = __atomic_load_n(&gt_n_written, __ATOMIC_RELAXED);
    if (!nw || __atomic_exchange_n(&gt_summary_logged, 1, __ATOMIC_RELAXED)) return;
    uint64_t np = __atomic_load_n(&gt_n_pos_delta, __ATOMIC_RELAXED);
    uint64_t ds = __atomic_load_n(&gt_delta_sum_ticks, __ATOMIC_RELAXED);
    uint64_t dm = __atomic_load_n(&gt_delta_max_ticks, __ATOMIC_RELAXED);
    uint64_t nc = __atomic_load_n(&gt_n_clamped, __ATOMIC_RELAXED);
    uint64_t nu = __atomic_load_n(&gt_n_unavail, __ATOMIC_RELAXED);
    uint64_t cr = __atomic_load_n(&gt_cal_refreshes, __ATOMIC_RELAXED);
    double mean_ms = np ? (double)ds / (double)np / 19200.0 : 0.0;
    double max_ms = (double)dm / 19200.0;
    rt_log("vk: GPU counter timestamps: %llu written, %llu positive deltas (mean %.3f ms, max %.3f ms), "
           "%llu clamped, %llu unavailable, %llu calibrations",
           (unsigned long long)nw, (unsigned long long)np, mean_ms, max_ms,
           (unsigned long long)nc, (unsigned long long)nu, (unsigned long long)cr);
}

void vk_exec_xfer_shutdown(void) {
    if (oq_state > 0) vkDestroyQueryPool(vk_ctx()->device, oq_pool, NULL);
    oq_pool = VK_NULL_HANDLE, oq_state = 0, oq_next = 0, oq_count = 0;
    if (gt_state > 0) {
        gt_log_summary();
        vkDestroyQueryPool(vk_ctx()->device, gt_pool, NULL);
    }
    gt_pool = VK_NULL_HANDLE, gt_state = 0, gt_next = 0;
    gt_cal_fn = NULL, gt_cal_gpu = 0, gt_cal_ns = 0, gt_cal_at = 0;
    gt_wrap_quarter_ns = 0, gt_prev_host_ns = 0;
    gt_last_ticks = 0, oq_last_ticks = 0;
    gt_n_written = gt_n_clamped = gt_n_unavail = gt_n_pos_delta = gt_delta_sum_ticks = gt_delta_max_ticks = 0;
    gt_cal_refreshes = 0;
    gt_summary_logged = 0;
    gt_anchored = 0, gt_prev_raw = 0, gt_acc_raw = 0, gt_base_ticks = 0;
    memset((void *)gt_busy, 0, sizeof gt_busy);
    vk_exec_contexts(vk_exec_oq_forget);
    memset((void *)oq_busy, 0, sizeof oq_busy);
}

static void oq_batch_cb(void *arg) {
    OqBatch *b = arg;
    const OqOp *ops = (const OqOp *)(b + 1);
    const uint32_t *q = (const uint32_t *)(ops + b->nops);
    VkDevice dev = vk_ctx()->device;
    uint64_t vals_stack[256], v[256 * 2];
    uint64_t *vals = b->nq <= 256 ? vals_stack : malloc(sizeof *vals * b->nq);
    if (!vals) rt_fatal("vk: out of memory");
    for (uint32_t i = 0; i < b->nq;) {
        uint32_t j = i + 1;
        while (j < b->nq && j - i < 256 && q[j] == q[j - 1] + 1) j++;
        // The fence has passed, so a query that is still unavailable will not become available: waiting would block the
        // completion thread, and with it every later callback, for good. It counts as visible (one sample).
        uint64_t t0 = kern_now_ns();
        VkResult r = vkGetQueryPoolResults(dev, oq_pool, q[i], j - i, sizeof v, v, 2 * sizeof v[0],
                                           VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (r != VK_SUCCESS && r != VK_NOT_READY) {
            vk_device_fault_report(r);
            rt_fatal("vk: occlusion query results failed (%d)", (int)r);
        }
        vkResetQueryPool(dev, oq_pool, q[i], j - i);
        vk_wait_note(VKW_OQ_READ, kern_now_ns() - t0);
        for (uint32_t k = i; k < j; k++) {
            if (v[2 * (k - i) + 1]) vals[k] = v[2 * (k - i)];
            else {
                vals[k] = 1;
                LOG_ONCE("vk: occlusion query slot %u not available after its fence, counted as visible", q[k]);
            }
            __atomic_store_n(&oq_busy[q[k]], 0, __ATOMIC_RELEASE);
        }
        i = j;
    }
    for (uint32_t o = 0; o < b->nops; o++) {
        const OqOp *op = &ops[o];
        if (op->reset) oq_count = 0;
        else {
            uint64_t sum = 0;
            for (uint32_t k = 0; k < op->q_count; k++) sum += vals[op->q_first + k];
            oq_count += sum;
            if (op->lost && !oq_count) oq_count = 1;
            if (op->addr) {
                uint64_t t0 = kern_now_ns();
                write_counter_oq(op->addr, oq_count);
                vk_wait_note(VKW_OQ_WRITE, kern_now_ns() - t0);
            }
        }
    }
    if (vals != vals_stack) free(vals);
    free(b);
}

// Appends the segment to ex's per-submission/chunk batch (flushed at submission/chunk end, or immediately when
// TOTK_OQ_BATCH=0).
static void oq_segment(VkExec *ex, uint64_t addr, int reset) {
    oq_close(ex);
    int batch = __atomic_load_n(&oq_batch_on, __ATOMIC_RELAXED);
    if (batch < 0) __atomic_store_n(&oq_batch_on, batch = rt_knob("OQ_BATCH", "1") != 0, __ATOMIC_RELAXED);
    if (ex->oq_nops == ex->oq_capops) {
        ex->oq_capops = ex->oq_capops ? ex->oq_capops * 2 : 64;
        ex->oq_ops = realloc(ex->oq_ops, sizeof(OqOp) * ex->oq_capops);
        if (!ex->oq_ops) rt_fatal("vk: out of memory");
    }
    ((OqOp *)ex->oq_ops)[ex->oq_nops++] = (OqOp){addr, ex->oq_seg_base, ex->oq_nseg - ex->oq_seg_base, (uint8_t)reset, (uint8_t)ex->oq_lost};
    ex->oq_seg_base = ex->oq_nseg;
    ex->oq_lost = 0;
    if (!batch) oq_flush_ops(ex);
}

static void reset_counter(VkExec *ex, const p_reset_counter *p) {
    if (p->type != NVN_COUNTER_TYPE_SAMPLES_PASSED || !oq_ready()) return;
    oq_segment(ex, 0, 1);
    ex->oq_counting = 1, ex->oq_reported = 0;
}

// A samples-passed report: the segment goes with it (addr 0: no CPU-visible memory) and counting stops until the next
// reset, unless reports came without resets before.
static void oq_report_state(VkExec *ex) {
    if (ex->oq_reported && !ex->oq_keep) {
        ex->oq_keep = 1;
        LOG_ONCE("vk: samples passed reported twice without a reset: counting every draw from now on");
    }
    ex->oq_reported = 1;
    if (!ex->oq_keep) ex->oq_counting = 0;
}

static void oq_report(VkExec *ex, uint64_t addr) {
    oq_segment(ex, addr, 0);
    oq_report_state(ex);
}

static void signal_event(VkExec *ex, const p_signal_event *p) {
    oq_flush_ops(ex);   // preserve submit order: earlier samples-passed writes land before this event
    EventWrite *e = malloc(sizeof *e);
    if (!e) rt_fatal("vk: out of memory");
    *e = (EventWrite){p->val, p->mode, p->value};
    if (vk_ahead_on) vk_ahead_gpu_write((uintptr_t)p->val, sizeof *p->val, AHW_EVENT, ex->fence);
    vk_completion_add(ex->fence, event_cb, e);
}

static void report_counter(VkExec *ex, const p_report_counter *p) {
    int samples = p->type == NVN_COUNTER_TYPE_SAMPLES_PASSED && oq_ready();
    if (nvn_gpu_only(p->addr)) {   // CPU-invisible pool: no host memory behind it
        if (samples) oq_report(ex, 0);
        return;
    }
    VkMemSpan m;
    if (!vk_mem_resolve(p->addr, sizeof(NVNcounterData), &m))
        rt_fatal("vk: counter report at %#llx is in no memory pool", (unsigned long long)p->addr);
    vk_mem_count(m.cls, VK_MUSE_GPU_WRITE, sizeof(NVNcounterData));
    if (vk_ahead_on) vk_ahead_gpu_write(p->addr, sizeof(NVNcounterData), samples ? AHW_SAMPLES : AHW_COUNTER, ex->fence);
    if (samples && vk_ahead_g.queries) vk_ahead_query(ex->fence);   // the in-place frame wait waits up to it
    if (samples) oq_report(ex, p->addr);
    else {
        oq_flush_ops(ex);   // preserve submit order between samples-passed writes and timestamp counter reports
        int ts_type = p->type == NVN_COUNTER_TYPE_TIMESTAMP || p->type == NVN_COUNTER_TYPE_TIMESTAMP_TOP;
        uint32_t q = UINT32_MAX;
        if (ts_type && ex->gpu_ts && p->addr < (1ull << (64 - GT_SHIFT)) && gt_ready()) q = gt_take();
        if (q != UINT32_MAX) {
            VkPipelineStageFlags2 stage = p->type == NVN_COUNTER_TYPE_TIMESTAMP_TOP
                                              ? VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT
                                              : VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
            vkCmdWriteTimestamp2(ex->cb, stage, gt_pool, q);
            ex->recorded++;
            vk_completion_add(ex->fence, gt_cb, (void *)(uintptr_t)((p->addr << GT_SHIFT) | q));
        } else {
            vk_completion_add(ex->fence, counter_cb, (void *)(uintptr_t)p->addr);
        }
    }
    if (!ex->chunked) pending_add(p->addr, ex->fence, samples);   // else the scan's
}

// ---- timestamps read one frame early (TOTK_SYNC_AHEAD)
//
// A report lands in guest memory when its submission's fence completes (write_counter). With the frame wait one frame
// late the game reads timestamps of work the GPU may not have finished. TotK's GPU time for its dynamic resolution
// controller (1.4.3 main+0xa1a50, 1.2.1 main+0x972bac) converts the end and then the begin report of a pair it issued
// two updates before, subtracts them unsigned and zeroes both reports. An end not written yet reads 0, and one written
// after the zeroing leaves the value of the report before it for the next read: either way the difference wraps to
// about 2^64, the controller sees an over-budget frame, and two of those in a row drop the game to its lowest quality
// level until 60 good frames bring it back (the half-second blur of #1123). Measured on 1.4.3 (islands): 12-20
// wrapped pairs in 40 s with the late wait, none without it.
//
// Every read is kept consistent with the order of the reports. At each frame wait the bound B becomes the newest
// timestamp written so far. A read of a report that holds 0, holds a time after B, or whose newest replayed report is
// not done yet reads B instead. Every report done before B was taken is written and holds at most B, so of two reports
// in submission order the first never reads later than the second: the difference lies between 0 and what the exact
// wait gives, never wrapped. Reports the exact wait would also have covered read as they are. Only the converted value
// changes (nvnDeviceGetTimestampInNanoseconds); guest memory, RENDER_COND and samples-passed counts stay as they were.
// TOTK_SYNC_AHEAD_TIMESTAMPS: 1 (default; acts only with the frame wait late), 0 off, check: counts what it would
// replace and leaves the reads as they are.
static uint64_t ts_bound;   // 0: off
static int ts_mode = -1;    // 0 off, 1 on, 2 check
static struct { uint64_t reads, zero, later, pending, last_log; } ts_stat;   // game threads, approximate counts

static int ts_on(void) {
    if (ts_mode < 0) {
        const char *v = cfg_get("TOTK_SYNC_AHEAD_TIMESTAMPS");
        ts_mode = !v || !*v ? 1 : !strcmp(v, "check") ? 2 : strcmp(v, "0") != 0;
        rt_log("sync-ahead: timestamps the game reads before their frame is done read as the newest one written at "
               "the frame wait: %s", ts_mode == 2 ? "check (counted, not replaced)" : ts_mode ? "on" : "off");
    }
    return ts_mode;
}

void vk_counter_frame(void) {
    if (ts_on()) __atomic_store_n(&ts_bound, __atomic_load_n(&counter_last, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
}

// 1: the newest replayed report to addr is not done
static int report_pending(uint64_t addr) {
    uint64_t done = vk_sync_fence_done();
    unsigned head = __atomic_load_n(&pending_head, __ATOMIC_ACQUIRE);
    for (unsigned k = 1; k <= PENDING; k++) {   // newest first: the last report to addr decides
        unsigned i = (head - k) % PENDING;
        if (__atomic_load_n(&pending[i].addr, __ATOMIC_ACQUIRE) == addr)
            return __atomic_load_n(&pending[i].fence, __ATOMIC_RELAXED) > done;
    }
    return 0;
}

static void ts_log(const char *when) {
    rt_log("sync-ahead: timestamps %s: %llu reads, %s %llu (zero %llu, after the bound %llu, report not done %llu)", when,
           (unsigned long long)ts_stat.reads, ts_mode == 2 ? "would be replaced" : "replaced",
           (unsigned long long)(ts_stat.zero + ts_stat.later + ts_stat.pending), (unsigned long long)ts_stat.zero,
           (unsigned long long)ts_stat.later, (unsigned long long)ts_stat.pending);
}

uint64_t vk_counter_timestamp(uint64_t addr, uint64_t t) {
    uint64_t b = __atomic_load_n(&ts_bound, __ATOMIC_ACQUIRE);
    if (!b) return t;
    ts_stat.reads++;
    int why = !t ? 1 : t > b ? 2 : report_pending(addr) ? 3 : 0;
    if (why == 1) ts_stat.zero++;
    else if (why == 2) ts_stat.later++;
    else if (why == 3) ts_stat.pending++;
    uint64_t now = kern_now_ns();
    if (now - ts_stat.last_log > 30000000000ull) {   // every 30 s of host time
        if (ts_stat.last_log) ts_log("so far");
        ts_stat.last_log = now;
    }
    return why && ts_mode == 1 ? b : t;
}

void vk_counter_log(void) {
    static int once;
    if (ts_mode > 0 && !__atomic_exchange_n(&once, 1, __ATOMIC_RELAXED)) ts_log("over the run");
    gt_log_summary();
}

// ---- conditional rendering

// 1: *v read, 0: not readable, 2: a samples-passed report not done yet (unknown)
static int counter_word(uint64_t addr, uint64_t *v) {
    uint64_t done = vk_sync_fence_done();
    for (unsigned k = 1; k <= PENDING; k++) {   // newest first: the last report to addr decides
        unsigned i = (pending_head - k) % PENDING;
        if (pending[i].addr == addr && pending[i].fence > done) return *v = 0, pending[i].unknown ? 2 : 1;
    }
    VkMemSpan m;
    if (nvn_gpu_only(addr) || !vk_mem_resolve(addr, sizeof *v, &m)) return 0;
    memcpy(v, (const void *)(uintptr_t)addr, sizeof *v);
    vk_mem_count(m.cls, VK_MUSE_CPU_READ, sizeof *v);
    return 1;
}

static int cond_enabled(const p_render_cond *c) {
    uint64_t x, y;
    int rx = counter_word(c->addr, &x), ry = counter_word(c->addr + 16, &y);
    if (!rx || !ry) {
        warn_once(W_BUFFER, "conditional render counters at %#llx are not readable: rendering", (unsigned long long)c->addr);
        return 1;
    }
    if (rx == 2 || ry == 2) return 1;   // a samples-passed count not done yet
    return c->mode == 0 ? x == y : x != y;
}

// ---- textures

typedef struct {
    const VkTexImage *img;
    VkImageAspectFlags aspect;
    uint32_t level, layer0;
    int bpb, bw, bh;
    int32_t x, y, z;           // region origin
    uint32_t w, h, nz;         // region extent; nz: slices (3D) or layers
} Sub;

// Resolves tex, its view and a copy region to image coordinates. 0 (warned) when the copy cannot be replayed.
static int sub_resolve(const tex_t *t, const view_t *v, int has_v, const NVNcopyRegion *r, int defaults_to_level,
                       Sub *s) {
    memset(s, 0, sizeof *s);
    if (!t) return 0;
    TexVkFormat f;
    if (!tex_vk_format(t->d.format, &f) || f.vk != f.ideal || f.expand_rgb || f.astc_bw) {
        warn_once(W_FORMAT, "copy of format %#x texture (decoded or expanded on upload): skipped", t->d.format);
        return 0;
    }
    s->bpb = nvn_fmt_bpb(t->d.format, &s->bw, &s->bh);
    s->img = vk_texture_get(t);
    if (!s->img || !s->bpb) {
        warn_once(W_FORMAT, "copy of format %#x texture without an image: skipped", t->d.format);
        return 0;
    }
    const VkTexImage *img = s->img;
    if (img->aspect & VK_IMAGE_ASPECT_COLOR_BIT) s->aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    else if (img->aspect == VK_IMAGE_ASPECT_DEPTH_BIT) s->aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    else {
        warn_once(W_FORMAT, "copy of depth-stencil format %#x texture: skipped", t->d.format);
        return 0;
    }
    s->level = has_v && v->set_levels ? v->base_level : 0;
    s->layer0 = has_v && v->set_layers ? v->min_layer : 0;
    uint32_t lw = max1(img->width >> s->level), lh = max1(img->height >> s->level);
    int k = img->scale > 1 ? img->scale : 1;   // a larger shadow map: the game's region in its texels
    s->x = r->xoffset * k, s->y = r->yoffset * k, s->z = r->zoffset;
    s->nz = r->depth > 0 ? (uint32_t)r->depth : 1;
    s->w = r->width > 0 ? (uint32_t)r->width * k : defaults_to_level ? (s->x < (int32_t)lw ? lw - (uint32_t)s->x : 0) : 0;
    s->h = r->height > 0 ? (uint32_t)r->height * k : defaults_to_level ? (s->y < (int32_t)lh ? lh - (uint32_t)s->y : 0) : 0;
    int is3d = img->type == VK_IMAGE_TYPE_3D;
    uint32_t layers = is3d ? 1 : (uint32_t)s->z + s->nz, first = is3d ? 0 : s->layer0;
    if (s->level >= img->levels || s->x < 0 || s->y < 0 || s->z < 0 || !s->w || !s->h ||
        (uint64_t)s->x + s->w > lw || (uint64_t)s->y + s->h > lh || first + layers > img->layers ||
        (is3d && (uint64_t)s->z + s->nz > max1(img->depth >> s->level))) {
        warn_once(W_REGION, "copy region %d,%d,%d %ux%ux%u outside level %u of a %ux%u texture: skipped", s->x, s->y,
                  s->z, s->w, s->h, s->nz, s->level, img->width, img->height);
        return 0;
    }
    return 1;
}

static VkImageSubresourceLayers sub_layers(const Sub *s) {
    int is3d = s->img->type == VK_IMAGE_TYPE_3D;
    return (VkImageSubresourceLayers){s->aspect, s->level, is3d ? 0 : s->layer0 + (uint32_t)s->z, is3d ? 1 : s->nz};
}

static VkOffset3D sub_offset(const Sub *s) {
    return (VkOffset3D){s->x, s->y, s->img->type == VK_IMAGE_TYPE_3D ? s->z : 0};
}

static VkExtent3D sub_extent(const Sub *s) {
    return (VkExtent3D){s->w, s->h, s->img->type == VK_IMAGE_TYPE_3D ? s->nz : 1};
}

// Buffer side of a texture <-> buffer copy: bytes covered, pitches, Vulkan buffer span (a VRAM mirror when the pool
// has one).
static int buffer_side(const VkExec *ex, const Sub *s, uint64_t addr, uint64_t *size, VkBufferImageCopy *c,
                       VkMemSpan *span) {
    uint32_t wb = (s->w + (uint32_t)s->bw - 1) / (uint32_t)s->bw, hb = (s->h + (uint32_t)s->bh - 1) / (uint32_t)s->bh;
    uint64_t row = ex->copy_stride > 0 ? (uint64_t)ex->copy_stride : (uint64_t)wb * (uint64_t)s->bpb;
    if (row % (uint64_t)s->bpb || row < (uint64_t)wb * (uint64_t)s->bpb) {
        warn_once(W_REGION, "buffer copy row stride %llu does not fit %u blocks of %d bytes: skipped",
                  (unsigned long long)row, wb, s->bpb);
        return 0;
    }
    uint64_t img = row * hb;
    *size = img * (s->nz - 1) + row * (hb - 1) + (uint64_t)wb * (uint64_t)s->bpb;
    VkMemSpan m;
    if (!addr || !vk_mem_resolve(addr, *size, &m) || m.avail < *size) {
        warn_once(W_BUFFER, "texture copy buffer %#llx (%llu bytes) is not one backed span: skipped",
                  (unsigned long long)addr, (unsigned long long)*size);
        return 0;
    }
    VK_MEM_PICK(m, *size);
    *span = m;
    *c = (VkBufferImageCopy){.bufferOffset = m.offset, .bufferRowLength = (uint32_t)(row / (uint64_t)s->bpb) * (uint32_t)s->bw,
                             .bufferImageHeight = hb * (uint32_t)s->bh, .imageSubresource = sub_layers(s),
                             .imageOffset = sub_offset(s), .imageExtent = sub_extent(s)};
    return 1;
}

static void copy_buffer_image(VkExec *ex, const p_copy_b2t *p, int to_image) {
    Sub s;
    if (!sub_resolve(p->tex, &p->view, p->has_view, &p->r, 1, &s)) return;
    if (s.img->scale > 1) {   // the buffer holds the game's texel count, the image more
        warn_once(W_REGION, "buffer copy of a shadow map enlarged by TOTK_SHADOW_SCALE: skipped");
        return;
    }
    uint64_t size;
    VkBufferImageCopy c;
    VkMemSpan m;
    if (!buffer_side(ex, &s, p->src, &size, &c, &m)) return;
    VK_AHEAD_READ(m, p->src, size, to_image ? VK_MUSE_COPY_SRC : VK_MUSE_GPU_WRITE);
    vk_mem_count(m.cls, to_image ? VK_MUSE_COPY_SRC : VK_MUSE_GPU_WRITE, size);
    vk_exec_pass_end(ex);
    vk_exec_barrier(ex);
    if (to_image) vkCmdCopyBufferToImage(ex->cb, m.buffer, s.img->image, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    else vkCmdCopyImageToBuffer(ex->cb, s.img->image, VK_IMAGE_LAYOUT_GENERAL, m.buffer, 1, &c);
    ex->recorded++;
    if (to_image) vk_texture_gpu_written(p->tex);
    else vk_mem_gpu_wrote(&m, size), note_gpu_write(ex, p->src, size);
}

static void copy_t2t(VkExec *ex, const p_copy_t2t *p) {
    Sub s, d;
    if (!sub_resolve(p->src, &p->sv, p->has_sv, &p->sr, 1, &s)) return;
    if (!sub_resolve(p->dst, &p->dv, p->has_dv, &p->dr, 1, &d)) return;
    d.nz = s.nz;
    int same_size = s.w == d.w && s.h == d.h;
    int same_format = s.img->format == d.img->format;
    if (s.img->samples != d.img->samples && !(s.img->samples > 1 && d.img->samples == 1 && same_size && same_format)) {
        warn_once(W_COPY, "texture copy between %u and %u samples: skipped", s.img->samples, d.img->samples);
        return;
    }
    if (s.aspect != d.aspect || (s.aspect != VK_IMAGE_ASPECT_COLOR_BIT && !same_format)) {
        warn_once(W_COPY, "texture copy between formats %#x and %#x: skipped", p->src->d.format, p->dst->d.format);
        return;
    }
    VkImageSubresourceLayers sl = sub_layers(&s), dl = sub_layers(&d);
    vk_exec_pass_end(ex);
    vk_exec_barrier(ex);
    if (s.img->samples > 1 && d.img->samples == 1) {
        VkImageResolve rv = {sl, sub_offset(&s), dl, sub_offset(&d), sub_extent(&s)};
        vkCmdResolveImage(ex->cb, s.img->image, VK_IMAGE_LAYOUT_GENERAL, d.img->image, VK_IMAGE_LAYOUT_GENERAL, 1, &rv);
    } else if (same_size && same_format) {
        VkImageCopy cp = {sl, sub_offset(&s), dl, sub_offset(&d), sub_extent(&s)};
        vkCmdCopyImage(ex->cb, s.img->image, VK_IMAGE_LAYOUT_GENERAL, d.img->image, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
    } else {   // scaled or converting copy: nearest, or linear when asked for (colour only)
        int is3d = s.img->type == VK_IMAGE_TYPE_3D;
        VkImageBlit bl = {.srcSubresource = sl, .dstSubresource = dl};
        bl.srcOffsets[0] = sub_offset(&s);
        bl.srcOffsets[1] = (VkOffset3D){s.x + (int32_t)s.w, s.y + (int32_t)s.h, is3d ? s.z + (int32_t)s.nz : 1};
        bl.dstOffsets[0] = sub_offset(&d);
        bl.dstOffsets[1] = (VkOffset3D){d.x + (int32_t)d.w, d.y + (int32_t)d.h, is3d ? d.z + (int32_t)d.nz : 1};
        int linear = (p->flags & NVN_COPY_FLAGS_LINEAR_FILTER_BIT) && s.aspect == VK_IMAGE_ASPECT_COLOR_BIT;
        vkCmdBlitImage(ex->cb, s.img->image, VK_IMAGE_LAYOUT_GENERAL, d.img->image, VK_IMAGE_LAYOUT_GENERAL, 1, &bl,
                       linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    }
    ex->recorded++;
    vk_texture_gpu_written(p->dst);
}

// ---- buffer to buffer

static void copy_b2b(VkExec *ex, const p_copy_b2b *p) {
    uint64_t src = p->src, dst = p->dst, left = p->size;
    int started = 0;
    while (left) {
        VkMemSpan s, d;
        if (!vk_mem_resolve(src, 1, &s) || !vk_mem_resolve(dst, 1, &d)) {
            warn_once(W_BUFFER, "buffer copy %#llx -> %#llx (%llu bytes) leaves backed memory: rest skipped",
                      (unsigned long long)p->src, (unsigned long long)p->dst, (unsigned long long)p->size);
            break;
        }
        uint64_t n = left < s.avail ? left : s.avail;
        if (n > d.avail) n = d.avail;
        VK_MEM_PICK(s, n);
        VK_MEM_PICK(d, n);
        VK_AHEAD_READ(s, src, n, VK_MUSE_COPY_SRC);
        VK_AHEAD_READ(d, dst, n, VK_MUSE_GPU_WRITE);
        if (s.buffer == d.buffer && s.offset < d.offset + n && d.offset < s.offset + n) {
            warn_once(W_OVERLAP, "buffer copy %#llx -> %#llx overlaps within one buffer: skipped",
                      (unsigned long long)p->src, (unsigned long long)p->dst);
            break;
        }
        if (!started) vk_exec_pass_end(ex), vk_exec_barrier(ex), started = 1;
        VkBufferCopy bc = {s.offset, d.offset, n};
        vkCmdCopyBuffer(ex->cb, s.buffer, d.buffer, 1, &bc);
        vk_mem_gpu_wrote(&d, n);
        ex->recorded++;
        vk_mem_count(s.cls, VK_MUSE_COPY_SRC, n);
        vk_mem_count(d.cls, VK_MUSE_GPU_WRITE, n);
        src += n, dst += n, left -= n;
    }
    if (started) note_gpu_write(ex, p->dst, p->size - left);
}

// ---- buffer fills (ClearBuffer, and ReportValue as a 4-byte one): vkCmdFillBuffer in GPU order after a full
// barrier, so the value lands after earlier work, as NVN's semaphore release does; CPU-visible ranges go to
// vk_guest_written at the fence, as copies do. Works in CPU-invisible pools.

static void clear_buf(VkExec *ex, const p_clear_buf *p) {
    if ((p->addr | p->size) & 3) {
        warn_once(W_BUFFER, "buffer fill at %#llx of %llu bytes is not 4-byte aligned: skipped", (unsigned long long)p->addr,
                  (unsigned long long)p->size);
        return;
    }
    uint64_t dst = p->addr, left = p->size;
    int started = 0;
    while (left) {
        VkMemSpan d;
        if (!vk_mem_resolve(dst, 1, &d) || d.offset % 4) {
            warn_once(W_BUFFER, "buffer fill at %#llx (%llu bytes) leaves backed memory: rest skipped",
                      (unsigned long long)p->addr, (unsigned long long)p->size);
            break;
        }
        uint64_t n = left < d.avail ? left : d.avail & ~3ull;
        if (!n) break;
        if (!started) vk_exec_pass_end(ex), vk_exec_barrier(ex), started = 1;
        VK_MEM_PICK(d, n);
        VK_AHEAD_READ(d, dst, n, VK_MUSE_GPU_WRITE);
        vk_cmd_fill(ex->cb, d.buffer, d.offset, n, p->value);
        vk_mem_gpu_wrote(&d, n);
        ex->recorded++;
        vk_mem_count(d.cls, VK_MUSE_GPU_WRITE, n);
        dst += n, left -= n;
    }
    if (started) note_gpu_write(ex, p->addr, p->size - left);
}

// ---- texture clears

static int int_format(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8_UINT: case VK_FORMAT_R8G8_UINT: case VK_FORMAT_R8G8B8A8_UINT: case VK_FORMAT_R8_SINT:
    case VK_FORMAT_R8G8_SINT: case VK_FORMAT_R8G8B8A8_SINT: case VK_FORMAT_R16_UINT: case VK_FORMAT_R16G16_UINT:
    case VK_FORMAT_R16G16B16A16_UINT: case VK_FORMAT_R16_SINT: case VK_FORMAT_R16G16_SINT:
    case VK_FORMAT_R16G16B16A16_SINT: case VK_FORMAT_R32_UINT: case VK_FORMAT_R32G32_UINT:
    case VK_FORMAT_R32G32B32A32_UINT: case VK_FORMAT_R32_SINT: case VK_FORMAT_R32G32_SINT:
    case VK_FORMAT_R32G32B32A32_SINT: case VK_FORMAT_A2B10G10R10_UINT_PACK32:
        return 1;
    default: return 0;
    }
}

// Whole levels only (vkCmdClear*Image has no rectangle); partial regions, channel masks and a view that reinterprets
// the format are skipped (MacNativeGames does not replay them either, nvn_mtl.m).
static void clear_tex(VkExec *ex, const p_clear_tex *p) {
    const tex_t *t = p->tex;
    if (!t) return;
    Sub s;
    if (!sub_resolve(t, &p->view, p->has_view, &p->r, 1, &s)) return;
    const VkTexImage *img = s.img;
    int is3d = img->type == VK_IMAGE_TYPE_3D;
    uint32_t lw = max1(img->width >> s.level), lh = max1(img->height >> s.level);
    int reformat = p->has_view && p->view.set_format && p->view.format != t->d.format;
    if (s.x || s.y || s.w != lw || s.h != lh || (p->mask & 0xf) != 0xf || reformat ||
        (is3d && (s.z || s.nz != max1(img->depth >> s.level)))) {
        warn_once(W_CLEAR, "texture clear of region %d,%d %ux%u mask %#x (level %ux%u, view format change %d): skipped",
                  s.x, s.y, s.w, s.h, p->mask, lw, lh, reformat);
        return;
    }
    VkImageSubresourceRange rng = {img->aspect, s.level, 1, is3d ? 0 : s.layer0 + (uint32_t)s.z, is3d ? 1 : s.nz};
    if (img->aspect & VK_IMAGE_ASPECT_COLOR_BIT) {
        rng.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        VkClearColorValue cv;
        if (int_format(img->format) != (p->is_uint != 0)) {
            warn_once(W_CLEAR, "texture clear value kind (uint %d) does not match format %d: skipped", p->is_uint, (int)img->format);
            return;
        }
        memcpy(&cv, &p->c, sizeof cv);
        vk_exec_pass_end(ex);
        vk_exec_barrier(ex);
        vkCmdClearColorImage(ex->cb, img->image, VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &rng);
    } else {
        int both = (img->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) && (img->aspect & VK_IMAGE_ASPECT_STENCIL_BIT);
        VkClearDepthStencilValue dv = {0, 0};
        if (img->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) dv.depth = p->c.f[0];
        if (img->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) dv.stencil = both ? p->c.u[1] : p->c.u[0];
        vk_exec_pass_end(ex);
        vk_exec_barrier(ex);
        vkCmdClearDepthStencilImage(ex->cb, img->image, VK_IMAGE_LAYOUT_GENERAL, &dv, 1, &rng);
    }
    ex->recorded++;
    vk_texture_gpu_written(t);
}

void vk_exec_op_xfer(VkExec *ex, uint32_t op, const void *payload) {
    if (op != OP_RENDER_ENABLE && op != OP_SIGNAL_EVENT) vk_contact_flush(ex);
    switch (op) {
    case OP_COPY_B2B: copy_b2b(ex, payload); break;
    case OP_COPY_B2T: copy_buffer_image(ex, payload, 1); break;
    case OP_COPY_T2B: copy_buffer_image(ex, payload, 0); break;   // p_copy_b2t: src holds the destination address
    case OP_COPY_T2T: copy_t2t(ex, payload); break;
    case OP_CLEAR_TEX: clear_tex(ex, payload); break;
    case OP_SIGNAL_EVENT: signal_event(ex, payload); break;
    case OP_REPORT_COUNTER: report_counter(ex, payload); break;
    case OP_RESET_COUNTER: reset_counter(ex, payload); break;
    case OP_CLEAR_BUF: clear_buf(ex, payload); break;
    case OP_RENDER_ENABLE: ex->render_disabled = !((const p_flag *)payload)->value; break;
    case OP_RENDER_COND:
        ex->render_cond = *(const p_render_cond *)payload;
        ex->has_render_cond = 1;
        ex->render_disabled = !(ex->chunked ? ex->cond[ex->cond_i++] : cond_enabled(payload));
        break;
    default: rt_fatal("vk: op %s is not a transfer", nvn_op_name(op));
    }
}

static int revive_new(const tex_t *t, uint32_t pos) { return t && t->mem && !vk_texture_revive(t, pos); }

int vk_exec_xfer_revive(uint32_t op, const void *payload, uint32_t pos) {
    if (op == OP_COPY_T2T) {
        int n = revive_new(((const p_copy_t2t *)payload)->src, pos);
        return revive_new(((const p_copy_t2t *)payload)->dst, pos) | n;
    }
    if (op == OP_COPY_B2T || op == OP_COPY_T2B) return revive_new(((const p_copy_b2t *)payload)->tex, pos);
    if (op == OP_CLEAR_TEX) return revive_new(((const p_clear_tex *)payload)->tex, pos);
    return 0;
}

uint64_t vk_exec_xfer_written(const VkExec *ex, uint32_t op, const void *payload, uint64_t *addr) {
    VkMemSpan m;
    if (op == OP_COPY_B2B) {
        const p_copy_b2b *p = payload;
        *addr = p->dst;
        return vk_mem_resolve(p->src, 1, &m) && vk_mem_resolve(p->dst, 1, &m) ? p->size : 0;
    }
    if (op == OP_CLEAR_BUF) {
        const p_clear_buf *p = payload;
        *addr = p->addr;
        return (p->addr | p->size) & 3 || !vk_mem_resolve(p->addr, 1, &m) ? 0 : p->size;
    }
    // COPY_T2B: the buffer side of copy_buffer_image from the texture descriptor (sub_resolve, buffer_side)
    const p_copy_b2t *p = payload;
    const tex_t *t = p->tex;
    int bw, bh, bpb = t ? nvn_fmt_bpb(t->d.format, &bw, &bh) : 0;
    *addr = p->src;
    if (!bpb) return 0;
    uint32_t level = p->has_view && p->view.set_levels ? p->view.base_level : 0;
    const NVNcopyRegion *r = &p->r;
    if (level >= 32 || r->xoffset < 0 || r->yoffset < 0) return 0;
    uint32_t lw = max1((uint32_t)t->d.width >> level), lh = max1((uint32_t)t->d.height >> level);
    uint32_t w = r->width > 0 ? (uint32_t)r->width : r->xoffset < (int32_t)lw ? lw - (uint32_t)r->xoffset : 0;
    uint32_t h = r->height > 0 ? (uint32_t)r->height : r->yoffset < (int32_t)lh ? lh - (uint32_t)r->yoffset : 0;
    uint32_t nz = r->depth > 0 ? (uint32_t)r->depth : 1;
    uint32_t wb = (w + (uint32_t)bw - 1) / (uint32_t)bw, hb = (h + (uint32_t)bh - 1) / (uint32_t)bh;
    if (!wb || !hb) return 0;
    uint64_t row = ex->copy_stride > 0 ? (uint64_t)ex->copy_stride : (uint64_t)wb * (uint64_t)bpb;
    return row * hb * (nz - 1) + row * (hb - 1) + (uint64_t)wb * (uint64_t)bpb;
}

int vk_exec_xfer_scan(VkExec *ex, uint32_t op, const void *payload) {
    switch (op) {
    case OP_RENDER_ENABLE: ex->render_disabled = !((const p_flag *)payload)->value; break;
    case OP_RENDER_COND: {
        int on = cond_enabled(payload);
        ex->render_cond = *(const p_render_cond *)payload;
        ex->has_render_cond = 1;
        ex->render_disabled = !on;
        return on;
    }
    case OP_RESET_COUNTER:
        if (((const p_reset_counter *)payload)->type == NVN_COUNTER_TYPE_SAMPLES_PASSED && oq_ready())
            ex->oq_counting = 1, ex->oq_reported = 0;
        break;
    case OP_REPORT_COUNTER: {
        const p_report_counter *p = payload;
        int samples = p->type == NVN_COUNTER_TYPE_SAMPLES_PASSED && oq_ready();
        VkMemSpan m;
        if (!nvn_gpu_only(p->addr) && !vk_mem_resolve(p->addr, sizeof(NVNcounterData), &m)) break;   // the recording stops
        if (samples) oq_report_state(ex);
        if (!nvn_gpu_only(p->addr)) pending_add(p->addr, ex->fence, samples);
        break;
    }
    }
    return 1;
}
