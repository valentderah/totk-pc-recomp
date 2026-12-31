"""Compile runtime/crash_explain.c and runtime/bug_report.c into a harness and verify classification, redaction, and ZIP.

    python tests/crash_report_test.py [--cc path/to/clang]
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MSYS_BIN = Path(r'C:\msys64\ucrt64\bin')

HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bug_report.h"
#include "crash_explain.h"
#include "mods.h"
#include "ui_text.h"

const int rt_game_version = 143;
const char rt_port_version[] = "0.5.5-test";

static char g_log_dir[512];
static char g_log_file[512];
static char g_exe_file[512];
static ModInfo g_mods[2];

const char *menu_text(UiTextId id) {
    switch (id) {
    case UI_CRASH_MODS_NOTE: return "(%d mod(s) enabled)";
    case UI_CRASH_DEVICE_LOST_HEAD: return "Device lost";
    case UI_CRASH_DEVICE_LOST_ADVICE: return "Update driver.";
    case UI_CRASH_VRAM_OOM_HEAD: return "Out of VRAM";
    case UI_CRASH_VRAM_OOM_ADVICE: return "Enable Compress ASTC to BC3.";
    case UI_CRASH_RAM_OOM_HEAD: return "Out of RAM";
    case UI_CRASH_RAM_OOM_ADVICE: return "Close programs.";
    case UI_CRASH_GPU_DRIVER_HEAD: return "GPU driver crash";
    case UI_CRASH_GPU_DRIVER_ADVICE: return "Delete cache.";
    case UI_CRASH_NO_VULKAN_HEAD: return "No Vulkan";
    case UI_CRASH_NO_VULKAN_ADVICE: return "Install Vulkan 1.3.";
    case UI_CRASH_GAME_FILES_HEAD: return "Bad game files";
    case UI_CRASH_GAME_FILES_ADVICE: return "Rebuild.";
    case UI_CRASH_MODS_HEAD: return "Mod error";
    case UI_CRASH_MODS_ADVICE: return "Disable mods.";
    case UI_CRASH_PROFILE_BUSY_HEAD: return "Profile busy";
    case UI_CRASH_PROFILE_BUSY_ADVICE: return "Close other instance.";
    case UI_CRASH_SAVE_ACCESS_HEAD: return "Save error";
    case UI_CRASH_SAVE_ACCESS_ADVICE: return "Move out of OneDrive.";
    case UI_CRASH_CPU_HEAD: return "Bad CPU";
    case UI_CRASH_CPU_ADVICE: return "Rebuild on this PC.";
    case UI_CRASH_INTERNAL_HEAD: return "Internal error";
    case UI_CRASH_INTERNAL_ADVICE: return "Report on GitHub.";
    default: return "text";
    }
}

const char *rt_log_path(void) { return g_log_file; }
int sysinfo_log_folder(char *out, size_t n) { snprintf(out, n, "%s", g_log_dir); return 1; }
int sysinfo_text(char *out, size_t n) {
    return snprintf(out, n, "OS: TestOS\nGPU: TestGPU\nPath: C:\\Users\\Alice\\game\n");
}
int mods_count(void) { return 2; }
ModInfo *mods_at(int i) { return (i >= 0 && i < 2) ? &g_mods[i] : NULL; }

int plat_exe_path(char *out, size_t cap) { snprintf(out, cap, "%s", g_exe_file); return 1; }
int plat_file_mkdir_p(const char *path) { (void)path; return 1; }
void plat_local_time(struct tm *out) { time_t now = time(NULL); struct tm *t = gmtime(&now); if (t) *out = *t; else memset(out, 0, sizeof *out); }

uint8_t *plat_file_read(const char *path, uint64_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return NULL; }
    uint8_t *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[got] = 0;
    *size = got;
    return buf;
}

int plat_file_write_atomic(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    size_t put = fwrite(data, 1, n, f);
    fclose(f);
    return put == n;
}

static void check_classify(void) {
    CrashInfo c;

    c = (CrashInfo){.fatal_msg = "profile is already in use by another TotK process: p1"};
    assert(crash_classify(&c) == CRASH_PROFILE_BUSY);

    c = (CrashInfo){.fatal_msg = "fs: cannot make the save working copy in C:/OneDrive"};
    assert(crash_classify(&c) == CRASH_SAVE_ACCESS);

    c = (CrashInfo){.fatal_msg = "RomFS image romfs.bin missing"};
    assert(crash_classify(&c) == CRASH_GAME_FILES);

    c = (CrashInfo){.fatal_msg = "loader: main image is 0x1 bytes, generated C and game files differ"};
    assert(crash_classify(&c) == CRASH_GAME_FILES);

    c = (CrashInfo){.fatal_msg = "RomFS overlay: modA and modB replace the same file foo"};
    assert(crash_classify(&c) == CRASH_MODS);

    c = (CrashInfo){.fatal_msg = "plugin-init: no free pool"};
    assert(crash_classify(&c) == CRASH_MODS);

    c = (CrashInfo){.fatal_msg = "vk: vkWaitSemaphores failed (-4; device lost?)"};
    assert(crash_classify(&c) == CRASH_DEVICE_LOST);

    c = (CrashInfo){.fatal_msg = "vk: staging buffer failed (-2, first -2)"};
    assert(crash_classify(&c) == CRASH_VRAM_OOM);

    c = (CrashInfo){.fatal_msg = "vk: out of memory (VK_ERROR_OUT_OF_DEVICE_MEMORY)"};
    assert(crash_classify(&c) == CRASH_VRAM_OOM);

    c = (CrashInfo){.fatal_msg = "vk: out of memory (command buffers)"};
    assert(crash_classify(&c) == CRASH_RAM_OOM);

    // High system commit takes priority over GPU driver fault
    c = (CrashInfo){.fault_module = "amdvlk64.dll", .commit_used_mb = 15800, .commit_limit_mb = 16000};
    assert(crash_classify(&c) == CRASH_RAM_OOM);

    c = (CrashInfo){.fault_module = "nvoglv64.dll", .commit_used_mb = 4000, .commit_limit_mb = 16000};
    assert(crash_classify(&c) == CRASH_GPU_DRIVER);

    c = (CrashInfo){.fault_module = "qcdx12um.dll", .commit_used_mb = 4000, .commit_limit_mb = 16000};
    assert(crash_classify(&c) == CRASH_GPU_DRIVER);

    c = (CrashInfo){.fatal_msg = "vk: no usable Vulkan device"};
    assert(crash_classify(&c) == CRASH_NO_VULKAN);

    c = (CrashInfo){.fatal_msg = "vk: vkCreateSampler failed (-13)"};
    assert(crash_classify(&c) == CRASH_NO_VULKAN);

    c = (CrashInfo){.fatal_msg = "staging buffer failed (-20)"};
    assert(crash_classify(&c) == CRASH_INTERNAL);

    c = (CrashInfo){.fatal_msg = "failed (-40)"};
    assert(crash_classify(&c) == CRASH_INTERNAL);

    c = (CrashInfo){.fault_what = "illegal instruction"};
    assert(crash_classify(&c) == CRASH_CPU_UNSUPPORTED);

    c = (CrashInfo){.fatal_msg = "kernel: handle table full"};
    assert(crash_classify(&c) == CRASH_INTERNAL);

    // Verify advice text includes BC3 hint for VRAM OOM and mods note for internal/device lost
    char head[192], adv[640];
    c = (CrashInfo){.fatal_msg = "vk: failed (-2)"};
    crash_explain_text(&c, head, sizeof head, adv, sizeof adv);
    assert(strstr(adv, "BC3") != NULL);

    c = (CrashInfo){.fatal_msg = "kernel: boom", .enabled_mods = 3};
    crash_explain_text(&c, head, sizeof head, adv, sizeof adv);
    assert(strstr(adv, "3 mod(s)") != NULL);

    c = (CrashInfo){.fatal_msg = "vk: failed (-4; device lost?)", .enabled_mods = 2};
    crash_explain_text(&c, head, sizeof head, adv, sizeof adv);
    assert(strstr(adv, "2 mod(s)") != NULL);
}

static void check_redact(void) {
    const char *sample =
        "log: C:\\Users\\Alice\\Desktop\\totk.log\n"
        "alt: C:/Users/Alice/AppData/totk.ini\n"
        "master_key_00 = 0123456789abcdef0123456789ABCDEF\n"
        "title_key: \"deadbeefdeadbeefdeadbeefdeadbeef\"\n"
        "normal: fps = 60\n";
    char out[1024];
    size_t n = bug_report_redact(sample, strlen(sample), "C:\\Users\\Alice", out, sizeof out);
    assert(n > 0);
    assert(strstr(out, "Alice") == NULL);
    assert(strstr(out, "0123456789abcdef") == NULL);
    assert(strstr(out, "deadbeef") == NULL);
    assert(strstr(out, "~\\Desktop\\totk.log") != NULL);
    assert(strstr(out, "~/AppData/totk.ini") != NULL);
    assert(strstr(out, "normal: fps = 60") != NULL);
    assert(strstr(out, "2 line(s) removed") != NULL);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    snprintf(g_log_dir, sizeof g_log_dir, "%s", argv[1]);
    snprintf(g_log_file, sizeof g_log_file, "%s/totk.log", argv[1]);
    snprintf(g_exe_file, sizeof g_exe_file, "%s/totk.exe", argv[1]);

    snprintf(g_mods[0].name, sizeof g_mods[0].name, "VisualFix");
    g_mods[0].enabled = 1;
    snprintf(g_mods[1].name, sizeof g_mods[1].name, "DisabledMod");
    g_mods[1].enabled = 0;

    check_classify();
    check_redact();

    char zpath[1280];
    char long_head[2048];
    memset(long_head, 'H', sizeof long_head - 1);
    long_head[sizeof long_head - 1] = 0;
    assert(bug_report_create(long_head, long_head, zpath, sizeof zpath) == 1);
    int ok = bug_report_create("Device lost", "vk: (-4)", zpath, sizeof zpath);
    assert(ok == 1);
    printf("%s\n", zpath);
    return 0;
}
'''


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', help='clang (default: from MSYS2 UCRT64 or PATH)')
    args = ap.parse_args()
    env = dict(os.environ)
    if MSYS_BIN.exists():
        env['PATH'] = str(MSYS_BIN) + os.pathsep + env.get('PATH', '')
    cc = args.cc or shutil.which('clang', path=env['PATH'])
    if not cc:
        print('crash_report_test: no clang')
        return 1

    with tempfile.TemporaryDirectory(prefix='totk-crash-test-') as td:
        tmp = Path(td)
        src = tmp / 'harness.c'
        exe = tmp / ('harness.exe' if os.name == 'nt' else 'harness')
        src.write_text(HARNESS, encoding='utf-8')
        (tmp / 'totk.log').write_text(
            '[host] log: C:\\Users\\Alice\\totk.log\n'
            'aes_kek_generation_source = 00112233445566778899aabbccddeeff\n'
            '[host] ok\n',
            encoding='utf-8',
        )
        (tmp / 'totk.ini').write_text('fps_limit = 60\n', encoding='utf-8')

        subprocess.check_call(
            [cc, '-O1', '-Wall', '-Wextra', '-Werror',
             '-I', str(ROOT / 'runtime'),
             str(src),
             str(ROOT / 'runtime' / 'crash_explain.c'),
             str(ROOT / 'runtime' / 'bug_report.c'),
             '-o', str(exe)],
            env=env,
        )
        out = subprocess.check_output([str(exe), str(tmp)], env=env, text=True).strip()
        zpath = Path(out)
        assert zpath.is_file(), f'missing zip: {zpath}'
        with zipfile.ZipFile(zpath, 'r') as zf:
            bad = zf.testzip()
            assert bad is None, f'corrupt zip entry: {bad}'
            names = set(zf.namelist())
            assert names == {'summary.txt', 'totk.log', 'totk.ini'}, f'unexpected entries: {names}'
            summary = zf.read('summary.txt').decode('utf-8')
            assert 'TotK Recomp 0.5.5-test (game 1.4.3)' in summary
            assert 'Headline: Device lost' in summary
            assert '[on] VisualFix' in summary
            assert '[off] DisabledMod' in summary
            log_text = zf.read('totk.log').decode('utf-8')
            assert '00112233445566778899aabbccddeeff' not in log_text
            assert '1 line(s) removed' in log_text
            assert '[host] ok' in log_text
            assert 'fps_limit = 60' in zf.read('totk.ini').decode('utf-8')

    print('crash_report_test: all checks passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
