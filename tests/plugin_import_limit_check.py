"""Check plugin_import in runtime/plugin_init.c records imports past 64 during DT_INIT.

Before the fix, plugin_init.c kept a fixed 64-entry imports[] array and silently dropped
the 65th and later distinct imports called during DT_INIT, so tools/exefs_plugins.py never
saw them when checking record.json against the allowed import lists. It also wrote to
imports[] when running == 0 (after DT_INIT, during multi-threaded gameplay).

    python tests/plugin_import_limit_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / 'runtime' / 'plugin_init.c'

HARNESS = r'''
#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_IMPORTS 64
#define SYM_DISPLAY_VERSION "_ZN2nn2oe17GetDisplayVersionEPNS0_14DisplayVersionE"

typedef struct { uint64_t pc, x[31]; } Cpu;

static int running;
static int rt_game_version = 143;
static __thread uint64_t import_lr;
static int refused_count;
static int orig_calls;
static const char *current_name;

static const char *hostfn_name(uint64_t pc) { (void)pc; return current_name; }
static void refuse(const char *why) { (void)why; refused_count++; }
static void rt_original(Cpu *c) { (void)c; orig_calls++; }

__PROD__

static int count_of(const char *name) {
    for (int i = 0; i < nimports; i++)
        if (!strcmp(imports[i].name, name)) return (int)imports[i].calls;
    return -1;
}

int main(void) {
    enum { N = 141 };
    static char names[N][32];
    for (int i = 0; i < N; i++) snprintf(names[i], sizeof names[i], "imp_%03d", i);

    Cpu c;
    memset(&c, 0, sizeof c);

    // During DT_INIT, every distinct import past 64 must be recorded with exact call counts.
    running = 1;
    for (int i = 0; i < N; i++) {
        current_name = names[i];
        plugin_import(&c);
        if (i == 0 || i == 63 || i == 64 || i == N - 1) plugin_import(&c);
    }
    assert(refused_count == 0);
    assert(nimports == N);
    for (int i = 0; i < N; i++) {
        int want = (i == 0 || i == 63 || i == 64 || i == N - 1) ? 2 : 1;
        assert(count_of(names[i]) == want);
    }

    // Outside DT_INIT (gameplay), calls must not mutate the recorded table or counts.
    running = 0;
    current_name = "after_init_only";
    plugin_import(&c);
    current_name = names[0];
    plugin_import(&c);
    assert(nimports == N);
    assert(count_of("after_init_only") == -1);
    assert(count_of(names[0]) == 2);

    // GetDisplayVersion still answers inline.
    char ver[16] = {0};
    c.x[0] = (uint64_t)(uintptr_t)ver;
    current_name = SYM_DISPLAY_VERSION;
    running = 1;
    plugin_import(&c);
    assert(!strcmp(ver, "1.4.3"));
    assert(count_of(SYM_DISPLAY_VERSION) == 1);
    assert(nimports == N + 1);

    printf("plugin_import_limit_check: ok (%d imports recorded)\n", nimports);
    return 0;
}
'''


def extract(text):
    if 'typedef struct { const char *name; uint64_t calls; } ImportCount;' in text:
        decl_start = text.index('typedef struct { const char *name; uint64_t calls; } ImportCount;')
        decl_end = text.index('static int nimports, cap_imports;') + len('static int nimports, cap_imports;')
    else:
        decl_start = text.index('static struct { const char *name; uint64_t calls; } imports[MAX_IMPORTS];')
        decl_end = text.index('static int nimports;') + len('static int nimports;')
    fn_start = text.index('static void plugin_import(Cpu *c) {')
    fn_end = text.index('\n}', fn_start) + 2
    return text[decl_start:decl_end] + '\n\n' + text[fn_start:fn_end]


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--src', type=Path, default=SRC)
    args = ap.parse_args()
    cc = shutil.which(args.cc) or args.cc
    src = HARNESS.replace('__PROD__', extract(args.src.read_text(encoding='utf-8')))
    with tempfile.TemporaryDirectory() as tmp:
        c = Path(tmp) / 'plugin_import_limit_check.c'
        exe = Path(tmp) / ('plugin_import_limit_check.exe' if shutil.which('cmd.exe') else 'plugin_import_limit_check')
        c.write_text(src, encoding='utf-8')
        subprocess.run([cc, '-O2', '-Wall', '-Wextra', str(c), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
