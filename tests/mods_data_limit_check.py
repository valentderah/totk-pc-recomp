"""Check exefs_file_cb in runtime/mods.c keeps data_bytes matching owns() past 16 data-only patch files.

A mod holds at most sizeof(m->data) / sizeof(*m->data) = 16 data-only ExeFS patch files.
Before the fix, a 17th data-only file was skipped from m->data[] while its byte count was
still added to m->data_bytes, so mods_exefs_data() later saw found != m->data_bytes and
refused all 16 valid ExeFS patch files in the mod.

    python tests/mods_data_limit_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / 'runtime' / 'mods.c'

HARNESS = r'''
#include <assert.h>
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define PLAT_FS_FILE 1
#define MOD_EXEFS 2
#define MOD_MAX_SETS 16

typedef struct {
    char name[256];
    int kind;
    char note[256];
    uint32_t unsupported;
    uint32_t other_version;
    uint32_t pending, pending_key;
    int nsets;
    uint32_t sets[MOD_MAX_SETS];
    int ndata;
    uint32_t data[16];
    uint32_t data_bytes;
    char overrides[256];
} ModInfo;

#define rt_log(...) ((void)0)

static int ends_with_ci(const char *s, const char *tail) {
    size_t n = strlen(s), t = strlen(tail);
    return n >= t && !strcasecmp(s + n - t, tail);
}
static uint32_t fnv(const void *p, size_t n) {
    uint32_t h = 0x811C9DC5u;
    for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 0x01000193u;
    return h;
}
static int same_build(const char *hex, size_t n) { (void)hex; (void)n; return 1; }
static uint8_t *plat_file_read(const char *path, uint64_t *n) {
    (void)path;
    uint8_t *p = (uint8_t *)malloc(5);
    memcpy(p, "probe", 5);
    *n = 5;
    return p;
}
static int add_set(ModInfo *m, const char *leaf, uint32_t key, const char *over) {
    (void)leaf; (void)over;
    if (m->nsets >= MOD_MAX_SETS) return 0;
    m->sets[m->nsets++] = key;
    return 1;
}
static int status_line(const char *key, const char *content, char *kind, char *over, char *note) {
    (void)key; (void)content;
    strcpy(kind, "data");
    over[0] = 0;
    strcpy(note, "data 1");
    return 1;
}

__PROD__

static void run_case(int nfiles) {
    ModInfo m;
    memset(&m, 0, sizeof m);
    strcpy(m.name, "DataMod");
    ExefsWalk w = {&m, "folder", "exefs", 0};
    uint32_t keys[20];
    for (int i = 0; i < nfiles; i++) {
        char leaf[64], rel[128];
        snprintf(leaf, sizeof leaf, "p%02d.ips", i);
        snprintf(rel, sizeof rel, "%s/%s/%s", m.name, w.rel, leaf);
        keys[i] = fnv(rel, strlen(rel));
        exefs_file_cb(leaf, PLAT_FS_FILE, 5, &w);
    }
    int expect = nfiles > 16 ? 16 : nfiles;
    int over = nfiles > 16 ? nfiles - 16 : 0;
    assert(m.ndata == expect);
    assert(m.data_bytes == (uint32_t)expect);
    assert(m.unsupported == (uint32_t)over);
    assert(w.unsupported == (over > 0));
    for (int i = 0; i < expect; i++) assert(owns(&m, keys[i]));
    for (int i = expect; i < nfiles; i++) assert(!owns(&m, keys[i]));
}

int main(void) {
    run_case(16);
    run_case(17);
    run_case(19);
    printf("mods_data_limit_check: ok\n");
    return 0;
}
'''


def extract(text):
    cb_start = text.index('typedef struct {\n    ModInfo *m;')
    cb_end = text.index('\n}', text.index('static int exefs_file_cb(')) + 2
    owns_start = text.index('static int owns(')
    owns_end = text.index('\n}', owns_start) + 2
    return text[cb_start:cb_end] + '\n\n' + text[owns_start:owns_end]


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--src', type=Path, default=SRC)
    args = ap.parse_args()
    cc = shutil.which(args.cc) or args.cc
    src = HARNESS.replace('__PROD__', extract(args.src.read_text(encoding='utf-8')))
    with tempfile.TemporaryDirectory() as tmp:
        c = Path(tmp) / 'mods_data_limit_check.c'
        exe = Path(tmp) / ('mods_data_limit_check.exe' if shutil.which('cmd.exe') else 'mods_data_limit_check')
        c.write_text(src, encoding='utf-8')
        subprocess.run([cc, '-O2', '-Wall', '-Wextra', str(c), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
