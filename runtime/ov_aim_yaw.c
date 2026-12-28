// Preserve unrounded camera look vectors across the float32 at = pos + dir round-trip (patch set "aim_yaw",
// recomp/patches-v143.txt, game 1.4.3 only).
//
// All 22 player camera modes write the camera target through main+0x23c20b0 (at = pos + dir in float32). Every frame
// main+0x2e228c then recovers (distance, pitch, yaw) from d = at - pos (main+0x2e22e4..0x2e2310) and writes it to
// ctx+0x40c..0x414. Aiming (bow/throw), AimingTelescope (Purah Pad Scope) and SpecialPower keep pitch in their own
// float32 fields, but reload yaw from ctx+0x414 each update. Far from the world origin (e.g. Hebra Mountains,
// (-3506, 387, 3570) where float32 ULP is 2^-12 m), adding a short dir vector to pos discards the low bits of dir;
// small horizontal inputs round straight back to the previous at and are permanently lost (#2099, #2026).
//
// Two sites keep the exact dir vector without altering the guest's at/pos values:
//   - main+0x23c20b0 (b page+0xf30): performs the original at = pos + dir leaf update and caches {ctx, pos, at, dir}
//     when dir is finite.
//   - main+0x2e230c (bl page+0xf20): replaces `stur s0, [x29, #-4]` right before `bl 0x2e2468`. If ctx, pos and at
//     still match the cached entry bit-for-bit, it writes the unrounded dir to [x29, #-0xc..#-4]; otherwise it stores
//     s0 to [x29, #-4] exactly as shipped. Any external camera change (Orbit, collision, blend, teleport) misses the
//     cache immediately.
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#define HOST_AIM_DIR_SPHERICAL (RT_PATCH_PAGE + 0xf20)
#define HOST_AIM_SET_AT (RT_PATCH_PAGE + 0xf30)
#define AIM_DIR_SLOTS 4

typedef struct {
    uint64_t ctx, stamp;
    uint32_t pos[3], at[3], dir[3];
} AimDirSlot;

static PlatMutex aim_lock = PLAT_MUTEX_INIT;
static AimDirSlot aim_slots[AIM_DIR_SLOTS];
static uint64_t aim_stamp;

static void aim_set_at_from_dir(Cpu *c) {
    uint64_t ctx;
    memcpy(&ctx, (const void *)(uintptr_t)(c->x[0] + 0x20), sizeof ctx);
    float dir[3], pos[3], at[3];
    memcpy(dir, (const void *)(uintptr_t)c->x[1], sizeof dir);
    memcpy(pos, (const void *)(uintptr_t)(ctx + 0x344), sizeof pos);
    at[0] = pos[0] + dir[0];
    at[1] = pos[1] + dir[1];
    at[2] = pos[2] + dir[2];
    memcpy((void *)(uintptr_t)(ctx + 0x338), at, sizeof at);

    // Match the original leaf function's caller-saved outputs verbatim.
    uint32_t bits;
    c->x[8] = ctx;
    memcpy(&bits, &at[2], sizeof bits), c->v[0] = bits;
    memcpy(&bits, &at[1], sizeof bits), c->v[1] = bits;
    memcpy(&bits, &dir[2], sizeof bits), c->v[2] = bits;
    memcpy(&bits, &pos[0], sizeof bits), c->v[3] = bits;
    memcpy(&bits, &pos[1], sizeof bits), c->v[4] = bits;
    memcpy(&bits, &pos[2], sizeof bits), c->v[5] = bits;

    int valid = isfinite(dir[0]) && isfinite(dir[1]) && isfinite(dir[2]);
    plat_mutex_lock(&aim_lock);
    int pick = 0;
    for (int i = 0; i < AIM_DIR_SLOTS; i++) {
        if (aim_slots[i].ctx == ctx) { pick = i; break; }
        if (aim_slots[i].stamp < aim_slots[pick].stamp) pick = i;
    }
    if (!valid) {
        if (aim_slots[pick].ctx == ctx) aim_slots[pick] = (AimDirSlot){0};
        plat_mutex_unlock(&aim_lock);
        return;
    }
    aim_slots[pick].ctx = ctx;
    aim_slots[pick].stamp = ++aim_stamp;
    memcpy(aim_slots[pick].pos, pos, sizeof pos);
    memcpy(aim_slots[pick].at, at, sizeof at);
    memcpy(aim_slots[pick].dir, dir, sizeof dir);
    plat_mutex_unlock(&aim_lock);
}

static void aim_dir_spherical_arg(Cpu *c) {
    uint64_t ctx = c->x[22];
    uint64_t arg = c->x[29] - 0xc;
    uint32_t pos_bits[3], at_bits[3], saved_dir[3];
    memcpy(at_bits, (const void *)(uintptr_t)(ctx + 0x338), sizeof at_bits);
    memcpy(pos_bits, (const void *)(uintptr_t)(ctx + 0x344), sizeof pos_bits);

    int hit = 0;
    plat_mutex_lock(&aim_lock);
    for (int i = 0; i < AIM_DIR_SLOTS; i++) {
        if (aim_slots[i].ctx != ctx) continue;
        if (!memcmp(aim_slots[i].at, at_bits, sizeof at_bits) &&
            !memcmp(aim_slots[i].pos, pos_bits, sizeof pos_bits)) {
            memcpy(saved_dir, aim_slots[i].dir, sizeof saved_dir);
            hit = 1;
        } else {
            // A later return to the same rounded coordinates cannot restore the old direction.
            aim_slots[i] = (AimDirSlot){0};
        }
        break;
    }
    plat_mutex_unlock(&aim_lock);

    if (hit) {
        static int logged;
        if (!__atomic_load_n(&logged, __ATOMIC_RELAXED)) {
            float pos[3], dir[3], dx, dz;
            memcpy(pos, pos_bits, sizeof pos);
            memcpy(dir, saved_dir, sizeof dir);
            memcpy(&dx, (const void *)(uintptr_t)arg, sizeof dx);
            uint32_t dz_bits = (uint32_t)c->v[0];
            memcpy(&dz, &dz_bits, sizeof dz);
            float yaw_exact = atan2f(dir[0], dir[2]) * 57.295776f;
            float yaw_round = atan2f(dx, dz) * 57.295776f;
            float diff = fabsf(remainderf(yaw_exact - yaw_round, 360.0f));
            if (diff > 1e-4f && !__atomic_exchange_n(&logged, 1, __ATOMIC_RELAXED)) {
                rt_log("aim_yaw: preserved unrounded look vector at pos (%.1f, %.1f, %.1f), r=%.3f m, yaw loss %.4f deg",
                       pos[0], pos[1], pos[2], sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]), diff);
            }
        }
        memcpy((void *)(uintptr_t)arg, saved_dir, sizeof saved_dir);
        return;
    }

    uint32_t z_bits = (uint32_t)c->v[0];
    memcpy((void *)(uintptr_t)(c->x[29] - 4), &z_bits, sizeof z_bits);
}

__attribute__((constructor)) static void aim_yaw_register(void) {
    if (rt_game_version == 143) {
        rt_register_host(HOST_AIM_SET_AT, aim_set_at_from_dir);
        rt_register_host(HOST_AIM_DIR_SPHERICAL, aim_dir_spherical_arg);
    }
}

#endif
