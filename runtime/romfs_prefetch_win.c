// A warp sound followed by area and terrain requests identifies a map region. A shrine's numbered scene
// parameters identify its interior. These files may stay resident after a first visit, so a later launch is
// often the next chance to recognize the same load. A false match only warms the wrong pages.
#include <windows.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "romfs_prefetch.h"

enum { DESTINATIONS = 8, RANGES = 1024, BUDGET = 32 << 20, WINDOW_MS = 2500 };
typedef struct { uint32_t area, terrain; } Destination;   // terrain is zero for a shrine
// The map uses the layer for Y. A shrine uses the player's position at the entrance sound.
typedef struct { float x, y, z; } Position;
typedef struct { Position pos; uint64_t time; int warp; } Cue;
typedef struct { uint32_t id, offset, size; } Range;
typedef struct { Destination key; Position pos; uint32_t count; Range reads[RANGES]; } Plan;
typedef struct {
    char index_hash[64];
    uint32_t version, next;
    Plan plans[DESTINATIONS];
} Cache;

static BOOL (WINAPI *prefetch)(HANDLE, ULONG_PTR, PWIN32_MEMORY_RANGE_ENTRY, ULONG);
static const uint8_t *view;
static uint64_t image_size;
static char cache_path[PLAT_PATH_MAX * 2];
static Cache history;   // owned by the worker after startup
static PlatMutex lock = PLAT_MUTEX_INIT;
static PlatCond ready = PLAT_COND_INIT;
static Plan learning;
static uint64_t started, warp_until;
static uint32_t area, terrain, budget;
static int pending;
static Cue cursor, queued;
static uint64_t last_cue;

void romfs_prefetch_map(float x, float z, uint32_t layer) {
    if (!plat_mutex_trylock(&lock)) return;
    cursor = (Cue){{x, (float)layer, z}, plat_now_ms(), 1};
    plat_mutex_unlock(&lock);
}

static int valid(Position p) {
    return isfinite(p.x) && isfinite(p.y) && isfinite(p.z) && (p.x || p.y || p.z);
}

// Only speculate for a unique nearby match. Wait for the scene files before updating the plan.
static Plan *nearby(Cue cue) {
    Plan *match = NULL;
    if (!valid(cue.pos)) return NULL;
    for (unsigned i = 0; i < DESTINATIONS; i++) {
        Plan *p = &history.plans[i];
        if (!p->count || !!p->key.terrain != cue.warp || !valid(p->pos)) continue;
        float dx = p->pos.x - cue.pos.x, dy = p->pos.y - cue.pos.y, dz = p->pos.z - cue.pos.z;
        if (cue.warp && dy != 0) continue;
        if (dx * dx + dy * dy + dz * dz > 25) continue;
        if (match) return NULL;
        match = p;
    }
    return match;
}

static int starts(const char *name, const char *prefix) { return !strncmp(name, prefix, strlen(prefix)); }

static int by_address(const void *a, const void *b) {
    uintptr_t left = (uintptr_t)((const WIN32_MEMORY_RANGE_ENTRY *)a)->VirtualAddress;
    uintptr_t right = (uintptr_t)((const WIN32_MEMORY_RANGE_ENTRY *)b)->VirtualAddress;
    return (left > right) - (left < right);
}

// Charge every touched 4 KiB page, even when a neighbouring request already included it.
static uint64_t charge(uint64_t offset, uint32_t size) { return ((offset & 4095) + size + 4095) & ~4095ull; }

// Check the cache against this run's immutable index and overlays before forming any addresses for Windows.
static unsigned resolve(const Plan *plan, WIN32_MEMORY_RANGE_ENTRY *ranges) {
    if (!plan->count || plan->count > RANGES) return 0;
    const char *scene = romfs_prefetch_entry(plan->key.area, NULL, NULL);
    if (!scene) return 0;
    if (plan->key.terrain) {
        const char *tile = romfs_prefetch_entry(plan->key.terrain, NULL, NULL);
        if (!tile || !starts(tile, "TerrainArc/MainField/") || !starts(scene, "Banc/MainField/")) return 0;
    } else if (!starts(scene, "Banc/GameBancParam/Dungeon")) return 0;
    uint64_t bytes = 0;
    for (unsigned i = 0; i < plan->count; i++) {
        Range r = plan->reads[i];
        uint64_t base, size;
        if (!romfs_prefetch_entry(r.id, &base, &size) || base > image_size || size > image_size - base ||
            !r.size || r.offset > size || r.size > size - r.offset) return 0;
        bytes += charge(base + r.offset, r.size);
        if (bytes > BUDGET) return 0;
        ranges[i] = (WIN32_MEMORY_RANGE_ENTRY){(void *)(view + base + r.offset), r.size};
    }
    return (unsigned)bytes;
}

// Combine adjacent and overlapping pages without pulling a gap of unused pages into the hint.
static unsigned combine(WIN32_MEMORY_RANGE_ENTRY *ranges, unsigned n) {
    qsort(ranges, n, sizeof(*ranges), by_address);
    unsigned count = 0;
    for (unsigned i = 0; i < n; i++) {
        WIN32_MEMORY_RANGE_ENTRY next = ranges[i];
        if (count) {
            WIN32_MEMORY_RANGE_ENTRY *last = &ranges[count - 1];
            uintptr_t base = (uintptr_t)last->VirtualAddress, start = (uintptr_t)next.VirtualAddress;
            uintptr_t end = base + last->NumberOfBytes;
            if (start / 4096 <= (end + 4095) / 4096) {
                if (start + next.NumberOfBytes > end) last->NumberOfBytes = start + next.NumberOfBytes - base;
                continue;
            }
        }
        ranges[count++] = next;
    }
    return count;
}

static void load_cache(void) {
    PlatFile *f = plat_file_open(cache_path);
    if (!f) return;
    Cache saved;
    PlatFileId id;
    int ok = plat_file_id(f, &id) && id.size == sizeof saved && plat_file_pread(f, &saved, sizeof saved, 0) == sizeof saved;
    plat_file_close(f);
    if (!ok || saved.version != history.version || saved.next >= DESTINATIONS ||
        memcmp(saved.index_hash, history.index_hash, sizeof saved.index_hash)) return;
    history.next = saved.next;
    WIN32_MEMORY_RANGE_ENTRY ranges[RANGES];
    unsigned loaded = 0;
    for (unsigned i = 0; i < DESTINATIONS; i++) {
        if (!resolve(&saved.plans[i], ranges)) continue;
        history.plans[i] = saved.plans[i];
        loaded++;
    }
    rt_log("RomFS prefetch: loaded %u destinations", loaded);
}

static Plan *lookup(Destination key) {
    for (unsigned i = 0; i < DESTINATIONS; i++) {
        Plan *p = &history.plans[i];
        if (p->key.area == key.area && p->key.terrain == key.terrain) return p;
    }
    return NULL;
}

static int request(Destination key, uint64_t when, int early) {
    static unsigned visits, matches;
    WIN32_MEMORY_RANGE_ENTRY ranges[RANGES];
    Plan *p = lookup(key);
    uint64_t begin = plat_now_ns();
    unsigned bytes = p ? resolve(p, ranges) : 0, count = 0;
    int requested = 0;
    const char *result = "learning";
    visits++;
    if (bytes) {
        matches++;
        count = combine(ranges, p->count);
        if (begin / 1000000 - when > 250) result = "stale";
        else {
            requested = prefetch(GetCurrentProcess(), count, ranges, 0);
            result = requested ? "requested" : "failed";
        }
    }
    rt_log("RomFS prefetch: %s %s, %u attempts, %u matches, %u ranges, %u KiB budgeted, %.2f ms, %s",
           key.terrain ? "warp" : "shrine", early ? "animation" : "scene", visits, matches, count,
           bytes >> 10, (plat_now_ns() - begin) / 1e6, result);
    return requested;
}

// The mapped view and index live until exit. Readers only offer samples. The worker owns the cache, snapshots the
// latest visit after its learning window and releases the lock before any OS hint, file access or logging.
static void worker(void *arg) {
    (void)arg;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    load_cache();
    Cue cue = {0};
    Destination predicted = {0};
    for (;;) {
        plat_mutex_lock(&lock);
        while (!queued.time && !pending && !learning.key.area) plat_cond_wait(&ready, &lock);
        if (queued.time) {
            cue = queued;
            queued.time = 0;
            plat_mutex_unlock(&lock);
            if (!cue.warp) {
                float xyz[3];
                if (frame_step_player_pos(xyz)) cue.pos = (Position){xyz[0], xyz[1], xyz[2]};
            }
            Plan *match = nearby(cue);
            predicted = (Destination){0};
            if (match && request(match->key, cue.time, 1)) predicted = match->key;
            continue;
        }
        if (pending) {
            Destination key = learning.key;
            uint64_t when = started;
            int recent = cue.time && when >= cue.time && when - cue.time < 15000 && cue.warp == !!key.terrain;
            if (recent && valid(cue.pos)) learning.pos = cue.pos;
            pending = 0;
            plat_mutex_unlock(&lock);
            // Spend the budget only once, even if the prediction was wrong.
            if (recent && predicted.area)
                rt_log("RomFS prefetch: prediction %s, %llu ms before scene",
                       predicted.area == key.area && predicted.terrain == key.terrain ? "matched" : "missed",
                       (unsigned long long)(when - cue.time));
            else request(key, when, 0);
            cue.time = 0;
            continue;
        }
        uint64_t elapsed = plat_now_ms() - started;
        if (elapsed < WINDOW_MS) {
            plat_cond_wait_ms(&ready, &lock, WINDOW_MS - (uint32_t)elapsed);
            plat_mutex_unlock(&lock);
            continue;
        }
        Plan observed = learning;
        learning.key.area = 0;
        plat_mutex_unlock(&lock);
        if (!observed.count) continue;
        Plan *p = lookup(observed.key);
        if (!p) {
            p = &history.plans[history.next];
            history.next = (history.next + 1) % DESTINATIONS;
        } else if (!valid(observed.pos)) observed.pos = p->pos;
        if (!memcmp(p, &observed, sizeof observed)) continue;
        *p = observed;
        if (!plat_file_write_atomic(cache_path, &history, sizeof history)) rt_log("RomFS prefetch: cache write failed");
    }
}

int romfs_prefetch_init(PlatFile *image, const uint8_t *map, const char *index_hash, uint64_t size) {
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    if (kernel) prefetch = (void *)GetProcAddress(kernel, "PrefetchVirtualMemory");
    int n = snprintf(cache_path, sizeof cache_path, "%s/romfs-prefetch.bin", rt_config()->profile);
    if (!prefetch || n < 0 || (size_t)n >= sizeof cache_path) return 0;
    history.version = 2;
    memcpy(history.index_hash, index_hash, sizeof history.index_hash);
    image_size = size;
    view = map ? map : plat_file_map(image);
    if (!view || !plat_thread_spawn(worker, NULL, "RomFS prefetch", 0)) {
        rt_log("RomFS prefetch: unavailable");
        return 0;
    }
    rt_log("RomFS prefetch: learning repeat visits, %u MiB per transition", BUDGET >> 20);
    return 1;
}

static void visit(uint32_t scene, uint32_t tile, uint64_t now) {
    warp_until = 0;
    started = now;
    budget = BUDGET;
    learning = (Plan){.key = {scene, tile}};
    pending = 1;
    plat_cond_signal(&ready);
}

void romfs_prefetch_read(uint32_t id, uint64_t offset, uint64_t size) {
    // Losing a sample to contention is cheaper than making an asset reader wait for the predictor.
    uint64_t base;
    const char *name = romfs_prefetch_entry(id, &base, NULL);
    if (!name || !plat_mutex_trylock(&lock)) return;
    uint64_t now = plat_now_ms();
    if (!strcmp(name, "Sound/Resource/Stream/Event_Demo_MapWarpIn.bwav")) {
        if (!last_cue || now - last_cue > 1000) {
            last_cue = now;
            warp_until = now + 15000;
            area = terrain = 0;
            if (cursor.time && now - cursor.time < 5000) {
                queued = cursor;
                queued.time = now;
                plat_cond_signal(&ready);
            }
        }
    } else if (!strcmp(name, "Sound/Resource/Stream/DgnObj_ZonauShrineEntranceGate_MarkVanish.bwav")) {
        if (!last_cue || now - last_cue > 1000) {
            last_cue = now;
            queued = (Cue){.time = now};
            plat_cond_signal(&ready);
        }
    } else if (starts(name, "Banc/GameBancParam/Dungeon")) {
        if (learning.key.area != id) visit(id, 0, now);
    } else if (now < warp_until) {
        if (!area && starts(name, "Banc/MainField/")) area = id;
        if (!terrain && starts(name, "TerrainArc/MainField/")) terrain = id;
        if (area && terrain) visit(area, terrain, now);
    } else if (learning.key.area && now - started >= 50 && now - started <= WINDOW_MS && learning.count < RANGES &&
               offset <= UINT32_MAX && size <= budget && !starts(name, "Sound/") && !starts(name, "Cave/")) {
        // Skip the first burst the worker cannot catch, plus audio and cave streams that vary between visits.
        uint64_t bytes = charge(base + offset, (uint32_t)size);
        if (bytes <= budget) {
            learning.reads[learning.count++] = (Range){id, (uint32_t)offset, (uint32_t)size};
            budget -= (uint32_t)bytes;
        }
    }
    plat_mutex_unlock(&lock);
}
