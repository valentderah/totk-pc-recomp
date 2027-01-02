"""Exercise the Windows ROG Ally (RC71L) sensor fallback helpers in runtime/sensors_win.c (#1796).

Compiles runtime/sensors_win.c with Clang and runs pure unit checks (axis mapping, unit scaling,
BIOS product matching, gyro staleness, fallback gating and subscription lifetime) without requiring RC71L
hardware or game files.

Run: python tests/sensors_win_test.py --cc <clang> --out build/<new-directory>
"""
import argparse
import subprocess
import sys
from pathlib import Path

DRIVER = r'''
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
// Exercise the private cache without starting a live WinRT watcher.
#include "sensors_win.c"

void rt_log(const char *fmt, ...) { (void)fmt; }

static void check(int ok, const char *what) {
    if (!ok) {
        fprintf(stderr, "FAIL %s\n", what);
        exit(1);
    }
    printf("PASS %s\n", what);
}

static int nearf(float a, float b, float eps) {
    return fabsf(a - b) <= eps;
}

int main(void) {
    float acc[3] = {0};
    win_sensors_rc71l_accel(1.0, 2.0, -3.0, acc);
    check(nearf(acc[0], -9.80665f, 1e-4f) &&
          nearf(acc[1],  29.41995f, 1e-4f) &&
          nearf(acc[2],  19.61330f, 1e-4f),
          "RC71L accel maps Windows axes and scales G to m/s^2");

    float gyro[3] = {0};
    win_sensors_rc71l_gyro(90.0, -180.0, 45.0, gyro);
    check(nearf(gyro[0], -1.5707963f, 1e-4f) &&
          nearf(gyro[1], -0.7853982f, 1e-4f) &&
          nearf(gyro[2], -3.1415927f, 1e-4f),
          "RC71L gyro maps Windows axes and scales deg/s to rad/s");

    check(win_sensors_product_is_rc71l("ROG Ally RC71L_RC71L") == 1, "matches RC71L BIOS product name");
    check(win_sensors_product_is_rc71l("ROG Ally X RC72LA") == 0, "rejects non-RC71L Ally X");
    check(win_sensors_product_is_rc71l("System Product Name") == 0, "rejects generic desktop");
    check(win_sensors_product_is_rc71l(NULL) == 0, "rejects NULL product name");

    check(win_sensors_gyro_stale(1000, 1000) == 0, "fresh gyro reading is not stale");
    check(win_sensors_gyro_stale(1250, 1000) == 0, "250 ms boundary is not stale");
    check(win_sensors_gyro_stale(1251, 1000) == 1, "251 ms gyro reading is stale");
    check(win_sensors_gyro_stale(900, 1000) == 0, "older now_ms does not underflow as stale");

    check(win_sensors_pad_needs_fallback(0x045e, 0x028e, 0.0f, 0.0f) == 1,
          "Xbox 360 built-in pad with 0 Hz SDL sensors triggers fallback");
    check(win_sensors_pad_needs_fallback(0x045e, 0x028e, 250.0f, 250.0f) == 0,
          "Xbox 360 pad with live SDL sensors skips fallback");
    check(win_sensors_pad_needs_fallback(0x054c, 0x0ce6, 0.0f, 0.0f) == 0,
          "DualSense controller skips RC71L fallback");

    reset_samples(1);
    samples[0] = (SensorSample){{0, 9.8f, 0}, 1000};
    samples[1] = (SensorSample){{1, 2, 3}, 1000};
    check(!win_sensors_read(0, acc, gyro) && last_request_ms == 0,
          "disabled motion neither reads cached data nor renews the watcher");
    check(read_samples(1300, acc, gyro) && acc[1] == 9.8f && gyro[0] == 0,
          "rest suppression preserves gravity during a live subscription");
    SensorSub accel_sub = {0}, gyro_sub = {0};
    stop_sensors(&accel_sub, &gyro_sub);
    check(!accepting_samples && !read_samples(4000, acc, gyro),
          "idle watcher has no readings before resubscription");
    reset_samples(1);
    samples[1] = (SensorSample){{4, 5, 6}, 4100};
    check(!read_samples(4100, acc, gyro), "new gyro cannot pair with old gravity");
    samples[0] = (SensorSample){{9.8f, 0, 0}, 4110};
    check(read_samples(4110, acc, gyro) && acc[0] == 9.8f && gyro[0] == 4,
          "motion resumes with two fresh readings");

    puts("Windows sensor fallback checks passed");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', required=True, help='C compiler executable (Clang)')
    parser.add_argument('--out', required=True, type=Path)
    parser.add_argument('--source', type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    root = args.source.resolve()
    out = args.out.resolve()
    if not any(out.is_relative_to(root / name) for name in ('build', 'generated')):
        parser.error('--out must be below the source checkout build/ or generated/')
    if out.exists():
        parser.error('--out must name a new directory')
    out.mkdir(parents=True)
    driver = out / 'sensors_win_test.c'
    driver.write_text(DRIVER, encoding='utf-8')
    exe = out / 'sensors_win_test.exe'
    cmd = [args.cc, '-std=c11', '-Wall', '-Wextra', '-Werror',
           '-I', str(root / 'runtime'),
           str(driver),
           '-ladvapi32', '-lm', '-o', str(exe)]
    res = subprocess.run(cmd)
    if res.returncode:
        return res.returncode
    return subprocess.run([str(exe)]).returncode


if __name__ == '__main__':
    sys.exit(main())
