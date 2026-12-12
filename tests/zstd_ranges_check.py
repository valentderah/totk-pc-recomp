"""Exercise production host zstd decoding with protected synthetic memory."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r"""
#define _GNU_SOURCE
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#define RT_ADDRESS_LIMIT UINT64_MAX
#define MAX_DICT (64u << 20)
#define NDICT 32
typedef int PlatMutex;
#define PLAT_MUTEX_INIT 0
static void plat_mutex_lock(PlatMutex *p) { (void)p; }
static void plat_mutex_unlock(PlatMutex *p) { (void)p; }
#define plat_mutex_lock_shared plat_mutex_lock
#define plat_mutex_unlock_shared plat_mutex_unlock
static void rt_log(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); fputc('\n', stderr);
}
static int cfg_bool(const char *name) { (void)name; return 0; }
static uint8_t *arena;
static int mem_guest_readable(uint64_t a, uint64_t n) {
    uint64_t first = (uintptr_t)arena;
    return a >= first && a <= first + 4096 && n <= first + 4096 - a;
}
PRODUCTION
int main(int argc, char **argv) {
    assert(argc == 2);
#ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    arena = VirtualAlloc(NULL, 8192, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    DWORD previous;
    assert(arena && VirtualProtect(arena + 4096, 4096, PAGE_NOACCESS, &previous));
#else
    arena = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(arena != MAP_FAILED && !mprotect(arena + 4096, 4096, PROT_NONE));
#endif
    const char payload[] = "host dictionary range check";
    size_t compressed = ZSTD_compress(arena, 128, payload, sizeof payload, 1);
    assert(!ZSTD_isError(compressed));
    int ok = 0;
    uint64_t dst = (uintptr_t)(arena + 1024), src = (uintptr_t)arena;
    if (!strcmp(argv[1], "valid")) {
        size_t n = host_decode(dst, 128, src, compressed, (uintptr_t)(arena+256), 64, 0, &ok);
        assert(ok && n == sizeof payload && !memcmp(arena+1024, payload, n));
    } else if (!strcmp(argv[1], "valid-header")) {
        uint64_t *fields = (uint64_t *)(arena+4096-24);
        fields[0] = 0; fields[1] = (uintptr_t)(arena+256); fields[2] = 64;
        size_t n = host_decode(dst, 128, src, compressed, 0, 0, (uintptr_t)fields, &ok);
        assert(ok && n == sizeof payload && !memcmp(arena+1024, payload, n));
    } else if (!strcmp(argv[1], "raw")) {
        assert(!dict_for(0, (uintptr_t)(arena+4096), 64));
    } else if (!strcmp(argv[1], "header")) {
        host_decode(dst, 128, src, compressed, 0, 0, (uintptr_t)(arena+4080), &ok);
        assert(!ok);
    } else if (!strcmp(argv[1], "diagnostic")) {
        uint64_t *fields = (uint64_t *)(arena+4096-24);
        fields[0] = fields[1] = fields[2] = 0;
        host_decode(dst, 128, src, compressed, 0, 0, (uintptr_t)fields, &ok);
        assert(!ok);
    } else if (!strcmp(argv[1], "source")) {
        host_decode(dst, 128, UINT64_MAX-3, 16, 0, 0, 0, &ok);
        assert(!ok);
    } else abort();
    return 0;
}
"""

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='clang')
    parser.add_argument('--source', type=Path, default=ROOT / 'runtime/ov_zstd.c',
                        help='decoder source to compare, such as an unchanged baseline')
    args = parser.parse_args()
    source = args.source.read_text()
    production = source[source.index('static void *gp('):source.index('// The host call inside')]
    code = HARNESS.replace('PRODUCTION', production)
    failures = []
    with tempfile.TemporaryDirectory(prefix='totk-zstd-ranges-') as tmp:
        folder = Path(tmp)
        driver = folder / 'check.c'
        driver.write_text(code)
        exe = folder / 'check.exe'
        subprocess.run([args.cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Wno-unused-function', '-Wno-unused-variable',
                        str(driver), '-lzstd', '-o', str(exe)], check=True)
        for case in ('valid', 'valid-header', 'raw', 'header', 'diagnostic', 'source'):
            result = subprocess.run([str(exe), case], timeout=10)
            print(case, result.returncode, flush=True)
            if result.returncode:
                failures.append(case)
    if failures:
        raise SystemExit('Failed cases: ' + ', '.join(failures))

if __name__ == '__main__':
    main()
