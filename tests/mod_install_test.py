"""Tests for runtime/mod_zip.c and runtime/mod_install.c without game files.

Compiles mod_zip.c, mod_install.c, and the platform file helpers with clang into a small harness and exercises:
- Stored and Deflate .zip extraction + CRC-32 check
- Outer wrapper folder stripping and multi-mod pack splitting
- Zip-slip ('../') rejection
- Unsupported archive (.7z) and TKMM/BCML (.bnp) rejection
- Overwrite detection and overwrite=1 replacement
- Recursive mod_remove (and rejection of '../' names)

Run with .venv: python tests/mod_install_test.py [--cc <clang.exe>]
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mod_install.h"
#include "mod_zip.h"
#include "platform/platform.h"

#ifndef _WIN32
#include <stdbool.h>
int cfg_bool(const char *key) { (void)key; return 0; }
bool SDL_SetClipboardText(const char *text) { (void)text; return false; }
#endif

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: harness <workdir>\n"); return 2; }
    const char *work = argv[1];
    char p[1024], mods[1024];
    snprintf(mods, sizeof mods, "%s/mods", work);
    ModInstallPlan plan;
    ModInstallResult res;
    int fails = 0;

    // 1. Single wrapped Deflate .zip
    snprintf(p, sizeof p, "%s/single_deflate.zip", work);
    if (mod_install_probe(p, mods, &plan) != MOD_INST_OK || plan.count != 1 || strcmp(plan.items[0].name, "single_deflate")) {
        fprintf(stderr, "FAIL 1 probe: st=%d count=%d name=%s\n", plan.status, plan.count, plan.items[0].name);
        fails++;
    } else if (mod_install_apply(p, mods, 0, &res) != MOD_INST_OK || res.installed != 1) {
        fprintf(stderr, "FAIL 1 apply: st=%d installed=%d\n", res.status, res.installed);
        fails++;
    } else {
        char fpath[1200];
        uint64_t fsz = 0;
        snprintf(fpath, sizeof fpath, "%s/single_deflate/romfs/test.txt", mods);
        uint8_t *data = plat_file_read(fpath, &fsz);
        if (!data || fsz < 100 || strncmp((const char *)data, "HELLO_DEFLATE_", 14) != 0) {
            fprintf(stderr, "FAIL 1 content: data=%p sz=%llu\n", (void *)data, (unsigned long long)fsz);
            fails++;
        }
        free(data);
    }

    // 2. Overwrite detection
    if (mod_install_probe(p, mods, &plan) != MOD_INST_OK || plan.overwrites != 1 || !plan.items[0].exists) {
        fprintf(stderr, "FAIL 2 overwrite probe: st=%d overwrites=%d\n", plan.status, plan.overwrites);
        fails++;
    }
    if (mod_install_apply(p, mods, 1, &res) != MOD_INST_OK || res.installed != 1) {
        fprintf(stderr, "FAIL 2 overwrite apply: st=%d installed=%d\n", res.status, res.installed);
        fails++;
    }

    // 3. Multi-mod pack (stored + deflate)
    snprintf(p, sizeof p, "%s/multi_pack.zip", work);
    if (mod_install_probe(p, mods, &plan) != MOD_INST_OK || plan.count != 2) {
        fprintf(stderr, "FAIL 3 multi probe: st=%d count=%d\n", plan.status, plan.count);
        fails++;
    } else if (mod_install_apply(p, mods, 1, &res) != MOD_INST_OK || res.installed != 2) {
        fprintf(stderr, "FAIL 3 multi apply: st=%d installed=%d\n", res.status, res.installed);
        fails++;
    } else {
        char f1[1200], f2[1200];
        snprintf(f1, sizeof f1, "%s/ModA/romfs/a.bin", mods);
        snprintf(f2, sizeof f2, "%s/ModB/exefs/patch.pchtxt", mods);
        if (!plat_file_exists(f1) || !plat_file_exists(f2)) {
            fprintf(stderr, "FAIL 3 missing extracted files\n");
            fails++;
        }
    }

    // 4. Zip-slip rejection
    snprintf(p, sizeof p, "%s/evil.zip", work);
    if (mod_install_probe(p, mods, &plan) != MOD_INST_UNSAFE) {
        fprintf(stderr, "FAIL 4 zip-slip expected UNSAFE, got %d\n", plan.status);
        fails++;
    }

    // 5. Unsupported .7z and TKMM .bnp rejection
    snprintf(p, sizeof p, "%s/mod.7z", work);
    if (mod_install_probe(p, mods, &plan) != MOD_INST_UNSUPPORTED_ARCHIVE) {
        fprintf(stderr, "FAIL 5 .7z expected UNSUPPORTED_ARCHIVE, got %d\n", plan.status);
        fails++;
    }
    snprintf(p, sizeof p, "%s/mod.bnp", work);
    if (mod_install_probe(p, mods, &plan) != MOD_INST_NEEDS_TKMM) {
        fprintf(stderr, "FAIL 6 .bnp expected NEEDS_TKMM, got %d\n", plan.status);
        fails++;
    }
    snprintf(p, sizeof p, "%s/tkmm_zip.zip", work);
    if (mod_install_probe(p, mods, &plan) != MOD_INST_NEEDS_TKMM) {
        fprintf(stderr, "FAIL 7 tkmm zip expected NEEDS_TKMM, got %d\n", plan.status);
        fails++;
    }

    // 6. Folder install + safe mod_remove
    snprintf(p, sizeof p, "%s/folder_mod", work);
    if (mod_install_probe(p, mods, &plan) != MOD_INST_OK || plan.count != 1 || strcmp(plan.items[0].name, "folder_mod")) {
        fprintf(stderr, "FAIL 8 folder probe: st=%d count=%d\n", plan.status, plan.count);
        fails++;
    } else if (mod_install_apply(p, mods, 1, &res) != MOD_INST_OK || res.installed != 1) {
        fprintf(stderr, "FAIL 8 folder apply: st=%d\n", res.status);
        fails++;
    }
    if (mod_remove(mods, "../mods") || mod_remove(mods, "a/b")) {
        fprintf(stderr, "FAIL 9 mod_remove accepted unsafe name\n");
        fails++;
    }
    if (!mod_remove(mods, "folder_mod")) {
        fprintf(stderr, "FAIL 9 mod_remove failed on folder_mod\n");
        fails++;
    }
    char rm_check[1200];
    snprintf(rm_check, sizeof rm_check, "%s/folder_mod", mods);
    if (plat_fs_kind(rm_check) != PLAT_FS_MISSING) {
        fprintf(stderr, "FAIL 9 folder_mod still exists\n");
        fails++;
    }

    // 7. Regressions: empty mods_root, embedded ".." mod name, bogus ZIP64, trailing space/dot, Windows reserved names
    if (mod_install_apply(p, "", 0, &res) == MOD_INST_OK) {
        fprintf(stderr, "FAIL 10 empty mods_root accepted\n");
        fails++;
    }
    snprintf(p, sizeof p, "%s/dotdot_name", work);
    if (mod_install_apply(p, mods, 1, &res) != MOD_INST_OK || !mod_remove(mods, "v1..2")) {
        fprintf(stderr, "FAIL 11 mod_remove rejected valid embedded '..' name\n");
        fails++;
    }
    snprintf(p, sizeof p, "%s/zip64_bomb.zip", work);
    ModZip *zb = NULL;
    if (mod_zip_open(p, &zb) != MOD_ZIP_CORRUPT) {
        fprintf(stderr, "FAIL 12 zip64_bomb expected CORRUPT\n");
        if (zb) mod_zip_close(zb);
        fails++;
    }
    const char *bad_zips[] = {"dotspace.zip", "reserved_con.zip"};
    for (int i = 0; i < 2; i++) {
        snprintf(p, sizeof p, "%s/%s", work, bad_zips[i]);
        if (mod_install_probe(p, mods, &plan) != MOD_INST_UNSAFE) {
            fprintf(stderr, "FAIL 13 %s expected UNSAFE, got %d\n", bad_zips[i], plan.status);
            fails++;
        }
    }

    if (fails) return 1;
    printf("mod_install_test: all checks passed\n");
    return 0;
}
'''


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--cc', default=r'C:\msys64\ucrt64\bin\clang.exe' if os.name == 'nt' else 'clang')
    args = ap.parse_args()

    plat_src = ROOT / 'runtime' / 'platform' / ('win32.c' if os.name == 'nt' else 'linux.c')
    with tempfile.TemporaryDirectory(prefix='mod-inst-test-') as tmp:
        d = Path(tmp)
        harness = d / 'harness.c'
        exe = d / ('harness.exe' if os.name == 'nt' else 'harness')
        harness.write_text(HARNESS, encoding='utf-8')

        # Build test fixtures
        with zipfile.ZipFile(d / 'single_deflate.zip', 'w', compression=zipfile.ZIP_DEFLATED) as zf:
            zf.writestr('Wrapper/romfs/test.txt', 'HELLO_DEFLATE_' + ('abc123' * 500))

        with zipfile.ZipFile(d / 'multi_pack.zip', 'w') as zf:
            zf.writestr('Pack/ModA/romfs/a.bin', b'\x01\x02\x03\x04' * 64, compress_type=zipfile.ZIP_STORED)
            zf.writestr('Pack/ModB/exefs/patch.pchtxt', '@nsobid-0000\n', compress_type=zipfile.ZIP_DEFLATED)

        with zipfile.ZipFile(d / 'evil.zip', 'w', compression=zipfile.ZIP_STORED) as zf:
            zf.writestr('../escape.txt', 'bad')

        (d / 'mod.7z').write_bytes(b'7z\xbc\xaf\x27\x1c')
        (d / 'mod.bnp').write_bytes(b'bnp')
        with zipfile.ZipFile(d / 'tkmm_zip.zip', 'w', compression=zipfile.ZIP_STORED) as zf:
            zf.writestr('info.json', '{}')

        fmod = d / 'folder_mod' / 'romfs'
        fmod.mkdir(parents=True)
        (fmod / 'hi.txt').write_text('hello', encoding='utf-8')

        dmod = d / 'dotdot_name' / 'v1..2' / 'romfs'
        dmod.mkdir(parents=True)
        (dmod / 'hi.txt').write_text('hello', encoding='utf-8')

        import struct
        z64 = struct.pack('<IQHHIIQQQQ', 0x06064B50, 44, 45, 45, 0, 0, 200000, 200000, 0, 0)
        loc = struct.pack('<IIQI', 0x07064B50, 0, 0, 1)
        eocd = struct.pack('<IHHHHIIH', 0x06054B50, 0, 0, 0xFFFF, 0xFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0)
        (d / 'zip64_bomb.zip').write_bytes(z64 + loc + eocd)

        with zipfile.ZipFile(d / 'dotspace.zip', 'w', compression=zipfile.ZIP_STORED) as zf:
            zf.writestr('romfs/.. /escape.txt', 'bad')
        with zipfile.ZipFile(d / 'reserved_con.zip', 'w', compression=zipfile.ZIP_STORED) as zf:
            zf.writestr('romfs/CON.txt', 'bad')

        cmd = [args.cc, '-O1', '-Wall', '-Wextra', '-I', str(ROOT / 'runtime'),
               str(harness), str(ROOT / 'runtime' / 'mod_zip.c'),
               str(ROOT / 'runtime' / 'mod_install.c'), str(plat_src), '-o', str(exe)]
        if os.name == 'nt':
            cmd += ['-lpsapi', '-lbcrypt', '-luser32', '-lwinmm', '-lole32', '-lshell32', '-luuid']
        else:
            cmd += ['-lpthread', '-ldl', '-lm']
        env = dict(os.environ)
        if os.name == 'nt':
            env['PATH'] = r'C:\msys64\ucrt64\bin' + os.pathsep + env.get('PATH', '')
        comp = subprocess.run(cmd, env=env, capture_output=True, text=True)
        if comp.returncode != 0:
            print(comp.stdout + comp.stderr, file=sys.stderr)
            return comp.returncode
        run = subprocess.run([str(exe), str(d)], env=env, capture_output=True, text=True)
        print(run.stdout, end='')
        if run.stderr:
            print(run.stderr, end='', file=sys.stderr)
        return run.returncode


if __name__ == '__main__':
    raise SystemExit(main())
