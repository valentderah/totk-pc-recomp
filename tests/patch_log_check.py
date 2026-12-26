"""Startup log coverage for runtime/patches.c with synthetic patch sets and no game files."""
import argparse
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r"""
#include <stdarg.h>
#include "patches.c"

int plat_mem_commit(uint64_t addr, size_t n) { return 1; }
const CfgMeta *cfg_meta(const char *key) { return NULL; }
const char *cfg_get(const char *key) { return NULL; }
int cfg_bool(const char *key) { return 0; }
void rt_fatal(const char *fmt, ...) { abort(); }
void rt_log(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    puts("");
}

int main(void) {
    #define X_NAME(i, name, key, on) {#name},
    static const struct { const char *name; } sets[] = { RT_PATCH_SETS(X_NAME) };
    #undef X_NAME
    rt_patches_init();
    for (int i = 0; i < RT_PATCH_COUNT; i++) {
        int want = (strncmp(sets[i].name, "cheat_", 6) == 0) ? 0 : (i % 2);
        if (rt_patch_enabled(i) != want) return 1;
    }
    return 0;
}
"""


def check(cc, names):
    sets = ' '.join(f'X({i}, {name}, "KEY", {i % 2})' for i, name in enumerate(names))
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        (folder / 'patches.h').write_text(f'#define RT_PATCH_PAGE 0x1000ull\n#define RT_PATCH_COUNT {len(names)}\n'
                                          f'#define RT_PATCH_SETS(X) {sets}\n')
        (folder / 'check.c').write_text(HARNESS)
        exe = folder / 'check.exe'
        subprocess.run([cc, '-std=gnu11', '-I', folder, '-I', ROOT / 'runtime', folder / 'check.c', '-o', exe],
                       check=True)
        lines = subprocess.check_output([exe], text=True).splitlines()
    expected = [f'{name} {"on" if (i % 2 and not name.startswith("cheat_")) else "off"}' for i, name in enumerate(names)]
    assert all(line.startswith('patches: ') for line in lines)
    assert lines[-1].endswith(' (page 0x1000)')
    actual = ', '.join(line.removeprefix('patches: ') for line in lines).removesuffix(' (page 0x1000)')
    assert actual == ', '.join(expected), actual


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='clang')
    compiler = parser.parse_args().cc
    check(compiler, ['fps60', 'cloth'])
    check(compiler, [f'cheat_{i:08x}' for i in range(96)])
    check(compiler, ['a' * 507, 'b', 'c' * 508, 'd' * 600, 'next'])
