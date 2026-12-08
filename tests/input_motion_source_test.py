"""Compile the production motion-source selector with controlled device open results.

INPUT_MOTION_TEST_SOURCE can name an unchanged input.c for baseline comparisons.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = r'''
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"failed: %s (line %d)\n",#x,__LINE__); return 1; } } while (0)
typedef uint32_t SDL_JoystickID;
typedef struct { SDL_JoystickID id; int motion, connected; } SDL_Gamepad;
static SDL_Gamepad virtual_pad={1,0,1}, physical_pad={2,1,1};
static SDL_Gamepad *pad=&virtual_pad, *motion_extra;
static int steam_hidden_n=1, open_calls, close_calls, fail_open=1, list_calls;
static uint64_t clock_ms, next_motion_scan;
enum { RESCAN_MS=1000 };
static uint64_t plat_now_ns(void) { return clock_ms*1000000; }
static int SDL_GamepadConnected(SDL_Gamepad *g) { return g->connected; }
static SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad *g) { return g->id; }
static int has_motion(SDL_Gamepad *g) { return g->motion; }
static int steam_virtual(SDL_Gamepad *g) { return g==&virtual_pad; }
static int steam_hidden_id(SDL_JoystickID id) { return id==2; }
static SDL_JoystickID *SDL_GetGamepads(int *n) {
    list_calls++; *n=2;
    SDL_JoystickID *ids=malloc(2*sizeof *ids); ids[0]=1; ids[1]=2; return ids;
}
static SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID id) {
    open_calls++;
    if (id!=2 || fail_open) return NULL;
    return &physical_pad;
}
static void SDL_CloseGamepad(SDL_Gamepad *g) { (void)g; close_calls++; }
static void SDL_free(void *p) { free(p); }
static const char *SDL_GetGamepadName(SDL_Gamepad *g) { (void)g; return "fixture"; }
static unsigned SDL_GetGamepadVendor(SDL_Gamepad *g) { (void)g; return 0x1234; }
static unsigned SDL_GetGamepadProduct(SDL_Gamepad *g) { (void)g; return 0x5678; }
static void rt_log(const char *fmt,...) { (void)fmt; }
'''
MAIN = r'''
int main(int argc,char **argv) {
    CHECK(argc==2);
    if (!strcmp(argv[1],"retry")) {
        CHECK(motion_source()==&virtual_pad);
        CHECK(open_calls==1);
        fail_open=0; clock_ms=500;
        CHECK(motion_source()==&virtual_pad);
        CHECK(open_calls==1 && list_calls==1);
        clock_ms=1000;
        CHECK(motion_source()==&physical_pad);
        CHECK(open_calls==2 && list_calls==2);
        CHECK(pad==&virtual_pad && close_calls==0);
        clock_ms=2000;
        CHECK(motion_source()==&physical_pad);
        CHECK(open_calls==2 && list_calls==2);
    } else if (!strcmp(argv[1],"no-sensors")) {
        fail_open=0; physical_pad.motion=0;
        CHECK(motion_source()==&virtual_pad);
        CHECK(open_calls==1 && close_calls==1);
        clock_ms=1000;
        CHECK(motion_source()==&virtual_pad);
        CHECK(open_calls==1 && close_calls==1);
    } else if (!strcmp(argv[1],"no-hidden")) {
        steam_hidden_n=0;
        CHECK(motion_source()==&virtual_pad);
        CHECK(open_calls==0 && list_calls==0);
    } else return 2;
    puts("motion source passed");
    return 0;
}
'''


class MotionSourceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cc = shutil.which(os.environ.get('CC', r'C:\msys64\ucrt64\bin\clang.exe' if os.name == 'nt' else 'clang'))
        if not cc:
            raise unittest.SkipTest('C compiler required')
        cls.temp = tempfile.TemporaryDirectory(prefix='totk-motion-source-')
        cls.addClassCleanup(cls.temp.cleanup)
        folder = Path(cls.temp.name)
        source = Path(os.environ.get('INPUT_MOTION_TEST_SOURCE', str(ROOT / 'runtime/input.c'))).read_text(encoding='utf-8')
        begin = source.index('static SDL_Gamepad *motion_source(void)')
        end = source.index('// Under lock: (re)enable the sensors', begin)
        harness = folder / 'motion_source.c'
        harness.write_text(FIXTURE + source[begin:end] + MAIN, encoding='utf-8')
        cls.exe = folder / ('motion-source.exe' if os.name == 'nt' else 'motion-source')
        subprocess.run([cc, '-O2', '-Wall', '-Wextra', '-Werror', str(harness), '-o', str(cls.exe)], check=True)

    def check_case(self, case):
        result = subprocess.run([str(self.exe), case], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_failed_open_is_retried_on_the_next_scan_and_buttons_stay_virtual(self):
        self.check_case('retry')

    def test_open_device_without_motion_is_closed_and_not_opened_again(self):
        self.check_case('no-sensors')

    def test_no_hidden_devices_do_not_start_motion_scans(self):
        self.check_case('no-hidden')


if __name__ == '__main__':
    unittest.main(verbosity=2)
