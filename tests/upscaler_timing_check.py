"""Exercise the real timing ring with deterministic query availability and CPU costs."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    src = (Path(__file__).resolve().parents[1] / 'runtime/vk_dlaa.c').read_text()
    timing = src[src.index('enum { T_MV0'):src.index('static int times_on(')]
    timing += src[src.index('static void times_begin('):src.index('// ----', src.index('static void times_begin('))]
    # Replay the three CPU measurements made during motion and evaluation.
    charges = re.findall(r'if \((?:timed|T.on > 0)\) (T\.[^;]+? \+?= kern_now_ns\(\) - c0;)', src)
    assert len(charges) == 4, charges  # FSR and NGX each have an evaluation site
    code = """
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef int VkQueryPool, VkCommandBuffer;
enum { VK_SUCCESS, VK_QUERY_RESULT_64_BIT };
static struct { int device; struct { struct { double timestampPeriod; } limits; } props; } ctx = {0, {{1}}};
#define vk_ctx() (&ctx)
#define times_on() 1
#define rt_log(...) do { printf(__VA_ARGS__); puts(""); } while (0)
#define vkCmdResetQueryPool(...) ((void)0)
static int ready;
static int query(uint64_t *q) {
    for (int i = 0; i < 5; i++) q[i] = i * 1000000;
    return ready ? VK_SUCCESS : 1;
}
#define vkGetQueryPoolResults(a,b,c,d,e,q,g,h) query(q)
""" + timing + """
int main(void) {
    for (unsigned i = 0; i < 2 * TIMES_SUMMARY + TIMES_SLOTS + 1; i++) {
        ready = i != TIMES_SLOTS + 1;
        times_begin(0);
        uint64_t cost = i == 1 ? 999 : i <= TIMES_SUMMARY ? 1 : 2;
        uint64_t c0 = 0;
#define kern_now_ns() (cost * 1000000)
""" + '\n'.join([charges[0], charges[2], 'if (i % 2) ' + charges[1] + ' else ' + charges[3]]) + """
        T.used[T.slot] = 1;
    }
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        c = Path(tmp) / 'ring.c'
        exe = Path(tmp) / 'ring.exe'
        c.write_text(code)
        subprocess.run([args.cc, '-O2', str(c), '-o', str(exe)], check=True)
        reports = subprocess.check_output([str(exe)], text=True).splitlines()
    assert len(reports) == 2, reports
    for index, report in enumerate(reports, 1):
        values = [float(x) for x in re.findall(r'([0-9.]+) ms', report)]
        assert values == [1, 1, 1, index, index, index], report
    print('Two timing periods passed with a late GPU query and changing CPU costs')


if __name__ == '__main__':
    main()
