// Warm the mapped RomFS pages while the game plays its own travel events. The game's
// asset reads, decompression and scene readiness checks still run on their normal paths.
#ifdef _WIN32
#include <windows.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "fs.h"
#include "host.h"
#include "platform/platform.h"
#include "travel_anchors.h"
#include "travel_prefetch.h"

enum { BUDGET = 96 << 20, MAX_RANGES = 128, MAP_SETTLE_MS = 250, REQUEST_CAP = 8 };
typedef struct { int x, z, valid; } Cell;
typedef enum { NONE, WARP, WARP_PREVIEW, ENTER, EXIT, ANCHORS, DUNGEON } Task;
typedef struct { Task task; Cell cell; unsigned dungeon; uint64_t index, generation; unsigned priority; } Request;
typedef struct { WIN32_MEMORY_RANGE_ENTRY ranges[MAX_RANGES]; unsigned count, bytes; } Batch;

static BOOL (WINAPI *prefetch)(HANDLE, ULONG_PTR, PWIN32_MEMORY_RANGE_ENTRY, ULONG);
static const uint8_t *view;
static uint64_t warp_sound, gate_sound, enter_event, return_event, goal_event, outside_event;
static uint64_t dungeon_begin, dungeon_end, tile_begin, tile_end;
static _Atomic uint64_t active_until;
static _Atomic int enabled;

// Only short copies and scalar updates under this lock. All file work runs on the worker.
static PlatMutex lock = PLAT_MUTEX_INIT;
static PlatCond ready = PLAT_COND_INIT;
static Request requests[REQUEST_CAP];
static unsigned request_count;
static Cell cursor, player, outside;
static uint64_t cursor_time, last_warp, last_entry, last_exit, tile_until, map_generation;
static int dungeon_id = -1, have_anchors, near_exit;
static float anchors[2][3];
static float previous_distance;
static Cell map_candidate, map_preview, map_warm;
static uint64_t map_candidate_at;

static Cell surface(float x, float z) {
    if (!(x >= -5000 && x < 5000 && z >= -4000 && z < 4000)) return (Cell){0};
    return (Cell){(int)((x + 5000) / 125), (int)((z + 4000) / 125), 1};
}

static void add_files(Batch *batch, const char *prefix) {
    size_t len = strlen(prefix);
    for (uint64_t i = romfs_travel_lower(prefix); batch->count < MAX_RANGES; i++) {
        const char *name = romfs_entry(i, NULL, NULL);
        if (!name || strncmp(name, prefix, len)) break;
        uint64_t offset, size;
        if (!romfs_travel_range(i, &offset, &size) || !size) continue;
        uint64_t bytes = ((offset & 4095) + size + 4095) & ~4095ull;
        if (bytes > BUDGET - batch->bytes) continue;
        batch->bytes += (unsigned)bytes;
        batch->ranges[batch->count++] = (WIN32_MEMORY_RANGE_ENTRY){(void *)(view + offset), (SIZE_T)size};
    }
}

static void add_range(Batch *batch, uint64_t index) {
    if (batch->count >= MAX_RANGES || index == UINT64_MAX) return;
    uint64_t offset, size;
    if (!romfs_travel_range(index, &offset, &size) || !size) return;
    uint64_t bytes = ((offset & 4095) + size + 4095) & ~4095ull;
    if (bytes > BUDGET - batch->bytes) return;
    batch->bytes += (unsigned)bytes;
    batch->ranges[batch->count++] = (WIN32_MEMORY_RANGE_ENTRY){(void *)(view + offset), (SIZE_T)size};
}

static void add_dungeon_banc(Batch *batch, unsigned dungeon) {
    char path[96];
    snprintf(path, sizeof path, "Banc/SmallDungeon/Dungeon%03u_Static.bcett.byml.zs", dungeon);
    add_files(batch, path);
    add_files(batch, "Banc/MainField/StartPos/MainField.startpos.byml.zs");
}

static unsigned touch_ranges(const Batch *batch) {
    unsigned checksum = 0;
    for (unsigned i = 0; i < batch->count; i++) {
        const volatile uint8_t *p = (const volatile uint8_t *)batch->ranges[i].VirtualAddress;
        size_t size = batch->ranges[i].NumberOfBytes;
        for (size_t at = 0; at < size; at += 4096) checksum += p[at];
        if (size) checksum += p[size - 1];
    }
    return checksum;
}

static void warm(Request req) {
    Batch batch = {0};
    if (req.task == ENTER) {
        add_files(&batch, "TexToGo/DgnObj_Small_BoxPartsFloor");
        add_files(&batch, "TexToGo/DgnObj_Small_Goal");
        add_files(&batch, "TexToGo/DgnObj_Small_ZenGarden");
        add_range(&batch, enter_event);
        add_range(&batch, gate_sound);
    } else if (req.task == DUNGEON) {
        // The first DungeonNNN bundle read identifies the destination. Warm that exact
        // bundle while the native entrance animation is still running.
        add_range(&batch, req.index);
        add_dungeon_banc(&batch, req.dungeon);
        add_files(&batch, "Scene/Component/SmallDungeonParam/");
        add_files(&batch, "WorldMgr/ResSmallDungeon/");
        add_files(&batch, "Sound/Resource/BGM_SmallDungeon");
        add_files(&batch, "Event/EventFlow/DmF_SY_SmallDungeon3Arrive");
    } else {
        // Baked lighting tiles span 125 m, volume cells 500 m. Visit the center first.
        static const int delta[] = {0, -1, 1};
        int x = req.cell.x, z = req.cell.z;
        // Cursor motion warms only the selected tile. A settled cursor is promoted to
        // the surrounding 3x3 scene set by the normal WARP request.
        int radius = req.task == WARP_PREVIEW ? 0 : 1;
        for (int i = 0; i < (radius ? 3 : 1); i++) {
            for (int j = 0; j < (radius ? 3 : 1); j++) {
                int di = radius ? delta[i] : 0;
                int dj = radius ? delta[j] : 0;
                char path[96];
                snprintf(path, sizeof path, "TexToGo/RBake_Scene_MainField_G_%d_%d_d0_t0.txtg", x + di, z + dj);
                add_files(&batch, path);
                snprintf(path, sizeof path, "VolumeStats/MainField/X%d_Z%d.vsts.zs", (x + di) / 4, (z + dj) / 4);
                add_files(&batch, path);
                if (req.task == WARP) {
                    snprintf(path, sizeof path, "Bake/Scene/MainField_G_%d_%d", x + di, z + dj);
                    add_files(&batch, path);
                    snprintf(path, sizeof path, "Bake/Scene/MainField_U_%d_%d", x + di, z + dj);
                    add_files(&batch, path);
                    snprintf(path, sizeof path, "Phive/StitchedNavMesh/MainField/X%d_Z%d.Nin_NX_NVN.bphnm.zs",
                             x / 2 + di, z / 2 + dj);
                    add_files(&batch, path);
                }
            }
        }
        if (req.task == WARP) add_range(&batch, warp_sound);
        if (req.task == EXIT) {
            add_range(&batch, return_event);
            add_range(&batch, outside_event);
            add_range(&batch, goal_event);
            add_files(&batch, "Model/DmF_SY_SmallDungeonGoal");
            add_files(&batch, "Effect/DmF_SY_SmallDungeonGoal");
            add_files(&batch, "Model/DgnObj_Small_Warpin_B");
            add_files(&batch, "TexToGo/DungeonEntrance_Square_");
            if (req.dungeon) {
                add_dungeon_banc(&batch, req.dungeon);
                char volume[64];
                snprintf(volume, sizeof volume, "VolumeStats/Dungeon%03u/", req.dungeon);
                add_files(&batch, volume);
            }
        }
    }
    if (!batch.count) return;
    uint64_t start = plat_now_ms();
    BOOL ok = prefetch(GetCurrentProcess(), batch.count, batch.ranges, 0);
    unsigned checksum = touch_ranges(&batch);
    const char *kind = req.task == ENTER ? "shrine" :
                       (req.task == WARP || req.task == WARP_PREVIEW) ? "warp" :
                       req.task == DUNGEON ? "dungeon" : "exit";
    rt_log("Travel prefetch: %s %u ranges, %u KiB, %llu ms, pages %08x%s", kind, batch.count, batch.bytes >> 10,
           (unsigned long long)(plat_now_ms() - start), checksum, ok ? "" : " (request failed)");
}

static void worker(void *arg) {
    (void)arg;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    for (;;) {
        plat_mutex_lock(&lock);
        while (!request_count) plat_cond_wait(&ready, &lock);
        unsigned best = 0;
        for (unsigned i = 1; i < request_count; i++)
            if (requests[i].priority > requests[best].priority) best = i;
        Request req = requests[best];
        requests[best] = requests[--request_count];
        int stale = (req.task == WARP || req.task == WARP_PREVIEW) && req.generation != map_generation;
        plat_mutex_unlock(&lock);
        if (stale) continue;
        plat_thread_priority(req.task == WARP || req.task == ENTER || req.task == EXIT || req.task == DUNGEON ?
                             PLAT_PRIO_NORMAL : PLAT_PRIO_BELOW_NORMAL);
        if (req.task != ANCHORS && req.task != DUNGEON) {
            warm(req);
            continue;
        }
        if (req.task == DUNGEON) warm(req);
        float points[2][3], target[3];
        if (!travel_anchors(req.dungeon, points, target)) continue;
        plat_mutex_lock(&lock);
        if (dungeon_id == (int)req.dungeon) {
            memcpy(anchors, points, sizeof anchors);
            have_anchors = 1;
            previous_distance = INFINITY;
            Cell gate = surface(target[0], target[2]);
            if (gate.valid) outside = gate;
        }
        plat_mutex_unlock(&lock);
    }
}

static unsigned request_priority(Task task) {
    return task == WARP_PREVIEW ? 0 : task == WARP ? 3 : 4;
}

// Called with lock held. New map generations replace only equivalent requests.
static void queue_locked(Request req) {
    req.priority = request_priority(req.task);
    for (unsigned i = 0; i < request_count; i++) {
        Request *old = &requests[i];
        if (old->task == req.task && old->cell.valid == req.cell.valid &&
            (!req.cell.valid || (old->cell.x == req.cell.x && old->cell.z == req.cell.z)) &&
            old->dungeon == req.dungeon) {
            *old = req;
            plat_cond_signal(&ready);
            return;
        }
        if (req.task == WARP_PREVIEW && old->task == WARP_PREVIEW) {
            *old = req;
            plat_cond_signal(&ready);
            return;
        }
    }
    if (request_count == REQUEST_CAP) {
        unsigned worst = 0;
        for (unsigned i = 1; i < request_count; i++)
            if (requests[i].priority < requests[worst].priority) worst = i;
        if (requests[worst].priority > req.priority) return;
        requests[worst] = req;
    } else {
        requests[request_count++] = req;
    }
    plat_cond_signal(&ready);
}

static void queue_map_preview(Cell cell) {
    // Map motion is speculative. Replace only another map request so a preview cannot
    // displace an entrance, dungeon or exit warm-up already accepted by the worker.
    queue_locked((Request){.task = WARP_PREVIEW, .cell = cell, .generation = map_generation});
}

static void map_commit_locked(Cell cell, uint64_t now, int force) {
    if (!cell.valid) return;
    if (map_warm.valid && map_warm.x == cell.x && map_warm.z == cell.z) return;
    if (!force) {
        for (unsigned i = 0; i < request_count; i++)
            if (requests[i].task == ENTER || requests[i].task == EXIT || requests[i].task == DUNGEON) return;
    }
    map_warm = cell;
    atomic_store(&active_until, now + 10000);
    queue_locked((Request){.task = WARP, .cell = cell, .generation = map_generation});
}

static void warm_exit(uint64_t now) {
    if (!outside.valid || (last_exit && now - last_exit < 10000)) return;
    last_exit = now;
    queue_locked((Request){.task = EXIT, .cell = outside, .dungeon = dungeon_id > 0 ? (unsigned)dungeon_id : 0});
}

void travel_prefetch_player(float x, float y, float z) {
    if (!atomic_load(&enabled) || !isfinite(x) || !isfinite(y) || !isfinite(z) || !plat_mutex_trylock(&lock)) return;
    player = surface(x, z);
    if (have_anchors) {
        float nearest = INFINITY;
        for (int i = 0; i < 2; i++) {
            float dx = x - anchors[i][0], dy = y - anchors[i][1], dz = z - anchors[i][2];
            nearest = fminf(nearest, dx * dx + dy * dy + dz * dz);
        }
        // The arrival event places the player inside the return radius, then walks away.
        // Count an approach over consecutive samples, ignoring the initial placement jump.
        float distance = sqrtf(nearest);
        float approach = previous_distance - distance;
        previous_distance = distance;
        if (distance > 12) near_exit = 0;
        if (distance <= 8 && approach > 0.01f && approach < 3 && !near_exit) {
            near_exit = 1;
            warm_exit(plat_now_ms());
        }
        // A player can pause at the gate before confirming departure.
        if (near_exit && distance <= 8) atomic_store(&active_until, plat_now_ms() + 10000);
    }
    plat_mutex_unlock(&lock);
}

void travel_prefetch_map(float x, float z, uint32_t layer) {
    if (!atomic_load(&enabled) || !plat_mutex_trylock(&lock)) return;
    Cell next = layer == 1 ? surface(x, z) : (Cell){0};
    if (next.valid != cursor.valid || (next.valid && (next.x != cursor.x || next.z != cursor.z))) {
        map_generation++;
        map_candidate = map_preview = map_warm = (Cell){0};
    }
    cursor = next;
    cursor_time = plat_now_ms();
    if (cursor.valid) {
        // Keep speculative motion cheap and replaceable. The full request waits until
        // this cell has remained selected for a quarter second.
        if (!map_candidate.valid || cursor.x != map_candidate.x || cursor.z != map_candidate.z) {
            map_candidate = cursor;
            map_candidate_at = cursor_time;
            if (!map_preview.valid || cursor.x != map_preview.x || cursor.z != map_preview.z) {
                map_preview = cursor;
                queue_map_preview(cursor);
            }
        }
        if (cursor_time - map_candidate_at >= MAP_SETTLE_MS)
            map_commit_locked(map_candidate, cursor_time, 0);
    }
    plat_mutex_unlock(&lock);
}

void travel_prefetch_confirm(void) {
    if (!atomic_load(&enabled) || !plat_mutex_trylock(&lock)) return;
    uint64_t now = plat_now_ms();
    // A map A press is the last reliable point before the game's warp sound. Promote the
    // latest selected cell immediately, even when the cursor moved less than 250 ms ago.
    if (cursor.valid) {
        map_candidate = cursor;
        map_candidate_at = now;
        map_commit_locked(cursor, now, 1);
        rt_log("Travel prefetch: map confirmed cell %d,%d at %llu ms", cursor.x, cursor.z,
               (unsigned long long)now);
    }
    plat_mutex_unlock(&lock);
}

int travel_prefetch_active(void) {
    uint64_t end = atomic_load_explicit(&active_until, memory_order_relaxed);
    return end && plat_now_ms() < end;
}

int travel_prefetch_available(void) {
    return atomic_load(&enabled) != 0;
}

void travel_prefetch_read(uint64_t index) {
    int tile = index >= tile_begin && index < tile_end;
    int dungeon = index >= dungeon_begin && index < dungeon_end;
    if (!tile && !dungeon && index != warp_sound && index != gate_sound && index != enter_event &&
        index != return_event && index != goal_event && index != outside_event) return;

    plat_mutex_lock(&lock);
    uint64_t now = plat_now_ms();
    if (tile) {
        // A missing cursor sample still leaves time to warm the volume data after the first lighting read.
        if (now < tile_until) {
            int x, z;
            const char *name = romfs_entry(index, NULL, NULL);
            if (sscanf(name, "TexToGo/RBake_Scene_MainField_G_%d_%d", &x, &z) == 2) {
                map_commit_locked((Cell){x, z, 1}, now, 1);
                tile_until = 0;
            }
        }
    } else if (dungeon) {
        if (frame_step_world_us() < 0) {
            plat_mutex_unlock(&lock);
            return;
        }
        int id;
        if (sscanf(romfs_entry(index, NULL, NULL), "Bake/Scene/Dungeon%3d", &id) == 1 && id != dungeon_id) {
            dungeon_id = id;
            have_anchors = near_exit = 0;
            last_exit = 0;
            queue_locked((Request){.task = DUNGEON, .dungeon = (unsigned)id, .index = index});
        }
    } else if (index == outside_event) {
        dungeon_id = -1;
        have_anchors = 0;
    } else if (index == warp_sound) {
        if (!last_warp || now - last_warp > 1000) {
            last_warp = now;
            atomic_store(&active_until, now + 10000);
            dungeon_id = -1;
            have_anchors = 0;
            tile_until = now + 10000;
            if (cursor.valid && now - cursor_time < 5000) {
                map_commit_locked(cursor, now, 1);
                tile_until = 0;
            }
        }
    } else if (index == enter_event || index == gate_sound) {
        atomic_store(&active_until, now + 10000);
        if (!last_entry || now - last_entry > 3000) {
            last_entry = now;
            tile_until = last_exit = 0;
            outside = player;
            dungeon_id = -1;
            have_anchors = 0;
            queue_locked((Request){.task = ENTER});
        }
    } else {
        atomic_store(&active_until, now + 10000);
        // The goal event is often loaded with the interior, before the player has even arrived.
        if (index == return_event || (last_entry && now - last_entry > 10000)) warm_exit(now);
    }
    plat_mutex_unlock(&lock);
}

static uint64_t cue(const char *path) {
    uint64_t i = romfs_travel_lower(path);
    const char *name = romfs_entry(i, NULL, NULL);
    return name && !strcmp(name, path) ? i : UINT64_MAX;
}

int travel_prefetch_init(PlatFile *image, const uint8_t *map) {
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    if (kernel) prefetch = (void *)GetProcAddress(kernel, "PrefetchVirtualMemory");
    if (!prefetch) return 0;
    view = map ? map : plat_file_map(image);
    if (!view || !plat_thread_spawn(worker, NULL, "Travel prefetch", 0)) return 0;
    warp_sound = cue("Sound/Resource/Stream/Event_Demo_MapWarpIn.bwav");
    gate_sound = cue("Sound/Resource/Stream/DgnObj_ZonauShrineEntranceGate_MarkVanish.bwav");
    enter_event = cue("Event/EventFlow/DmF_SY_SmallDungeon2Go.bfevfl.zs");
    return_event = cue("Event/EventFlow/DmF_SY_SmallDungeon4Return.bfevfl.zs");
    goal_event = cue("Event/EventFlow/DmF_SY_SmallDungeonGoal.101.bfevfl.zs");
    outside_event = cue("Event/EventFlow/DmF_SY_SmallDungeon5Out.110.bfevfl.zs");
    dungeon_begin = romfs_travel_lower("Bake/Scene/Dungeon0");
    dungeon_end = romfs_travel_lower("Bake/Scene/Dungeon:");
    tile_begin = romfs_travel_lower("TexToGo/RBake_Scene_MainField_G_0");
    tile_end = romfs_travel_lower("TexToGo/RBake_Scene_MainField_G_:");
    atomic_store(&enabled, 1);
    return 1;
}
#endif
