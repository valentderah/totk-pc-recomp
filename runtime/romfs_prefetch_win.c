// Repeat visits only. A map warp starts with a generic sound, then area and terrain requests identify the region.
// A shrine's numbered scene parameters identify its interior. Remember a bounded prefix of the reads that followed
// each such transition in this run. A false match only warms the wrong pages: romfs.c still performs every read.
#include <windows.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "romfs_prefetch.h"

enum { DESTINATIONS = 8, RANGES = 1024, BUDGET = 32 << 20 };
typedef struct {
    const char *area, *terrain;   // immutable index pointers; terrain is NULL for a shrine
    unsigned count, bytes;
    WIN32_MEMORY_RANGE_ENTRY ranges[RANGES];
} Plan;

static PlatMutex lock = PLAT_MUTEX_INIT;
static PlatCond ready = PLAT_COND_INIT;
static BOOL (WINAPI *prefetch)(HANDLE, ULONG_PTR, PWIN32_MEMORY_RANGE_ENTRY, ULONG);
static const uint8_t *view;
static Plan history[DESTINATIONS], *recording, pending;
static unsigned replace, visits, matches, skipped;
static uint64_t started, warp_until, queued;
static const char *area, *terrain;
static int busy;

static int by_address(const void *a, const void *b) {
    uintptr_t left = (uintptr_t)((const WIN32_MEMORY_RANGE_ENTRY *)a)->VirtualAddress;
    uintptr_t right = (uintptr_t)((const WIN32_MEMORY_RANGE_ENTRY *)b)->VirtualAddress;
    return (left > right) - (left < right);
}

// Combine adjacent and overlapping pages on the worker, without pulling a gap of unused pages into the hint.
static unsigned combine(Plan *plan) {
    qsort(plan->ranges, plan->count, sizeof(plan->ranges[0]), by_address);
    unsigned count = 0;
    for (unsigned i = 0; i < plan->count; i++) {
        WIN32_MEMORY_RANGE_ENTRY next = plan->ranges[i];
        if (count) {
            WIN32_MEMORY_RANGE_ENTRY *last = &plan->ranges[count - 1];
            uintptr_t base = (uintptr_t)last->VirtualAddress, start = (uintptr_t)next.VirtualAddress;
            uintptr_t end = base + last->NumberOfBytes;
            if (start / 4096 <= (end + 4095) / 4096) {
                if (start + next.NumberOfBytes > end) last->NumberOfBytes = start + next.NumberOfBytes - base;
                continue;
            }
        }
        plan->ranges[count++] = next;
    }
    return count;
}

// The mapped view and index live until process exit. The worker owns pending while busy and never holds the
// predictor lock across an OS hint, sorting or logging. There is no queue of obsolete destinations to drain.
static void worker(void *arg) {
    (void)arg;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    plat_mutex_lock(&lock);
    for (;;) {
        while (!busy) plat_cond_wait(&ready, &lock);
        unsigned seen = visits, hits = matches, dropped = skipped;
        plat_mutex_unlock(&lock);
        uint64_t begin = plat_now_ns();
        const char *result = "learning";
        unsigned ranges = combine(&pending);
        if (ranges) {
            if (begin / 1000000 - queued > 250) result = "stale";
            else result = prefetch(GetCurrentProcess(), ranges, pending.ranges, 0) ? "requested" : "failed";
        }
        rt_log("RomFS prefetch: %s, %u visits, %u matches, %u busy, %u ranges, %u KiB budgeted, %.2f ms, %s",
               pending.terrain ? "warp" : "shrine", seen, hits, dropped, ranges, pending.bytes >> 10,
               (plat_now_ns() - begin) / 1e6, result);
        plat_mutex_lock(&lock);
        busy = 0;
    }
}

int romfs_prefetch_init(PlatFile *image, const uint8_t *map) {
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    if (kernel) prefetch = (void *)GetProcAddress(kernel, "PrefetchVirtualMemory");
    if (!prefetch) {
        rt_log("RomFS prefetch: Windows memory hints unavailable");
        return 0;
    }
    view = map ? map : plat_file_map(image);
    if (!view || !plat_thread_spawn(worker, NULL, "RomFS prefetch", 0)) {
        rt_log("RomFS prefetch: unavailable");
        return 0;
    }
    rt_log("RomFS prefetch: learning repeat visits, %u MiB per transition", BUDGET >> 20);
    return 1;
}

static void visit(const char *scene, const char *tile, uint64_t now) {
    warp_until = 0;
    Plan *plan = NULL;
    for (unsigned i = 0; i < DESTINATIONS; i++) {
        if (history[i].area == scene && history[i].terrain == tile) {
            plan = &history[i];
            break;
        }
    }
    if (!plan) {
        plan = &history[replace++ % DESTINATIONS];
        plan->area = scene;
        plan->terrain = tile;
        plan->count = 0;
        plan->bytes = 0;
    }
    visits++;
    if (plan->count) matches++;
    if (busy) skipped++;
    else {
        memcpy(&pending, plan, offsetof(Plan, ranges) + plan->count * sizeof(plan->ranges[0]));
        queued = now;
        busy = 1;
        plat_cond_signal(&ready);
    }
    recording = plan;
    recording->count = recording->bytes = 0;
    started = now;
}

static int starts(const char *name, const char *prefix) { return !strncmp(name, prefix, strlen(prefix)); }

void romfs_prefetch_read(const char *name, uint64_t offset, uint64_t size) {
    // Losing a sample to contention is cheaper than making an asset reader wait for the predictor.
    if (!plat_mutex_trylock(&lock)) return;
    uint64_t now = plat_now_ms();
    if (!strcmp(name, "Sound/Resource/Stream/Event_Demo_MapWarpIn.bwav")) {
        warp_until = now + 15000;
        area = terrain = NULL;
        recording = NULL;
    } else if (starts(name, "Banc/GameBancParam/Dungeon")) {
        if (!recording || recording->area != name || now - started > 2500) visit(name, NULL, now);
    } else if (now < warp_until) {
        if (!area && starts(name, "Banc/MainField/")) area = name;
        if (!terrain && starts(name, "TerrainArc/MainField/")) terrain = name;
        if (area && terrain) visit(area, terrain, now);
    } else if (recording && now - started >= 50 && now - started <= 2500 && recording->count < RANGES &&
               !starts(name, "Sound/") && !starts(name, "Cave/")) {
        // Skip the first burst the worker cannot catch, plus audio and cave streams that vary between visits.
        // Charge every touched 4 KiB page, even when a neighbouring request already included it.
        uint64_t bytes = ((offset & 4095) + size + 4095) & ~4095ull;
        if (bytes <= BUDGET - recording->bytes) {
            recording->ranges[recording->count++] = (WIN32_MEMORY_RANGE_ENTRY){(void *)(view + offset), size};
            recording->bytes += (unsigned)bytes;
        }
    }
    plat_mutex_unlock(&lock);
}
