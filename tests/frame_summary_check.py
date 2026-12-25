"""Compile the frame summary with a synthetic clock and capture its real log output."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    src = (ROOT / 'runtime/perf.c').read_text()
    summary = src[src.index('// ---- Frame-time summary'):src.index('// The second line of the 60-frame window')]
    with tempfile.TemporaryDirectory() as tmp:
        c = Path(tmp) / 'summary.c'
        exe = Path(tmp) / 'summary.exe'
        c.write_text("""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
enum { PERF_XLATE, PERF_PIPE, PERF_TEX, PERF_ASTC, PERF_FENCE, PERF_DRAIN, PERF_PACE, PERF_N };
static uint64_t frame_ns[PERF_N], now;
static int64_t frame_replay_ns;
#define rt_log(...) do { printf(__VA_ARGS__); puts(""); } while (0)
#define plat_xchg64(ptr, value) (*(ptr) = (value))
#define kern_now_ns() now
""" + summary + """
static void run(int count, int slow, uint64_t slow_ns) {
    ft_frame(0, ++now, 0);
    for (int i = 1; i <= count; i++) {
        uint64_t d = i <= slow ? slow_ns : 16000000;
        now += d;
        ft_frame(i, now, d);
    }
    perf_summary_flush();
}
int main(void) {
    run(100, 1, 383800000);
    run(101, 1, 383800000);
    run(101, 2, 500000000);
    run(100, 1, 255999999);
    run(100, 1, 256000000);
    run(100, 1, 2000000000);
    run(1, 1, 70000000000ULL);
    run(100, 0, 0);
}
""")
        subprocess.run([args.cc, '-O2', str(c), '-o', str(exe)], check=True)
        lines = subprocess.check_output([str(exe)], text=True).splitlines()
    lows = [float(s.split('1% low ')[1].split()[0]) for s in lines if '1% low ' in s]
    assert lows == [2.6, 61.5, 2.0, 3.9, 3.9, 0.5, 0.0, 61.5], lows
    assert any('worst frame 1: 383.8 ms' in s for s in lines)
    print('frame summary: 8 periods passed')


if __name__ == '__main__':
    main()
