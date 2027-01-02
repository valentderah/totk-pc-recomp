"""Check runtime/ov_aim_yaw.c against float32 at = pos + dir cancellation without game data.

Usage: python tests/ov_aim_yaw_check.py --cc <clang.exe>
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ov_aim_yaw.c"

const int rt_game_version = TEST_GAME_VERSION;
static GuestFn set_at_hook, arg_hook;
static int logged_count;
static char last_log[256];

void rt_register_host(uint64_t addr, GuestFn fn) {
    if (addr == HOST_AIM_SET_AT) set_at_hook = fn;
    else if (addr == HOST_AIM_DIR_SPHERICAL) arg_hook = fn;
    else abort();
}
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
void rt_log(const char *fmt, ...) {
    logged_count++;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, ap);
    va_end(ap);
}

static uint32_t fbits(float f) __attribute__((unused));
static float bfloat(uint32_t b) __attribute__((unused));
static uint32_t fbits(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }
static float bfloat(uint32_t b) { float f; memcpy(&f, &b, 4); return f; }

#if TEST_GAME_VERSION == 143 || TEST_GAME_VERSION == 121
static void run_set_at(unsigned char *cam, const float dir[3]) {
    Cpu c;
    memset(&c, 0, sizeof c);
    c.x[0] = (uintptr_t)cam;
    c.x[1] = (uintptr_t)dir;
    set_at_hook(&c);
    // Original leaf function writes ctx to x8 and leaves at[2], at[1], dir[2], pos[0..2] in s0..s5.
    uint64_t ctx;
    memcpy(&ctx, cam + 0x20, 8);
    assert(c.x[8] == ctx);
    float at[3], pos[3];
    memcpy(at, (void *)(uintptr_t)(ctx + 0x338), 12);
    memcpy(pos, (void *)(uintptr_t)(ctx + 0x344), 12);
    assert(fbits(bfloat((uint32_t)c.v[0])) == fbits(at[2]));
    assert(fbits(bfloat((uint32_t)c.v[1])) == fbits(at[1]));
    assert(fbits(bfloat((uint32_t)c.v[2])) == fbits(dir[2]));
    assert(fbits(bfloat((uint32_t)c.v[3])) == fbits(pos[0]));
    assert(fbits(bfloat((uint32_t)c.v[4])) == fbits(pos[1]));
    assert(fbits(bfloat((uint32_t)c.v[5])) == fbits(pos[2]));
}

static void run_arg(unsigned char *ctx, float out_d[3]) {
    float at[3], pos[3];
    memcpy(at, ctx + 0x338, 12);
    memcpy(pos, ctx + 0x344, 12);
    float frame[16];
    memset(frame, 0, sizeof frame);
    uint64_t x29 = (uintptr_t)(frame + 12);
    uint64_t arg_off = TEST_GAME_VERSION == 121 ? 0x10ull : 0xcull;
    out_d[0] = at[0] - pos[0];
    out_d[1] = at[1] - pos[1];
    out_d[2] = at[2] - pos[2];
    // Original sequence already stored d.x and d.y at [x29, #-arg_off] and holds d.z in s0.
    memcpy((void *)(uintptr_t)(x29 - arg_off), out_d, 8);
    Cpu c;
    memset(&c, 0, sizeof c);
    if (TEST_GAME_VERSION == 121) c.x[21] = (uintptr_t)ctx;
    else c.x[22] = (uintptr_t)ctx;
    c.x[29] = x29;
    c.v[0] = fbits(out_d[2]);
    arg_hook(&c);
    memcpy(out_d, (void *)(uintptr_t)(x29 - arg_off), 12);
}

static float yaw_deg(const float d[3]) {
    return atan2f(d[0], d[2]) * 57.295776f;
}

static void make_dir(float r, float yaw_d, float dir[3]) {
    float y = yaw_d * 0.017453292f;
    dir[0] = r * sinf(y);
    dir[1] = 0.0f;
    dir[2] = r * cosf(y);
}
#endif

int main(void) {
#if TEST_GAME_VERSION != 143 && TEST_GAME_VERSION != 121
    assert(!set_at_hook && !arg_hook && !logged_count);
    return 0;
#else
    assert(set_at_hook && arg_hook);
    unsigned char ctx[0x440], cam[0x40];
    memset(ctx, 0, sizeof ctx);
    memset(cam, 0, sizeof cam);
    uint64_t ctx_addr = (uintptr_t)ctx;
    memcpy(cam + 0x20, &ctx_addr, 8);

    // Hebra Mountains (-3506, 387, 3570) with r = 0.5 m: each +0.005 deg step is below half a float32 ULP.
    const float hebra[3] = {-3506.0f, 387.0f, 3570.0f};
    const float r = 0.5f;
    const float start_yaw = 45.0f;
    const float step_deg = 0.005f;
    memcpy(ctx + 0x344, hebra, 12);

    // Without the fix, feeding at - pos back each frame freezes yaw completely.
    float yaw_vanilla = start_yaw;
    for (int i = 0; i < 100; i++) {
        float dir[3], at[3], d[3];
        make_dir(r, yaw_vanilla + step_deg, dir);
        at[0] = hebra[0] + dir[0];
        at[1] = hebra[1] + dir[1];
        at[2] = hebra[2] + dir[2];
        d[0] = at[0] - hebra[0];
        d[1] = at[1] - hebra[1];
        d[2] = at[2] - hebra[2];
        yaw_vanilla = yaw_deg(d);
    }
    assert(fabsf(yaw_vanilla - start_yaw) < 0.02f);

    // With the fix, 100 steps of +0.005 deg accumulate cleanly to ~+0.50 deg.
    float yaw_fixed = start_yaw;
    for (int i = 0; i < 100; i++) {
        float dir[3], d[3];
        make_dir(r, yaw_fixed + step_deg, dir);
        run_set_at(cam, dir);
        run_arg(ctx, d);
        yaw_fixed = yaw_deg(d);
    }
    assert(fabsf((yaw_fixed - start_yaw) - 100.0f * step_deg) < 0.01f);
    assert(logged_count == 1);

    // External at modification misses the cache and returns the guest's own at - pos.
    float dir[3], d[3];
    make_dir(1.0f, 90.0f, dir);
    run_set_at(cam, dir);
    float ext_at[3] = {hebra[0] + 0.0f, hebra[1] + 0.0f, hebra[2] + 1.0f};
    memcpy(ctx + 0x338, ext_at, 12);
    run_arg(ctx, d);
    assert(fabsf(yaw_deg(d) - 0.0f) < 0.05f);

    // Returning to the same rounded target must not revive a direction from before the change.
    make_dir(0.5f, 45.005f, dir);
    run_set_at(cam, dir);
    float rounded[3];
    memcpy(rounded, ctx + 0x338, sizeof rounded);
    memcpy(ctx + 0x338, ext_at, sizeof ext_at);
    run_arg(ctx, d);
    memcpy(ctx + 0x338, rounded, sizeof rounded);
    run_arg(ctx, d);
    assert(d[0] == rounded[0] - hebra[0] && d[2] == rounded[2] - hebra[2]);

    // External pos modification also misses the cache.
    make_dir(1.0f, 90.0f, dir);
    run_set_at(cam, dir);
    float ext_pos[3] = {0.0f, 120.0f, 0.0f};
    memcpy(ctx + 0x344, ext_pos, 12);
    run_arg(ctx, d);
    assert(fabsf(d[0] - (hebra[0] + 1.0f)) < 1e-3f);

    // Non-finite dir updates at as shipped without polluting the cache.
    memcpy(ctx + 0x344, hebra, 12);
    make_dir(0.5f, 45.005f, dir);
    run_set_at(cam, dir);
    float bad_dir[3] = {NAN, 0.0f, 1.0f};
    run_set_at(cam, bad_dir);
    run_arg(ctx, d);
    assert(isnan(d[0]));
    // The invalid setter must discard the old direction even without an intervening read.
    run_set_at(cam, dir);
    run_set_at(cam, bad_dir);
    memcpy(ctx + 0x338, rounded, sizeof rounded);
    run_arg(ctx, d);
    assert(d[0] == rounded[0] - hebra[0]);

    // Slot eviction preserves the newest 4 distinct contexts.
    unsigned char ctxs[5][0x440], cams[5][0x40];
    memset(ctxs, 0, sizeof ctxs);
    memset(cams, 0, sizeof cams);
    for (int i = 0; i < 5; i++) {
        uint64_t a = (uintptr_t)ctxs[i];
        memcpy(cams[i] + 0x20, &a, 8);
        memcpy(ctxs[i] + 0x344, hebra, 12);
        make_dir(0.25f, 10.0f * (i + 1), dir);
        run_set_at(cams[i], dir);
    }
    for (int i = 1; i < 5; i++) {
        run_arg(ctxs[i], d);
        assert(fabsf(yaw_deg(d) - 10.0f * (i + 1)) < 0.01f);
    }
    // Oldest slot (0) was evicted, so it gets the rounded at - pos rather than exact dir.
    run_arg(ctxs[0], d);
    assert(fabsf(d[0] - ((hebra[0] + 0.25f * sinf(10.0f * 0.017453292f)) - hebra[0])) < 1e-7f);

    return 0;
#endif
}
'''

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        src = tmp / 'harness.c'
        exe = tmp / ('harness.exe' if os.name == 'nt' else 'harness')
        src.write_text(HARNESS, encoding='utf-8')
        for ver in (143, 121, 111, 110):
            cmd = [args.cc, '-O2', '-Wall', '-Wextra', '-Werror', f'-DTEST_GAME_VERSION={ver}',
                   f'-DRT_PATCH_PAGE=0x7003adf000ull', f'-I{ROOT / "runtime"}',
                   str(src), '-lm', '-o', str(exe)]
            subprocess.run(cmd, check=True)
            subprocess.run([str(exe)], check=True)
    print('ov_aim_yaw_check: passed (v143, v121, v111, v110)')

if __name__ == '__main__':
    main()
